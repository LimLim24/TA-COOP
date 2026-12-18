# TA-COOP

Play **Total Annihilation** in your web browser, using the game files from
your own copy of the game.

TA-COOP runs the real game engine inside the browser: the game's own
menus, skirmish, campaigns, controls, graphics and sound, full screen. A
small host program reads your installed Total Annihilation and serves the
game to the browser. The engine is
[Open Annihilation](#thank-you-open-annihilation); TA-COOP is built on it
with thanks.

No game files are included. You need your own copy of Total Annihilation
with the 3.1 update, such as the GOG edition.

## Where it is at

- **Single player:** the main menu, skirmish against computer players and
  the campaigns your copy holds.
- **Multiplayer:** everyone plays from one computer, the server, each in
  their own browser. One hosts a game from the page and the others join
  it, in the game's own battle room. Up to ten can connect.
- **Removed:** an earlier hand-made copy of the game that redrew the
  battlefield in the page. The engine itself replaced it.

## Start the server on Windows

The server is the computer that has your Total Annihilation folder. It
needs Windows, and [Tailscale](https://tailscale.com/) if other computers
are to reach it.

1. Get **TA-COOP-Browser-Battles.exe** from the
   [latest release](https://github.com/LimLim24/TA-COOP/releases/latest).
2. Double-click it. Windows may warn that it is unsigned: choose **More
   info**, then **Run anyway**.
3. Choose your Total Annihilation folder. It is remembered for next time,
   and the window is then drawn with your game's own menu art.
4. Press **Start the server**. On first use the window shows Tailscale's
   approval page.
5. The window shows a **link** and a **password**. Give both to the people
   you are playing with, and only to them: with these they can download
   your game files. The password is new each time the server starts.

Leave the window open while anyone plays. **Stop the server** ends it.
Without Tailscale the game still plays on the server itself.

## Play

You need Chrome or Edge 137 or newer. Firefox and Safari cannot run it yet.

1. Open the link and type the password. On the server itself, press **Play
   on this computer** in the window instead.
2. The first time, the browser copies the game files, which takes about a
   minute. Later starts reuse that copy.
3. Type your name, then choose:
   - **Play alone** for the game's own menu: skirmish and the campaigns.
   - **Host a multiplayer game** to open a battle room.
   - **Join …'s game** once someone is hosting.
4. In the battle room each player ticks **Go**, and the host presses
   **Start Game**.
5. Click in the game for full screen. F11 leaves full screen and returns.

## Updates

The TA-COOP window shows its version at the bottom right. When a newer
release is on GitHub it becomes **Update to …**: click it and the window
downloads the new EXE, checks it against GitHub's checksum, puts it in the
old one's place and restarts. It only looks at this repository's releases.

## Known limits

- Two-player play has been checked with two browsers on one Linux machine:
  signing in, hosting, joining, starting a match, orders and chat. It has
  not been checked over
  Tailscale between two computers, or on Windows.
- The Windows package is checked on Windows only as far as opening and
  closing its window. The game itself is checked in Chrome on Linux.
- Only Chrome and Edge 137 or newer can run it.

## For developers

The host window and the engine's browser build are in
[tools/coop/web](tools/coop/web/README.md). The game page, its build and
its checks are in [tools/coop/web/engine-app](tools/coop/web/engine-app/README.md).

Build the game for the browser, then the Windows package, on Linux. The
first build of the game takes about two hours on two cores.

```sh
bash tools/coop/web/engine-app/build.sh
python tools/coop/web/package_room.py
makensis -DPAYLOAD=<unzipped package> -DOUTPUT=TA-COOP-Browser-Battles.exe tools/coop/web/battle_room.nsi
```

Run the checks:

```sh
python -m unittest discover -s tools/coop
python -m unittest discover -s tools/coop/web
python tools/coop/web/engine-app/check.py --game-dir "/path/to/Total Annihilation" --profile /tmp/oa-profile
```

Never commit game files or anything taken from them.

## Thank you, Open Annihilation

TA-COOP exists because of
[Open Annihilation](https://github.com/open-annihilation/open-annihilation),
the open-source engine by Steve Gray and its contributors that plays Total
Annihilation on modern computers. Everything you see once the game starts
is their work: the simulation, the renderer, the menus, the controls, the
sound, the campaigns and the network play. TA-COOP adds only the pieces
around it: the build of that engine for the browser, the server and its
sign-in, and the link that carries the engine's own network play between
browsers.

Thank you to everyone who built it. If you enjoy this, the engine's own
project is the one to star, follow and support. Its overview, with the
native game, mods, network play and recordings, is kept here in
[docs/open-annihilation.md](docs/open-annihilation.md), and its
contributors are listed in [CONTRIBUTORS.md](CONTRIBUTORS.md).

## Licence

TA-COOP is free software under the [GNU General Public Licence, version 3](LICENSE).
See [COPYRIGHT](COPYRIGHT) for the authors.

TA-COOP is an independent project. It is not affiliated with or endorsed by
the owners of Total Annihilation. Total Annihilation, including its name,
game data and other content, is the copyright and trademark of its owners.
