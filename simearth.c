/*
 * TermEarth - a terminal SimEarth-style planet simulator.
 * Build:  make     Run: ./simearth [seed]     Headless test: ./simearth --test N [seed]
 *
 * Life is simulated as species: every cell holds up to three trophic layers
 * (producers, herbivores, carnivores), each with its own species. Species mutate,
 * compete, spread, speciate and go extinct. Several nations (each with its own
 * traits) grow from the sapient species, trade, fight and pollute.
 */
#include <ncurses.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define MAXW 400
#define MAXH 120
#define PW 22   /* tools panel width */
#define MAXSP 240
#define MAXNAT 6
static int W = 78, H = 18;

enum { B_WATER, B_ICE, B_TUNDRA, B_DESERT, B_GRASS, B_FOREST, B_JUNGLE, B_MOUNT };
enum { ST_BARREN, ST_MICROBE, ST_FLORA, ST_FAUNA, ST_SAPIENT, ST_CIV };
enum { V_BIOME, V_TEMP, V_LIFE, V_SPECIES, V_CIV, V_COUNT };
enum { K_MICROBE, K_PLANT, K_HERB, K_CARN, K_SAPIENT };
enum { HB_WATER, HB_LAND, HB_BOTH };

static const char *stage_name[] = {"Barren", "Microbial", "Flora", "Fauna", "Sapient", "Civilization"};
static const char *view_name[] = {"Biome", "Temperature", "Life", "Species", "Nations"};
static const char *kind_name[] = {"microbe", "plant", "herbivore", "carnivore", "sapient"};
static const char *biome_name[] = {"water", "ice", "tundra", "desert", "grass", "forest", "jungle", "mountain"};

typedef struct { const char *name; int cost; const char *desc; } Tool;
static const Tool tools[] = {
    {"Raise land", 4, "uplift terrain"},
    {"Lower land", 4, "subside terrain"},
    {"Seed life", 8, "add a new species"},
    {"Volcano", 12, "uplift + CO2 burst"},
    {"Meteor", 25, "crater, kills life"},
    {"Pump CO2", 10, "+300 ppm (warmer)"},
    {"Scrub CO2", 10, "-300 ppm (cooler)"},
};
#define NTOOLS ((int)(sizeof tools / sizeof tools[0]))

/* ---------- world state ---------- */
static float elev[MAXH][MAXW], temp_[MAXH][MAXW], moist[MAXH][MAXW];
static float life[MAXH][MAXW], herb[MAXH][MAXW], carn[MAXH][MAXW], civ[MAXH][MAXW];
static short psp[MAXH][MAXW], hsp[MAXH][MAXW], csp[MAXH][MAXW];   /* species per layer, -1 none */
static signed char civo[MAXH][MAXW];                                /* owning nation, -1 none */
static unsigned char biome[MAXH][MAXW];

typedef struct {
    char genus[24], latin[48], common[56], parent_name[56];
    int used, alive, kind, hab, born_civ, died_civ;
    float opt_t, tol, opt_m, size;
    double born, died;
    long born_tick, died_tick;
    int ncells;
} Species;
static Species sp[MAXSP];
static int nsp;

typedef struct {
    char name[48];
    int used, active;
    float sci, agg, grow, green;
    double tech, pop, founded;
    int cells, conquests, losses, hy, hx;
} Nation;
static Nation nat[MAXNAT];

static struct {
    double age;        /* Myr, then years once civilised */
    double lum, co2, o2, evo, tech, energy;
    double avg_temp, biomass, pop, ice;
    int stage, won, sapient, nalive, nextinct, nnat;
    long tick;
    char msg[160];
} G;

static double frand(void) { return rand() / (RAND_MAX + 1.0); }
static double rsym(void) { return frand() * 2 - 1; }
static int wrapx(int x) { return (x % W + W) % W; }
static int clampy(int y) { return y < 0 ? 0 : y >= H ? H - 1 : y; }
static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(G.msg, sizeof G.msg, fmt, ap);
    va_end(ap);
}
static void appendf(char *buf, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void appendf(char *buf, size_t n, const char *fmt, ...) {
    size_t l = strlen(buf);
    if (l >= n - 1) return;
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf + l, n - l, fmt, ap);
    va_end(ap);
}
static unsigned hash_str(const char *s) { unsigned h = 5381; while (*s) h = h * 33 + (unsigned char)*s++; return h; }

/* ---------- terrain ---------- */
static void blur(float a[MAXH][MAXW]) {
    static float t[MAXH][MAXW];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            t[y][x] = (a[y][x] * 2 + a[clampy(y - 1)][x] + a[clampy(y + 1)][x] +
                       a[y][wrapx(x - 1)] + a[y][wrapx(x + 1)]) / 6.0f;
    for (int y = 0; y < H; y++) memcpy(a[y], t[y], sizeof(float) * W);
}

static int cmpf(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

static void gen_terrain(void) {
    static float fine[MAXH][MAXW], sorted[MAXH * MAXW];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) elev[y][x] = fine[y][x] = (float)(frand() * 2 - 1);
    for (int i = 0; i < 6; i++) blur(elev);
    for (int i = 0; i < 2; i++) blur(fine);
    float mx = 0.0001f;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            elev[y][x] += fine[y][x] * 0.15f;
            if (fabsf(elev[y][x]) > mx) mx = fabsf(elev[y][x]);
        }
    int n = 0;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) sorted[n++] = elev[y][x];
    qsort(sorted, n, sizeof(float), cmpf);
    float sea = sorted[(int)(n * 0.68)];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) elev[y][x] = (elev[y][x] - sea) / mx * 140.0f;
}

static void new_game(unsigned seed) {
    memset(&G, 0, sizeof G);
    srand(seed);
    memset(life, 0, sizeof life); memset(herb, 0, sizeof herb);
    memset(carn, 0, sizeof carn); memset(civ, 0, sizeof civ);
    memset(psp, 0xff, sizeof psp); memset(hsp, 0xff, sizeof hsp);
    memset(csp, 0xff, sizeof csp); memset(civo, 0xff, sizeof civo);
    memset(sp, 0, sizeof sp); memset(nat, 0, sizeof nat); nsp = 0;
    gen_terrain();
    G.age = 1000; G.lum = 0.8; G.co2 = 2500; G.o2 = 0; G.energy = 60;
    G.avg_temp = 10; G.sapient = -1;
    say("Welcome. Seed life in a warm ocean (tool 3, Enter).");
}

/* ---------- climate ---------- */
static void update_climate(void) {
    static float m[MAXH][MAXW];
    G.lum = 0.75 + 0.25 * fmin(1.0, (G.age < 5000 ? G.age : 5000) / 4600.0);
    double off = 4.0 * log2(G.co2 / 280.0) + (G.lum - 1.0) * 60.0 - 14.0 * G.ice + 5.0;

    for (int y = 0; y < H; y++) {
        double lat = fabs((y + 0.5) / H * 2.0 - 1.0);
        double base = 31.0 - 58.0 * pow(lat, 1.4);
        for (int x = 0; x < W; x++) {
            double t = base + off;
            if (elev[y][x] > 0) t -= elev[y][x] * 0.12;
            else t = t * 0.85 + 3.0;                 /* oceans moderate */
            temp_[y][x] = (float)t;
            m[y][x] = elev[y][x] <= 0 ? 1.0f : 0.0f;
        }
    }
    for (int i = 0; i < 7; i++) {                    /* moisture diffuses from the ocean */
        blur(m);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                if (elev[y][x] <= 0) m[y][x] = 1.0f;
    }
    double icecells = 0, tsum = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            double t = temp_[y][x], mo = m[y][x] * clampd((t + 10) / 25.0, 0.2, 1.0);
            moist[y][x] = (float)mo;
            int b;
            if (elev[y][x] <= 0) b = t < -6 ? B_ICE : B_WATER;
            else if (elev[y][x] > 75) b = t < -2 ? B_ICE : B_MOUNT;
            else if (t < -8) b = B_ICE;
            else if (t < 2) b = B_TUNDRA;
            else if (mo < 0.22 && t > 8) b = B_DESERT;
            else if (mo < 0.4) b = B_GRASS;
            else if (t > 22 && mo > 0.6) b = B_JUNGLE;
            else if (mo > 0.5) b = B_FOREST;
            else b = B_GRASS;
            biome[y][x] = (unsigned char)b;
            if (b == B_ICE) icecells++;
            tsum += t;
        }
    G.ice = icecells / (W * H);
    G.avg_temp = tsum / (W * H);
}

/* ================= species ================= */
static const char *GEN1[] = {"Pro", "Ala", "Ker", "Mon", "Bra", "Tor", "Vel", "Syl", "Nor", "Ixo", "Cre", "Fal", "Dra", "Lum", "Ory", "Pel", "Zan", "Gor", "Thal", "Mer"};
static const char *GEN2[] = {"ta", "ni", "ro", "ke", "la", "mu", "vi", "so", "dra", "pho", "ri", "ga"};
static const char *GEN3[] = {"us", "a", "is", "on", "ium", "ella", "opsis", "ax", "ites", "ina"};
#define NELEM(a) ((int)(sizeof(a) / sizeof((a)[0])))

static void make_genus(char *out, size_t n) {
    snprintf(out, n, "%s%s%s", GEN1[rand() % NELEM(GEN1)], GEN2[rand() % NELEM(GEN2)], GEN3[rand() % NELEM(GEN3)]);
}

static const char *epithet(const Species *s) {
    if (s->kind == K_SAPIENT) return "sapiens";
    if (s->size > 0.85) return "gigas";
    if (s->size < 0.12) return "minimus";
    if (s->opt_t < 2) return "borealis";
    if (s->opt_t > 32) return "tropicalis";
    if (s->hab == HB_WATER) return "aquaticus";
    if (s->opt_m < 0.28) return "arenarius";
    if (s->opt_m > 0.7) return "palustris";
    return s->opt_t < 14 ? "montanus" : "campestris";
}

static const char *adjective(const Species *s, unsigned h) {
    static const char *cold[] = {"Frost", "Polar", "Glacial", "Snow"};
    static const char *hot[] = {"Sun", "Ember", "Scorch", "Blaze"};
    static const char *dry[] = {"Dune", "Dust", "Sand", "Mesa"};
    static const char *wet[] = {"Marsh", "Mist", "Bog", "Fen"};
    static const char *sea[] = {"Reef", "Tide", "Deep", "Brine"};
    static const char *mild[] = {"Meadow", "Glen", "Plains", "Dell", "Highland"};
    if (s->opt_t < 3) return cold[h % 4];
    if (s->opt_t > 31) return hot[h % 4];
    if (s->hab == HB_WATER) return sea[h % 4];
    if (s->kind == K_PLANT && s->opt_m < 0.28) return dry[h % 4];
    if (s->opt_m > 0.7) return wet[h % 4];
    return mild[h % 5];
}

static const char *form_name(const Species *s) {
    double z = s->size; int w = s->hab == HB_WATER;
    switch (s->kind) {
    case K_MICROBE: { static const char *f[] = {"Bacteria", "Slime", "Mat", "Plankton", "Archaea"}; return f[(int)(s->opt_t * 7 + 100) % 5]; }
    case K_PLANT:
        if (w) return z < 0.3 ? "Algae" : z < 0.6 ? "Seaweed" : "Kelp";
        if (z < 0.15) return "Lichen";
        if (z < 0.3) return "Moss";
        if (z < 0.5) return s->opt_m < 0.3 ? "Succulent" : "Fern";
        if (z < 0.7) return s->opt_m < 0.3 ? "Cactus" : s->opt_m > 0.65 ? "Reed" : "Grass";
        return "Tree";
    case K_HERB:
        if (w) return z < 0.25 ? "Krill" : z < 0.5 ? "Minnow" : z < 0.75 ? "Sea Cow" : "Grazing Whale";
        return z < 0.2 ? "Beetle" : z < 0.4 ? "Hopper" : z < 0.65 ? "Grazer" : z < 0.85 ? "Herd Beast" : "Behemoth";
    case K_CARN:
        if (w) return z < 0.3 ? "Eel" : z < 0.6 ? "Hunter Fish" : z < 0.85 ? "Shark" : "Sea Dragon";
        return z < 0.2 ? "Spider" : z < 0.4 ? "Lizard" : z < 0.65 ? "Prowler" : z < 0.85 ? "Predator" : "Apex Hunter";
    default: return "Hominid";
    }
}

static void finalize_names(Species *s, const Species *parent) {
    static const char *roman[] = {"", "", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X", "XI", "XII"};
    if (parent && parent->kind == s->kind) snprintf(s->genus, sizeof s->genus, "%s", parent->genus);
    else make_genus(s->genus, sizeof s->genus);
    for (int tries = 0; tries < 40; tries++) {
        snprintf(s->latin, sizeof s->latin, "%s %s", s->genus, epithet(s));
        int dup = 0;
        for (int i = 0; i < nsp; i++) if (sp[i].used && !strcmp(sp[i].latin, s->latin)) { dup = 1; break; }
        if (!dup) break;
        make_genus(s->genus, sizeof s->genus);
    }
    char base[56];
    snprintf(base, sizeof base, "%s %s", adjective(s, hash_str(s->latin)), form_name(s));
    int n = 0;
    for (int i = 0; i < nsp; i++) if (sp[i].used && !strncmp(sp[i].common, base, strlen(base))) n++;
    if (n > 0) snprintf(s->common, sizeof s->common, "%s %s", base, n < NELEM(roman) ? roman[n + 1 < NELEM(roman) ? n + 1 : n] : "XX");
    else snprintf(s->common, sizeof s->common, "%s", base);
}

static int alloc_species(void) {
    if (nsp < MAXSP) return nsp++;
    int best = -1;
    for (int i = 0; i < nsp; i++)
        if (!sp[i].alive && i != G.sapient && (best < 0 || sp[i].died_tick < sp[best].died_tick)) best = i;
    return best;
}

/* commit a prepared species into a slot; returns its index or -1 */
static int commit_species(Species *t, const Species *parent) {
    t->used = 1; t->alive = 1; t->born = G.age; t->born_civ = G.stage == ST_CIV;
    t->born_tick = G.tick; t->ncells = 0;
    finalize_names(t, parent);
    t->parent_name[0] = 0;
    if (parent) snprintf(t->parent_name, sizeof t->parent_name, "%s", parent->common);
    int i = alloc_species();
    if (i < 0) return -1;
    sp[i] = *t;
    return i;
}

static double fit(const Species *s, int y, int x) {
    int water = elev[y][x] <= 0;
    if (s->hab == HB_WATER && !water) return 0;
    if (s->hab == HB_LAND && water) return 0;
    double f = clampd(1.0 - fabs(temp_[y][x] - s->opt_t) / s->tol, 0, 1);
    f *= clampd(1.4 - s->tol / 35.0, 0.5, 1.0);          /* specialists peak higher */
    if (!water && s->kind == K_PLANT) f *= clampd(1.0 - fabs(moist[y][x] - s->opt_m) / 0.9, 0.35, 1.0);
    if (s->kind == K_MICROBE && !water && G.stage >= ST_FLORA) f *= 0.4;
    return f;
}
static double score(const Species *s, int y, int x) {
    double f = fit(s, y, x);
    return f > 0 && s->kind == K_PLANT ? f + 0.1 + 0.5 * s->size : f;
}

static Species fresh_species(int kind, int hab, int y, int x) {
    Species s; memset(&s, 0, sizeof s);
    s.kind = kind; s.hab = hab;
    s.opt_t = (float)clampd(temp_[y][x], -10, 42);
    s.tol = 27; s.opt_m = (float)clampd(moist[y][x], 0.05, 0.95);
    s.size = kind == K_MICROBE ? 0.02f : kind == K_PLANT ? 0.1f : kind == K_HERB ? 0.12f : 0.18f;
    return s;
}

static void mutate(Species *c, int y, int x) {
    c->opt_t = (float)clampd(c->opt_t + (temp_[y][x] - c->opt_t) * 0.4 + rsym() * 4.0, -10, 45);
    c->tol = (float)clampd(c->tol + rsym() * 3.0, 12, 34);
    c->opt_m = (float)clampd(c->opt_m + (moist[y][x] - c->opt_m) * 0.2 + rsym() * 0.12, 0.02, 0.98);
    c->size = (float)clampd(c->size + rsym() * 0.12 + (c->kind == K_MICROBE ? 0 : c->kind == K_PLANT ? 0.12 : 0.04), 0.02, 1.0);
}

static void place(int kind, int idx, int y, int x, double amt) {
    switch (kind) {
    case K_MICROBE: case K_PLANT: psp[y][x] = (short)idx; if (life[y][x] < amt || psp[y][x] != idx) life[y][x] = (float)amt; break;
    case K_HERB: hsp[y][x] = (short)idx; if (herb[y][x] < amt) herb[y][x] = (float)amt; break;
    case K_CARN: csp[y][x] = (short)idx; if (carn[y][x] < amt) carn[y][x] = (float)amt; break;
    default: break;
    }
}

static int has_land_neighbor(int y, int x, int *ty, int *tx) {
    int cnt = 0;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int ny = clampy(y + dy), nx = wrapx(x + dx);
            if (elev[ny][nx] > 0 && biome[ny][nx] != B_ICE && ++cnt == 1 + rand() % 3) { *ty = ny; *tx = nx; }
        }
    return cnt;
}

static void speciate(void) {
    int tries = 2 + W * H / 800;
    for (int k = 0; k < tries; k++) {
        if (frand() > 0.09) continue;
        int y = rand() % H, x = rand() % W, layer = rand() % 3;
        if (layer == 0 && G.stage >= ST_FLORA)               /* land plants get their share of evolution */
            for (int t = 0; t < 12 && elev[y][x] <= 0; t++) { y = rand() % H; x = rand() % W; }
        int ps = -1; double amt = 0;
        if (layer == 0) { ps = psp[y][x]; amt = life[y][x]; }
        else if (G.stage >= ST_FAUNA && layer == 1) { ps = hsp[y][x]; amt = herb[y][x]; }
        else if (G.stage >= ST_FAUNA && layer == 2) { ps = csp[y][x]; amt = carn[y][x]; }
        if (ps < 0 || amt < 0.2) continue;
        Species c = sp[ps]; Species par = sp[ps];
        mutate(&c, y, x);
        int ty = y, tx = x; const char *what = NULL;
        if (c.kind == K_MICROBE && G.stage >= ST_FLORA && frand() < 0.35) {
            c.kind = K_PLANT; c.hab = elev[y][x] <= 0 ? HB_WATER : HB_LAND; c.size = 0.1f; what = "evolves";
        } else if (c.kind == K_HERB && frand() < 0.4 && csp[y][x] < 0 && herb[y][x] > 0.2) {
            c.kind = K_CARN; c.size += 0.06f; what = "evolves as a new predator";
        }
        if (c.kind != K_MICROBE && c.hab == HB_WATER && frand() < 0.25) {
            int ny = y, nx = x;
            if (has_land_neighbor(y, x, &ny, &nx)) { c.hab = HB_LAND; ty = ny; tx = nx; what = "crawls onto land"; }
        }
        if (fit(&c, ty, tx) < 0.15) continue;
        if (c.kind == K_HERB && life[ty][tx] < 0.1) continue;
        if (c.kind == K_CARN && herb[ty][tx] < 0.1 && !(ty == y && tx == x)) continue;
        int idx = commit_species(&c, &par);
        if (idx < 0) continue;
        place(c.kind, idx, ty, tx, 0.1);
        if (what && frand() < 0.5) say("%s %s from %s.", sp[idx].common, what, par.common);
    }
}

static void count_species(void) {
    for (int i = 0; i < nsp; i++) sp[i].ncells = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            if (psp[y][x] >= 0) sp[psp[y][x]].ncells++;
            if (hsp[y][x] >= 0) sp[hsp[y][x]].ncells++;
            if (csp[y][x] >= 0) sp[csp[y][x]].ncells++;
            if (civo[y][x] >= 0 && civ[y][x] > 0.02 && G.sapient >= 0) sp[G.sapient].ncells++;
        }
    G.nalive = G.nextinct = 0;
    for (int i = 0; i < nsp; i++) {
        if (!sp[i].used) continue;
        if (sp[i].alive && sp[i].ncells == 0) {
            sp[i].alive = 0; sp[i].died = G.age; sp[i].died_civ = G.stage == ST_CIV; sp[i].died_tick = G.tick;
            say("%s (%s) has gone extinct.", sp[i].common, sp[i].latin);
            if (i == G.sapient) G.sapient = -1;
        }
        if (sp[i].alive) G.nalive++; else G.nextinct++;
    }
}

/* ---------- producers / herbivores / carnivores ---------- */
static double biomecap(int y, int x) {
    int b = biome[y][x];
    double c;
    if (G.stage == ST_BARREN) return 0;
    switch (b) {
    case B_WATER: c = 0.7; break;
    case B_ICE: return 0;
    case B_TUNDRA: c = 0.2; break;
    case B_DESERT: c = 0.08; break;
    case B_GRASS: c = 0.55; break;
    case B_FOREST: c = 0.85; break;
    case B_JUNGLE: c = 1.0; break;
    default: c = 0.05; break;
    }
    if (b != B_WATER) {
        if (G.stage == ST_MICROBE) c *= 0.03;
        if (G.o2 < 1.0 && G.stage >= ST_FLORA) c *= 0.5;
    }
    return c;
}

static void update_producers(void) {
    static float nl[MAXH][MAXW]; static short ns[MAXH][MAXW];
    double total = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int s = psp[y][x]; double l = life[y][x];
            int bs = -1; double bsc = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int ny = clampy(y + dy), nx = wrapx(x + dx), t = psp[ny][nx];
                    if (t < 0 || t == s || life[ny][nx] < 0.1) continue;
                    double sc = score(&sp[t], y, x);
                    if (sc > bsc) { bsc = sc; bs = t; }
                }
            if (s < 0) {
                if (bs >= 0 && bsc > 0.05) { s = bs; l = 0.02; } else l = 0;
            } else if (bs >= 0 && bsc > score(&sp[s], y, x) + 0.12 && frand() < 0.25) {
                s = bs; l *= 0.5;                        /* displaced by a fitter neighbour */
            }
            if (s >= 0) {
                double cap = biomecap(y, x) * fit(&sp[s], y, x);
                if (sp[s].kind == K_PLANT) cap *= 0.6 + 1.0 * sp[s].size;
                l += (cap - l) * 0.12;
                l -= herb[y][x] * 0.03;                  /* grazing */
                int o = civo[y][x];
                if (civ[y][x] > 0 && o >= 0) l -= civ[y][x] * 0.04 * (1 + (nat[o].tech > 35 ? 1 : 0));
            }
            if (l < 0.004) { l = 0; s = -1; }
            nl[y][x] = (float)clampd(l, 0, 1); ns[y][x] = (short)s;
            total += nl[y][x];
        }
    for (int y = 0; y < H; y++) { memcpy(life[y], nl[y], sizeof(float) * W); memcpy(psp[y], ns[y], sizeof(short) * W); }
    G.biomass = total / (W * H);
}

/* shared logic for the two animal layers */
static void update_animals(float amt[MAXH][MAXW], short spc[MAXH][MAXW], float food[MAXH][MAXW],
                           float pred[MAXH][MAXW], double eff, double colonise_min) {
    static float na[MAXH][MAXW]; static short ns[MAXH][MAXW];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int s = spc[y][x]; double a = amt[y][x], fd = food[y][x];
            int bs = -1; double bsc = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int ny = clampy(y + dy), nx = wrapx(x + dx), t = spc[ny][nx];
                    if (t < 0 || t == s || amt[ny][nx] < 0.1) continue;
                    double sc = fit(&sp[t], y, x);
                    if (sc > bsc) { bsc = sc; bs = t; }
                }
            if (s < 0) {
                if (bs >= 0 && bsc > 0.05 && fd > colonise_min && frand() < 0.3) { s = bs; a = 0.02; } else a = 0;
            } else if (bs >= 0 && bsc > fit(&sp[s], y, x) + 0.12 && frand() < 0.25) {
                s = bs; a *= 0.5;
            }
            if (s >= 0) {
                double target = fd < 0.05 ? 0 : fd * eff * fit(&sp[s], y, x);
                a += (target - a) * 0.1;
                if (pred) a -= pred[y][x] * 0.05;        /* hunted */
            }
            if (a < 0.004) { a = 0; s = -1; }
            na[y][x] = (float)clampd(a, 0, 1); ns[y][x] = (short)s;
        }
    for (int y = 0; y < H; y++) { memcpy(amt[y], na[y], sizeof(float) * W); memcpy(spc[y], ns[y], sizeof(short) * W); }
}

/* ---------- stage transitions that seed new species ---------- */
static void spawn_flora(void) {
    int made = 0;
    for (int t = 0; t < 600 && made < 3; t++) {            /* aquatic plants from microbes */
        int y = rand() % H, x = rand() % W, s = psp[y][x];
        if (s < 0 || life[y][x] < 0.08 || elev[y][x] > 0) continue;
        Species par = sp[s], c = par;
        mutate(&c, y, x); c.kind = K_PLANT; c.hab = HB_WATER; c.size = 0.15f;
        int i = commit_species(&c, &par);
        if (i >= 0) { place(K_PLANT, i, y, x, life[y][x]); made++; }
    }
    made = 0;
    for (int t = 0; t < 1500 && made < 3; t++) {            /* land plants at the coast */
        int y = rand() % H, x = rand() % W;
        if (elev[y][x] <= 0 || biome[y][x] == B_ICE) continue;
        int ny = y, nx = x, found = 0;
        for (int dy = -1; dy <= 1 && !found; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int a = clampy(y + dy), b = wrapx(x + dx);
                if (elev[a][b] <= 0 && psp[a][b] >= 0 && life[a][b] > 0.1) { ny = a; nx = b; found = 1; break; }
            }
        if (!found) continue;
        Species par = sp[psp[ny][nx]], c = fresh_species(K_PLANT, HB_LAND, y, x);
        c.opt_t = par.opt_t; c.size = 0.08f;
        if (fit(&c, y, x) < 0.1) continue;
        int i = commit_species(&c, &par);
        if (i >= 0) { place(K_PLANT, i, y, x, 0.15); made++; }
    }
}

static void spawn_fauna(void) {
    int made = 0;
    for (int t = 0; t < 2000 && made < 4; t++) {
        int y = rand() % H, x = rand() % W;
        int water = elev[y][x] <= 0;
        if (life[y][x] < 0.25 || psp[y][x] < 0 || (made % 2 == 1) == water) continue;   /* alternate sea / land */
        Species par = sp[psp[y][x]], c = fresh_species(K_HERB, water ? HB_WATER : HB_LAND, y, x);
        if (fit(&c, y, x) < 0.15) continue;
        int i = commit_species(&c, &par);
        if (i >= 0) { place(K_HERB, i, y, x, 0.2); made++; }
    }
}

static void make_sapient(void) {
    int best = -1;
    for (int pass = 0; pass < 2 && best < 0; pass++)
        for (int i = 0; i < nsp; i++) {
            if (!sp[i].alive || (sp[i].kind != K_HERB && sp[i].kind != K_CARN)) continue;
            if (pass == 0 && sp[i].hab != HB_LAND) continue;
            if (best < 0 || sp[i].ncells > sp[best].ncells) best = i;
        }
    Species c; memset(&c, 0, sizeof c);
    c.kind = K_SAPIENT; c.hab = HB_LAND; c.tol = 30; c.opt_m = 0.5f; c.size = 0.45f; c.opt_t = 20;
    Species par; int havepar = best >= 0;
    if (havepar) { par = sp[best]; c.opt_t = par.opt_t; }
    int i = commit_species(&c, havepar ? &par : NULL);
    G.sapient = i;
}

/* ================= nations ================= */
static int near_nation(int y, int x, int r) {
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            int ny = y + dy; if (ny < 0 || ny >= H) continue;
            int nx = wrapx(x + dx);
            if (civo[ny][nx] >= 0 && civ[ny][nx] > 0.05) return 1;
        }
    return 0;
}

static int found_nation(int y, int x) {
    static const char *PA[] = {"Kar", "Thu", "Vel", "Ora", "Syn", "Mor", "Eld", "Zar", "Bel", "Ith", "Nav", "Ur"};
    static const char *PB[] = {"an", "ul", "eth", "ora", "ik", "ar", "on", "ium"};
    static const char *S_WAR[] = {"Empire", "Horde", "Dominion", "Hegemony"};
    static const char *S_SCI[] = {"Collective", "Technocracy", "Academy"};
    static const char *S_GRN[] = {"Concord", "Covenant", "Grove"};
    static const char *S_MID[] = {"Republic", "Union", "Kingdom", "League"};
    int id = -1;
    for (int i = 0; i < MAXNAT && id < 0; i++) if (!nat[i].used) id = i;
    for (int i = 0; i < MAXNAT && id < 0; i++) if (!nat[i].active) id = i;
    if (id < 0) return -1;
    Nation *n = &nat[id];
    memset(n, 0, sizeof *n);
    n->used = n->active = 1;
    n->sci = (float)(0.7 + frand() * 0.8); n->agg = (float)frand();
    n->grow = (float)(0.7 + frand() * 0.7); n->green = (float)(0.4 + frand() * 1.1);
    n->tech = 1; n->hy = y; n->hx = x; n->founded = G.stage == ST_CIV ? G.age : 0;
    const char *suf = n->agg > 0.65 ? S_WAR[rand() % 4] : n->sci > 1.2 ? S_SCI[rand() % 3]
                    : n->green < 0.6 ? S_GRN[rand() % 3] : S_MID[rand() % 4];
    snprintf(n->name, sizeof n->name, "%s%s %s", PA[rand() % NELEM(PA)], PB[rand() % NELEM(PB)], suf);
    for (int i = 0; i < MAXNAT; i++)                      /* keep names distinct */
        if (i != id && nat[i].used && !strcmp(nat[i].name, n->name)) n->name[0] = 'Q';
    civ[y][x] = 0.2f; civo[y][x] = (signed char)id;
    return id;
}

static int era_of(double tech) { return tech < 10 ? 0 : tech < 30 ? 1 : tech < 60 ? 2 : tech < 100 ? 3 : 4; }

static int try_found(double min_life, int spacing) {
    for (int t = 0; t < 300; t++) {
        int y = rand() % H, x = rand() % W, b = biome[y][x];
        if (b == B_WATER || b == B_ICE || life[y][x] < min_life || near_nation(y, x, spacing)) continue;
        return found_nation(y, x);
    }
    return -1;
}

static void update_nations(void) {
    double pop[MAXNAT] = {0}; int cells[MAXNAT] = {0};
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            double c = civ[y][x];
            if (c <= 0) continue;
            int o = civo[y][x];
            if (o < 0 || !nat[o].active) { civ[y][x] = 0; civo[y][x] = -1; continue; }
            Nation *N = &nat[o];
            double t = temp_[y][x];
            int b = biome[y][x];
            if (b == B_WATER || b == B_ICE) c = 0;
            else {
                c += 0.06 * (1 - c) * clampd(life[y][x] * 2 + 0.4, 0, 1);
                if (t > 40 || t < -12) c -= 0.15;
                if (life[y][x] < 0.05) c -= 0.02;
                if (c > 0.4 && frand() < (0.12 + N->tech * 0.002) * N->grow) {
                    int ny = clampy(y + rand() % 3 - 1), nx = wrapx(x + rand() % 3 - 1);
                    int nb = biome[ny][nx];
                    if (nb != B_WATER && nb != B_ICE) {
                        int p = civo[ny][nx];
                        if (civ[ny][nx] < 0.05 || p < 0) { civ[ny][nx] = 0.08f; civo[ny][nx] = (signed char)o; }
                        else if (p != o && nat[p].active) {
                            Nation *P = &nat[p];
                            if (frand() < N->agg * 0.5 + 0.02) {               /* war */
                                double atk = c * (1 + N->tech * 0.02) * (0.7 + frand() * 0.6);
                                double def = civ[ny][nx] * (1 + P->tech * 0.02) * (0.7 + frand() * 0.6) * 1.1;
                                if (atk > def) {
                                    civ[ny][nx] *= 0.5f; civo[ny][nx] = (signed char)o; c -= 0.05;
                                    N->conquests++; P->losses++;
                                    if (frand() < 0.15) say("%s seizes land from %s!", N->name, P->name);
                                } else c -= 0.1;
                            } else {                                            /* trade: tech diffuses */
                                if (P->tech > N->tech) N->tech += (P->tech - N->tech) * 0.003;
                                else P->tech += (N->tech - P->tech) * 0.003;
                            }
                        }
                    }
                }
            }
            if (c <= 0.01) { civ[y][x] = 0; civo[y][x] = -1; }
            else { civ[y][x] = (float)clampd(c, 0, 1); pop[civo[y][x]] += civ[y][x]; cells[civo[y][x]]++; }
        }
    int active = 0; double best = 0, total = 0;
    for (int i = 0; i < MAXNAT; i++) {
        Nation *N = &nat[i];
        if (!N->active) continue;
        N->pop = pop[i]; N->cells = cells[i];
        if (N->pop < 0.05) {
            N->active = 0;
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (civo[y][x] == i) { civ[y][x] = 0; civo[y][x] = -1; }
            say("The %s has collapsed.", N->name);
            continue;
        }
        N->tech += (0.02 + N->pop * 0.004) * N->sci;
        if (N->tech > 35) G.co2 += (N->tech - 35) * N->pop * 0.0015 * N->green;      /* emissions */
        active++; total += N->pop;
        if (N->tech > best) best = N->tech;
        if (N->tech >= 100 && !G.won) { G.won = 1; say("%s reaches the stars! YOU WIN! (keep playing if you like)", N->name); }
    }
    G.nnat = active; G.pop = total; G.tech = best;
    if (active < MAXNAT && active > 0 && frand() < 0.004) {
        int id = try_found(0.3, 7);
        if (id >= 0) say("A new people arise: the %s.", nat[id].name);
    }
    if (active == 0) {
        G.stage = ST_FAUNA; G.evo = 300; G.tech = 0; G.pop = 0;
        say("All civilizations have perished. Life goes on...");
    }
}

/* ---------- life orchestration ---------- */
static void update_life(void) {
    update_producers();
    if (G.stage >= ST_FAUNA) {
        update_animals(herb, hsp, life, carn, 0.9, 0.15);
        update_animals(carn, csp, herb, NULL, 0.7, 0.1);
    }
    speciate();
    count_species();

    double land_bonus = G.stage >= ST_FLORA ? 1.0 : 0.4;
    G.o2 += G.biomass * 1.2 * land_bonus - G.o2 * 0.03 * (0.3 + G.biomass);
    G.o2 = clampd(G.o2, 0, 35);
    G.co2 += 25.0 - G.biomass * 42.0 * land_bonus - (G.co2 - 100) * 0.012;
    G.co2 = clampd(G.co2, 150, 12000);

    if (G.stage == ST_BARREN) {
        if (G.biomass > 0.005) { G.stage = ST_MICROBE; say("Life has taken hold: microbial era."); }
    } else if (G.stage >= ST_MICROBE && G.stage < ST_SAPIENT) {
        G.evo += G.biomass * 3.0 * (G.stage == ST_MICROBE ? 1.5 : 1.0);
        if (G.stage == ST_MICROBE && G.evo > 60 && G.o2 > 0.5) { G.stage = ST_FLORA; spawn_flora(); say("Plants evolve and begin to colonise the land!"); }
        else if (G.stage == ST_FLORA && G.evo > 200 && G.o2 > 6) { G.stage = ST_FAUNA; spawn_fauna(); say("Animals appear and graze the planet."); }
        else if (G.stage == ST_FAUNA && G.evo > 450 && G.biomass > 0.1) { G.stage = ST_SAPIENT; make_sapient(); say("Intelligence emerges..."); }
    }
    if (G.stage == ST_SAPIENT) {
        int first = try_found(0.3, 0);
        if (first < 0) first = try_found(0.1, 0);
        if (first >= 0) {
            G.stage = ST_CIV; G.age = 0; G.tech = 1;
            for (int i = 0; i < 2; i++) try_found(0.25, 12);            /* other tribes on other lands */
            say("Tribes form. Civilization begins (year 0): the %s and others.", nat[first].name);
        }
    }
}

/* ---------- geology & events ---------- */
static void poke(int y0, int x0, int r, float dh) {
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            int y = y0 + dy, x = wrapx(x0 + dx);
            if (y < 0 || y >= H) continue;
            double f = 1.0 - (double)(abs(dx) + abs(dy)) / (2.0 * r + 1);
            elev[y][x] = (float)clampd(elev[y][x] + dh * f, -150, 150);
        }
}

static void kill_area(int y0, int x0, int r) {
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            int y = y0 + dy, x = wrapx(x0 + dx);
            if (y < 0 || y >= H) continue;
            life[y][x] *= 0.1f; herb[y][x] *= 0.1f; carn[y][x] *= 0.1f; civ[y][x] = 0;
        }
}

static void update_geology(void) {
    static float n[MAXH][MAXW];
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float avg = (elev[clampy(y - 1)][x] + elev[clampy(y + 1)][x] +
                         elev[y][wrapx(x - 1)] + elev[y][wrapx(x + 1)]) * 0.25f;
            n[y][x] = elev[y][x] + (avg - elev[y][x]) * 0.01f;
        }
    for (int y = 0; y < H; y++) memcpy(elev[y], n[y], sizeof(float) * W);
    if (rand() % 3 == 0) {
        int y = rand() % H, x = rand() % W;
        poke(y, x, 2 + rand() % 3, (frand() < 0.5 ? -1 : 1) * (6 + frand() * 10));
    }
    if (frand() < 0.03) {
        int y = rand() % H, x = rand() % W;
        poke(y, x, 1, 25);
        G.co2 += 60;
        say("A volcano erupts at (%d,%d)!", x, y);
    }
    if (frand() < 0.0015) {
        int y = rand() % H, x = rand() % W;
        poke(y, x, 2, -45);
        kill_area(y, x, 3);
        G.co2 = fmax(150, G.co2 - 100);
        say("A meteor strikes at (%d,%d)!", x, y);
    }
}

static void step(void) {
    G.tick++;
    G.energy = fmin(100.0, G.energy + 1.5);
    update_geology();
    update_climate();
    update_life();
    if (G.stage == ST_CIV) { update_nations(); G.age += 200; }
    else G.age += 5;
}

/* ---------- player tools ---------- */
static int seed_here(int y, int x) {
    int water = elev[y][x] <= 0, kind, hab;
    if (biome[y][x] == B_ICE) { say("Nothing can be seeded on ice."); return 0; }
    if (G.stage == ST_BARREN) {
        if (!(water && temp_[y][x] > 0 && temp_[y][x] < 45)) { say("First life needs a warm, ice-free ocean."); return 0; }
        kind = K_MICROBE; hab = HB_BOTH;
    } else if (psp[y][x] < 0 || life[y][x] < 0.1) {
        kind = G.stage == ST_MICROBE ? K_MICROBE : K_PLANT;
        hab = kind == K_MICROBE ? HB_BOTH : water ? HB_WATER : HB_LAND;
    } else if (G.stage >= ST_FAUNA && hsp[y][x] < 0) {
        kind = K_HERB; hab = water ? HB_WATER : HB_LAND;
    } else if (G.stage >= ST_FAUNA && csp[y][x] < 0 && herb[y][x] > 0.15) {
        kind = K_CARN; hab = water ? HB_WATER : HB_LAND;
    } else {
        say("This cell already holds a full food chain; try another spot.");
        return 0;
    }
    Species c = fresh_species(kind, hab, y, x);
    if (fit(&c, y, x) < 0.1) { say("Conditions here are too extreme for any %s.", kind_name[kind]); return 0; }
    Species par; memset(&par, 0, sizeof par);
    int i = commit_species(&c, NULL);
    if (i < 0) { say("The planet cannot hold any more species."); return 0; }
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int ny = clampy(y + dy), nx = wrapx(x + dx);
            if (fit(&sp[i], ny, nx) < 0.05) continue;
            if (kind == K_HERB && life[ny][nx] < 0.1) continue;
            if (kind == K_CARN && herb[ny][nx] < 0.1) continue;
            place(kind, i, ny, nx, 0.3);
        }
    if (G.stage == ST_BARREN) { G.stage = ST_MICROBE; say("Life begins: %s (%s).", sp[i].common, sp[i].latin); }
    else say("Seeded %s (%s).", sp[i].common, sp[i].latin);
    (void)par;
    return 1;
}

static void apply_tool(int tool, int cy, int cx) {
    if (G.energy < tools[tool].cost) { say("Not enough energy for %s (need %d).", tools[tool].name, tools[tool].cost); return; }
    G.energy -= tools[tool].cost;
    switch (tool) {
    case 0: poke(cy, cx, 2, 30); break;
    case 1: poke(cy, cx, 2, -30); break;
    case 2: if (!seed_here(cy, cx)) { G.energy += tools[tool].cost; return; } break;
    case 3: poke(cy, cx, 1, 40); G.co2 += 80; say("Volcano!"); break;
    case 4: poke(cy, cx, 2, -45); kill_area(cy, cx, 3); say("Meteor impact!"); break;
    case 5: G.co2 = fmin(12000, G.co2 + 300); say("CO2 pumped into the sky."); break;
    case 6: G.co2 = fmax(150, G.co2 - 300); say("CO2 scrubbed from the sky."); break;
    }
    update_climate();
}

/* ================= info text ================= */
typedef struct { int type, idx; double amt; } Layer;   /* type: 0 nation, 1 carn, 2 herb, 3 producer */

static int layers_at(int y, int x, Layer *out) {
    int n = 0;
    if (civo[y][x] >= 0 && civ[y][x] > 0.05 && nat[(int)civo[y][x]].active) out[n++] = (Layer){0, civo[y][x], civ[y][x]};
    if (csp[y][x] >= 0 && carn[y][x] > 0.03) out[n++] = (Layer){1, csp[y][x], carn[y][x]};
    if (hsp[y][x] >= 0 && herb[y][x] > 0.03) out[n++] = (Layer){2, hsp[y][x], herb[y][x]};
    if (psp[y][x] >= 0 && life[y][x] > 0.03) out[n++] = (Layer){3, psp[y][x], life[y][x]};
    return n;
}

static const char *size_word(double z) { return z < 0.2 ? "tiny" : z < 0.45 ? "small" : z < 0.7 ? "sizeable" : "massive"; }
static const char *climate_word(double t) { return t < 0 ? "frigid" : t < 8 ? "cold" : t < 16 ? "cool" : t < 24 ? "temperate" : t < 32 ? "warm" : "hot"; }
static const char *moist_word(double m) { return m < 0.25 ? "arid" : m < 0.5 ? "semi-arid" : m < 0.7 ? "humid" : "wet"; }
static const char *dens_word(double a) { return a < 0.3 ? "sparse" : a < 0.6 ? "moderate" : "lush"; }

static void describe_species(const Species *s, double amt, char *out, size_t n) {
    static const char *intro[5][3] = {
        {"A single-celled colonist living in films and mats, it drives the planet's chemistry.",
         "Microscopic and endlessly numerous, it recycles nutrients and reshapes the atmosphere.",
         "Simple cells that multiply fast and adapt faster."},
        {"Rooted and patient, it turns sunlight into sugar and feeds everything above it.",
         "A photosynthesiser that fixes carbon and quietly shapes the soil and air around it.",
         "It converts sunlight and CO2 into living tissue, anchoring its habitat."},
        {"It grazes the plants and algae around it, and is itself a meal for predators.",
         "A plant-eater whose herds or shoals strip and fertilise the growth around them.",
         "It converts vegetation into meat, linking plants to hunters."},
        {"A hunter that culls herbivores and keeps their numbers in check.",
         "It stalks and chases prey, and its presence shapes where herbivores dare to live.",
         "A predator whose hunting reshapes the animals below it on the food chain."},
        {"Tool-making, social and curious, the first species to reshape the world on purpose.",
         "Clever and cooperative, it passes knowledge down the generations.",
         "It tells stories, trades and builds."}};
    const char *hab = s->hab == HB_WATER ? "aquatic" : s->hab == HB_LAND ? "land" : "ubiquitous";
    out[0] = 0;
    appendf(out, n, "%s", intro[s->kind][hash_str(s->latin) % 3]);
    appendf(out, n, " A %s %s %s of %s climates", size_word(s->size), hab, kind_name[s->kind], climate_word(s->opt_t));
    if (s->kind == K_PLANT && s->hab != HB_WATER) appendf(out, n, " and %s ground", moist_word(s->opt_m));
    appendf(out, n, ".");
    if (s->tol < 17) appendf(out, n, " A narrow specialist.");
    else if (s->tol > 28) appendf(out, n, " An adaptable generalist.");
    if (s->parent_name[0]) appendf(out, n, " Evolved from the %s.", s->parent_name);
    appendf(out, n, " First appeared at %.0f %s.", s->born, s->born_civ ? "years" : "Myr");
    appendf(out, n, " Range: %d cells (%.0f%% of the world); local abundance %s.",
            s->ncells, s->ncells * 100.0 / (W * H), dens_word(amt));
}

static void describe_nation(const Nation *N, double amt, char *out, size_t n) {
    static const char *ct[] = {
        "Small bands of tool-users follow the herds, make fire and tell stories.",
        "Fields of grain, walled towns and trade roads mark a settled people. Writing and metal tools spread quickly.",
        "Smokestacks, railways and factories transform the landscape. Coal and oil power rapid growth, and rising CO2.",
        "Glittering networks of cities, wires and satellites cover the land. Knowledge doubles within a generation.",
        "Orbital docks and launch gantries gleam. This people has outgrown the cradle and looks to the stars."};
    out[0] = 0;
    appendf(out, n, "%s", ct[era_of(N->tech)]);
    appendf(out, n, " They are %s, %s and %s.",
            N->agg > 0.66 ? "warlike" : N->agg < 0.33 ? "peaceful" : "wary",
            N->sci > 1.2 ? "scholarly" : N->sci < 0.9 ? "traditional" : "inventive",
            N->green < 0.7 ? "reverent of nature" : N->green > 1.2 ? "heavily industrial" : "pragmatic");
    if (G.sapient >= 0) appendf(out, n, " A people of the %s.", sp[G.sapient].common);
    appendf(out, n, " Population %.0f, tech %.0f, %d regions, %d conquests, %d losses. Local density %s.",
            N->pop, N->tech, N->cells, N->conquests, N->losses, dens_word(amt));
}

/* ================= rendering ================= */
enum { C_WATER = 1, C_ICE, C_TUNDRA, C_DESERT, C_GRASS, C_FOREST, C_JUNGLE, C_MOUNT, C_DEAD, C_CITY,
       C_T0, C_T1, C_T2, C_T3, C_T4, C_L1, C_L2, C_L3, C_UI, C_WARN, C_CIV0 };

static void init_colors(void) {
    static const short cc[6] = {COLOR_RED, COLOR_MAGENTA, COLOR_YELLOW, COLOR_CYAN, COLOR_WHITE, COLOR_BLUE};
    start_color();
    use_default_colors();
    init_pair(C_WATER, COLOR_BLUE, -1);   init_pair(C_ICE, COLOR_WHITE, -1);
    init_pair(C_TUNDRA, COLOR_CYAN, -1);  init_pair(C_DESERT, COLOR_YELLOW, -1);
    init_pair(C_GRASS, COLOR_GREEN, -1);  init_pair(C_FOREST, COLOR_GREEN, -1);
    init_pair(C_JUNGLE, COLOR_GREEN, -1); init_pair(C_MOUNT, COLOR_WHITE, -1);
    init_pair(C_DEAD, COLOR_BLACK, -1);   init_pair(C_CITY, COLOR_RED, -1);
    init_pair(C_T0, COLOR_WHITE, COLOR_BLUE);  init_pair(C_T1, COLOR_BLACK, COLOR_CYAN);
    init_pair(C_T2, COLOR_BLACK, COLOR_GREEN); init_pair(C_T3, COLOR_BLACK, COLOR_YELLOW);
    init_pair(C_T4, COLOR_WHITE, COLOR_RED);
    init_pair(C_L1, COLOR_GREEN, -1); init_pair(C_L2, COLOR_BLACK, COLOR_GREEN);
    init_pair(C_L3, COLOR_WHITE, COLOR_GREEN);
    init_pair(C_UI, COLOR_CYAN, -1); init_pair(C_WARN, COLOR_YELLOW, -1);
    for (int i = 0; i < 6; i++) init_pair(C_CIV0 + i, cc[i], -1);
}

static void cell_glyph(int view, int y, int x, chtype *ch) {
    int b = biome[y][x];
    double l = life[y][x];
    int own = civo[y][x];
    int city = own >= 0 && civ[y][x] > 0.05 && nat[own].active;
    switch (view) {
    case V_TEMP: {
        double t = temp_[y][x];
        int p = t < 0 ? C_T0 : t < 12 ? C_T1 : t < 24 ? C_T2 : t < 36 ? C_T3 : C_T4;
        *ch = ' ' | COLOR_PAIR(p); return;
    }
    case V_LIFE: {
        if (l < 0.03) { *ch = (elev[y][x] <= 0 ? '~' : '.') | COLOR_PAIR(C_DEAD) | A_BOLD; return; }
        *ch = (l < 0.3 ? '.' : l < 0.6 ? ':' : '#') | COLOR_PAIR(l < 0.3 ? C_L1 : l < 0.6 ? C_L2 : C_L3);
        return;
    }
    case V_SPECIES: {
        int s = -1; char g = '.';
        if (csp[y][x] >= 0 && carn[y][x] > 0.03) { s = csp[y][x]; g = 'x'; }
        else if (hsp[y][x] >= 0 && herb[y][x] > 0.03) { s = hsp[y][x]; g = 'o'; }
        else if (psp[y][x] >= 0 && l > 0.03) { s = psp[y][x]; g = elev[y][x] <= 0 ? '~' : '"'; }
        if (s < 0) { *ch = (elev[y][x] <= 0 ? '~' : '.') | COLOR_PAIR(C_DEAD) | A_BOLD; return; }
        *ch = g | COLOR_PAIR(C_CIV0 + s % 6) | A_BOLD; return;
    }
    case V_CIV: {
        if (city) { double c = civ[y][x]; *ch = (c < 0.3 ? 'o' : c < 0.7 ? 'O' : '#') | COLOR_PAIR(C_CIV0 + own) | A_BOLD; return; }
        *ch = (elev[y][x] <= 0 ? '~' : '.') | COLOR_PAIR(elev[y][x] <= 0 ? C_WATER : C_DEAD) | (elev[y][x] <= 0 ? 0 : A_BOLD);
        return;
    }
    default: break;
    }
    if (city) { *ch = (civ[y][x] > 0.5 ? '#' : 'o') | COLOR_PAIR(C_CIV0 + own) | A_BOLD; return; }
    switch (b) {
    case B_WATER: *ch = '~' | COLOR_PAIR(l > 0.1 ? C_TUNDRA : C_WATER) | (elev[y][x] < -50 ? 0 : A_BOLD); break;
    case B_ICE: *ch = '*' | COLOR_PAIR(C_ICE) | A_BOLD; break;
    case B_MOUNT: *ch = '^' | COLOR_PAIR(C_MOUNT) | A_BOLD; break;
    default: {
        static const char g[] = {0, 0, '"', '.', ',', 'T', '&', 0};
        static const int col[] = {0, 0, C_TUNDRA, C_DESERT, C_GRASS, C_FOREST, C_JUNGLE, 0};
        int ps = psp[y][x];
        if (l < 0.08) *ch = (b == B_DESERT ? '.' : ':') | COLOR_PAIR(b == B_DESERT ? C_DESERT : C_DEAD) | A_BOLD;
        else if (ps >= 0 && sp[ps].kind == K_PLANT) {       /* glyph shows plant size: moss, grass, thicket, tree */
            double z = sp[ps].size;
            char pg = z < 0.3 ? ',' : z < 0.5 ? '"' : z < 0.7 ? '&' : 'T';
            *ch = pg | COLOR_PAIR(z < 0.5 ? C_GRASS : z < 0.7 ? C_JUNGLE : C_FOREST) | (z >= 0.7 || l > 0.5 ? A_BOLD : 0);
        }
        else *ch = g[b] | COLOR_PAIR(col[b]) | (l > 0.5 ? A_BOLD : 0);
    }
    }
}

static int info_sel = 0;

static void draw_infobox(int cy, int cx) {
    Layer ly[4];
    int nly = layers_at(cy, cx, ly);
    if (!nly) return;
    if (info_sel >= nly) info_sel = 0;
    Layer L = ly[info_sel];
    char title[80], para[1100];
    if (L.type == 0) { snprintf(title, sizeof title, "%s", nat[L.idx].name); describe_nation(&nat[L.idx], L.amt, para, sizeof para); }
    else { snprintf(title, sizeof title, "%s", sp[L.idx].common); describe_species(&sp[L.idx], L.amt, para, sizeof para); }
    appendf(para, sizeof para, " (%s)", L.type == 0 ? "nation" : L.type == 3 ? kind_name[sp[L.idx].kind] : kind_name[sp[L.idx].kind]);

    int bw = 48;
    if (bw > W - 2) bw = W - 2;
    if (bw < 16) return;
    int inner = bw - 4;
    char lines[30][80]; int nl = 0;
    char *save, *w = strtok_r(para, " ", &save);
    char cur[80] = "";
    while (w && nl < 26) {
        if (cur[0] && (int)(strlen(cur) + 1 + strlen(w)) > inner) { snprintf(lines[nl++], 80, "%s", cur); cur[0] = 0; }
        if (cur[0]) strncat(cur, " ", sizeof cur - strlen(cur) - 1);
        strncat(cur, w, sizeof cur - strlen(cur) - 1);
        w = strtok_r(NULL, " ", &save);
    }
    if (cur[0] && nl < 27) snprintf(lines[nl++], 80, "%s", cur);
    if (nly > 1) { snprintf(lines[nl++], 80, "[i] layer %d/%d", info_sel + 1, nly); }
    int bh = nl + 4;
    if (bh > H) return;
    int sx = PW + cx, sy = 1 + cy;
    int x0 = (sx + 1 + bw <= PW + W) ? sx + 1 : sx - bw;
    int y0 = (sy + 1 + bh <= 1 + H) ? sy + 1 : sy - bh;
    if (x0 < PW) x0 = PW;
    if (x0 + bw > PW + W) x0 = PW + W - bw;
    if (y0 < 1) y0 = 1;
    if (y0 + bh > 1 + H) y0 = 1 + H - bh;
    attron(COLOR_PAIR(C_UI) | A_BOLD);
    for (int y = 0; y < bh; y++) {
        move(y0 + y, x0);
        for (int x = 0; x < bw; x++) {
            chtype ch = ' ';
            int top = y == 0, bot = y == bh - 1, sep = y == 2, l = x == 0, r = x == bw - 1;
            if (top && l) ch = ACS_ULCORNER; else if (top && r) ch = ACS_URCORNER;
            else if (bot && l) ch = ACS_LLCORNER; else if (bot && r) ch = ACS_LRCORNER;
            else if (sep && l) ch = ACS_LTEE; else if (sep && r) ch = ACS_RTEE;
            else if (top || bot || sep) ch = ACS_HLINE;
            else if (l || r) ch = ACS_VLINE;
            addch(ch);
        }
    }
    int tl = (int)strlen(title); if (tl > inner) tl = inner;
    mvprintw(y0 + 1, x0 + 2 + (inner - tl) / 2, "%.*s", tl, title);
    attroff(A_BOLD);
    for (int i = 0; i < nl; i++) mvprintw(y0 + 3 + i, x0 + 2, "%s", lines[i]);
    attroff(COLOR_PAIR(C_UI));
}

static void draw(int view, int cy, int cx, int tool, int paused, int speed) {
    erase();
    attron(A_REVERSE | COLOR_PAIR(C_UI));
    mvhline(0, 0, ' ', COLS);
    mvprintw(0, 1, "TermEarth | [Tab] View: %s | [Space] %s | [-/+] Speed x%d | [s] Species [c] Nations [i] Layer | [w] Save [o] Open | [n] New [q] Quit",
             view_name[view], paused ? "Resume" : "Pause", speed);
    attroff(A_REVERSE | COLOR_PAIR(C_UI));
    attron(COLOR_PAIR(C_UI));
    mvprintw(1, 1, "TOOLS");
    for (int y = 1; y < LINES; y++) mvaddch(y, PW - 1, ACS_VLINE);
    attroff(COLOR_PAIR(C_UI));
    for (int i = 0; i < NTOOLS; i++) {
        if (i == tool) attron(A_REVERSE);
        mvprintw(3 + i, 1, "%d %-11s %3d ", i + 1, tools[i].name, tools[i].cost);
        if (i == tool) attroff(A_REVERSE);
    }
    mvprintw(4 + NTOOLS, 1, "Enter: use tool");
    attron(COLOR_PAIR(C_WARN));
    mvprintw(6 + NTOOLS, 1, "Energy %3.0f/100", G.energy);
    attroff(COLOR_PAIR(C_WARN));
    mvprintw(7 + NTOOLS, 1, "[");
    int bw = PW - 5, fill = (int)(G.energy / 100.0 * bw);
    for (int i = 0; i < bw; i++) addch(i < fill ? '=' : ' ');
    addch(']');
    mvprintw(9 + NTOOLS, 1, "Species %d", G.nalive);
    mvprintw(10 + NTOOLS, 1, "Extinct %d", G.nextinct);
    mvprintw(11 + NTOOLS, 1, "Nations %d", G.nnat);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            chtype ch; cell_glyph(view, y, x, &ch);
            if (y == cy && x == cx) ch |= A_REVERSE;
            mvaddch(y + 1, x + PW, ch);
        }
    draw_infobox(cy, cx);
    int r = H + 1;
    attron(COLOR_PAIR(C_UI));
    mvprintw(r++, PW, "%s %.0f%s | %s | Temp %.1fC | CO2 %.0f | O2 %.1f%% | Life %.0f%% | Ice %.0f%%",
             G.stage == ST_CIV ? "Year" : "Age", G.age, G.stage == ST_CIV ? "" : " Myr",
             stage_name[G.stage], G.avg_temp, G.co2, G.o2, G.biomass * 100, G.ice * 100);
    mvprintw(r++, PW, "Evo %.0f | Best tech %.1f/100 | Pop %.1f | %s",
             G.evo, G.tech, G.pop, paused ? "PAUSED" : "running");
    attroff(COLOR_PAIR(C_UI));
    mvprintw(r++, PW, "(%d,%d) %s elev %.0f temp %.1fC moist %.2f", cx, cy, biome_name[biome[cy][cx]],
             elev[cy][cx], temp_[cy][cx], moist[cy][cx]);
    attron(COLOR_PAIR(C_WARN));
    mvprintw(r++, PW, "%s", G.msg);
    attroff(COLOR_PAIR(C_WARN));
    refresh();
}

/* scrolling full-screen list */
static void list_overlay(const char *title, const char *header, char (*lines)[120], int n) {
    int top = 0;
    timeout(-1);
    for (;;) {
        int rows = LINES - 4; if (rows < 1) rows = 1;
        if (top > n - rows) top = n - rows;
        if (top < 0) top = 0;
        erase();
        attron(A_REVERSE | COLOR_PAIR(C_UI));
        mvhline(0, 0, ' ', COLS);
        mvprintw(0, 1, "%s", title);
        attroff(A_REVERSE | COLOR_PAIR(C_UI));
        attron(A_BOLD); mvprintw(1, 1, "%s", header); attroff(A_BOLD);
        for (int i = 0; i < rows && top + i < n; i++) mvprintw(2 + i, 1, "%.*s", COLS - 2, lines[top + i]);
        mvprintw(LINES - 1, 1, "Up/Down, PgUp/PgDn scroll | q or Esc closes   (%d entries)", n);
        refresh();
        int c = getch();
        if (c == 'q' || c == 'Q' || c == 27 || c == 's' || c == 'c') return;
        if (c == KEY_UP || c == 'k') top--;
        else if (c == KEY_DOWN || c == 'j') top++;
        else if (c == KEY_PPAGE) top -= rows;
        else if (c == KEY_NPAGE) top += rows;
    }
}

static int cmp_sp(const void *a, const void *b) {
    const Species *x = &sp[*(const int *)a], *y = &sp[*(const int *)b];
    if (x->alive != y->alive) return y->alive - x->alive;
    if (x->alive) return y->ncells - x->ncells;
    return (y->died_tick > x->died_tick) - (y->died_tick < x->died_tick);
}

static void show_species(void) {
    static char lines[MAXSP + 4][120]; int idx[MAXSP], n = 0;
    for (int i = 0; i < nsp; i++) if (sp[i].used) idx[n++] = i;
    qsort(idx, n, sizeof(int), cmp_sp);
    for (int i = 0; i < n; i++) {
        const Species *s = &sp[idx[i]];
        snprintf(lines[i], 120, "%-24.24s %-24.24s %-10s %-9s %5d  %s", s->common, s->latin, kind_name[s->kind],
                 s->alive ? "alive" : "EXTINCT", s->ncells, s->parent_name[0] ? s->parent_name : "-");
    }
    list_overlay("Species log", "Name                     Latin                    Kind       Status    Cells  Descended from", lines, n);
}

static void show_nations(void) {
    static char lines[MAXNAT + 2][120]; int n = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < MAXNAT; i++)
            if (nat[i].used && nat[i].active == (pass == 0))
                snprintf(lines[n++], 120, "%-26.26s %-8s %6.1f %6.1f %5d %4.2f %4.2f %4.2f %5d/%-5d",
                         nat[i].name, nat[i].active ? "active" : "fallen", nat[i].tech, nat[i].pop,
                         nat[i].cells, nat[i].agg, nat[i].sci, nat[i].green, nat[i].conquests, nat[i].losses);
    list_overlay("Nations", "Name                       Status     Tech    Pop Cells  Agg  Sci Poll  Won/Lost", lines, n);
}

/* ================= save / load ================= */
#define SAVE_MAGIC "TERMEARTHSAV1"
typedef struct { char magic[16]; unsigned szG, szSp, szNat, maxsp, maxnat, w, h; } SaveHdr;
static char save_path[256] = "";

static const char *save_game(const char *path) {
    static char tmp[300];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return "cannot open file for writing";
    SaveHdr h; memset(&h, 0, sizeof h);
    snprintf(h.magic, sizeof h.magic, "%s", SAVE_MAGIC);
    h.szG = sizeof G; h.szSp = sizeof(Species); h.szNat = sizeof(Nation);
    h.maxsp = MAXSP; h.maxnat = MAXNAT; h.w = (unsigned)W; h.h = (unsigned)H;
    int ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(&G, sizeof G, 1, f) == 1 &&
             fwrite(&nsp, sizeof nsp, 1, f) == 1 && fwrite(sp, sizeof sp, 1, f) == 1 &&
             fwrite(nat, sizeof nat, 1, f) == 1;
#define PUT(arr) for (int y = 0; ok && y < H; y++) ok = fwrite(arr[y], sizeof arr[y][0], W, f) == (size_t)W;
    PUT(elev) PUT(life) PUT(herb) PUT(carn) PUT(civ) PUT(psp) PUT(hsp) PUT(csp) PUT(civo)
#undef PUT
    if (fclose(f) != 0) ok = 0;
    if (!ok) { remove(tmp); return "write failed (disk full?)"; }
    if (rename(tmp, path) != 0) { remove(tmp); return "cannot replace the save file"; }
    return NULL;
}

/* the whole file is read and checked before any live state is touched */
static const char *load_game(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return "cannot open file";
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    if (len < (long)sizeof(SaveHdr) || len > 64L * 1024 * 1024) { fclose(f); return "not a TermEarth save"; }
    unsigned char *buf = malloc((size_t)len);
    if (!buf) { fclose(f); return "out of memory"; }
    if (fread(buf, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(buf); return "read failed"; }
    fclose(f);
    SaveHdr h; memcpy(&h, buf, sizeof h);
    const char *err = NULL;
    if (strncmp(h.magic, SAVE_MAGIC, sizeof SAVE_MAGIC) != 0) err = "not a TermEarth save";
    else if (h.szG != sizeof G || h.szSp != sizeof(Species) || h.szNat != sizeof(Nation) ||
             h.maxsp != MAXSP || h.maxnat != MAXNAT) err = "save was made by an incompatible version";
    else if (h.w < 1 || h.w > MAXW || h.h < 1 || h.h > MAXH) err = "save has invalid world size";
    if (!err) {
        size_t cells = (size_t)h.w * h.h;
        size_t need = sizeof h + sizeof G + sizeof nsp + sizeof sp + sizeof nat +
                      cells * (5 * sizeof(float) + 3 * sizeof(short) + sizeof(signed char));
        if ((size_t)len != need) err = "save file is truncated or corrupt";
    }
    if (err) { free(buf); return err; }

    unsigned char *p = buf + sizeof h;
    int w = (int)h.w, hh = (int)h.h, new_nsp;
    memcpy(&G, p, sizeof G); p += sizeof G;
    memcpy(&new_nsp, p, sizeof new_nsp); p += sizeof new_nsp;
    memcpy(sp, p, sizeof sp); p += sizeof sp;
    memcpy(nat, p, sizeof nat); p += sizeof nat;
    nsp = new_nsp < 0 ? 0 : new_nsp > MAXSP ? MAXSP : new_nsp;
    W = w; H = hh;
#define GET(arr) for (int y = 0; y < H; y++) { memcpy(arr[y], p, sizeof arr[y][0] * W); p += sizeof arr[y][0] * W; }
    GET(elev) GET(life) GET(herb) GET(carn) GET(civ) GET(psp) GET(hsp) GET(csp) GET(civo)
#undef GET
    free(buf);
    /* sanitise indices so a damaged file cannot cause out-of-range access */
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            if (psp[y][x] >= nsp) psp[y][x] = -1;
            if (hsp[y][x] >= nsp) hsp[y][x] = -1;
            if (csp[y][x] >= nsp) csp[y][x] = -1;
            if (civo[y][x] >= MAXNAT) civo[y][x] = -1;
        }
    if (G.stage < 0 || G.stage > ST_CIV) G.stage = ST_BARREN;
    if (G.sapient >= nsp) G.sapient = -1;
    update_climate();
    return NULL;
}

static void with_sav_ext(char *path) {
    size_t n = strlen(path);
    if (n < 4 || strcmp(path + n - 4, ".sav") != 0) strncat(path, ".sav", 255 - n);
}

/* one-line prompt on the bottom row; empty input accepts the default */
static int prompt_path(const char *label, char *out, size_t n) {
    char tmp[256];
    move(LINES - 1, 0); clrtoeol();
    attron(A_REVERSE | COLOR_PAIR(C_UI));
    mvprintw(LINES - 1, 0, "%s [%s] (Esc cancels): ", label, out);
    attroff(A_REVERSE | COLOR_PAIR(C_UI));
    int col = (int)strlen(label) + (int)strlen(out) + 20;
    timeout(-1); echo(); curs_set(1);
    int r = mvgetnstr(LINES - 1, col, tmp, (int)sizeof tmp - 1);
    noecho(); curs_set(0);
    if (r == ERR || tmp[0] == 27) return 0;
    if (tmp[0]) snprintf(out, n, "%s", tmp);
    if (!out[0]) return 0;
    with_sav_ext(out);
    return 1;
}

static void calc_dims(int *w, int *h) {
    *w = COLS - PW; *h = LINES - 1 - 4;
    if (*w < 20) *w = 20;
    if (*h < 6) *h = 6;
    if (*w > MAXW) *w = MAXW;
    if (*h > MAXH) *h = MAXH;
}

/* resample the world to new dimensions (nearest neighbour) */
static void resize_world(int nw, int nh) {
    static float tmp[MAXH][MAXW]; static short tms[MAXH][MAXW]; static signed char tmc[MAXH][MAXW];
    if (nw == W && nh == H) return;
    float (*fa[])[MAXW] = {elev, life, herb, carn, civ};
    short (*sa[])[MAXW] = {psp, hsp, csp};
    for (int a = 0; a < 5; a++) {
        memcpy(tmp, fa[a], sizeof tmp);
        for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) fa[a][y][x] = tmp[y * H / nh][x * W / nw];
    }
    for (int a = 0; a < 3; a++) {
        memcpy(tms, sa[a], sizeof tms);
        for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) sa[a][y][x] = tms[y * H / nh][x * W / nw];
    }
    memcpy(tmc, civo, sizeof tmc);
    for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) civo[y][x] = tmc[y * H / nh][x * W / nw];
    W = nw; H = nh;
    update_climate();
}

static void headless(int n, unsigned seed) {
    new_game(seed);
    update_climate();
    int every = n / 20 ? n / 20 : 1;
    for (int i = 0; i <= n; i++) {
        if (i == 5) {
            int by = 0, bx = 0; double best = -1e9;
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++)
                if (elev[y][x] <= 0 && temp_[y][x] < 40 && temp_[y][x] > best) { best = temp_[y][x]; by = y; bx = x; }
            apply_tool(2, by, bx);
        }
        if (i % every == 0)
            printf("t=%4d age=%7.0f %-12s T=%5.1f CO2=%5.0f O2=%4.1f bio=%.2f sp=%3d/%-3d nat=%d tech=%5.1f pop=%5.1f | %.60s\n",
                   i, G.age, stage_name[G.stage], G.avg_temp, G.co2, G.o2, G.biomass, G.nalive, G.nextinct,
                   G.nnat, G.tech, G.pop, G.msg);
        if (i % every == 0) { int land = 0, green = 0, hh = 0, cc = 0; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (elev[y][x] > 0) { land++; if (life[y][x] > 0.1) green++; if (herb[y][x] > .05) hh++; if (carn[y][x] > .05) cc++; } int tr = 0; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (elev[y][x] > 0 && psp[y][x] >= 0 && life[y][x] > 0.1 && sp[psp[y][x]].size >= 0.7) tr++; printf("    land %d green %d trees %d herb %d carn %d\n", land, green, tr, hh, cc); }
        step();
    }
    int kinds[5] = {0};
    for (int i = 0; i < nsp; i++) if (sp[i].used && sp[i].alive) kinds[sp[i].kind]++;
    { double mx = 0, sum = 0; int np = 0; for (int i = 0; i < nsp; i++) if (sp[i].used && sp[i].alive && sp[i].kind == K_PLANT) { np++; sum += sp[i].size; if (sp[i].size > mx) mx = sp[i].size; } printf("plants %d mean size %.2f max %.2f\n", np, np ? sum / np : 0, mx); }
    printf("alive: microbe %d plant %d herb %d carn %d sapient %d\n", kinds[0], kinds[1], kinds[2], kinds[3], kinds[4]);
    for (int i = 0; i < MAXNAT; i++)
        if (nat[i].used) printf("  %-24s %s tech %.1f pop %.1f cells %d agg %.2f sci %.2f won %d lost %d\n", nat[i].name,
                                nat[i].active ? "active" : "fallen", nat[i].tech, nat[i].pop, nat[i].cells, nat[i].agg,
                                nat[i].sci, nat[i].conquests, nat[i].losses);
    int shown = 0;
    for (int i = 0; i < nsp && shown < 8; i++)
        if (sp[i].used && sp[i].alive && sp[i].ncells > 5) { printf("  %-26s %-24s %-9s %d cells\n", sp[i].common, sp[i].latin, kind_name[sp[i].kind], sp[i].ncells); shown++; }
}

int main(int argc, char **argv) {
    unsigned seed = (unsigned)time(NULL);
    if (argc >= 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        printf("TermEarth - a terminal SimEarth-style planet simulator\n"
               "Created by Luke Brooks\n\n"
               "Usage: simearth [seed]          start a game (optional world seed)\n"
               "       simearth FILE.sav        resume a saved game\n"
               "       simearth --info FILE.sav print a summary of a save\n"
               "       simearth --test N [seed] run N ticks headless and print a summary\n"
               "       simearth -h, --help      show this help\n\n"
               "Seed life in a warm ocean and steer the planet from microbes to plants,\n"
               "animals and rival civilizations. Reach tech 100 to win.\n\n"
               "Controls:\n"
               "  arrows / hjkl   move cursor        1-7      select tool\n"
               "  Enter / x       use tool           Tab      cycle map view\n"
               "  Space           pause              - / +    slower / faster\n"
               "  .               single step        i        cycle info layer\n"
               "  s               species log        c        nations list\n"
               "  w               save game (.sav)   o        open a saved game\n"
               "  n               new world          q        quit\n"
               "  mouse click     pick a tool or move the cursor\n");
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "--test")) {
        headless(atoi(argv[2]), argc > 3 ? (unsigned)atoi(argv[3]) : 1);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "--info")) {
        const char *err = load_game(argv[2]);
        if (err) { fprintf(stderr, "%s: %s\n", argv[2], err); return 1; }
        count_species();
        printf("%s: %s, %s %.0f, world %dx%d, temp %.1fC, CO2 %.0f, O2 %.1f%%, species %d alive / %d extinct, nations %d, best tech %.1f\n",
               argv[2], stage_name[G.stage], G.stage == ST_CIV ? "year" : "age (Myr)", G.age, W, H, G.avg_temp,
               G.co2, G.o2, G.nalive, G.nextinct, G.nnat, G.tech);
        return 0;
    }
    const char *loadpath = NULL;
    if (argc >= 2) {
        size_t n = strlen(argv[1]);
        if (n > 4 && !strcmp(argv[1] + n - 4, ".sav")) loadpath = argv[1];
        else seed = (unsigned)atoi(argv[1]);
    }

    initscr(); cbreak(); noecho(); keypad(stdscr, TRUE); curs_set(0);
    mousemask(BUTTON1_CLICKED | BUTTON1_PRESSED, NULL);
    if (has_colors()) init_colors();
    calc_dims(&W, &H);
    new_game(seed);
    update_climate();
    if (loadpath) {
        const char *err = load_game(loadpath);
        if (err) { endwin(); fprintf(stderr, "%s: %s\n", loadpath, err); return 1; }
        snprintf(save_path, sizeof save_path, "%s", loadpath);
        int nw, nh; calc_dims(&nw, &nh); resize_world(nw, nh);
        say("Loaded %s.", loadpath);
    }
    int view = V_BIOME, cy = H / 2, cx = W / 2, tool = 2, paused = 0, speed = 3;
    for (;;) {
        if (cy >= H) cy = H - 1;
        if (cx >= W) cx = W - 1;
        draw(view, cy, cx, tool, paused, speed);
        static const int delay[] = {0, 1000, 500, 250, 120, 50};
        timeout(paused ? -1 : delay[speed]);
        int c = getch();
        switch (c) {
        case 'q': case 'Q': endwin(); return 0;
        case KEY_RESIZE: {
            int nw, nh; endwin(); refresh();
            calc_dims(&nw, &nh); resize_world(nw, nh);
            break;
        }
        case KEY_MOUSE: {
            MEVENT me;
            if (getmouse(&me) == OK) {
                if (me.x < PW - 1 && me.y >= 3 && me.y < 3 + NTOOLS) tool = me.y - 3;
                else if (me.x >= PW && me.y >= 1 && me.y <= H) { cx = me.x - PW; cy = me.y - 1; info_sel = 0; }
            }
            break;
        }
        case KEY_UP: case 'k': cy = clampy(cy - 1); info_sel = 0; break;
        case KEY_DOWN: case 'j': cy = clampy(cy + 1); info_sel = 0; break;
        case KEY_LEFT: case 'h': cx = wrapx(cx - 1); info_sel = 0; break;
        case KEY_RIGHT: case 'l': cx = wrapx(cx + 1); info_sel = 0; break;
        case 'i': info_sel++; break;
        case 's': case 'c': {
            if (c == 's') show_species(); else show_nations();
            int nw, nh; calc_dims(&nw, &nh); resize_world(nw, nh);
            break;
        }
        case '\t': view = (view + 1) % V_COUNT; break;
        case ' ': paused = !paused; break;
        case '+': case '=': if (speed < 5) speed++; break;
        case '-': case '_': if (speed > 1) speed--; break;
        case '.': step(); break;
        case 'n': new_game((unsigned)time(NULL)); update_climate(); break;
        case 'w': case 'o': {
            char path[256];
            snprintf(path, sizeof path, "%s", save_path[0] ? save_path : "termearth.sav");
            if (!prompt_path(c == 'w' ? "Save as" : "Open", path, sizeof path)) { say("Cancelled."); break; }
            const char *err = c == 'w' ? save_game(path) : load_game(path);
            if (err) say("%s failed: %s (%s)", c == 'w' ? "Save" : "Open", err, path);
            else {
                snprintf(save_path, sizeof save_path, "%s", path);
                if (c == 'w') say("Saved to %s.", path);
                else {
                    int nw, nh; calc_dims(&nw, &nh); resize_world(nw, nh);
                    cy = clampy(cy); cx = wrapx(cx);
                    say("Loaded %s.", path);
                }
            }
            break;
        }
        case '\n': case KEY_ENTER: case 'x': apply_tool(tool, cy, cx); break;
        case ERR: if (!paused) step(); break;
        default:
            if (c >= '1' && c < '1' + NTOOLS) tool = c - '1';
        }
    }
}
