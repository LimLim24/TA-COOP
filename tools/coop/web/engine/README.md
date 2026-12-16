# The engine in the browser

This folder builds the engine's own simulation for WebAssembly, separately
from the alpha page and its small archive reader, and holds it to the same
code built for this machine. It is the first step of moving the native
engine into the browser. The alpha page in `tools/coop/web/public` is
unchanged and still plays the simplified JavaScript rules.

| File | What it is |
|---|---|
| `CMakeLists.txt` | Adds the engine's simulation, data and format modules with their own build files, unchanged, and two programs over them. No SDL, window, sound, font or game data. |
| `match.cpp` | `oa-web-match`: a builder, a tank and a factory type on a flat map, with no game data. The tank is sent to a point, stopped and sent on, and the builder builds a factory. It prints the match-state digest each tick. |
| `mission.cpp` | `oa-web-mission`: a campaign mission from the player's game folder. It plays scripted move, stop and build orders and prints the digest each tick. |
| `bridge.cpp` | `oa-web-bridge`: the simulation behind a C interface for the page. It starts a skirmish (map, seats, sides, start positions, resources, unit limit, difficulty, seed) or a campaign mission, by campaign and mission or by its map alone, or `match.cpp`'s scene; gives a unit an order; plays ticks; and writes a snapshot each frame: units (type, owner, position, heading, health, build progress, standing orders, route, factory queue, the players shown it and whose radar holds it, its bank and pitch and, on request, piece transforms), shots, features, each player's economy, the outcome and the digest. It seats the built-in computer player. |
| `bridge.hpp` | The bridge's session and the match it loads, shared by `bridge.cpp`, `campaign.cpp` and `saves.cpp`. |
| `campaign.cpp` | The campaigns of the archives and their missions' briefings, narration paths and unit availability, read by the engine's campaign loader (`src/data/campaign`), and a mission started as the game's campaign start does it (`oa_web_start_campaign`). |
| `saves.cpp` | Saving the running match in the game's save format (`src/data/persist`) to bytes, reading a save's Summary, and starting a match from a save, as `src/app/runtime_saveload.cpp` does. |
| `campaign_fixture.cpp` | `oa-web-campaign-fixture`: a made-up campaign of two missions, with briefings, narration, use-only files and conditions, and every file the engine's loaders read, for the checks without game data. |
| `check_campaign.cjs` | Under Node: campaigns, briefings, missions won, unit availability and save, load and play on, against the native `oa-web-bridge`, on the fixture and with `--game-dir` on the ARM and CORE campaigns. |
| `animation_scene.cpp` | The animation scene's walker: the units fixture's walker model (`../reader/animation_fixture.hpp`) and a unit script that swings its legs, spins its turret, kicks its barrel back and shows and hides its muzzle flash. `bridge.cpp` starts it as `match.cpp`'s scene with the tank made the walker (`oa_web_start_animation_scene`). |
| `animation_main.cpp` | `oa-web-animation`: plays the animation scene and prints each unit's root turn and piece words after every tick, which `../check_animation.py` holds the WebAssembly build to. |
| `bridge_main.cpp` | Plays a scripted run through that interface and prints the digest each tick, so the same script can be compared natively and in WebAssembly. |
| `check_bridge.cjs` | Under Node, through `public/engine_host.js`: the scene against `oa-web-match`, and with `--game-dir` AC02 against `oa-web-mission` and a skirmish with the computer player against the native `oa-web-bridge`. |
| `build.sh` | Builds both programs with Emscripten into `build-web/engine-wasm` and with the host compiler into `build-web/engine-native`. |
| `check.py` | Runs both builds, natively, under Node and in headless Chrome, and exits non-zero when any line differs. |

```sh
bash tools/coop/web/engine/build.sh
python3 tools/coop/web/engine/check.py
python3 tools/coop/web/engine/check.py --no-browser --game-dir "/path/to/Total Annihilation"
```

`build.sh` uses Emscripten 4.0.0. If no such `emcc` is on the path, it
sets one up in `local/deps` from GitHub only: Emscripten's source, the
Binaryen 121 release and the npm packages. That setup uses the
distribution's LLVM 20 (`clang-20`, `lld-20`, `llvm-20`). The official
`emsdk install 4.0.0` gives the same compiler where its download host can
be reached. The check needs Node 18 or newer. The browser run needs
`pip install playwright` and a Chrome or Chromium (`--chromium PATH`).

The digest is `match_state_hash` (`src/sim/state-hash`), the one a saved
game carries. It covers every player's economy, each live unit's record,
weapons, script state, movement and saved orders, the plots' metal, the
sight words and the rule state. Each tick's line must be the same in every
build. The game folder is read in place and nothing of it is copied. CI has
no game data, so the committed check runs without it.

## What ran

All runs were on one Linux x86-64 container with 2 cores and no GPU,
using g++ 13 for native and Emscripten 4.0.0 with LLVM 20 for Wasm. The
numbers below are wall time on that machine, from one run of `check.py`;
they vary by tens of percent between runs.
The browser played only the match with no game data.

| Run | Native | Wasm | Result |
|---|---|---|---|
| `oa-web-match`, 360 ticks, no game data | 0.02 s | Node 22: 0.17 s; headless Chrome 158 | 360 distinct digests, every line identical in all three |
| AC01 "A Hero Returns", retail data, 360 ticks | load 0.59 s (cold), ticks 0.14 s | Node 22: load 0.44 s, ticks 0.49 s | 19 archives mounted, 272 unit types, 193 weapons, 34 mission units placed; 360 distinct digests, identical |
| AC02 "CORE KBot Base, Destroy It!", retail data, 360 ticks | load 0.13 s, ticks 0.20 s | Node 22: load 0.38 s, ticks 0.56 s | 54 mission units; the ARM Commander moves, stops, walks to a site and puts up a Solar Collector frame that is 63% built at tick 359; 360 distinct digests, identical |

On AC01 the first unit that can move is an ARM Jeffy (`ARMFAV`). It is
ordered 120 world units east and 90 north at tick 4. At tick 60 it is
stopped and it does not move again. No unit of the player can build, so
the build order is left out. On AC02 the ARM Commander takes the same
move and stop. At tick 90 it is ordered to build `ARMSOLAR` 160 units east
of where it started. It walks there, places the frame and builds it while
the player's metal and energy fall.

Each run was compared with itself built two ways from the same sources.
None was compared with the game itself. The Windows engine, `run.sh` and a
two-player network check did not run here. This machine cannot configure
the whole engine because its font downloads are not reachable, and it has
no Windows. Matching the game is a further step; see the tracker below.

## Campaigns and saves

`campaign.cpp` and `saves.cpp` add to the bridge's interface the
campaign list (`oa_web_campaigns`), a mission's briefing and start
(`oa_web_mission_info`), any file of the archives (`oa_web_read`, which
the page uses for the narration), the running mission's conditions
(`oa_web_conditions`), the mission start (`oa_web_start_campaign`) and
saved games (`oa_web_save`, `oa_web_save_summary`, `oa_web_load`). The
mission start and the save and load follow `src/app/runtime_campaign.cpp`,
`runtime_skirmish_start.cpp` and `runtime_saveload.cpp` step by step, in
this folder. A save holds what the game's does,
less what this match never has: no mod profile, mutators or brains, no
radar picture, Enhanced Mode off and no meteor storm.

```sh
node tools/coop/web/engine/check_campaign.cjs [--game-dir "/path/to/Total Annihilation"]
python3 tools/coop/web/check_campaign_page.py ["/path/to/Total Annihilation"] --chromium PATH
```

A match loaded from a save has the saved match's digest, natively and in
Wasm, and plays on tick for tick as the match that was never saved. A 3.1c
save leaves out part of what the next tick reads, and its load sets part of
the match otherwise, so beside the 3.1c sections each save holds the
engine's own Resume account (`src/data/persist/include/oa/data/persist/save_resume.hpp`): the
match's resume image (`Match::write_resume`), packed, and the match-state
digest it was written at. The load restores the 3.1c sections as before;
when the match they restore has that digest, the image puts back the rest
at the load's tick in place of the players' pass (`Match::run_load_pass`):

- the shared and `rand()` random streams, the wind, the outcome state, the
  scenario's own state and the remembered sight;
- every unit record whole, and the game record but for the pause bit, the
  local player, the viewpoint, the camera, the map size, the player count,
  the mode and the mission, which the load sets itself;
- the players' storages, totals and settlements, which the 3.1c sections
  leave to the next economy tick, and the strategic refreshes;
- each ground unit's movement, its navigator's route, search flags and
  whether it still follows its goal, each aircraft's steering, and each
  unit's weapon slots;
- each order's own state (its wait and wake ticks, raised events, goal and
  parameters) and which unit it observes, where the 3.1c load links the
  saved target whatever the order is;
- the Aim scripts still running, whose answer the 3.1c load drops;
- the computer players' controllers and knowledge, the movement classes'
  occupancy grids, the path search's budgets and a search half done;
- the projectiles, the effects (which draw from the shared stream) with
  their sequences and models by number, the sight grids, the spatial
  buckets and projection, the plots and the placed features.

A save without the account, written by 3.1c or before it (the check loads
one from `testdata/`), loads as before, from its 3.1c sections alone, and
3.1c and earlier builds read past the account. An image is held as the
build that wrote it lays its records out, in the byte order of its host; a
build of another layout (another byte order, another word size, another
version of a record) loads the save from its 3.1c sections. The browser's
32-bit Wasm build and a 64-bit native build are such builds: a save written
by one plays on in the other as a 3.1c save does. The account adds about 20 to 120 KB to a save.

`state_image.cjs` compares two matches' state images (`oa_web_state_image`,
`Match::write_state_image`) and names the first section, record and field
that differ; the check uses it to say where a loaded match parts from the
one never saved.

## The page's simulation

The page loads `oa-web-bridge` as `/engine.js` and `/engine.wasm` into its
reader worker (`public/engine_host.js`). The archives reach it without a
path: Emscripten's WORKERFS is given, for each archive, contents whose
slices the worker reads from its open origin-private file, so the engine
mounts the folder `/game` with its own unchanged `AssetStore`. The page's
orders are read against the match as it stands at their tick, in the
worker, so two machines that apply the same orders before the same ticks
play the same match; `public/engine_sim.js` documents the interface.

A skirmish's computer player builds only once the sight grids are rebuilt
after the commanders stand, as the game's start does (`start_as_game`):
without that, a builder's second structure waits for a site its player has
not mapped and never starts. A mission started without that flag is
`mission.cpp`'s, and its digests are `oa-web-mission`'s.

```sh
node tools/coop/web/engine/check_bridge.cjs --game-dir "/path/to/Total Annihilation"
python3 tools/coop/web/check_engine.py "/path/to/Total Annihilation" --chromium PATH --shots DIR
```

## Build notes

- The engine's modules build unchanged under Emscripten 4.0.0 with C++
  exceptions on. The match tick throws none, while the loaders catch
  their own.
- Emscripten's CMake toolchain names the processor `x86`, and
  `cmake/OaOptions.cmake` treated the build as 32-bit x86 until
  `tools/coop/web/engine-app` left Emscripten out of that test. It
  would add `-msse -mfpmath=sse`, which WebAssembly refuses, and link
  `oa-base-float-precision` whole, which Emscripten's linker cannot do.
  This build sets the processor to `wasm32` first. The engine's options
  file could leave out Emscripten in the same test.
- Emscripten 3.1.6, the Ubuntu 24.04 package, cannot build the engine
  because its library lacks `std::bit_cast`. Emscripten 3.1.52 with LLVM
  18 cannot build it either. Its C++ library (LLVM 18) checks
  `std::span<Player>` against the range concepts while `Player` is still
  incomplete, in `oa/sim/unit_spawn/legacy_views.hpp` (`RefField`). The
  check reaches `span::end` and fails there. The C++ library of LLVM 19
  and newer builds it, and so do GCC and Zig's library.
- `mission.cpp` reads the game folder through Node's file system
  (`NODERAWFS`), so its Wasm build runs only under Node for now. In a
  browser the archives sit in the origin-private file system. There they
  must reach `AssetStore` through the archive source the reader already
  uses (`tools/coop/web/reader/mounts.hpp`), not through a path.

## Tracker

Status of each part of the game in this browser build, measured against
the engine on Windows, which plays the whole game. "Same in Wasm" means
the native and Wasm builds of this folder gave identical digests every
tick. It says nothing about agreement with the game.

| Area | Browser build today | Evidence | Next step | Blocker |
|---|---|---|---|---|
| Mission loading | Loads a campaign mission's map, features, weapons, unit types, sides and placed units through the engine's own loaders. `oa_web_start_campaign` follows the game's campaign start: the campaign's side for the local player, the use-only file's unit availability, the mission's conditions, session rules and resources. It skips the mod profile, rule keys, feature drawing and sound. | AC01 and AC02 from the retail folder, the same in Wasm | Move the mission start in `src/app/runtime_skirmish_start.cpp` and `runtime_campaign.cpp` into a library both the game and this build call. Then the digests can be compared with the game's. | None here. It is engine work, and the game must still build and pass its checks on every platform. |
| Archives | `AssetStore` mounts the folder as the game does, with the installation folder as its own disc: 19 archives with Battle Tactics. The engine game page (`tools/coop/web/engine-app`) reads OPFS into the game's in-memory file system and mounts by path. | Retail folder, the same in Wasm under Node and in Chrome | Give `AssetStore` an archive source seam, so that the browser's OPFS files mount without a path and stay out of memory. | Engine change to `src/formats/hpi` |
| Pathfinding and movement | Ground moves, stop and the walk to a build site run in the match tick on real maps. | AC01 and AC02, 360 ticks, the same in Wasm | Longer runs, ships, aircraft and blocked routes. Then compare with the game. | Needs the shared mission start |
| Terrain | Real TNT plots, features, collision plots, sight masks and line-of-sight tables are prepared by `src/sim/map-runtime`. | AC01 (140 by 180 plots) and AC02 (128 by 136) | Draw them. The alpha page draws only the flat tile layer. | Rendering, below |
| Units | 272 unit types with their FBI, model and COB loaded. Mission units placed with their InitialMission scripts. A campaign start keeps only the use-only file's types (`src/ui/campaign`'s `load_unit_availability`, built alone). | AC01 34 units and 14 types, AC02 22 types, AC03 30, CORE 1 57 | The HUD's build menus | They live in a UI module |
| Economy | Mission start resources and storage, construction spending | AC02: metal and energy fall while the Solar Collector frame is built | Production from mines and solars over longer runs, factories | None |
| Combat | Weapons (193 installed) and the combat code are compiled in and run each tick. | Compiled and ticked. No fight was scripted or measured. | Script an attack and compare damage and kills | None |
| Unit scripts | The COB virtual machine runs every unit's scripts inside the tick. | Part of every digest | None beyond the above | None |
| Computer player | `bridge.cpp` seats the built-in computer player (`src/sim/ai`) with the session's AI profile and every type's build list. No brain (`src/sim/brains`) and no players' build menus, which the HUD's page reader gathers. | Metal Heck skirmish, 5400 ticks: the computer builds extractors, a wind generator, a KBot lab and Storms; the same digests natively and in Wasm | Brains, build menus | The menus need the HUD's GUI reader |
| Saves | `saves.cpp` writes and loads the game's save format (HAPIBANK) as `runtime_saveload.cpp` does; the page keeps saves in IndexedDB. A loaded match's digest is the saved match's. | Fixture and AC02: saved, loaded twice, played on, the same natively and in Wasm | Load a save the Windows game wrote and compare | A loaded match parts from the one never saved (below) |
| Rendering, sound and input | The whole game, `oa-game`, runs in Chrome from `tools/coop/web/engine-app`: its first-run window, main menu, Single Player, New Campaign, the AC01 briefing and the match, drawn by the game's own renderer through SDL's `opengles2` renderer on WebGL 2, with the game's own pointer input. | Headless Chrome 158 over the retail folder kept in OPFS: the menus followed by clicks, AC01 started, 15 units drag-selected and moved by a click, the match clock and sight advancing (`tools/coop/web/engine-app/check.py`) | Reach AC02 (the campaign menu offers only the first mission of a new campaign), keys, sound checked by ear, resizing, saves in browser storage | AC02 needs campaign progress or a way to start a mission from the command line in a window; sound was not checked |
| Two players | None in this build; the alpha's room relays orders for the JavaScript rules | `tools/coop/check_native_pair.py` runs two native engines; not run here | An in-memory turn interface in `src/app/campaign_link.cpp` | Needs the main loop split |
| Windows comparison | Not run | None | Run the game on Windows with `--mcp --mcp-clock stepped --seed 73517`. Read `state_hash` through the automation endpoint each tick and compare it with this build, once both share the mission start. | A Windows machine with the game data |

## Splitting the main loop

`Runtime::run()` in `src/app/runtime.cpp` owns the whole run. It starts the
menu and then loops until the player quits. Each turn it either waits
for an event or runs a frame and then paces the next one. The browser
gives control back after every frame, so this loop must become three
calls, with the loop's locals kept in the Runtime:

1. `begin_run()` holds what `run()` does before its `while`: releasing the
   launch window, taking pending content, the extension's start, the
   headless checks and benchmarks, the version check and the menu music.
   It returns whether the loop runs at all. The two guards declared at
   the top of `run()`, one for the crash record and one for the photo on
   the clipboard, become members cleared by `end_run()`.
2. `run_one_turn()` is the loop body. `frames` and `running` become
   members. It runs once a call and returns false when the loop would
   end. It must never block. In the browser, `SDL_WaitEvent` and
   `SDL_WaitEventTimeout` in `run()` and the idle wait in
   `Runtime::pace_next_frame` (`src/app/runtime_frame_stats.cpp`) turn
   into "no frame this turn", because the browser already waits for the
   next animation frame. `SDL_DelayPrecise` in the same function goes
   away, since the browser paces frames. The background handoff wait for
   mod packages and the log maintenance stay as they are.
3. `end_run()` holds what follows the loop: the inactive-loop check, the
   video capture, the extension's shutdown, the preferences, releasing
   the pointer and the exit status.

Natively, `run()` becomes `begin_run()`, then `while (run_one_turn()) {}`,
then `end_run()`, with the same calls in the same order. Under Emscripten,
`main` returns after `begin_run()`, and `emscripten_set_main_loop_arg` or
SDL3's main callbacks (`SDL_AppIterate`) call `run_one_turn()`.

Other blocking work needs its own change:

- `SDL_Delay` polling loops in `game_directory_dialog.cpp` and
  `runtime_library.cpp` wait on native file dialogs. The browser has a
  file input and the origin-private file system instead.
- `long_work.cpp`, `photo_writer.cpp`, `setup_before_game.cpp` and
  `runtime_engine_settings.cpp` start threads. The music in
  `src/audio/src/sdl_music.cpp` and the folder checks in
  `src/platform/src/dataless.cpp` do too. They need Emscripten's
  pthreads with cross-origin isolation, or an inline path.
- Every self-check that sleeps with `SDL_Delay` is native only. It need
  not run in the browser.

The split is now in `src/app/runtime.cpp`, as above, with
`oa::platform::end_loop_turn` between turns (`app_loop.hpp`). The browser
build (`tools/coop/web/engine-app`) waits there for the page's next frame with its
stack kept (JavaScript promise integration), so `main()` keeps its shape;
the threads are WebAssembly threads under cross-origin isolation, and the
native folder and file dialogs are left out (`OA_NATIVE_FOLDER_DIALOG=OFF`).
