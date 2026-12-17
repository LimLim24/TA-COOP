# TA-COOP in the browser

The original engine, built for WebAssembly, served to the browser by a small
host program. There is no second implementation of the game here: the page
runs the engine itself.

| Part                               | What it does                                                                                                                                                                                                                                                             |
| ---------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| [engine-app](engine-app/README.md) | The game page, the engine's browser build (`build.sh`), the server that gives the page its isolation headers and the player's game folder (`serve.py`), the relay between the pages of one game (`page_network.py`), and the check that plays it in Chrome (`check.py`). |
| `room.py`                          | Starts `engine-app/serve.py` over the folder the host chose.                                                                                                                                                                                                             |
| `room_window.py`                   | The host's window: choose the folder, Play, End room. Run it alone for a preview of each screen: `python room_window.py [setup\|opening\|open\|solo]`.                                                                                                                   |
| `package_room.py`                  | The Windows ZIP: the window, the game's build and a portable Python. No game data.                                                                                                                                                                                       |
| `battle_room.nsi`                  | Wraps the ZIP's files into the single EXE.                                                                                                                                                                                                                               |
| `check_windows.py`                 | On Windows, starts the package from its script and from the EXE and checks the window opens and closes cleanly.                                                                                                                                                          |

## Build and package

```sh
bash tools/coop/web/engine-app/build.sh
python tools/coop/web/package_room.py
makensis -DPAYLOAD=/absolute/folder -DOUTPUT=/absolute/TA-COOP-Browser-Battles.exe tools/coop/web/battle_room.nsi
```

Extract TA-COOP-Browser-Battles.zip to a fresh folder for `PAYLOAD`. The
Windows browser room workflow builds both without the game (its build takes
longer than the job may) and starts them on a Windows runner.

## Releases and updates

`VERSION` holds the version, `vMAJOR.MINOR.PATCH`. Changing it on main runs
the Browser game release workflow, which builds the game for the browser
from nothing, packages the ZIP and the EXE with that version inside
(`version.txt`) and publishes them as a GitHub release. The window
(`room_window.py`) asks GitHub for the newest stable release at its start
and offers a newer one: `tools/coop/updates.py` downloads the EXE, checks
its size and SHA-256 against the release's, and puts it in the running
EXE's place, which `battle_room.nsi` tells the window through
`TA_COOP_EXE`. Started from the extracted ZIP, the window opens the
release's page instead.

## Checks

```sh
python -m unittest discover -s tools/coop/web
python tools/coop/web/engine-app/check.py --game-dir "/path/to/Total Annihilation" --profile /tmp/oa-profile
```

## Two players

The engine plays network games natively over sockets, which a page does
not have. The browser build swaps the socket calls of
`src/netgame/socket/socket_host.cpp` for `web_sockets.cpp`, which hands
them to the page (`window.oaNet` in `engine-app/app.js`); the page carries
them over one WebSocket to `engine-app/page_network.py`, which `serve.py`
answers at `/net`. The relay is a private network of the pages in one game,
10.77.0.0/24, with the host's page at 10.77.0.1: datagrams (broadcast for
the game search), listening, connections. Nothing else is reachable on it.

`room.py`'s "online" mode makes two secret links, host and guest
(`serve.Access`): `/?k=SECRET` keeps the secret as a cookie, and without it
nothing is served. A Tailscale Funnel carries guests to the server, which
still listens on this computer alone. The page starts the host's game with
`--host` and a guest's with `--join 10.77.0.1`.

Never commit game files or anything taken from them.
