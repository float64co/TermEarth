/*
 * TermEarth - a terminal SimEarth-style planet simulator.
 * Build:  make     Run: ./termearth [seed]     Headless test: ./termearth --test N [seed]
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

#define VERSION "0.0.6"
#define MAXW 400
#define MAXH 120
#define PW 22   /* tools panel width */
#define MAXSP 240
#define NAT_LIMIT 30000   /* nations are stored in a growing array; ids fit in a short */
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
static short civo[MAXH][MAXW];                                /* owning nation, -1 none */
static unsigned char biome[MAXH][MAXW];
enum { SP_NONE, SP_MEGA, SP_RESERVE };
static unsigned char special[MAXH][MAXW];     /* megacities and conservation reserves */

typedef struct {
    char genus[24], latin[48], common[56], parent_name[56];
    int used, alive, kind, hab, born_civ, died_civ;
    int how, owner;      /* how: 0 wild, 1 domesticated, 2 engineered, 3 invasive pest; owner: the nation behind it */
    float opt_t, tol, opt_m, size;
    double born, died;
    long born_tick, died_tick;
    int ncells;
} Species;
static Species sp[MAXSP];
static int nsp;

typedef struct {
    char name[64];
    int used, active;
    float sci, agg, grow, green;
    double tech, pop, founded;
    int cells, conquests, losses, hy, hx;
    int nukes, reclaimed, flooded, enemy;   /* nukes launched, cells raised from sea, enemy cells sunk, last attacker */
    float cult, space;                      /* culture (0..1, drifts) and space-programme progress (0..100) */
    int ally, truce, truce_until, contact;  /* alliance, truce partner and expiry tick, last neighbour met */
    int plague, immune, plagues, released;  /* plague ticks left, immunity ticks left, outbreaks survived, plagues unleashed */
    int shield, orbital, intercepted;       /* missile-defence network, self-sufficient in orbit, nukes shot down */
    int megas, reserves, domest, engineered, pests, exterminated;
    int stolen, caught, voyages, flattened, ranges, storms;
} Nation;
static Nation *nat = NULL;      /* grows on demand: any number of nations */
static int nnats = 0, natcap = 0;

static struct {
    double age;        /* Myr, then years once civilised */
    double lum, co2, o2, evo, tech, energy, winter;   /* winter: nuclear-winter cooling in C */
    int nukes;
    double avg_temp, biomass, pop, ice;
    int stage, won, sapient, nalive, nextinct, nnat, victor, celebrate;   /* victor: nation that won; celebrate: show the victory box */
    double space;      /* furthest space-programme progress among living nations */
    long tick;
    char msg[160];
} G;

static double frand(void) { return rand() / (RAND_MAX + 1.0); }
static double rsym(void) { return frand() * 2 - 1; }
static int wrapx(int x) { return (x % W + W) % W; }
static int clampy(int y) { return y < 0 ? 0 : y >= H ? H - 1 : y; }
static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

/* history of the yellow status messages, for the message log screen (not saved) */
#define LOGMAX 600
enum { CAT_LIFE, CAT_NATIONS, CAT_WAR, CAT_POWERS, CAT_PLANET, CAT_SYSTEM, CAT_COUNT };
static const char *const cat_name[CAT_COUNT] = {"Life", "Nations", "War", "Powers", "Planet", "System"};
static unsigned mlog_mask = (1u << CAT_SYSTEM) - 1;          /* message categories shown in the log; System is off by default */
static struct { double age; int civ, cat; char text[160]; } mlog[LOGMAX];
static int mlog_n = 0, mlog_next = 0;

static void sayc(int cat, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#define say(...) sayc(CAT_SYSTEM, __VA_ARGS__)
static void sayc(int cat, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(G.msg, sizeof G.msg, fmt, ap);
    va_end(ap);
    int last = (mlog_next + LOGMAX - 1) % LOGMAX;
    if (mlog_n && !strcmp(mlog[last].text, G.msg)) return;          /* don't repeat the same line back to back */
    mlog[mlog_next].age = G.age; mlog[mlog_next].civ = G.stage == ST_CIV; mlog[mlog_next].cat = cat;
    snprintf(mlog[mlog_next].text, sizeof mlog[mlog_next].text, "%s", G.msg);
    mlog_next = (mlog_next + 1) % LOGMAX;
    if (mlog_n < LOGMAX) mlog_n++;
}
static void appendf(char *buf, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void appendf(char *buf, size_t n, const char *fmt, ...) {
    size_t l = strlen(buf);
    if (l >= n - 1) return;
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf + l, n - l, fmt, ap);
    va_end(ap);
}
/* whole number with thousands separators: 1234567 -> "1,234,567" */
static const char *commas(double v, char *buf, size_t n) {
    char t[40]; snprintf(t, sizeof t, "%.0f", v);
    const char *d = t; size_t len = strlen(t), o = 0;
    if (*d == '-') { if (o + 1 < n) buf[o++] = *d; d++; len--; }
    for (size_t i = 0; i < len && o + 2 < n; i++) {
        if (i && (len - i) % 3 == 0) buf[o++] = ',';
        buf[o++] = d[i];
    }
    buf[o] = 0;
    return buf;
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
    memset(carn, 0, sizeof carn); memset(civ, 0, sizeof civ); memset(special, 0, sizeof special);
    memset(psp, 0xff, sizeof psp); memset(hsp, 0xff, sizeof hsp);
    memset(csp, 0xff, sizeof csp); memset(civo, 0xff, sizeof civo);
    memset(sp, 0, sizeof sp); if (nat) memset(nat, 0, sizeof *nat * natcap); nnats = 0; nsp = 0;
    mlog_n = mlog_next = 0;
    gen_terrain();
    G.age = 1000; G.lum = 0.8; G.co2 = 2500; G.o2 = 0; G.energy = 60;
    G.avg_temp = 10; G.sapient = -1;
    say("Welcome. Seed life in a warm ocean (tool 3, Enter).");
}

/* ---------- climate ---------- */
typedef struct { float mo; int idx; } CandT;
static int cmp_cand(const void *pa, const void *pb) {      /* wettest first, stable by position */
    const CandT *a = pa, *b = pb;
    if (a->mo != b->mo) return a->mo < b->mo ? 1 : -1;
    return (a->idx > b->idx) - (a->idx < b->idx);
}

static void update_climate(void) {
    static float m[MAXH][MAXW];
    G.lum = 0.75 + 0.25 * fmin(1.0, (G.age < 5000 ? G.age : 5000) / 4600.0);
    double off = 4.0 * log2(G.co2 / 280.0) + (G.lum - 1.0) * 60.0 - 14.0 * G.ice - G.winter + 5.0;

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
    /* Forest is kept exactly as common as desert: deserts are the dry warm land, then the same
     * number of the wettest remaining temperate cells become forest (everything else is grass). */
    static CandT cand[MAXH * MAXW];
    int ncand = 0, ndesert = 0;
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
            else if (mo < 0.2 && t > 8) { b = B_DESERT; ndesert++; }
            else if (t > 22 && mo > 0.6) b = B_JUNGLE;
            else {
                b = B_GRASS;
                if (mo >= 0.2) { cand[ncand].mo = (float)mo; cand[ncand].idx = y * MAXW + x; ncand++; }
            }
            biome[y][x] = (unsigned char)b;
            if (b == B_ICE) icecells++;
            tsum += t;
        }
    if (ndesert > 0 && ncand > 0) {
        qsort(cand, (size_t)ncand, sizeof(CandT), cmp_cand);
        for (int i = 0; i < ncand && i < ndesert; i++) biome[cand[i].idx / MAXW][cand[i].idx % MAXW] = B_FOREST;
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
    t->born_tick = G.tick; t->ncells = 0; t->how = 0; t->owner = -1;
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
        if (what && frand() < 0.5) sayc(CAT_LIFE, "%s %s from %s.", sp[idx].common, what, par.common);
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
            sayc(CAT_LIFE, "%s (%s) has gone extinct.", sp[i].common, sp[i].latin);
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

static const char *roman_num(int n, char *buf, size_t sz) {
    static const int v[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
    static const char *r[] = {"M", "CM", "D", "CD", "C", "XC", "L", "XL", "X", "IX", "V", "IV", "I"};
    buf[0] = 0;
    if (n >= 4000) { snprintf(buf, sz, "%d", n); return buf; }
    for (int i = 0; i < 13; i++) while (n >= v[i]) { strncat(buf, r[i], sz - strlen(buf) - 1); n -= v[i]; }
    return buf;
}

static int name_taken(const char *nm) {
    for (int i = 0; i < nnats; i++) if (!strcmp(nat[i].name, nm)) return 1;
    return 0;
}

/* Names are permutations of title + two or three syllables + a government word chosen by the
 * nation's traits. If a random permutation is taken, try again; if the space is exhausted,
 * the base name gets a Roman numeral so any number of nations can have distinct names. */
static void gen_nation_name(Nation *n) {
    static const char *PA[] = {"Kar", "Thu", "Vel", "Ora", "Syn", "Mor", "Eld", "Zar", "Bel", "Ith", "Nav", "Ur",
                               "Tal", "Rix", "Oss", "Yth", "Dun", "Gal", "Hesp", "Quor", "Sar", "Brin", "Cael", "Fen"};
    static const char *PB[] = {"an", "ul", "eth", "ora", "ik", "ar", "on", "ium", "ael", "ush", "ia", "ek", "oro", "an", "ith", "ud"};
    static const char *PC[] = {"", "", "", "a", "ia", "or", "en", "is"};
    static const char *S_WAR[] = {"Empire", "Horde", "Dominion", "Hegemony", "Legion", "Imperium", "Warband"};
    static const char *S_SCI[] = {"Collective", "Technocracy", "Academy", "Syndicate", "Institute", "Conclave"};
    static const char *S_GRN[] = {"Concord", "Covenant", "Grove", "Commonwealth", "Circle", "Kinship"};
    static const char *S_MID[] = {"Republic", "Union", "Kingdom", "League", "Confederacy", "Federation", "Realm", "Principality"};
    static const char *T_WAR[] = {"Grand", "Iron", "Red", "Black"};
    static const char *T_SCI[] = {"Radiant", "Silver", "Learned"};
    static const char *T_GRN[] = {"Verdant", "Green", "Quiet"};
    static const char *T_MID[] = {"Free", "United", "Northern", "Southern", "Eastern", "Western", "Golden"};
    char base[64];
    for (int t = 0; t < 80; t++) {
        const char *suf, *title;
        if (n->agg > 0.65) { suf = S_WAR[rand() % NELEM(S_WAR)]; title = T_WAR[rand() % NELEM(T_WAR)]; }
        else if (n->sci > 1.2) { suf = S_SCI[rand() % NELEM(S_SCI)]; title = T_SCI[rand() % NELEM(T_SCI)]; }
        else if (n->green < 0.6) { suf = S_GRN[rand() % NELEM(S_GRN)]; title = T_GRN[rand() % NELEM(T_GRN)]; }
        else { suf = S_MID[rand() % NELEM(S_MID)]; title = T_MID[rand() % NELEM(T_MID)]; }
        char core[32];
        snprintf(core, sizeof core, "%s%s%s", PA[rand() % NELEM(PA)], PB[rand() % NELEM(PB)], PC[rand() % NELEM(PC)]);
        if (frand() < 0.4) snprintf(base, sizeof base, "%s %s %s", title, core, suf);
        else snprintf(base, sizeof base, "%s %s", core, suf);
        if (!name_taken(base)) { snprintf(n->name, sizeof n->name, "%s", base); return; }
    }
    int len = (int)strlen(base), k = 1;                       /* permutations exhausted: number them */
    for (int i = 0; i < nnats; i++)
        if (!strncmp(nat[i].name, base, (size_t)len) && (nat[i].name[len] == 0 || nat[i].name[len] == ' ')) k++;
    for (;; k++) {
        char rn[24], cand[64];
        snprintf(cand, sizeof cand, "%.50s %s", base, roman_num(k, rn, sizeof rn));
        if (!name_taken(cand)) { snprintf(n->name, sizeof n->name, "%s", cand); return; }
    }
}

/* append a new nation (inheriting jittered traits from parent, if any); returns its id or -1 */
static int new_nation(const Nation *parent) {
    Nation pc; memset(&pc, 0, sizeof pc);
    if (parent) pc = *parent;                      /* copy first: the array may move when it grows */
    if (nnats >= NAT_LIMIT) return -1;
    if (nnats == natcap) {
        int nc = natcap ? natcap * 2 : 16;
        Nation *t = realloc(nat, sizeof *t * (size_t)nc);
        if (!t) return -1;
        memset(t + natcap, 0, sizeof *t * (size_t)(nc - natcap));
        nat = t; natcap = nc;
    }
    Nation *n = &nat[nnats];
    memset(n, 0, sizeof *n);
    n->used = n->active = 1; n->enemy = -1; n->ally = n->truce = n->contact = -1;
    if (parent) {
        n->sci = (float)clampd(pc.sci + rsym() * 0.15, 0.6, 1.5); n->agg = (float)clampd(pc.agg + rsym() * 0.2, 0, 1);
        n->grow = (float)clampd(pc.grow + rsym() * 0.15, 0.7, 1.4); n->green = (float)clampd(pc.green + rsym() * 0.2, 0.4, 1.5);
        n->tech = pc.tech * 0.85;
        n->cult = (float)clampd(pc.cult + rsym() * 0.25, 0, 1);
    } else {
        n->cult = (float)frand();
        n->sci = (float)(0.7 + frand() * 0.8); n->agg = (float)frand();
        n->grow = (float)(0.7 + frand() * 0.7); n->green = (float)(0.4 + frand() * 1.1);
        n->tech = 1;
    }
    n->founded = G.stage == ST_CIV ? G.age : 0;
    gen_nation_name(n);
    return nnats++;
}

static int found_nation(int y, int x) {
    int id = new_nation(NULL);
    if (id < 0) return -1;
    nat[id].hy = y; nat[id].hx = x;
    civ[y][x] = 0.2f; civo[y][x] = (short)id;
    return id;
}

static int nat_dist(int y1, int x1, int y2, int x2) {
    int dy = abs(y1 - y2), dx = abs(x1 - x2);
    if (dx > W - dx) dx = W - dx;
    return dy > dx ? dy : dx;
}

/* a province of a large nation declares independence */
static void secede(int o) {
    int sy = -1, sx = -1;
    for (int t = 0; t < 80 && sy < 0; t++) {
        int y = rand() % H, x = rand() % W;
        if (civo[y][x] == o && civ[y][x] > 0.1 && nat_dist(y, x, nat[o].hy, nat[o].hx) >= 8) { sy = y; sx = x; }
    }
    if (sy < 0) return;
    int id = new_nation(&nat[o]);
    if (id < 0) return;
    nat[id].hy = sy; nat[id].hx = sx;
    for (int dy = -3; dy <= 3; dy++)
        for (int dx = -3; dx <= 3; dx++) {
            int y = sy + dy; if (y < 0 || y >= H) continue;
            int x = wrapx(sx + dx);
            if (civo[y][x] == o) civo[y][x] = (short)id;
        }
    sayc(CAT_NATIONS, "%s breaks away from %s!", nat[id].name, nat[o].name);
}

static int era_of(double tech) { return tech < 10 ? 0 : tech < 30 ? 1 : tech < 60 ? 2 : 3; }

static int try_found(double min_life, int spacing) {
    for (int t = 0; t < 300; t++) {
        int y = rand() % H, x = rand() % W, b = biome[y][x];
        if (b == B_WATER || b == B_ICE || life[y][x] < min_life || near_nation(y, x, spacing)) continue;
        return found_nation(y, x);
    }
    return -1;
}

/* ---------- advanced-nation powers ---------- */
#define TECH_CLIMATE 60    /* carbon capture / greenhouse control */
#define TECH_LAND    70    /* land reclamation */
#define TECH_FLOOD   80    /* sinking enemy coasts (aggressive nations) */
#define TECH_NUKES   90    /* nuclear weapons (aggressive nations) */
#define TECH_DOM      8    /* domestication */
#define TECH_SEA     18    /* naval voyaging */
#define TECH_DIPLO   25    /* alliances and treaties */
#define TECH_RESERVE 30    /* conservation reserves (nature-loving nations) */
#define TECH_SPY     40    /* espionage */
#define TECH_MEGA    50    /* megacities */
#define TECH_TERRA   55    /* mountain terraforming */
#define TECH_GEN     65    /* genetic engineering */
#define TECH_BIOWAR  70    /* engineered plagues (aggressive nations) */
#define TECH_PEST    72    /* invasive species (aggressive nations) */
#define TECH_WEATHER 75    /* weather weapons (aggressive nations) */
#define TECH_SPACE   78    /* space programme */
#define TECH_EXTINCT 82    /* deliberate extinction */
#define TECH_SHIELD  85    /* nuclear interception network */

static int random_cell_of(int o, int *ry, int *rx) {
    for (int t = 0; t < 100; t++) {
        int y = rand() % H, x = rand() % W;
        if (civo[y][x] == o && civ[y][x] > 0.1) { *ry = y; *rx = x; return 1; }
    }
    return 0;
}

static int friendly(int a, int b) {
    if (a < 0 || b < 0 || a >= nnats || b >= nnats) return 0;
    return nat[a].ally == b || nat[b].ally == a ||
           (nat[a].truce == b && G.tick < nat[a].truce_until) || (nat[b].truce == a && G.tick < nat[b].truce_until);
}

/* a random cell held by some other active nation that is not a friend */
static int enemy_cell(int o, int *ry, int *rx) {
    for (int t = 0; t < 120; t++) {
        int y = rand() % H, x = rand() % W, p = civo[y][x];
        if (p >= 0 && p != o && nat[p].active && civ[y][x] > 0.05 && !friendly(o, p)) { *ry = y; *rx = x; return p; }
    }
    return -1;
}

static void nuke(int o, int p, int ty, int tx) {
    Nation *N = &nat[o], *P = &nat[p];
    N->nukes++; G.nukes++; P->enemy = o;
    if (P->ally >= 0 && P->ally != o && nat[P->ally].active) nat[P->ally].enemy = o;     /* allies take the victim's side */
    double ic = 0;
    if (P->shield) ic = 0.55 + fmin(0.35, (P->tech - TECH_SHIELD) * 0.01);
    else if (P->ally >= 0 && nat[P->ally].active && nat[P->ally].shield) ic = 0.4;
    if (frand() < ic) {
        P->intercepted++;
        sayc(CAT_WAR, "%s's missile defences shoot down a nuclear strike from %s!", P->name, N->name);
        return;
    }
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++) {
            int y = ty + dy; if (y < 0 || y >= H) continue;
            int x = wrapx(tx + dx);
            civ[y][x] = 0; civo[y][x] = -1;
            if (special[y][x] == SP_MEGA) special[y][x] = SP_NONE;
            life[y][x] *= 0.15f; herb[y][x] *= 0.15f; carn[y][x] *= 0.15f;
        }
    P->tech = fmax(1.0, P->tech - 3);
    G.winter = fmin(25.0, G.winter + 3.0);
    sayc(CAT_WAR, "%s launches nuclear weapons at %s!", N->name, P->name);
}

static void nation_powers(int i) {
    Nation *N = &nat[i];
    int y, x;
    /* climate management: hold the planet inside a comfortable band */
    if (N->tech >= TECH_CLIMATE && frand() < 0.2) {
        double amt = clampd(N->pop * 4.0, 10, 120);
        if (G.avg_temp > 24 || G.co2 > 3000) {
            G.co2 = fmax(150, G.co2 - amt);
            if (frand() < 0.05) sayc(CAT_PLANET, "%s runs a carbon-capture programme.", N->name);
        } else if (G.avg_temp < 8) {
            G.co2 = fmin(12000, G.co2 + amt);
            if (frand() < 0.05) sayc(CAT_PLANET, "%s releases greenhouse gases to warm the world.", N->name);
        }
    }
    /* land reclamation: raise shallow sea next to our territory */
    if (N->tech >= TECH_LAND && frand() < 0.03 * N->grow && random_cell_of(i, &y, &x)) {
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int ny = clampy(y + dy), nx = wrapx(x + dx);
                if (elev[ny][nx] <= 0 && elev[ny][nx] > -45) {
                    elev[ny][nx] = 8; N->reclaimed++;
                    if (frand() < 0.1) sayc(CAT_POWERS, "%s reclaims land from the sea.", N->name);
                    dy = 2; break;
                }
            }
    }
    /* sinking enemy coastlines */
    if (N->tech >= TECH_FLOOD && N->agg > 0.5 && frand() < 0.02 * N->agg) {
        int ey, ex, p = enemy_cell(i, &ey, &ex);
        if (p >= 0) {
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int ny = clampy(ey + dy), nx = wrapx(ex + dx);
                    if (civo[ny][nx] == p) {
                        elev[ny][nx] = -20; civ[ny][nx] = 0; civo[ny][nx] = -1;
                        life[ny][nx] = 0; herb[ny][nx] = 0; carn[ny][nx] = 0;
                    }
                }
            N->flooded++;
            if (frand() < 0.25) sayc(CAT_WAR, "%s floods land belonging to %s!", N->name, nat[p].name);
        }
    }
    /* nuclear war: unprovoked from hawks, retaliation from anyone not entirely peaceful */
    if (N->tech >= TECH_NUKES) {
        int target = -1;
        if (N->enemy >= 0 && N->enemy != i && nat[N->enemy].active && N->agg > 0.3 && frand() < 0.1) target = N->enemy;
        else if (N->agg > 0.65 && frand() < 0.004 * N->agg) target = -2;
        if (target != -1) {
            int ty, tx, p = -1;
            if (target >= 0) { for (int t = 0; t < 120; t++) { int yy = rand() % H, xx = rand() % W; if (civo[yy][xx] == target) { ty = yy; tx = xx; p = target; break; } } }
            else p = enemy_cell(i, &ty, &tx);
            if (p >= 0) nuke(i, p, ty, tx);
            N->enemy = -1;
        }
    }
}


static void poke(int y0, int x0, int r, float dh);

/* ---------- the wider toolbox of advanced nations ---------- */
static const char *CULTURE[] = {"Seafaring", "Pastoral", "Martial", "Mercantile", "Devout", "Artisan", "Nomadic", "Philosophic"};
static const char *culture_word(double c) { int k = (int)(c * 8); return CULTURE[k < 0 ? 0 : k > 7 ? 7 : k]; }

static void infect(int p, int from) {
    Nation *P = &nat[p];
    if (P->plague || P->immune) return;
    P->plague = 150;
    if (from >= 0) sayc(CAT_PLANET, "A plague spreads from %s to %s!", nat[from].name, P->name);
}

static void update_reserves(void) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            if (special[y][x] != SP_RESERVE) continue;
            if (psp[y][x] >= 0 && life[y][x] < 0.6f) life[y][x] += 0.02f;
            if (hsp[y][x] >= 0 && herb[y][x] < 0.35f) herb[y][x] += 0.01f;
            if (csp[y][x] >= 0 && carn[y][x] < 0.25f) carn[y][x] += 0.005f;
        }
}

/* wipe a species out wherever it is not sheltered by a reserve */
static void extinguish(int s) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            if (special[y][x] == SP_RESERVE) continue;
            if (psp[y][x] == s) { psp[y][x] = -1; life[y][x] = 0; }
            if (hsp[y][x] == s) { hsp[y][x] = -1; herb[y][x] = 0; }
            if (csp[y][x] == s) { csp[y][x] = -1; carn[y][x] = 0; }
        }
}

/* breed a new plant or herbivore from something living in nation o's land (how: 2 crop or livestock, 3 pest) */
static int engineer(int o, int how, int *py, int *px) {
    for (int t = 0; t < 40; t++) {
        int y, x;
        if (!random_cell_of(o, &y, &x)) return -1;
        int s = -1;
        if (frand() < 0.5 && hsp[y][x] >= 0 && herb[y][x] > 0.1) s = hsp[y][x];
        else if (psp[y][x] >= 0 && life[y][x] > 0.1) s = psp[y][x];
        if (s < 0 || !sp[s].alive || (sp[s].kind != K_PLANT && sp[s].kind != K_HERB)) continue;
        if (how == 3 && sp[s].hab == HB_WATER) continue;
        Species c = sp[s], par = sp[s];
        c.tol = (float)fmin(34, c.tol + (how == 3 ? 8 : 4));
        c.size = (float)fmin(1.0, c.size + 0.08);
        c.opt_t += (temp_[y][x] - c.opt_t) * 0.5f;
        c.opt_m += (moist[y][x] - c.opt_m) * 0.3f;
        int idx = commit_species(&c, &par);
        if (idx < 0) return -1;
        sp[idx].how = how; sp[idx].owner = o;
        *py = y; *px = x;
        return idx;
    }
    return -1;
}

static int space_guardian(void) {
    int best = -1;
    for (int i = 0; i < nnats; i++)
        if (nat[i].active && nat[i].space >= 60 && (best < 0 || nat[i].space > nat[best].space)) best = i;
    return best;
}

static void nation_actions(int i) {
    Nation *N = &nat[i];
    double T = N->tech;
    int y, x, ey, ex, p;

    N->cult = (float)clampd(N->cult + rsym() * 0.008, 0, 1);               /* cultural drift */

    /* alliances, treaties, betrayal and unification */
    if (N->ally >= 0 && (!nat[N->ally].active || nat[N->ally].ally != i)) N->ally = -1;
    if (N->ally >= 0) {
        Nation *A = &nat[N->ally];
        int a = N->ally;
        if (fabs(N->cult - A->cult) > 0.55 || (N->agg > 0.7 && frand() < 0.002)) {
            sayc(CAT_NATIONS, "%s breaks its alliance with %s!", N->name, A->name);
            if (N->agg > 0.5) A->enemy = i;
            A->ally = -1; N->ally = -1;
        } else if (N->contact == a && N->cells >= A->cells && fabs(N->cult - A->cult) < 0.08 && frand() < 0.004) {
            for (int yy = 0; yy < H; yy++) for (int xx = 0; xx < W; xx++) if (civo[yy][xx] == a) civo[yy][xx] = (short)i;
            N->tech = fmax(N->tech, A->tech);
            A->active = 0; A->ally = -1; N->ally = -1;
            sayc(CAT_NATIONS, "%s and %s unite as a single nation.", N->name, A->name);
        }
    } else if (T >= TECH_DIPLO && frand() < 0.01) {
        p = enemy_cell(i, &ey, &ex);
        if (p >= 0 && nat[p].tech >= TECH_DIPLO && N->enemy != p && nat[p].enemy != i) {
            Nation *P = &nat[p];
            if (P->ally < 0 && N->agg < 0.7 && P->agg < 0.7 && fabs(N->cult - P->cult) < 0.35) {
                N->ally = p; P->ally = i;
                sayc(CAT_NATIONS, "%s and %s form an alliance.", N->name, P->name);
            } else if (frand() < 0.5) {
                N->truce = p; P->truce = i; N->truce_until = P->truce_until = (int)G.tick + 400;
                if (frand() < 0.3) sayc(CAT_NATIONS, "%s and %s sign a peace treaty.", N->name, P->name);
            }
        }
    }

    /* domestication: tame a plant or herbivore from our own land */
    if (T >= TECH_DOM && N->domest < 8 && frand() < 0.02 && random_cell_of(i, &y, &x)) {
        int s = (frand() < 0.5 && hsp[y][x] >= 0 && herb[y][x] > 0.2) ? hsp[y][x] : (psp[y][x] >= 0 && life[y][x] > 0.3 ? psp[y][x] : -1);
        if (s >= 0 && sp[s].alive && sp[s].how == 0 && (sp[s].kind == K_PLANT || sp[s].kind == K_HERB)) {
            sp[s].how = 1; sp[s].owner = i; N->domest++;
            if (frand() < 0.5) sayc(CAT_POWERS, "%s domesticates the %s.", N->name, sp[s].common);
        }
    }

    /* naval voyaging: settle, trade and spread disease across the water */
    if (T >= TECH_SEA && frand() < 0.02 * N->grow && random_cell_of(i, &y, &x)) {
        int R = 4 + (int)(T / 8); if (R > 24) R = 24;
        int oy = rand() % (2 * R + 1) - R, ox = rand() % (2 * R + 1) - R;
        int ty = y + oy, tx = wrapx(x + ox), sea = 0;
        if (ty >= 0 && ty < H && elev[ty][tx] > 0 && biome[ty][tx] != B_ICE && special[ty][tx] != SP_RESERVE && civo[ty][tx] != i) {
            for (int k = 1; k < 8; k++) if (elev[clampy(y + oy * k / 8)][wrapx(x + ox * k / 8)] <= 0) sea = 1;
            int q = civo[ty][tx];
            if (sea && (q < 0 || civ[ty][tx] < 0.05)) {
                civ[ty][tx] = 0.12f; civo[ty][tx] = (short)i; N->voyages++;
                for (int s = 0; s < nsp; s++)
                    if (sp[s].alive && (sp[s].how == 1 || sp[s].how == 2) && sp[s].owner == i && sp[s].hab != HB_WATER && fit(&sp[s], ty, tx) > 0.2) {
                        place(sp[s].kind, s, ty, tx, 0.3); break;
                    }
                if (frand() < 0.1) sayc(CAT_POWERS, "%s sends ships to settle new shores.", N->name);
            } else if (sea && q >= 0 && nat[q].active && !friendly(i, q)) {
                N->contact = q; nat[q].contact = i;
                if (N->plague && frand() < 0.3) infect(q, i);
                else if (nat[q].plague && frand() < 0.3) infect(i, q);
            }
        }
    }

    /* conservation reserves: nature-loving nations fence off living land */
    if (T >= TECH_RESERVE && N->green < 0.9 && N->reserves < 12 + N->cells / 10 && frand() < 0.01 && random_cell_of(i, &y, &x)) {
        if (special[y][x] == SP_NONE && elev[y][x] > 0 && life[y][x] > 0.2) {
            special[y][x] = SP_RESERVE; civ[y][x] = 0; civo[y][x] = -1; N->reserves++;
            if (frand() < 0.3) sayc(CAT_POWERS, "%s sets aside a conservation reserve.", N->name);
        }
    }

    /* espionage */
    if (T >= TECH_SPY && frand() < 0.012) {
        p = enemy_cell(i, &ey, &ex);
        if (p >= 0 && nat[p].tech > T) {
            Nation *P = &nat[p];
            N->tech += (P->tech - T) * 0.06 * N->sci; N->stolen++;
            if (frand() < 0.15 + 0.15 * P->sci) {
                N->caught++;
                if (P->agg > 0.5) P->enemy = i;
                sayc(CAT_WAR, "%s catches %s spying!", P->name, N->name);
            } else if (frand() < 0.1) sayc(CAT_WAR, "%s steals technology from %s.", N->name, P->name);
        }
    }

    /* megacities */
    if (T >= TECH_MEGA && N->megas < 1 + N->cells / 12 && frand() < 0.01 && random_cell_of(i, &y, &x)) {
        if (civ[y][x] > 0.7 && special[y][x] == SP_NONE) {
            special[y][x] = SP_MEGA; N->megas++;
            if (frand() < 0.4) sayc(CAT_POWERS, "%s raises a megacity.", N->name);
        }
    }

    /* mountain terraforming: flatten ranges into farmland, or raise them as border walls */
    if (T >= TECH_TERRA && frand() < 0.01 && random_cell_of(i, &y, &x)) {
        if (frand() < 0.5) {
            int did = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int ny = clampy(y + dy), nx = wrapx(x + dx);
                    if (elev[ny][nx] > 55) { elev[ny][nx] -= 40; did = 1; }
                }
            if (did) { N->flattened++; if (frand() < 0.2) sayc(CAT_POWERS, "%s levels a mountain range.", N->name); }
        } else if (N->agg > 0.35) {
            int border = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int q = civo[clampy(y + dy)][wrapx(x + dx)];
                    if (q >= 0 && q != i && nat[q].active && !friendly(i, q)) border = 1;
                }
            if (border) { poke(y, x, 1, 35); N->ranges++; if (frand() < 0.2) sayc(CAT_POWERS, "%s raises a mountain wall on its border.", N->name); }
        }
    }

    /* genetic engineering: new crops and livestock */
    if (T >= TECH_GEN && N->engineered < 6 && frand() < 0.01) {
        int s = engineer(i, 2, &y, &x);
        if (s >= 0) {
            place(sp[s].kind, s, y, x, 0.4);
            for (int k = 0; k < 6; k++) { int yy, xx; if (random_cell_of(i, &yy, &xx)) place(sp[s].kind, s, yy, xx, 0.4); }
            N->engineered++;
            if (frand() < 0.5) sayc(CAT_POWERS, "%s engineers the %s.", N->name, sp[s].common);
        }
    }

    /* invasive species against an enemy */
    if (T >= TECH_PEST && N->agg > 0.4 && N->pests < 5 && frand() < 0.006 * N->agg) {
        p = enemy_cell(i, &ey, &ex);
        if (p >= 0) {
            int s = engineer(i, 3, &y, &x);
            if (s >= 0) {
                for (int k = 0; k < 6; k++) {
                    int yy = clampy(ey + rand() % 5 - 2), xx = wrapx(ex + rand() % 5 - 2);
                    if (elev[yy][xx] > 0) place(sp[s].kind, s, yy, xx, 0.7);
                }
                N->pests++;
                sayc(CAT_WAR, "%s releases an invasive %s into %s!", N->name, sp[s].common, nat[p].name);
            }
        }
    }

    /* deliberate extinction: purge foreign pests, or (for industrial nations) wipe out a predator */
    if (T >= TECH_EXTINCT && frand() < 0.006) {
        int tgt = -1, ncarn = 0;
        for (int s = 0; s < nsp; s++) {
            if (!sp[s].alive) continue;
            if (sp[s].kind == K_CARN) ncarn++;
            if (tgt < 0 && sp[s].how == 3 && sp[s].owner != i && sp[s].ncells > 0 && !friendly(i, sp[s].owner)) tgt = s;
        }
        if (tgt < 0 && N->green > 1.0 && N->agg > 0.3 && ncarn >= 4)
            for (int t = 0; t < 30 && tgt < 0; t++) {
                int s = nsp ? rand() % nsp : 0;
                if (nsp && sp[s].alive && sp[s].kind == K_CARN && sp[s].how == 0 && sp[s].ncells > 0) tgt = s;
            }
        if (tgt >= 0) {
            sayc(CAT_POWERS, "%s drives the %s to extinction.", N->name, sp[tgt].common);
            extinguish(tgt); N->exterminated++;
        }
    }

    /* weather weapons */
    if (T >= TECH_WEATHER && N->agg > 0.4 && frand() < 0.01 * N->agg) {
        p = enemy_cell(i, &ey, &ex);
        if (p >= 0) {
            static const char *kind[] = {"a drought", "a hurricane", "a blizzard"};
            int k = rand() % 3;
            for (int dy = -3; dy <= 3; dy++)
                for (int dx = -3; dx <= 3; dx++) {
                    int yy = ey + dy; if (yy < 0 || yy >= H) continue;
                    int xx = wrapx(ex + dx);
                    civ[yy][xx] *= 0.55f;
                    if (special[yy][xx] != SP_RESERVE) { life[yy][xx] *= 0.5f; herb[yy][xx] *= 0.7f; }
                }
            N->storms++;
            if (frand() < 0.5) nat[p].enemy = i;
            if (frand() < 0.5) sayc(CAT_WAR, "%s unleashes %s on %s!", N->name, kind[k], nat[p].name);
        }
    }

    /* engineered plague */
    if (T >= TECH_BIOWAR && N->agg > 0.6 && frand() < 0.002) {
        p = enemy_cell(i, &ey, &ex);
        if (p >= 0 && !nat[p].plague && !nat[p].immune) {
            infect(p, -1); N->released++; nat[p].enemy = i;
            sayc(CAT_PLANET, "%s unleashes an engineered plague on %s!", N->name, nat[p].name);
            if (frand() < 0.2) infect(i, -1);                               /* blowback */
        }
    }

    /* space programme */
    if (T >= TECH_SPACE && N->space < 100) {
        float old = N->space;
        N->space = (float)fmin(100, N->space + (0.08 + N->pop * 0.01) * N->sci);
        if (old < 25 && N->space >= 25) sayc(CAT_POWERS, "%s launches its first satellite.", N->name);
        if (old < 60 && N->space >= 60) sayc(CAT_POWERS, "%s builds an orbital station and can now deflect asteroids.", N->name);
        if (N->space >= 100) {
            N->orbital = 1;
            if (!G.won) { G.won = 1; G.victor = i; G.celebrate = 1; sayc(CAT_POWERS, "%s founds orbital habitats and reaches the stars! YOU WIN!", N->name); }
            else sayc(CAT_POWERS, "%s founds self-sufficient orbital habitats.", N->name);
        }
    }

    /* nuclear interception network */
    if (T >= TECH_SHIELD && !N->shield && frand() < 0.02) {
        N->shield = 1;
        sayc(CAT_POWERS, "%s completes a missile-defence network.", N->name);
    }
}

static void update_nations(void) {
    int n0 = nnats;
    double *pop = calloc((size_t)n0 + 1, sizeof *pop), *sev = calloc((size_t)n0 + 1, sizeof *sev);
    int *cells = calloc((size_t)n0 + 1, sizeof *cells), *megaN = calloc((size_t)n0 + 1, sizeof *megaN);
    if (!pop || !cells || !sev || !megaN) { free(pop); free(cells); free(sev); free(megaN); return; }
    for (int i = 0; i < n0; i++)
        if (nat[i].active && nat[i].plague > 0) sev[i] = 0.025 * (1 - fmin(0.8, nat[i].tech / 150));
    update_reserves();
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
                c -= c * sev[o];                                                  /* plague */
                {
                    int ps = psp[y][x], hs = hsp[y][x];
                    if (ps >= 0 && (sp[ps].how == 1 || sp[ps].how == 2) && sp[ps].owner == o) {      /* own crops and herds */
                        c += 0.015 * (1 - c); if (life[y][x] < 0.25f) life[y][x] = 0.25f;
                    }
                    if (hs >= 0 && (sp[hs].how == 1 || sp[hs].how == 2) && sp[hs].owner == o) {
                        c += 0.015 * (1 - c); if (herb[y][x] < 0.25f) herb[y][x] = 0.25f;
                    }
                    if (ps >= 0 && sp[ps].how == 3 && sp[ps].owner != o) c -= 0.03;               /* invasive pests */
                    if (hs >= 0 && sp[hs].how == 3 && sp[hs].owner != o) c -= 0.03;
                }
                if (c > 0.4 && frand() < (0.12 + N->tech * 0.002) * N->grow) {
                    int ny = clampy(y + rand() % 3 - 1), nx = wrapx(x + rand() % 3 - 1);
                    int nb = biome[ny][nx];
                    if (nb != B_WATER && nb != B_ICE && special[ny][nx] != SP_RESERVE) {
                        int p = civo[ny][nx];
                        if (civ[ny][nx] < 0.05 || p < 0) { civ[ny][nx] = 0.08f; civo[ny][nx] = (short)o; }
                        else if (p != o && nat[p].active) {
                            Nation *P = &nat[p];
                            int fr = friendly(o, p);
                            double cd = fabs(N->cult - P->cult);
                            N->contact = p; P->contact = o;
                            if (!fr && frand() < N->agg * 0.5 * (0.5 + 1.5 * cd) + 0.02) {               /* war */
                                double atk = c * (1 + N->tech * 0.02) * (0.7 + frand() * 0.6);
                                double def = civ[ny][nx] * (1 + P->tech * 0.02) * (0.7 + frand() * 0.6) * 1.1;
                                if (biome[ny][nx] == B_MOUNT) def *= 1.4;
                                if (N->plague && frand() < 0.1) infect(p, o);
                                else if (P->plague && frand() < 0.1) infect(o, p);
                                if (atk > def) {
                                    civ[ny][nx] *= 0.5f; civo[ny][nx] = (short)o; c -= 0.05;
                                    N->conquests++; P->losses++;
                                    if (frand() < 0.15) sayc(CAT_NATIONS, "%s seizes land from %s!", N->name, P->name);
                                } else c -= 0.1;
                            } else {                                            /* trade: tech diffuses */
                                double rate = fr ? 0.012 : 0.003;
                                if (P->tech > N->tech) N->tech += (P->tech - N->tech) * rate;
                                else P->tech += (N->tech - P->tech) * rate;
                                N->cult += (P->cult - N->cult) * (float)(fr ? 0.04 : 0.01);
                                P->cult += (N->cult - P->cult) * (float)(fr ? 0.04 : 0.01);
                                if (N->plague && frand() < 0.12) infect(p, o);
                                else if (P->plague && frand() < 0.12) infect(o, p);
                            }
                        }
                    }
                }
            }
            if (c <= 0.01) { civ[y][x] = 0; civo[y][x] = -1; if (special[y][x] == SP_MEGA) special[y][x] = SP_NONE; }
            else {
                civ[y][x] = (float)clampd(c, 0, 1);
                if (special[y][x] == SP_MEGA) { if (civ[y][x] < 0.9f) civ[y][x] = 0.9f; pop[civo[y][x]] += 2.5; megaN[civo[y][x]]++; }
                pop[civo[y][x]] += civ[y][x]; cells[civo[y][x]]++;
            }
        }
    int active = 0; double best = 0, total = 0, bestspace = 0;
    for (int i = 0; i < n0; i++) {
        Nation *N = &nat[i];
        if (!N->active) continue;
        N->pop = pop[i]; N->cells = cells[i];
        if (N->plague > 0) {
            if (--N->plague == 0) { N->immune = 500; N->plagues++; sayc(CAT_PLANET, "The plague in %s has run its course.", N->name); }
        } else if (N->immune > 0) N->immune--;
        else if (frand() < 0.0006 * (1 + megaN[i] * 1.5 + N->cells / 25.0)) { N->plague = 150; sayc(CAT_PLANET, "A plague breaks out in %s!", N->name); }
        if (N->pop < 0.05) {
            if (N->orbital) {                                  /* the orbital habitats carry on, and may resettle */
                if (N->cells == 0 && frand() < 0.03)
                    for (int t = 0; t < 200; t++) {
                        int y = rand() % H, x = rand() % W, b = biome[y][x];
                        if (b == B_WATER || b == B_ICE || life[y][x] < 0.15 || special[y][x] == SP_RESERVE || (civo[y][x] >= 0 && civ[y][x] > 0.05)) continue;
                        civ[y][x] = 0.2f; civo[y][x] = (short)i;
                        sayc(CAT_POWERS, "%s descends from orbit to resettle the world.", N->name);
                        break;
                    }
            } else {
                N->active = 0;
                for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (civo[y][x] == i) { civ[y][x] = 0; civo[y][x] = -1; if (special[y][x] == SP_MEGA) special[y][x] = SP_NONE; }
                sayc(CAT_NATIONS, "The %s has collapsed.", N->name);
                continue;
            }
        }
        N->tech += (0.02 + N->pop * 0.004 + megaN[i] * 0.01) * N->sci;
        G.co2 += megaN[i] * 0.3;
        if (N->tech > 35) G.co2 += (N->tech - 35) * N->pop * 0.0015 * N->green;      /* emissions */
        active++; total += N->pop;
        if (N->tech > best) best = N->tech;
        if (N->space > bestspace) bestspace = N->space;
    }
    G.nnat = active; G.pop = total; G.tech = best; G.space = bestspace;
    for (int i = 0; i < n0; i++) if (nat[i].active) { nation_powers(i); if (nat[i].active) nation_actions(i); }
    for (int i = 0; i < n0; i++)                        /* big nations can fracture */
        if (nat[i].active && nat[i].cells >= 40 && frand() < 0.003) secede(i);
    if (active > 0 && frand() < 0.004) {
        int id = try_found(0.3, 7);
        if (id >= 0) sayc(CAT_NATIONS, "A new people arise: the %s.", nat[id].name);
    }
    free(pop); free(cells); free(sev); free(megaN);
    if (active == 0) {
        G.stage = ST_FAUNA; G.evo = 300; G.tech = 0; G.pop = 0;
        sayc(CAT_NATIONS, "All civilizations have perished. Life goes on...");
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
        if (G.biomass > 0.005) { G.stage = ST_MICROBE; sayc(CAT_LIFE, "Life has taken hold: microbial era."); }
    } else if (G.stage >= ST_MICROBE && G.stage < ST_SAPIENT) {
        G.evo += G.biomass * 3.0 * (G.stage == ST_MICROBE ? 1.5 : 1.0);
        if (G.stage == ST_MICROBE && G.evo > 60 && G.o2 > 0.5) { G.stage = ST_FLORA; spawn_flora(); sayc(CAT_LIFE, "Plants evolve and begin to colonise the land!"); }
        else if (G.stage == ST_FLORA && G.evo > 200 && G.o2 > 6) { G.stage = ST_FAUNA; spawn_fauna(); sayc(CAT_LIFE, "Animals appear and graze the planet."); }
        else if (G.stage == ST_FAUNA && G.evo > 450 && G.biomass > 0.1) { G.stage = ST_SAPIENT; make_sapient(); sayc(CAT_LIFE, "Intelligence emerges..."); }
    }
    if (G.stage == ST_SAPIENT) {
        int first = try_found(0.3, 0);
        if (first < 0) first = try_found(0.1, 0);
        if (first >= 0) {
            G.stage = ST_CIV; G.age = 0; G.tech = 1;
            for (int i = 0; i < 2; i++) try_found(0.25, 12);            /* other tribes on other lands */
            sayc(CAT_NATIONS, "Tribes form. Civilization begins (year 0): the %s and others.", nat[first].name);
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
        sayc(CAT_PLANET, "A volcano erupts at (%d,%d)!", x, y);
    }
    if (frand() < 0.0015) {
        int g = space_guardian();
        if (g >= 0 && frand() < 0.7) { sayc(CAT_PLANET, "%s deflects an incoming asteroid!", nat[g].name); return; }
        int y = rand() % H, x = rand() % W;
        poke(y, x, 2, -45);
        kill_area(y, x, 3);
        G.co2 = fmax(150, G.co2 - 100);
        sayc(CAT_PLANET, "A meteor strikes at (%d,%d)!", x, y);
    }
}

static void step(void) {
    G.tick++;
    G.energy = fmin(100.0, G.energy + 1.5);
    G.winter *= 0.97;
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
    if (G.stage == ST_BARREN) { G.stage = ST_MICROBE; sayc(CAT_LIFE, "Life begins: %s (%s).", sp[i].common, sp[i].latin); }
    else sayc(CAT_LIFE, "Seeded %s (%s).", sp[i].common, sp[i].latin);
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
    case 3: poke(cy, cx, 1, 40); G.co2 += 80; sayc(CAT_PLANET, "Volcano!"); break;
    case 4: poke(cy, cx, 2, -45); kill_area(cy, cx, 3); sayc(CAT_PLANET, "Meteor impact!"); break;
    case 5: G.co2 = fmin(12000, G.co2 + 300); sayc(CAT_PLANET, "CO2 pumped into the sky."); break;
    case 6: G.co2 = fmax(150, G.co2 - 300); sayc(CAT_PLANET, "CO2 scrubbed from the sky."); break;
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

static void describe_species(const Species *s, double amt, int spec, char *out, size_t n) {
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
    appendf(out, n, "\n* Type: %s %s %s", size_word(s->size), hab, kind_name[s->kind]);
    appendf(out, n, "\n* Climate: %s", climate_word(s->opt_t));
    if (s->kind == K_PLANT && s->hab != HB_WATER) appendf(out, n, "\n* Ground: %s", moist_word(s->opt_m));
    appendf(out, n, "\n* Tolerance: %s", s->tol < 17 ? "narrow specialist" : s->tol > 28 ? "adaptable generalist" : "average");
    if (s->parent_name[0]) appendf(out, n, "\n* Evolved from: %s", s->parent_name);
    char bb[32];
    appendf(out, n, "\n* First appeared: %s %s", commas(s->born, bb, sizeof bb), s->born_civ ? "years" : "Myr");
    appendf(out, n, "\n* Range: %d cells (%.0f%% of world)", s->ncells, s->ncells * 100.0 / (W * H));
    appendf(out, n, "\n* Local abundance: %s", dens_word(amt));
    if (s->how && s->owner >= 0 && s->owner < nnats)
        appendf(out, n, "\n* %s %s", s->how == 1 ? "Domesticated by" : s->how == 2 ? "Engineered by" : "Invasive pest bred by", nat[s->owner].name);
    if (spec == SP_RESERVE) appendf(out, n, "\n* Sheltered in a conservation reserve");
}

static void describe_nation(const Nation *N, double amt, int spec, char *out, size_t n) {
    static const char *ct[] = {
        "Small bands of tool-users follow the herds, make fire and tell stories.",
        "Fields of grain, walled towns and trade roads mark a settled people. Writing and metal tools spread quickly.",
        "Smokestacks, railways and factories transform the landscape. Coal and oil power rapid growth, and rising CO2.",
        "Glittering networks of cities, wires and satellites cover the land. Knowledge doubles within a generation.",
        "Orbital docks and launch gantries gleam. This people has outgrown the cradle and looks to the stars."};
    out[0] = 0;
    appendf(out, n, "%s", ct[N->space >= 60 ? 4 : era_of(N->tech)]);      /* the orbital era needs an orbital station */
    appendf(out, n, " They are %s, %s and %s.",
            N->agg > 0.66 ? "warlike" : N->agg < 0.33 ? "peaceful" : "wary",
            N->sci > 1.2 ? "scholarly" : N->sci < 0.9 ? "traditional" : "inventive",
            N->green < 0.7 ? "reverent of nature" : N->green > 1.2 ? "heavily industrial" : "pragmatic");
    if (G.sapient >= 0) appendf(out, n, " A people of the %s.", sp[G.sapient].common);
    int id = (int)(N - nat);
    double T = N->tech;
    appendf(out, n, "\n* Population: %.0f", N->pop);
    appendf(out, n, "\n* Tech level: %.0f", T);
    appendf(out, n, "\n* Regions held: %d (won %d, lost %d)", N->cells, N->conquests, N->losses);
    appendf(out, n, "\n* Culture: %s", culture_word(N->cult));
    if (N->ally >= 0 && N->ally < nnats) appendf(out, n, "\n* Allied with %s", nat[N->ally].name);
    if (N->truce >= 0 && N->truce < nnats && G.tick < N->truce_until) appendf(out, n, "\n* Truce with %s", nat[N->truce].name);
    (void)id;
    char pw[480] = "";
#define POWER(cond, label) if (cond) { if (pw[0]) appendf(pw, sizeof pw, ", "); appendf(pw, sizeof pw, "%s", label); }
    POWER(T >= TECH_DOM, "domestication")
    POWER(T >= TECH_SEA, "naval voyaging")
    POWER(T >= TECH_DIPLO, "alliances and treaties")
    POWER(T >= TECH_RESERVE && N->green < 0.9, "conservation reserves")
    POWER(T >= TECH_SPY, "espionage")
    POWER(T >= TECH_MEGA, "megacities")
    POWER(T >= TECH_TERRA, "mountain terraforming")
    POWER(T >= TECH_CLIMATE, "climate control")
    POWER(T >= TECH_GEN, "genetic engineering")
    POWER(T >= TECH_LAND, "land reclamation")
    POWER(T >= TECH_BIOWAR && N->agg > 0.6, "engineered plagues")
    POWER(T >= TECH_PEST && N->agg > 0.4, "invasive species")
    POWER(T >= TECH_WEATHER && N->agg > 0.4, "weather weapons")
    POWER(T >= TECH_SPACE, "space programme")
    POWER(T >= TECH_FLOOD && N->agg > 0.5, "coastal flooding")
    POWER(T >= TECH_EXTINCT, "deliberate extinction")
    POWER(T >= TECH_SHIELD, "missile defence")
    POWER(T >= TECH_NUKES && N->agg > 0.3, "nuclear arms")
#undef POWER
    appendf(out, n, "\n* Powers: %s", pw[0] ? pw : "none yet");
    char rc[480] = "";
#define REC(v, label) if (v) { if (rc[0]) appendf(rc, sizeof rc, ", "); appendf(rc, sizeof rc, "%d %s", v, label); }
    REC(N->nukes, "nukes launched") REC(N->intercepted, "nukes intercepted") REC(N->reclaimed, "cells raised from sea")
    REC(N->flooded, "enemy cells sunk") REC(N->voyages, "overseas settlements") REC(N->domest, "species domesticated")
    REC(N->engineered, "species engineered") REC(N->pests, "pests released") REC(N->exterminated, "species exterminated")
    REC(N->reserves, "reserves") REC(N->megas, "megacities") REC(N->stolen, "tech thefts")
    REC(N->caught, "spies caught") REC(N->flattened, "ranges levelled") REC(N->ranges, "ranges raised")
    REC(N->storms, "storms unleashed") REC(N->plagues, "plagues survived") REC(N->released, "plagues unleashed")
#undef REC
    if (rc[0]) appendf(out, n, "\n* Record: %s", rc);
    appendf(out, n, "\n* Local density: %s", dens_word(amt));
    if (spec == SP_MEGA) appendf(out, n, "\n* A megacity stands here");
    if (N->plague > 0) appendf(out, n, "\n* Gripped by plague");
    else if (N->immune > 0) appendf(out, n, "\n* Recovering from plague (immune)");
    if (N->space > 0) appendf(out, n, "\n* Space programme: %.0f%%%s", N->space, N->orbital ? " (orbital habitats)" : "");
    if (N->shield) appendf(out, n, "\n* Missile-defence network active");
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
        if (city) { double c = civ[y][x]; *ch = (special[y][x] == SP_MEGA ? '@' : c < 0.3 ? 'o' : c < 0.7 ? 'O' : '#') | COLOR_PAIR(C_CIV0 + own % 6) | A_BOLD; return; }
        *ch = (elev[y][x] <= 0 ? '~' : '.') | COLOR_PAIR(elev[y][x] <= 0 ? C_WATER : C_DEAD) | (elev[y][x] <= 0 ? 0 : A_BOLD);
        return;
    }
    default: break;
    }
    if (city) { *ch = (special[y][x] == SP_MEGA ? '@' : civ[y][x] > 0.5 ? '#' : 'o') | COLOR_PAIR(C_CIV0 + own % 6) | A_BOLD; return; }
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
        if (special[y][x] == SP_RESERVE) *ch |= A_REVERSE;      /* conservation reserves are drawn inverted */
    }
    }
}

static int info_sel = 0;
#define C_BOX (C_CIV0 + 6)
#define C_BOXTXT (C_CIV0 + 7)   /* white body text inside the info box */

/* colour of the cell under the cursor, as drawn in the current view */
static short cell_color(int view, int y, int x) {
    chtype ch; cell_glyph(view, y, x, &ch);
    short fg = COLOR_WHITE, bg = -1;
    if (has_colors() && pair_content((short)PAIR_NUMBER(ch & A_COLOR), &fg, &bg) == OK) {
        if ((ch & A_CHARTEXT) == ' ' && bg >= 0) fg = bg;      /* filled cells (temperature view) */
        if (fg < 0 || fg == COLOR_BLACK) fg = COLOR_WHITE;     /* default/black would vanish on black */
    }
    return fg;
}

static void draw_infobox(int view, int cy, int cx) {
    Layer ly[4];
    int nly = layers_at(cy, cx, ly);
    if (!nly) return;
    if (info_sel >= nly) info_sel = 0;
    Layer L = ly[info_sel];
    char title[80], para[2600];
    if (L.type == 0) { snprintf(title, sizeof title, "%s", nat[L.idx].name); describe_nation(&nat[L.idx], L.amt, special[cy][cx], para, sizeof para); }
    else { snprintf(title, sizeof title, "%s", sp[L.idx].common); describe_species(&sp[L.idx], L.amt, special[cy][cx], para, sizeof para); }

    int bw = 48;
    if (bw > W - 2) bw = W - 2;
    if (bw < 16) return;
    int inner = bw - 4;
    char lines[120][80]; int nl = 0, trunc = 0;
    int maxl = H - 4 - (nly > 1 ? 1 : 0);
    if (maxl > 118) maxl = 118;
    if (maxl < 3) return;
    char *seg, *sp_save;
    for (seg = strtok_r(para, "\n", &sp_save); seg; seg = strtok_r(NULL, "\n", &sp_save)) {
        if (nl >= maxl) { trunc = 1; break; }
        int bullet = seg[0] == '*' && seg[1] == ' ';
        if (bullet) seg += 2;
        const char *first = bullet ? "- " : "", *cont = bullet ? "  " : "";
        char cur[80]; snprintf(cur, sizeof cur, "%s", first);
        int fresh = 1;
        char *save, *w = strtok_r(seg, " ", &save);
        while (w) {
            if (!fresh && (int)(strlen(cur) + 1 + strlen(w)) > inner) {
                if (nl >= maxl) { trunc = 1; break; }
                snprintf(lines[nl++], 80, "%s", cur);
                snprintf(cur, sizeof cur, "%s", cont); fresh = 1;
            }
            if (!fresh) strncat(cur, " ", sizeof cur - strlen(cur) - 1);
            strncat(cur, w, sizeof cur - strlen(cur) - 1);
            fresh = 0;
            w = strtok_r(NULL, " ", &save);
        }
        if (trunc) break;
        if (!fresh) { if (nl < maxl) snprintf(lines[nl++], 80, "%s", cur); else { trunc = 1; break; } }
    }
    if (trunc && nl > 0) snprintf(lines[nl - 1], 80, "...");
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
    if (has_colors()) { init_pair(C_BOX, cell_color(view, cy, cx), COLOR_BLACK); init_pair(C_BOXTXT, COLOR_WHITE, COLOR_BLACK); }
    attron(COLOR_PAIR(C_BOX) | A_BOLD);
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
    attroff(COLOR_PAIR(C_BOX) | A_BOLD);
    attron(COLOR_PAIR(C_BOXTXT) | A_BOLD);                       /* body text: bright white */
    for (int i = 0; i < nl; i++) mvprintw(y0 + 3 + i, x0 + 2, "%s", lines[i]);
    attroff(COLOR_PAIR(C_BOXTXT) | A_BOLD);
}

static void draw(int view, int cy, int cx, int tool, int paused, int speed) {
    erase();
    attron(A_REVERSE | COLOR_PAIR(C_UI));
    mvhline(0, 0, ' ', COLS);
    mvprintw(0, 1, "TermEarth | [Tab] View: %s | [Space] %s | [-/+] Speed x%d | [s] Species [n] Nations [m] Log [i] Layer | [w] Save [o] Open | [q] Quit",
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
    draw_infobox(view, cy, cx);
    int r = H + 1;
    attron(COLOR_PAIR(C_UI));
    char agebuf[32]; commas(G.age, agebuf, sizeof agebuf);
    mvprintw(r++, PW, "%s %s%s | %s | Temp %.1fC | CO2 %.0f | O2 %.1f%% | Life %.0f%% | Ice %.0f%%",
             G.stage == ST_CIV ? "Year" : "Age", agebuf, G.stage == ST_CIV ? "" : " Myr",
             stage_name[G.stage], G.avg_temp, G.co2, G.o2, G.biomass * 100, G.ice * 100);
    mvprintw(r++, PW, "Evo %.0f | Best tech %.1f | Space %.0f%% | Pop %.1f | %s",
             G.evo, G.tech, G.space, G.pop, paused ? "PAUSED" : "running");
    if (G.winter > 1) { attron(COLOR_PAIR(C_WARN)); printw(" | Nuclear winter -%.0fC (%d nukes)", G.winter, G.nukes); attroff(COLOR_PAIR(C_WARN)); }
    attroff(COLOR_PAIR(C_UI));
    mvprintw(r++, PW, "(%d,%d) %s elev %.0f temp %.1fC moist %.2f", cx, cy, biome_name[biome[cy][cx]],
             elev[cy][cx], temp_[cy][cx], moist[cy][cx]);
    attron(COLOR_PAIR(C_WARN));
    mvprintw(r++, PW, "%s", G.msg);
    attroff(COLOR_PAIR(C_WARN));
    refresh();
}

/* scrolling full-screen list */
/* A scrolling full-screen list whose sort column and direction the player can change. */
typedef struct {
    const char *title, *header;
    const char *const *keys; int nkeys;       /* sortable columns */
    int key, rev;                             /* current choice; remembered between openings */
    int (*build)(int key, int rev, char (**out)[120]);   /* returns row count, rows are malloc'd */
    int self;                                 /* the key that opens this list; pressing it again closes it */
    void (*bar)(char *out, size_t n);         /* optional line under the title (filters) */
    int (*onkey)(int c);                      /* optional extra keys; returns 1 if the list must be rebuilt */
    const char *foot;                         /* optional footer text (printf format with one %d) */
} ListView;

/* Returns 0 when closed, or the key ('s', 'n' or 'm') of another list the player asked to jump to. */
static int list_overlay(ListView *v) {
    int next = 0;
    char (*lines)[120] = NULL;
    int n = 0, top = 0, dirty = 1;
    timeout(-1);
    for (;;) {
        if (dirty) { free(lines); lines = NULL; n = v->build(v->key, v->rev, &lines); top = 0; dirty = 0; }
        int off = v->bar ? 1 : 0;
        int rows = LINES - 4 - off; if (rows < 1) rows = 1;
        if (top > n - rows) top = n - rows;
        if (top < 0) top = 0;
        erase();
        attron(A_REVERSE | COLOR_PAIR(C_UI));
        mvhline(0, 0, ' ', COLS);
        mvprintw(0, 1, "%s | Sort: %s%s", v->title, v->keys[v->key], v->rev ? " (reversed)" : "");
        attroff(A_REVERSE | COLOR_PAIR(C_UI));
        if (v->bar) { char bar[200]; v->bar(bar, sizeof bar); attron(COLOR_PAIR(C_WARN)); mvprintw(1, 1, "%.*s", COLS - 2, bar); attroff(COLOR_PAIR(C_WARN)); }
        attron(A_BOLD); mvprintw(1 + off, 1, "%.*s", COLS - 2, v->header); attroff(A_BOLD);
        for (int i = 0; i < rows && top + i < n; i++) mvprintw(2 + off + i, 1, "%.*s", COLS - 2, lines[top + i]);
        mvprintw(LINES - 1, 1, v->foot ? v->foot : "o/O sort, r reverse, PgUp/PgDn scroll, s/n/m switch list, q/Bksp close (%d)", n);
        refresh();
        int c = getch();
        if (c == 's' || c == 'n' || c == 'm') { if (c != v->self) next = c; break; }      /* own key closes, others switch */
        if (c == 'q' || c == 'Q' || c == 27 || c == KEY_BACKSPACE || c == 127 || c == 8) break;
        if (c == KEY_UP || c == 'k') top--;
        else if (c == KEY_DOWN || c == 'j') top++;
        else if (c == KEY_PPAGE) top -= rows;
        else if (c == KEY_NPAGE) top += rows;
        else if (c == KEY_HOME) top = 0;
        else if (c == KEY_END) top = n;
        else if (c == 'o' || c == '\t') { v->key = (v->key + 1) % v->nkeys; v->rev = 0; dirty = 1; }
        else if (c == 'O' || c == KEY_BTAB) { v->key = (v->key + v->nkeys - 1) % v->nkeys; v->rev = 0; dirty = 1; }
        else if (c == 'r') { v->rev = !v->rev; dirty = 1; }
        else if (v->onkey && v->onkey(c)) dirty = 1;
    }
    free(lines);
    return next;
}

/* ---- species ---- */
static int sp_key, sp_rev;
static int cmp_sp(const void *a, const void *b) {
    int ia = *(const int *)a, ib = *(const int *)b;
    const Species *x = &sp[ia], *y = &sp[ib];
    int r = 0;
    switch (sp_key) {
    case 0:                                                   /* status: living first, biggest range first */
        if (x->alive != y->alive) r = y->alive - x->alive;
        else if (x->alive) r = y->ncells - x->ncells;
        else r = (y->died_tick > x->died_tick) - (y->died_tick < x->died_tick);
        break;
    case 1: r = strcmp(x->common, y->common); break;
    case 2: r = x->kind != y->kind ? x->kind - y->kind : y->ncells - x->ncells; break;
    case 3: r = y->ncells - x->ncells; break;
    case 4: r = (y->born_tick > x->born_tick) - (y->born_tick < x->born_tick); break;
    case 5: r = strcmp(x->latin, y->latin); break;
    }
    if (sp_rev) r = -r;
    return r ? r : ia - ib;
}

static int build_species(int key, int rev, char (**out)[120]) {
    int *idx = malloc(sizeof(int) * ((size_t)nsp + 1)), n = 0;
    char (*lines)[120] = malloc(sizeof *lines * ((size_t)nsp + 1));
    if (!idx || !lines) { free(idx); free(lines); *out = NULL; return 0; }
    for (int i = 0; i < nsp; i++) if (sp[i].used) idx[n++] = i;
    sp_key = key; sp_rev = rev;
    qsort(idx, (size_t)n, sizeof(int), cmp_sp);
    for (int i = 0; i < n; i++) {
        const Species *s = &sp[idx[i]];
        snprintf(lines[i], 120, "%-24.24s %-24.24s %-10s %-9s %5d  %s", s->common, s->latin, kind_name[s->kind],
                 s->alive ? "alive" : "EXTINCT", s->ncells, s->parent_name[0] ? s->parent_name : "-");
    }
    free(idx);
    *out = lines;
    return n;
}

static int show_species(void) {
    static const char *const keys[] = {"Status", "Name", "Kind", "Range", "Newest", "Latin name"};
    static ListView v = {"Species log", "Name                     Latin                    Kind       Status    Cells  Descended from",
                         keys, 6, 0, 0, build_species, 's', NULL, NULL, NULL};
    return list_overlay(&v);
}

/* ---- nations ---- */
static int na_key, na_rev;
/* active nations first, then those living only in orbit, then the fallen */
static int nat_rank(const Nation *N) { return !N->active ? 2 : (N->orbital && N->cells == 0) ? 1 : 0; }
static const char *nat_status(const Nation *N) { return !N->active ? "fallen" : (N->orbital && N->cells == 0) ? "orbital" : "active"; }

static int cmp_nat(const void *a, const void *b) {
    int ia = *(const int *)a, ib = *(const int *)b;
    const Nation *x = &nat[ia], *y = &nat[ib];
    int r = 0;
    switch (na_key) {
    case 0: {
        int rx = nat_rank(x), ry = nat_rank(y);
        r = rx != ry ? rx - ry : (y->tech > x->tech) - (y->tech < x->tech); break;
    }
    case 1: r = strcmp(x->name, y->name); break;
    case 2: r = (y->tech > x->tech) - (y->tech < x->tech); break;
    case 3: r = (y->pop > x->pop) - (y->pop < x->pop); break;
    case 4: r = y->cells - x->cells; break;
    case 5: r = (y->agg > x->agg) - (y->agg < x->agg); break;
    case 6: r = y->conquests - x->conquests; break;
    case 7: r = ib - ia; break;                               /* newest first */
    }
    if (na_rev) r = -r;
    return r ? r : ia - ib;
}

static int build_nations(int key, int rev, char (**out)[120]) {
    int *idx = malloc(sizeof(int) * ((size_t)nnats + 1)), n = 0;
    char (*lines)[120] = malloc(sizeof *lines * ((size_t)nnats + 1));
    if (!idx || !lines) { free(idx); free(lines); *out = NULL; return 0; }
    for (int i = 0; i < nnats; i++) if (nat[i].used) idx[n++] = i;
    na_key = key; na_rev = rev;
    qsort(idx, (size_t)n, sizeof(int), cmp_nat);
    for (int i = 0; i < n; i++) {
        const Nation *N = &nat[idx[i]];
        char cl[8]; snprintf(cl, sizeof cl, N->active && N->orbital && N->cells == 0 ? "-" : "%d", N->cells);
        snprintf(lines[i], 120, "%-34.34s %-7s %6.1f %6.1f %5s %4.2f %4.2f %4.2f %5d/%-5d",
                 N->name, nat_status(N), N->tech, N->pop, cl, N->agg, N->sci, N->green,
                 N->conquests, N->losses);
    }
    free(idx);
    *out = lines;
    return n;
}

static int show_nations(void) {
    static const char *const keys[] = {"Status", "Name", "Tech", "Population", "Territory", "Aggression", "Conquests", "Newest"};
    static ListView v = {"Nations", "Name                               Status     Tech    Pop Cells  Agg  Sci Poll  Won/Lost",
                         keys, 8, 0, 0, build_nations, 'n', NULL, NULL, NULL};
    return list_overlay(&v);
}

/* ---- message log: time in a fixed column so every message starts at the same place ---- */
#define LOG_COL 17

static int build_messages(int key, int rev, char (**out)[120]) {
    (void)key;
    int avail = COLS - 2 - LOG_COL;
    if (avail > 100) avail = 100;
    if (avail < 20) avail = 20;
    char (*lines)[120] = malloc(sizeof *lines * ((size_t)mlog_n * 4 + 1));
    if (!lines) { *out = NULL; return 0; }
    int n = 0;
    for (int k = 0; k < mlog_n; k++) {
        if (!(mlog_mask & (1u << mlog[(rev ? (mlog_next - mlog_n + k + LOGMAX * 2) % LOGMAX : (mlog_next - 1 - k + LOGMAX * 2) % LOGMAX)].cat))) continue;
        int e = rev ? (mlog_next - mlog_n + k + LOGMAX * 2) % LOGMAX : (mlog_next - 1 - k + LOGMAX * 2) % LOGMAX;    /* newest first */
        char text[160], cur[120] = "", when[48];
        snprintf(text, sizeof text, "%s", mlog[e].text);
        char ab[32]; commas(mlog[e].age, ab, sizeof ab);
        snprintf(when, sizeof when, "%11s %-3s", ab, mlog[e].civ ? "yr" : "Myr");
        int first = 1, lines_made = 0;
        char *save, *w = strtok_r(text, " ", &save);
        while (w && lines_made < 4) {
            if (cur[0] && (int)(strlen(cur) + 1 + strlen(w)) > avail) {
                snprintf(lines[n++], 120, "%-17.16s%.100s", first ? when : "", cur);
                first = 0; lines_made++; cur[0] = 0;
            }
            if (lines_made >= 4) break;
            if (cur[0]) strncat(cur, " ", sizeof cur - strlen(cur) - 1);
            strncat(cur, w, sizeof cur - strlen(cur) - 1);
            w = strtok_r(NULL, " ", &save);
        }
        if (cur[0]) snprintf(lines[n++], 120, "%-17.16s%.100s", first ? when : "", cur);
    }
    *out = lines;
    return n;
}

static void messages_bar(char *out, size_t n) {
    out[0] = 0;
    int shown = 0;
    for (int k = 0; k < mlog_n; k++) if (mlog_mask & (1u << mlog[k].cat)) shown++;
    for (int c = 0; c < CAT_COUNT; c++) appendf(out, n, "%d %s [%c]  ", c + 1, cat_name[c], (mlog_mask >> c) & 1 ? 'x' : ' ');
    appendf(out, n, "| showing %d of %d", shown, mlog_n);
}

static int messages_key(int c) {
    if (c >= '1' && c < '1' + CAT_COUNT) { mlog_mask ^= 1u << (c - '1'); return 1; }
    if (c == '0' || c == 'a') { mlog_mask = (1u << CAT_COUNT) - 1; return 1; }
    return 0;
}

static int show_messages(void) {
    static const char *const keys[] = {"Newest first"};
    static ListView v = {"Message log", "When             Message", keys, 1, 0, 0, build_messages, 'm', messages_bar, messages_key,
                         "1-6 filter, 0 all, r reverse, PgUp/PgDn scroll, s/n/m switch list, q/Bksp close (%d)"};
    return list_overlay(&v);
}

/* ================= save / load ================= */
#define SAVE_MAGIC "TERMEARTHSAV3"
typedef struct { char magic[16]; unsigned szG, szSp, szNat, maxsp, w, h; } SaveHdr;
static char save_path[256] = "";

static const char *save_game(const char *path) {
    static char tmp[300];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return "cannot open file for writing";
    SaveHdr h; memset(&h, 0, sizeof h);
    snprintf(h.magic, sizeof h.magic, "%s", SAVE_MAGIC);
    h.szG = sizeof G; h.szSp = sizeof(Species); h.szNat = sizeof(Nation);
    h.maxsp = MAXSP; h.w = (unsigned)W; h.h = (unsigned)H;
    int ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(&G, sizeof G, 1, f) == 1 &&
             fwrite(&nsp, sizeof nsp, 1, f) == 1 && fwrite(sp, sizeof sp, 1, f) == 1 &&
             fwrite(&nnats, sizeof nnats, 1, f) == 1 && (nnats == 0 || fwrite(nat, sizeof *nat, (size_t)nnats, f) == (size_t)nnats);
#define PUT(arr) for (int y = 0; ok && y < H; y++) ok = fwrite(arr[y], sizeof arr[y][0], W, f) == (size_t)W;
    PUT(elev) PUT(life) PUT(herb) PUT(carn) PUT(civ) PUT(psp) PUT(hsp) PUT(csp) PUT(civo) PUT(special)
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
             h.maxsp != MAXSP) err = "save was made by an incompatible version";
    else if (h.w < 1 || h.w > MAXW || h.h < 1 || h.h > MAXH) err = "save has invalid world size";
    if (!err) {
        size_t cells = (size_t)h.w * h.h;
        size_t off = sizeof h + sizeof G + sizeof nsp + sizeof sp;
        int nn = -1;
        if ((size_t)len >= off + sizeof nn) memcpy(&nn, buf + off, sizeof nn);
        size_t need = off + sizeof nn + (nn >= 0 ? (size_t)nn * sizeof(Nation) : 0) +
                      cells * (5 * sizeof(float) + 4 * sizeof(short) + 1);
        if (nn < 0 || nn > NAT_LIMIT || (size_t)len != need) err = "save file is truncated or corrupt";
    }
    if (err) { free(buf); return err; }

    unsigned char *p = buf + sizeof h;
    int w = (int)h.w, hh = (int)h.h, new_nsp;
    memcpy(&G, p, sizeof G); p += sizeof G;
    memcpy(&new_nsp, p, sizeof new_nsp); p += sizeof new_nsp;
    memcpy(sp, p, sizeof sp); p += sizeof sp;
    int nn; memcpy(&nn, p, sizeof nn); p += sizeof nn;
    if (nn > natcap) {
        Nation *t = realloc(nat, sizeof *t * (size_t)(nn ? nn : 1));
        if (!t) { free(buf); return "out of memory"; }       /* nothing has been replaced yet except G/sp */
        nat = t; natcap = nn ? nn : 1;
    }
    if (nn) memcpy(nat, p, sizeof *nat * (size_t)nn);
    p += sizeof *nat * (size_t)nn; nnats = nn;
    nsp = new_nsp < 0 ? 0 : new_nsp > MAXSP ? MAXSP : new_nsp;
    W = w; H = hh;
#define GET(arr) for (int y = 0; y < H; y++) { memcpy(arr[y], p, sizeof arr[y][0] * W); p += sizeof arr[y][0] * W; }
    GET(elev) GET(life) GET(herb) GET(carn) GET(civ) GET(psp) GET(hsp) GET(csp) GET(civo) GET(special)
#undef GET
    free(buf);
    /* sanitise indices so a damaged file cannot cause out-of-range access */
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            if (psp[y][x] >= nsp) psp[y][x] = -1;
            if (hsp[y][x] >= nsp) hsp[y][x] = -1;
            if (csp[y][x] >= nsp) csp[y][x] = -1;
            if (civo[y][x] >= nnats) civo[y][x] = -1;
            if (special[y][x] > SP_RESERVE) special[y][x] = SP_NONE;
        }
    for (int i = 0; i < nsp; i++) if (sp[i].owner < 0 || sp[i].owner >= nnats) { sp[i].owner = -1; sp[i].how = 0; }
    for (int i = 0; i < nnats; i++) {
        Nation *N = &nat[i];
        if (N->ally < -1 || N->ally >= nnats) N->ally = -1;
        if (N->truce < -1 || N->truce >= nnats) N->truce = -1;
        if (N->contact < -1 || N->contact >= nnats) N->contact = -1;
        if (N->enemy < -1 || N->enemy >= nnats) N->enemy = -1;
    }
    if (G.stage < 0 || G.stage > ST_CIV) G.stage = ST_BARREN;
    if (G.sapient >= nsp) G.sapient = -1;
    mlog_n = mlog_next = 0;                      /* the log belongs to the world it was written in */
    G.celebrate = 0;                             /* never replay a victory box from a file */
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
    static float tmp[MAXH][MAXW]; static short tms[MAXH][MAXW]; static short tmc[MAXH][MAXW];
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
    {
        static unsigned char tmu[MAXH][MAXW];
        memcpy(tmu, special, sizeof tmu);
        for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) special[y][x] = tmu[y * H / nh][x * W / nw];
    }
    memcpy(tmc, civo, sizeof tmc);
    for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) civo[y][x] = tmc[y * H / nh][x * W / nw];
    W = nw; H = nh;
    update_climate();
}

static void headless(int n, unsigned seed, const char *savefile) {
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
    if (savefile) { const char *e = save_game(savefile); printf("%s %s\n", e ? "save failed:" : "saved", e ? e : savefile); }
    int kinds[5] = {0};
    for (int i = 0; i < nsp; i++) if (sp[i].used && sp[i].alive) kinds[sp[i].kind]++;
    { double mx = 0, sum = 0; int np = 0; for (int i = 0; i < nsp; i++) if (sp[i].used && sp[i].alive && sp[i].kind == K_PLANT) { np++; sum += sp[i].size; if (sp[i].size > mx) mx = sp[i].size; } printf("plants %d mean size %.2f max %.2f\n", np, np ? sum / np : 0, mx); }
    printf("alive: microbe %d plant %d herb %d carn %d sapient %d\n", kinds[0], kinds[1], kinds[2], kinds[3], kinds[4]);
    for (int i = 0; i < nnats; i++)
        if (nat[i].used) printf("  %-24s %s tech %.1f pop %.1f cells %d agg %.2f sci %.2f won %d lost %d nukes %d raised %d sunk %d\n", nat[i].name,
                                nat[i].active ? "active" : "fallen", nat[i].tech, nat[i].pop, nat[i].cells, nat[i].agg,
                                nat[i].sci, nat[i].conquests, nat[i].losses, nat[i].nukes, nat[i].reclaimed, nat[i].flooded);
    for (int i = 0; i < nnats; i++)
        if (nat[i].used && nat[i].tech >= 40) {
            const Nation *N = &nat[i];
            printf("    %-22s ally %d culture %s space %.0f%s shield %d icpt %d vox %d dom %d eng %d pest %d xtn %d res %d mega %d spy %d/%d flat %d rng %d storm %d plg %d/%d\n",
                   N->name, N->ally, culture_word(N->cult), N->space, N->orbital ? "*" : "", N->shield, N->intercepted, N->voyages,
                   N->domest, N->engineered, N->pests, N->exterminated, N->reserves, N->megas, N->stolen, N->caught,
                   N->flattened, N->ranges, N->storms, N->plagues, N->released);
        }
    int shown = 0;
    for (int i = 0; i < nsp && shown < 8; i++)
        if (sp[i].used && sp[i].alive && sp[i].ncells > 5) { printf("  %-26s %-24s %-9s %d cells\n", sp[i].common, sp[i].latin, kind_name[sp[i].kind], sp[i].ncells); shown++; }
}

/* Victory box: pauses the game, centred, border in the winning nation's colour. Returns on Enter. */
static void show_victory(int view, int cy, int cx, int tool, int speed) {
    char body[900] = "", ab[32];
    const char *nm = G.victor >= 0 && G.victor < nnats ? nat[G.victor].name : "A nation";
    appendf(body, sizeof body, "The %s have founded self-sufficient habitats in orbit. Their people no longer depend on the world below: "
            "a civilization born on this planet has reached the stars.\n", nm);
    appendf(body, sizeof body, "You steered the planet from barren rock to this moment, in the year %s.\n", commas(G.age, ab, sizeof ab));
    appendf(body, sizeof body, "The world carries on if you wish to keep playing.");
    for (;;) {
        draw(view, cy, cx, tool, 1, speed);
        int rows, cols; getmaxyx(stdscr, rows, cols);
        int bw = 58 < cols - 2 ? 58 : cols - 2, inner = bw - 4;
        char lines[40][80]; int nl = 0;
        char copy[900]; snprintf(copy, sizeof copy, "%s", body);
        char *seg, *sv;
        for (seg = strtok_r(copy, "\n", &sv); seg && nl < 30; seg = strtok_r(NULL, "\n", &sv)) {
            if (nl) snprintf(lines[nl++], 80, "%s", "");
            char cur[80] = "", *save, *w = strtok_r(seg, " ", &save);
            while (w && nl < 30) {
                if (cur[0] && (int)(strlen(cur) + 1 + strlen(w)) > inner) { snprintf(lines[nl++], 80, "%s", cur); cur[0] = 0; }
                if (cur[0]) strncat(cur, " ", sizeof cur - strlen(cur) - 1);
                strncat(cur, w, sizeof cur - strlen(cur) - 1);
                w = strtok_r(NULL, " ", &save);
            }
            if (cur[0] && nl < 30) snprintf(lines[nl++], 80, "%s", cur);
        }
        int bh = nl + 6;                      /* border, title, rule, blank, body, blank, prompt, border */
        if (bh > rows) bh = rows;
        int y0 = (rows - bh) / 2, x0 = (cols - bw) / 2;
        if (y0 < 0) y0 = 0;
        if (x0 < 0) x0 = 0;
        if (has_colors()) {
            short fg = COLOR_WHITE, bg;
            if (pair_content((short)(C_CIV0 + (G.victor < 0 ? 0 : G.victor) % 6), &fg, &bg) != OK || fg < 0 || fg == COLOR_BLACK) fg = COLOR_WHITE;
            init_pair(C_BOX, fg, COLOR_BLACK); init_pair(C_BOXTXT, COLOR_WHITE, COLOR_BLACK);
        }
        attrset(COLOR_PAIR(C_BOX) | A_BOLD);
        for (int y = 0; y < bh; y++) {
            move(y0 + y, x0);
            for (int x = 0; x < bw; x++) {
                int top = y == 0, bot = y == bh - 1, sep = y == 2, l = x == 0, r = x == bw - 1;
                chtype ch = ' ';
                if (top && l) ch = ACS_ULCORNER; else if (top && r) ch = ACS_URCORNER;
                else if (bot && l) ch = ACS_LLCORNER; else if (bot && r) ch = ACS_LRCORNER;
                else if (sep && l) ch = ACS_LTEE; else if (sep && r) ch = ACS_RTEE;
                else if (top || bot || sep) ch = ACS_HLINE;
                else if (l || r) ch = ACS_VLINE;
                addch(ch);
            }
        }
        attrset(COLOR_PAIR(C_BOXTXT) | A_BOLD);
        const char *title = "Congratulations!", *prompt = "Press ENTER to continue";
        mvprintw(y0 + 1, x0 + (bw - (int)strlen(title)) / 2, "%s", title);
        for (int i = 0; i < nl && 3 + i < bh - 3; i++) mvprintw(y0 + 4 + i - 1, x0 + 2, "%s", lines[i]);
        mvprintw(y0 + bh - 2, x0 + (bw - (int)strlen(prompt)) / 2, "%s", prompt);
        attrset(A_NORMAL);
        refresh();
        timeout(-1);
        int c = getch();
        if (c == '\n' || c == '\r' || c == KEY_ENTER) return;
        if (c == KEY_RESIZE) {
            int nw, nh; endwin(); refresh();
            calc_dims(&nw, &nh); resize_world(nw, nh);
        }
    }
}

/* Modal "Are you sure?" dialog centred on the screen; returns 1 on yes. */
static int confirm_quit(int view, int cy, int cx, int tool, int speed) {
    for (;;) {
        draw(view, cy, cx, tool, 1, speed);
        int rows, cols; getmaxyx(stdscr, rows, cols);
        const char *msg = "Are you sure? (y/n)";
        int bw = (int)strlen(msg) + 6, bh = 5;
        int y0 = (rows - bh) / 2, x0 = (cols - bw) / 2;
        if (y0 < 0) y0 = 0;
        if (x0 < 0) x0 = 0;
        attrset(A_NORMAL);
        for (int y = 0; y < bh; y++) {
            move(y0 + y, x0);
            for (int x = 0; x < bw; x++) {
                int top = y == 0, bot = y == bh - 1, l = x == 0, r = x == bw - 1;
                chtype ch = ' ';
                if (top && l) ch = ACS_ULCORNER;
                else if (top && r) ch = ACS_URCORNER;
                else if (bot && l) ch = ACS_LLCORNER;
                else if (bot && r) ch = ACS_LRCORNER;
                else if (top || bot) ch = ACS_HLINE;
                else if (l || r) ch = ACS_VLINE;
                addch(ch);
            }
        }
        attrset(A_BOLD);
        mvaddstr(y0 + 2, x0 + 3, msg);
        attrset(A_NORMAL);
        refresh();
        timeout(-1);
        int c = getch();
        if (c == 'y' || c == 'Y') return 1;
        if (c == 'n' || c == 'N' || c == 27 || c == 'q' || c == 'Q') return 0;
        if (c == KEY_RESIZE) {
            int nw, nh; endwin(); refresh();
            calc_dims(&nw, &nh); resize_world(nw, nh);
        }
    }
}

int main(int argc, char **argv) {
    unsigned seed = (unsigned)time(NULL);
    if (argc >= 2 && !strcmp(argv[1], "--version")) {
        printf("TermEarth " VERSION "\n");
        return 0;
    }
    if (argc >= 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        printf("TermEarth - a terminal SimEarth-style planet simulator\n"
               "Created by Luke Brooks\n\n"
               "Usage: termearth [seed]          start a game (optional world seed)\n"
               "       termearth FILE.sav        resume a saved game\n"
               "       termearth --info FILE.sav print a summary of a save\n"
               "       termearth --test N [seed] run N ticks headless and print a summary\n"
               "       termearth -h, --help      show this help\n"
               "       termearth --version       show the version\n\n"
               "Seed life in a warm ocean and steer the planet from microbes to plants,\n"
               "animals and rival civilizations. The first nation to found\n"
               "orbital habitats wins.\n\n"
               "Controls:\n"
               "  arrows / hjkl   move cursor        1-7      select tool\n"
               "  Enter / x       use tool           Tab      cycle map view\n"
               "  Space           pause              - / +    slower / faster\n"
               "  .               single step        i        cycle info layer\n"
               "  s               species log        n        nations list\n"
               "  m               message log\n"
               "  w               save game (.sav)   o        open a saved game\n"
               "  q               quit (asks to confirm)\n"
               "  mouse click     pick a tool or move the cursor\n");
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "--test")) {
        headless(atoi(argv[2]), argc > 3 ? (unsigned)atoi(argv[3]) : 1, argc > 4 ? argv[4] : NULL);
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
        if (G.celebrate) { G.celebrate = 0; paused = 1; show_victory(view, cy, cx, tool, speed); }
        draw(view, cy, cx, tool, paused, speed);
        static const int delay[] = {0, 1000, 500, 250, 120, 50};
        timeout(paused ? -1 : delay[speed]);
        int c = getch();
        switch (c) {
        case 'q': case 'Q':
            if (confirm_quit(view, cy, cx, tool, speed)) { endwin(); return 0; }
            break;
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
        case 's': case 'n': case 'm': {
            int k = c;                                   /* lists can hand over to one another */
            while (k) k = k == 's' ? show_species() : k == 'n' ? show_nations() : show_messages();
            int nw, nh; calc_dims(&nw, &nh); resize_world(nw, nh);
            break;
        }
        case '\t': view = (view + 1) % V_COUNT; break;
        case ' ': paused = !paused; break;
        case '+': case '=': if (speed < 5) speed++; break;
        case '-': case '_': if (speed > 1) speed--; break;
        case '.': step(); break;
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
