# The game in the browser

This folder builds the game itself, the `oa-game` program with its own
renderer, screens, menus and input, for WebAssembly, and starts it in a page
over the player's own Total Annihilation folder. It is the next step after
[the engine's simulation in WebAssembly](../engine/README.md), whose tracker
says what works and what does not. The alpha page in `tools/coop/web/public`
is unchanged.

| File | What it is |
|---|---|
| `build.sh` | Builds the game with Emscripten 4.0.0 and SDL 3.4.16 into `build-web/engine-app/site`. |
| `index.html`, `app.js` | The page: the player chooses their game folder once; its archives and music are kept in the browser's private storage (OPFS), read into the game's file system and the game is started with `--game-dir /game`. |
| `serve.py` | Serves the page on 127.0.0.1 with the isolation headers the game's threads need. |
| `check.py` | Plays the page in headless Chrome over a game folder and saves a screenshot of each stage. |

```sh
bash tools/coop/web/engine-app/build.sh
python3 tools/coop/web/engine-app/serve.py        # then open http://127.0.0.1:8790/
python3 tools/coop/web/engine-app/check.py --game-dir "/path/to/Total Annihilation" \
    --chromium /usr/bin/google-chrome --profile /tmp/oa-profile --shots /tmp/oa-shots
```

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
- **Threads.** The game's threads are WebAssembly threads from a pool of 12
  started with the page. They need shared memory, which the browser gives
  only to a page served with `Cross-Origin-Opener-Policy: same-origin` and
  `Cross-Origin-Embedder-Policy: require-corp`, as `serve.py` does.
- **Exceptions.** WebAssembly's own exceptions (`-fwasm-exceptions`), which
  the turn's wait can suspend through.
- **Drawing.** SDL's `opengles2` renderer over WebGL 2, the standard tier's
  renderer walk taking it first. Where there is no WebGL the walk ends at
  SDL's software renderer.
- **Files.** The archives are read into memory, into the game's in-memory
  file system, so a page needs as much memory as the archives take (about
  850 MB for the retail game with both expansions). The files that travel
  with the game (fonts, registries, licences) are packed into
  `open-annihilation.data` at `/`, where `SDL_GetBasePath()` names them.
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
kept in the profile's OPFS): the first-run window, then Skip, the main
menu, SINGLE, New Campaign, Start, the AC01 briefing and Start drew and
answered pointer clicks; the AC01 match opened about 90 s after its Start;
a drag selected 15 units and a click sent them, and 5 to 15 s later they had
moved and the sight had followed them. The first build of the game took
about three hours on that machine while other builds shared it.

Not run: AC02 (a new campaign offers only its first mission), sound by ear,
keys, other browsers, and a machine with a graphics card.
