# TA-COOP browser campaign • Fable handoff

Two brothers want to open a private URL, sign in, pick a campaign together and
play with independent controls. Each desktop browser downloads the files it
needs and runs the game on its own CPU and GPU. The Tohyee machine should host
a separate service for distribution, sessions, orders and eventually saves.
Keep Tohyee ERP accounts, databases, ports and deployments independent.
There is no video stream or remote desktop in this design.

## What runs today

This branch builds on **native-campaign** at `aff8e586` (PR #6). Its Windows
client remains the playable path. The browser prototype stops at **a map's
minimap read from local files**. It has two seats, private codes, presence, a
manifest and resumable downloads. A dedicated worker mounts the verified local
archives in the order the engine mounts a game folder's, lists the maps they
hold, and for the chosen map reads its description, the minimap its map file
stores and the game's palette, and the page draws the minimap. The reading is
the engine's own C++ compiled to WebAssembly: its archive reader, both
decoders and its map and description parsers. It does not render terrain,
simulate a mission or send orders yet. No service has been deployed to the
Tohyee machine.

First target desktop Chromium. Each person should use their own trusted
browser profile. Everyone with a valid code and network access can download
every archive in the configured folder. Use only files you are authorised
to provide to both players. Never commit game files, keys or player saves.

## Reproduce

From the repo root on Linux with Python 3.12, Bash, sed and a C++ build host,
run the following. The build helper obtains the repository's pinned zlib
source if absent. Only the build machine needs Zig.

```sh
python -m pip install ziglang==0.14.1
bash tools/coop/web/build.sh
python tools/coop/web/server.py --init --keys ../ta-private-keys.json
python tools/coop/web/server.py --keys ../ta-private-keys.json --data /path/to/private-archives
```

On Windows with a prebuilt reader, use Python 3.12 and specify the module
with `--wasm`. The server itself uses only the Python standard library.
The archive directory must contain unpacked TA v1 HPI, CCX, GP3 or UFO
archives at its top level. Use a dedicated read-only folder. Restart the
server after changing files. A single valid archive works for this test.

The init command prints the two random player codes once and saves only
hashes. Give each person their own code privately. Store the keys file
outside the repo, protect its permissions and rotate both codes by
initialising a new file and restarting. Each new login replaces that seat's
session. Sessions expire after eight hours or a restart.

Open **http://127.0.0.1:8085** on the server for local testing. Sign in,
press **Prepare this computer**, then choose a map: its minimap is drawn from
this browser's files. Reload and run the check again.
The second check should fetch no archive chunks. Local files persist after
logout. Use **Clear local files** before signing out on a shared device.
Browser storage can be evicted. A different origin or profile gets a new cache.

### Private access from both PCs

Keep the service on loopback. Inspect `tailscale serve status` first.
Choose an unused HTTPS port on the tailnet. For example, on a machine where
8443 is free, an operator can run this in a separate terminal.

```sh
tailscale serve --https=8443 http://127.0.0.1:8085
```

Start the Python service with the exact HTTPS origin printed by Serve,
including any nonstandard port, with no trailing slash. For example, add
`--origin https://machine.example.ts.net:8443` to the server command above.
The proxy must preserve the original Host header. Allow only the two intended
players to reach this port in the tailnet policy. Test sign-in and logout
through the real proxy before making any game files available. Use a test
archive first. Avoid Funnel, public port forwarding and changes to existing
ERP routes. Stop the foreground Serve process and Python to roll back.
See [Tailscale Serve](https://tailscale.com/docs/reference/tailscale-cli/serve).

## Engineering map

| Area | Starting point | Contract |
|---|---|---|
| Distribution | `server.py` | Exact static allowlist. Login, logout and ready are same-origin JSON POSTs. State, manifest, reader and chunk GETs require a session. A chunk request carries only a SHA-256 digest. |
| Local storage | `public/worker.js` | Origin-private file system (OPFS), keyed by normalised filename hash. Recheck each 4 MiB block with Web Crypto. Fetch and verify changed blocks only. The worker keeps every verified file open for the reader until the page ends it. |
| Mounts | `reader/mounts.hpp` | A folder's archives in the engine's order: the revision archive, `*.CCX`, `*.UFO`, then ten `*.HPI`, each group as Windows lists a folder. A path resolves in the first mount holding it. Reads are ranges of a file, never a whole archive. No file system and no threads, so the same code runs in the worker and natively. |
| Map picture | `reader/map_picture.hpp` | One map's description (at most 1 MiB), the minimap its map file stores and the palette. Of the map file only the header and the minimap are read. The minimap is shown as stored, with the unused margin the engine's previews crop. |
| C++ boundary | `reader/wasm.cpp`, `public/reader.js`, `build.sh` | The module's calls and the only JavaScript that makes them. An ArchiveSource reads synchronously from the worker's local handle. The build compiles the engine's sources unchanged. The module has no unwinder: a C++ throw stops it, reader.js lets that surface as a WebAssembly.RuntimeError, and the worker reports it and makes a new module on the next check. `single/` stands in for the engine's lock in this build only. |
| UI | `public/app.js` | Sign-in, presence, the map list and the minimap. A verified seat reports the manifest version. That flag is client-provided and cannot authorise gameplay or prove an honest simulation. |
| Native reference | `src/app/campaign_link.cpp`, `tools/coop/native.py`, `tools/coop/check_native_pair.py` | Same seed, shared army, host orders before guest orders, one barrier every four ticks. Selection and camera stay local. |

## Fable's next PRs, in order

1. **Read a real map locally.** Done for a made-up folder; see the
   regression check. Still open: run `check_reader.py` and `check_browser.py`
   on the user's complete retail archives, which no build machine has had.
   Then crop the minimap to the map's playable part as the engine's map
   previews do (src/ui/map-previews), and read a map's terrain tiles in
   ranges for a first drawn view.
2. **Run a single local mission.** Evaluate Emscripten with SDL3 for the
   game target separately from this small WASI reader. Keep filesystem reads
   in the worker. Split the blocking loop in src/app/runtime.cpp into
   initialise, frame and teardown. Replace blocking event waits, native
   dialogs and desktop-only services. Prototype canvas presentation,
   mouse capture, hotkeys, resizing and audio after a user gesture.
   First gate is an ARM opening mission that accepts move, stop and build
   offline after asset preparation. Compare 360 scripted ticks against
   native and record peak memory, load time and frame time on both PCs.
3. **Join two simulations.** Replace the native in/out file transport with
   an in-memory turn interface and an authenticated same-origin WebSocket.
   Keep one private room. Host picks mission and difficulty. Both acknowledge
   engine build, archive digest, mission, seed and protocol before tick zero.
   Server owns the two seats and sequence numbers. Enforce input limits,
   unit ownership and idempotent retries. Send host then guest inputs to
   both. Pause on missing turns, hidden tabs or checksum drift. Expand the
   current sampled signature to cover resources, orders, RNG and script state.
   Pass the two-browser test with independent selections and cameras, shared
   movement, production, combat and matching outcomes. Never send video.
4. **Make sessions recoverable.** Save an agreed checkpoint and ordered
   input log outside the web root. On reconnect verify the build and data,
   restore both seats, replay to the agreed tick and compare before resuming.
   Pin a room to one release until it ends. Test server restart, network loss,
   storage eviction, wrong builds, expired sessions and a rollback.
5. **Pilot on Tohyee.** Run as a separate unprivileged service. Check the
   Tailscale route, two distinct devices and browser profiles, latency and
   impact on Plex and ERP. Start with ARM, repeat with CORE and matching
   expansions, then offer an opt-in release. Preserve the Windows launcher
   as fallback until this works end to end.

## Regression check

```sh
python -m pip install ziglang==0.14.1
python tools/coop/web/check_reader.py
```

This needs Node and no browser or game data, and runs in the campaign
workflow. It builds the module and three native programs, writes a folder of
made-up archives with the engine's archive writer, and reads it three ways:
through reader.wasm under Node with the page's own reader.js, through the
same reader built for this machine, and through the engine's AssetStore. The
mounted archives must be the same list in all three, and every file read the
same bytes. The made-up folder covers each group of the mount order, the
limit on plain archives, a file that is not an archive, paths one archive
holds over another's, stored, LZ77 and zlib files across block boundaries,
and maps that lack a description that parses, a map file or a minimap. Pass
a folder of real archives, and `--path` for each file to compare, to run the
same comparison on them.

```sh
python -m pip install playwright
python -m playwright install chromium
python tools/coop/web/check_browser.py /path/to/private-archives
python -m unittest discover -s tools/coop
```

The smoke test uses two isolated headless Chromium contexts on loopback.
It checks unauthenticated denial, both seats, local parsing, the map list
and up to three drawn minimaps against the native reader pixel for pixel
(after `build.sh --native`), warm reuse, one damaged block, cache deletion
and logout. Use `--chromium /path/to/chrome` to select an existing browser.
With the made-up folder each context mounted 13 archives and drew minimaps
identical to the native reader's. With worlds.hpi alone, before maps were
read, each context read 837 entries from 76.3 MiB, a reload transferred zero
archive bytes, and corrupting one byte caused a 4 MiB repair and reused
72.3 MiB. These results cover made-up archives and one real archive on one
host, not the retail campaign, two physical PCs or playable browser co-op.
