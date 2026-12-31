# TA-COOP in the browser

The original engine, built for WebAssembly, served to the browser by a small
host program. There is no second implementation of the game here: the page
runs the engine itself.

| Part                               | What it does                                                                                                                                                                                                                                                                                                                                                                                                 |
| ---------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| [engine-app](engine-app/README.md) | The game page, the engine's browser build (`build.sh`), the server that gives the page its isolation headers and the player's game folder (`serve.py`), the relay between the pages of one game (`page_network.py`), and the check that plays it in Chrome (`check.py`).                                                                                                                                     |
| `room.py`                          | Starts `engine-app/serve.py` over the folder the host chose.                                                                                                                                                                                                                                                                                                                                                 |
| `room_window.py`                   | The host's window: choose the folder, start the server, hand out the link and the password. Run it alone for a preview of each screen: `python room_window.py [setup\|starting\|running]`.                                                                                                                                                                                                                   |
| `open_game.py`                    | Opens the game on the host's computer in Chrome or Edge, whichever browser is the default there: other browsers do not play it. |
| `game_look.py`                     | Draws that window, and the game's page in the browser, with the menu art of the chosen game folder: logo, boxes, pipes, buttons and lettering, read from the player's own archives each time. The page gets it from the server as pictures (`look/…`), only once it has signed in; the sign-in page is drawn without it. A folder without that art leaves both plain. No art is kept here or in the package. |
| `large_art.py`, `large-art/`       | The larger pictures the game draws its menus from (the engine's "A larger frame"): PNG files made from the game's own menu art, named by the art's key, and `scale.txt`. `large_art.py` packs them into the one archive the server gives the game.                                                                                                                                                           |
| `package_room.py`                  | The Windows ZIP: the window, the game's build, a portable Python and the archive of larger menu pictures. No other game data.                                                                                                                                                                                                                                                                                |
| `battle_room.nsi`                  | Wraps the ZIP's files into the single EXE.                                                                                                                                                                                                                                                                                                                                                                   |
| `check_windows.py`                 | On Windows, starts the package from its script and from the EXE and checks the window opens and closes cleanly.                                                                                                                                                                                                                                                                                              |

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

## The Hard computer player

A computer set to Hard is played by Warlord (`brains/warlord`), not the
game's built-in player, unless a brain was chosen for that seat or made the
default. The room gives the page the brain's two files (`/brain/…`), the
page puts them in the game's own `Brains/warlord` folder before the game
starts, and the game seats it (`with_hard_brain`). Easy and Medium are the
built-in player as before.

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
10.77.0.0/24: datagrams (broadcast for
the game search), listening, connections. Nothing else is reachable on it.

`room.py` starts the server with a password (`serve.Access`): a browser
sees only the sign-in page until it has typed it, wrong guesses are
limited, and a session is kept in a cookie. This computer's own browser is
signed in by a key in its address, good at 127.0.0.1 alone. A Tailscale
Funnel carries the others to the server, which still listens on this
computer alone; without Tailscale it serves this computer only. The
password is new each time the server starts, made from the operating
system's own source of chance (`secrets`), so one given out before stops
working when the server stops.

On the page, Play alone starts the game at its menu. Host a multiplayer
game starts it with `--host` and tells the relay the host's name; the other
pages ask `/hosts.json` and offer Join, which starts the game with `--join`
and the host's address on the pages' network.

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
10.77.0.0/24: datagrams (broadcast for
the game search), listening, connections. Nothing else is reachable on it.

`room.py`'s "online" mode makes two secret links, host and guest
(`serve.Access`): `/?k=SECRET` keeps the secret as a cookie, and without it
nothing is served. A Tailscale Funnel carries guests to the server, which
still listens on this computer alone. The page starts the host's game with
`--host` and a guest's with `--join 10.77.0.1`.

Never commit game files or anything taken from them.
