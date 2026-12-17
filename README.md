# TA-COOP

Play **Total Annihilation** in your web browser, using the game files from
your own copy of the game.

TA-COOP runs the real game engine inside the browser: the game's own
menus, skirmish, campaigns, controls, graphics and sound, full screen. A
small host program reads your installed Total Annihilation and serves the
game to the browser.

No game files are included. You need your own copy of Total Annihilation
with the 3.1 update, such as the GOG edition.

## Where it is at

- **Single player:** the main menu, skirmish against computer players and
  the campaigns your copy holds.
- **Two players:** the host sends a friend a link, and both land in the
  game's own battle room, each in their own browser. Up to ten can join.
  The engine's network play is carried between the browsers through the
  host's computer.
- **Removed:** an earlier hand-made copy of the game that redrew the
  battlefield in the page. The engine itself replaced it.

## Start playing on Windows

You need Windows, your Total Annihilation folder, and Chrome or Edge 137 or
newer. Firefox and Safari cannot run it yet.

1. Get **TA-COOP-Browser-Battles.exe** from the
   [latest release](https://github.com/LimLim24/TA-COOP/releases/latest).
2. Double-click it. Windows may warn that it is unsigned: choose **More
   info**, then **Run anyway**.
3. In the TA-COOP window, choose your Total Annihilation folder. It is
   remembered for next time.
4. Press **Play**. The game opens in your browser.
5. The first time, the browser keeps a copy of your game files, which takes
   about a minute. Later starts reuse that copy.
6. Click in the game for full screen. F11 leaves full screen and returns.

Leave the TA-COOP window open while you play. **End room** stops the game.

## Updates

The TA-COOP window shows its version at the bottom right. When a newer
release is on GitHub it becomes **Update to …**: click it and the window
downloads the new EXE, checks it against GitHub's checksum, puts it in the
old one's place and restarts. It only looks at this repository's releases.

## Play with a friend

Only the host's computer needs [Tailscale](https://tailscale.com/), which
makes a private link to it over the internet.

1. In the TA-COOP window, choose **Host a friend** and press **Open room**.
   On first use the window shows Tailscale's approval page.
2. The window shows a link for your friend. Send it only to them: anyone
   with the link can join and can download your game files.
3. Your friend opens the link in Chrome or Edge 137 or newer, types a name
   and presses **Play**. Their browser copies the game files first.
4. You press **Play** in the tab the window opened for you.
5. You both arrive in the battle room. Each ticks **Go**, and the host
   presses **Start Game**.

## Known limits

- Two-player play has been checked with two browsers on one Linux machine:
  joining, starting a match, orders and chat. It has not been checked over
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

## Built on Open Annihilation

TA-COOP is built on [Open Annihilation](https://github.com/open-annihilation/open-annihilation),
an open-source engine that plays Total Annihilation on modern computers.
Its own overview, with the native game, mods, network play and recordings,
is in [docs/open-annihilation.md](docs/open-annihilation.md).

## Licence

TA-COOP is free software under the [GNU General Public Licence, version 3](LICENSE).
See [COPYRIGHT](COPYRIGHT) for the authors.

TA-COOP is an independent project. It is not affiliated with or endorsed by
the owners of Total Annihilation. Total Annihilation, including its name,
game data and other content, is the copyright and trademark of its owners.
