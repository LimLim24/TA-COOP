# TA-COOP

Play **Total Annihilation** in your web browser, on your own or with a
friend, using the game files from your own copy of the game.

TA-COOP is a small Windows host program and a browser game. The host reads
your installed Total Annihilation, and each player's browser plays it: the
real units, maps, menus, music and sounds, running on the game engine's own
rules. Your friend only needs a browser.

No game files are included. You need your own copy of Total Annihilation
with the 3.1 update, such as the GOG edition.

## What you can play

- **Single player:** skirmish against up to nine computer players, or any
  campaign your copy holds: Arm, Core, Core Contingency, Battle Tactics and
  Krogoth Encounter. Missions have their briefings and narration, their own
  goals and their own unit limits. You can save and load.
- **Two players:** campaign co-op on one shared army, allied skirmish with
  a base each, or deathmatch against each other. Both browsers stay in step
  and pause if they ever disagree.
- **The original game's feel:** the main menu, the in-game side bar and
  resource bars, the build menus and unit pictures are all drawn from your
  own copy. The units are the real 3D models, animated by their own
  scripts. The battlefield has its trees, rocks, metal patches, shots,
  explosions, wrecks and unit sounds. Your own soundtrack plays, with calm
  and battle music.
- **The original controls:** left click selects and orders, Shift queues,
  Ctrl and a number makes a group, and the original hotkeys work (M move,
  A attack, P patrol, G guard, S stop, and more). Chat with Enter, and
  change the game speed with `=` and `-`.

## Start playing on Windows

You need Windows, your Total Annihilation folder, and Chrome or Edge.

1. Get **TA-COOP-Browser-Battles.exe**. There is no published release yet:
   build it as described under [For developers](#for-developers), or use a
   copy someone has built for you.
2. Double-click it. Windows may warn that it is unsigned: choose **More
   info**, then **Run anyway**.
3. In the TA-COOP window, choose your Total Annihilation folder. It is
   remembered for next time.
4. Choose **Single player** and press **Play**. Your browser opens, already
   signed in.
5. The first time, press **Prepare this computer** and wait while your
   browser keeps a copy of the game files (about 850 MB). Later visits reuse
   that copy.
6. Use **Menu**, then **Single**, then **Campaign** or **Skirmish**.

Leave the TA-COOP window open while you play. **End room** stops the game.

## Play with a friend

Only the host's computer needs [Tailscale](https://tailscale.com/), which
makes a private link to the room over the internet.

1. On the host's computer, choose **Host online** in the TA-COOP window.
   On first use the window shows Tailscale's approval page.
2. The window shows a guest link, a room password and your own private
   link. Send your friend the guest link and the password separately.
3. Your friend opens the link in Chrome or Edge, enters a name and the
   password, and prepares their computer. Anyone with both can download
   the game files, so share them only with the person you are playing with.
4. When both seats show ready, the host chooses **Multi**, then
   **Co-op**, **Allied** or **Deathmatch**, and starts.

To try two-player play on one computer, choose **Local two-player preview**
and open the room in two browser profiles.

## The original engine in your browser (experimental)

A separate page runs the game engine itself in the browser, with its own
screens, menus and controls. It needs Chrome or Edge 137 or newer. See
[tools/coop/web/engine-app](tools/coop/web/engine-app/README.md).

## Known limits

- It has been tested on Windows only by automated checks with made-up game
  files. Testing on a real PC with the real game is still to do.
- The computer player is passive: it builds a base but rarely attacks.
- A few orders are not in the browser yet: load and unload, cloak, on and
  off, and area orders.
- A loaded save can play on slightly differently from a game that was never
  saved.
- Some mission maps cannot start as a skirmish. The game says so and offers
  another map or the simplified rules.
- Only Chrome and Edge have been tested. Firefox and Safari are untested.

## For developers

Everything for the browser game is in [tools/coop/web](tools/coop/web/README.md):
the room server, the browser page, the WebAssembly reader, the engine's
simulation bridge and the checks. Its README describes how each part works,
the controls in full, and how to build and test.

Build the reader and the Windows package on Linux:

```sh
python -m pip install ziglang==0.14.1
bash tools/coop/web/build.sh --native
python tools/coop/web/package_room.py
makensis -DPAYLOAD=<unzipped package> -DOUTPUT=TA-COOP-Browser-Battles.exe tools/coop/web/battle_room.nsi
```

Run the main checks:

```sh
python -m unittest discover -s tools/coop
python -m unittest discover -s tools/coop/web
node tools/coop/web/check_battle.cjs
python tools/coop/web/check_browser.py
```

The engine's simulation in the browser is built from
[tools/coop/web/engine](tools/coop/web/engine/README.md). Never commit game
files or anything taken from them.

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
