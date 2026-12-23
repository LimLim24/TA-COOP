# The game in the browser

This folder builds the game itself, the `oa-game` program with its own
renderer, screens, menus and input, for WebAssembly, and starts it in a page
over the player's own Total Annihilation folder.

| File | What it is |
|---|---|
| `build.sh` | Builds the game with Emscripten 4.0.0 and SDL 3.4.16 into `build-web/engine-app/site`. |
| `index.html`, `app.js` | The page: it checks the browser, asks for the game folder once, keeps its archives and music in the browser's private storage (OPFS) and starts the game full-window over them, with a progress bar and a spinner while it loads. |
| `serve.py` | Serves the page on 127.0.0.1 with the isolation headers the game's threads need; with `--game-dir` it also offers that folder to the page, which keeps it without asking. The TA-COOP room starts it this way (`serve.start`). |
| `check.py` | Plays the page in headless Chrome over a game folder: the menu, keys, sound and, on request, a skirmish and the first ARM mission, with the game's own timings, a screenshot of each stage and the page's peak memory. |
| `../test_engine_app.py` | Tests `serve.py` with a fixture folder; needs no game data. |

```sh
bash tools/coop/web/engine-app/build.sh
python3 tools/coop/web/engine-app/serve.py        # then open http://127.0.0.1:8790/
python3 tools/coop/web/engine-app/serve.py --game-dir "/path/to/Total Annihilation"
python3 tools/coop/web/engine-app/check.py --game-dir "/path/to/Total Annihilation" \
    --chromium /usr/bin/google-chrome --profile /tmp/oa-profile --shots /tmp/oa-shots \
    [--skirmish] [--campaign]
```

## Playing

The page needs **Chrome or Edge 137 or newer** on a computer: the game's loop
waits through JavaScript promise integration (JSPI), which Firefox and Safari
do not have yet. The page says so, and stops, in any other browser.

The first visit asks for the Total Annihilation folder (or, from the room,
takes it from the room) and copies its archives and music into the browser,
about 13 s for the retail game with both expansions; later visits go
straight to Play. Play starts the game full-screen with the keyboard locked,
so Escape, Ctrl+number and Alt+number reach the game (hold Escape to leave
full screen); untick the box to play in the window. The game's own settings,
saves and campaign progress are kept in the browser too, so the first-run
window shows once and a campaign goes on at the next visit. "Use a different
folder" asks for another one; the kept archives go once one is picked, and Back
leaves them.

The keys are the game's: its menus' hotkeys (S for SINGLE), Ctrl+number to
make a group and Alt+number to select it, Enter for a chat line, F2 for the
game menu and Escape to go back or clear the selection. The mouse wheel
zooms.

## How the game runs in the page

- **The loop.** `Runtime::run()` is `begin_run()`, then `run_one_turn()`
  until it returns false, then `end_run()`. After each turn the browser
  build waits for the page's next animation frame
  (`oa::platform::end_loop_turn`), and its waits for events take only what
  is already queued. The wait suspends the program with its stack through
  JavaScript promise integration (`-sJSPI`), so `main()`, the archives and
  the runtime stay where they are, and the loops that still wait inside a
  turn (the loading screen, the progress of long work) give the page its
  turn at each `SDL_Delay`. Chrome 137 and later have it; Firefox and
  Safari do not yet.
- **Threads.** The game's threads are WebAssembly threads from a pool of 16
  started with the page. They need shared memory, which the browser gives
  only to a page served with `Cross-Origin-Opener-Policy: same-origin` and
  `Cross-Origin-Embedder-Policy: require-corp`, as `serve.py` does.
- **Exceptions.** WebAssembly's own exceptions (`-fwasm-exceptions`), which
  the turn's wait can suspend through.
- **Drawing.** SDL's `opengles2` renderer over WebGL 2, the standard tier's
  renderer walk taking it first. Where there is no WebGL the walk ends at
  SDL's software renderer.
- **Speed.** The page draws and simulates on one thread, so what that thread
  does each frame sets the frame rate, whatever the graphics card. The HD
  minimap is painted again only when a tick, the camera or the pointer
  changes it, and its fog five times a second; the larger HUD art only where
  the HUD's drawing changed. The units' geometry is shared among up to 6 threads. The code is
  built with WebAssembly's vector instructions. `--bench`
  ([docs/command-line.md](../../../../docs/command-line.md#--bench)) times a
  battle.
- **Effects.** The graphics card adds the light of explosions itself. Heat
  distortion is not drawn in the page, whatever its setting: it needs the
  battlefield read back from the card, which in a browser holds the page's
  thread until the browser's graphics process has caught up.
- **Smooth edges.** Settings › Graphics offers Off, MSAA and FXAA in the page
  in place of Enhanced anti-aliasing, which draws the battlefield several
  times larger. While the battlefield is drawn, the window's framebuffer is
  stood in for by one of the page's own (`src/app/smooth_edges_browser.cpp`):
  4x multisampled for MSAA, which smooths the outlines of units and
  buildings, or a plain one for FXAA, a pass that also smooths the art's own
  edges. The HUD is drawn after it. Zoomed out past the game's own scale
  neither is used: the picture there is drawn at twice the size already. A
  pixel of background can show where two faces of a unit meet with MSAA.
- **Files.** The archives are read where the browser keeps them. Each
  appears in the game's file system under `/game` as a file whose reads go
  to a worker holding the kept file open: the game reads on the page's own
  thread, which cannot wait for a promise, so the page asks the worker
  through shared memory and spins until it answers, which takes about
  0.15 ms per read (24 000 reads, 59 MB, 3.7 s in all from the page's start
  to a skirmish). Only what the game reads is ever in memory. The game's
  home folder (`/home/web_user`: settings, saves, progress) lives in memory
  and is written back to the browser's storage every 5 s, all but its logs
  and lock; it is restored before the game starts. The files that travel
  with the game (fonts, registries, licences) are packed into
  `open-annihilation.data` at `/`, where `SDL_GetBasePath()` names them.
- **Sound.** SDL's Emscripten audio (a ScriptProcessorNode) makes its audio
  context when the game opens its sound device, after the Play press, so
  the context starts running; a press later resumes it if a browser held
  it back.
- **Loading.** A worker paints a spinner over the game whenever the game
  has not given the page a frame for over a second, so a long load never
  looks like a hang; the worker's canvas turns while the page's own thread
  is busy.
- **Build options.** No self-checks, no screen reader bridge, no
  Boneyards, no process spawning, no system folder dialog and no self
  update. Classic is not packed (a cross build packs it only with a host
  `oa-tool`). HarfBuzz is left out, so Bengali and Devanagari are not
  offered. FreeType is the Ubuntu 24.04 source of 2.13.2, pinned by its
  SHA-256: FreeType's own release host is not on GitHub.

## What ran

On one Linux container with 2 cores and no GPU, in headless Chrome 158,
whose WebGL 2 is ANGLE on Mesa's llvmpipe (a software rasteriser), over the
retail folder with both expansions (19 archives and 18 music tracks, 926 MB,
kept in the profile's OPFS):

- The first-run window, Skip, the main menu; S and Escape in the menus; a
  skirmish from the game's own skirmish setup (slots, Select Map, Start) on
  Canal Crossing and Checker Ponds: a lab, energy storage and Kbots built,
  Ctrl+1 and Alt+1, Enter and a chat line typed, F2's game menu, the wheel's
  zoom, Exit to Menu. No battle was met in the skirmishes: in 25 and 7
  minutes the units found no computer player's units on either map.
- The ARM campaign from New Campaign: AC01 won (9 kills, the VICTORY
  screen), then AC02 started from that screen's mission list.
- Sound: the audio context runs and every callback of SDL's node carried
  sound (65 of 65 in 3 s).
- Measured with `check.py`, the page's processes' summed proportional set
  size at its peak, and the game's own timings:

  | | PR #30's page (archives in memory) | This page (archives read in place) |
  |---|---|---|
  | Peak memory, menus and AC01 | 1806 MB | 912 MB |
  | Peak memory, at the main menu | 1623 MB | 675 MB |
  | Play to the game's start (`main`) | about 5 s (reading 926 MB) | 1.6 s |
  | AC01's Start to its world | 3.4 s | 3.3 s |
  | A skirmish's Start to its world | | 8.2 s |

  The 90 s that PR #30 saw for AC01 did not come back on this machine with
  either page; that build shared two cores with other builds.

Not run: Windows, macOS, a machine with a graphics card, Edge, the
full-screen keyboard lock (headless Chrome has no full screen), sound by ear,
and a skirmish battle.
