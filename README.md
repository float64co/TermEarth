# TermEarth

TermEarth is a terminal planet simulator written in C with ncurses. You start with a barren world and guide it from the first microbes through plants, animals and rival civilizations, steering the climate and geology as you go. The map fills your whole terminal and resizes with it. ![TermEarth screenshot](screenshot.png)

Created by Luke Brooks.

## Features

- **Living world:** procedurally generated continents that wrap east to west, with eight biomes (water, ice, tundra, desert, grassland, forest, jungle, mountain). Climate comes from latitude, altitude, CO2, sunlight and ice cover.
- **Real species:** each cell holds three trophic layers (producers, herbivores, carnivores). Species have their own preferred temperature, tolerance, moisture and size. They mutate, compete, spread, speciate and go extinct, and each gets a generated Latin and common name.
- **Evolution you can watch:** microbes become plants, herbivores give rise to predators, aquatic species crawl onto land, and plants grow tall enough to form forests.
- **Rival nations:** up to six nations with different aggression, science, growth and pollution traits. They trade technology, wage war, emerge and collapse.
- **Feedback loops:** life changes the air (CO2 and O2), the air changes the climate, and industry pushes CO2 back up.
- **Info boxes:** park the cursor on any life or nation and a box attached to the cursor describes it.
- **Species log and nations list:** scrolling full-screen lists, including extinct species and their ancestry.
- **Save and resume:** write the whole game to a `.sav` file and pick it up later, even in a different sized terminal.
- **Goal:** lead a nation to tech 100 and reach the stars.

## Build and run

Requires a C compiler, `make` and the ncurses development package (for example `libncurses-dev` on Debian or Ubuntu). Use a color terminal of at least 80x24.

```
make
./simearth            # random world
./simearth 7          # a specific world seed
./simearth game.sav   # resume a saved game
./simearth --help     # usage and controls
./simearth --info game.sav   # print a one-line summary of a save
```

A headless mode runs the simulation without the UI and prints a summary, which is handy for tuning:

```
./simearth --test 2500 3     # 2500 ticks on seed 3
```

## Controls

| Key | Action |
|---|---|
| Arrows or `h` `j` `k` `l` | Move the cursor |
| `1`-`7` | Select a tool |
| Enter or `x` | Use the selected tool at the cursor |
| Tab | Cycle the map view (Biome, Temperature, Life, Species, Nations) |
| Space | Pause or resume |
| `-` / `+` | Slower / faster |
| `.` | Advance one step |
| `i` | Cycle which layer the info box shows |
| `s` | Species log |
| `c` | Nations list |
| `w` | Save the game (prompts for a file name) |
| `o` | Open a saved game |
| `n` | New world |
| `q` | Quit |

The mouse works too: click a tool to select it, or click the map to move the cursor.

## Saving and resuming

Press `w` to save. The prompt shows the current file name (default `termearth.sav`); press Enter to accept it, type another name, or press Esc to cancel. A `.sav` extension is added if you leave it off. Press `o` to open a save, or start the game with `./simearth game.sav`.

If your terminal is a different size when you resume, the world is resampled to fit. Saves are written to a temporary file and then renamed, so a failed write never destroys your previous save. Damaged, truncated or foreign files are rejected with an error message rather than loaded. Save files are binary and tied to the version that wrote them.

## Tools

Tools cost energy, which regenerates over time.

| Tool | Cost | Effect |
|---|---|---|
| Raise land | 4 | Uplift terrain |
| Lower land | 4 | Subside terrain |
| Seed life | 8 | Add a new species suited to the local climate |
| Volcano | 12 | Uplift plus a CO2 burst |
| Meteor | 25 | Crater that kills life |
| Pump CO2 | 10 | +300 ppm, warmer |
| Scrub CO2 | 10 | -300 ppm, cooler |

**Seed life** builds food chains: it seeds a producer first, then a herbivore where plants already grow, then a carnivore where herbivores graze. The first seed needs a warm, ice-free ocean.

## How a game goes

1. **Barren:** seed life in a warm ocean.
2. **Microbial:** microbes spread and begin to oxygenate the air.
3. **Flora:** plants evolve and colonise the land.
4. **Fauna:** herbivores and then predators appear.
5. **Sapient:** an intelligent species arises from the animals.
6. **Civilization:** nations grow, trade and fight. Watch the CO2 and temperature, because overheating, freezing or industrial collapse can wipe nations out. If every nation dies, the planet falls back to the fauna era and can evolve again.

## Notes

The simulation is deliberately simple, and tuning varies from world to world. Plant diversity, predator numbers and how quickly nations take off all differ between seeds.
