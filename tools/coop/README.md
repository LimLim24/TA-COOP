# Two-player campaign co-op

[Browser prototype and Fable handoff](web/README.md) • Two invitation links and a shared password. Browser alpha with simplified campaign battles, allied skirmish and deathmatch.

## Install the Windows app

Download **TA-COOP-Setup.exe** on each gaming PC and run it. Start **TA-COOP**
from the desktop or Start menu. Choose your existing game folder once if
the launcher cannot find it. It needs totala1.hpi plus your campaign archives.
**Import old ZIP** copies game archives once if you have an existing data ZIP.
Original game files remain local. The relay runs without game data.

The Windows launcher checks Steam library manifests, Windows installation
records and common GOG, Galaxy and Cavedog folders. For a custom or CD
installation, select the installed folder. The engine targets original Total
Annihilation with the 3.1 update. The launcher identifies expansion files
and warns when it cannot find rev31.gp3. Archive names alone cannot verify
that a copy is complete. Kingdoms is a separate game and is unsupported.

For co-op across editions, try **Base game only** on both clients. This
uses totala1–4.hpi, worlds.hpi and rev31.gp3 where present. The files in
use and the engine must still match. Leave the box clear to use matching
expansions and extra archives. This setting does not modify installed files.

For the [1997 demo](../../docs/open-annihilation.md#playing-the-demo), select the directory
holding its original installer on both PCs. Only the first three ARM
missions are available. Demo and retail clients cannot play together.

For native co-op, use **Host co-op** and **Join co-op**. On an optional third
PC use **Tailscale relay**. Follow the same invite and mission steps below.

On startup the app checks the latest public stable GitHub release. You can
keep playing offline. Approve an update to download and verify its installer.
Installed builds have separate directories. Remove an older version from
Windows Installed apps after testing its replacement. Your folder choice and
imported archives live separately under %LOCALAPPDATA%\TA-COOP.

## Two full game clients over Tailscale (beta)

Each PC runs its own game window, camera, selection and build menus. You share
one army, economy and objective. Use identical builds and game archives.
The launcher checks their SHA-256 hashes before joining.

1. Extract this build on both gaming PCs. Put your private **TA-Data.zip**
   beside **Play.cmd** on each PC. Connect both to Tailscale.
2. On PC one open **Host native co-op.cmd**, click **Start hosting**,
   then **Copy invite**. Use Alt+Tab to get back to the launcher.
3. Optional server hop — open **Tailscale relay.cmd** from this same build
   on the server, paste the host invite and start the relay. Use the resulting
   player two invite. The server needs no game archives or ERP access.
4. On PC two open **Join native co-op.cmd**, paste the private invite and
   click **Join**. Keep all launcher and relay windows open.
5. Both choose **Single Player → New Campaign**, the same side and
   difficulty, then start the same mission. The first game waits at tick zero.

Share invites only with a trusted player. Every four ticks the two games
compare mission and live unit information and apply orders in host then
guest order. Simultaneous commands can override each other. Network delay
and pausing can slow or hold both games. The checks sample game state and
cannot detect every difference. Use fresh missions, avoid cheats, loading
saves and dragging queued orders. Shift-click queue cancellation is disabled.
After a mismatch or disconnect exit both games and make a fresh invite.

## Browser alternative

The host plays the original mission in Open Annihilation. The guest uses a
browser on the same network to command units on a live tactical map. You
share the army, commander, resources, objectives and outcome. Each player
has their own view and selection. If you both command the same unit, the
latest order normally replaces the previous one.

## Portable Windows download

Extract **TA-COOP-Windows-x64.zip** from Releases. Put your own **TA-Data.zip**
beside **Play.cmd** and double-click **Play.cmd**. The host uses the same ZIP.
Keep it for future releases. You can also keep it one folder above the game
so multiple extracted versions can share it.

To make the ZIP once, run **Make game data.cmd**. It looks for a local
installation and asks for a folder only if it cannot find one. Alternatively,
zip your original HPI, CCX, GP3 and UFO files together, including totala1.hpi
and the campaign maps. Name that file **TA-Data.zip**. Keep it private.
The launcher unpacks game archives into a temporary folder for each session.
Allow enough free disk space for a copy. Other files are ignored.

Without a ZIP the launcher still checks for an installed game and loose files
in **Game Data**. **Change game folder.cmd** lets you override the ZIP for one run.

For browser co-op, open **Host co-op.cmd**, choose the host LAN address and click
**Launch game**. Share **Copy link** with the other player on your trusted LAN.
Then open **Single Player → New Campaign**. The guest has a browser tactical map.
No separate Python or engine install is required.

## Browser co-op with a separate Tailscale server

Use the same portable build on both machines. Only the gaming PC needs
TA-Data.zip. The relay is a separate program and uses no ERP account or database.

1. Connect the gaming PC, server and guest device to Tailscale.
2. On the gaming PC, open **Host co-op.cmd**, choose **Tailscale**, launch,
   and copy the host invite. Start the campaign as usual.
3. On the Windows server open **Tailscale relay.cmd**, paste the host invite,
   click **Start relay**, then copy the new player two link. Leave it running.
   On a Linux server with Python 3.12, use `python3 tools/coop/relay.py`
   from the repository, or `python3 coop/relay.py` in the extracted package.
4. Player two opens the server link in a browser. Stop the relay and exit
   the game when finished. Each session uses new links.

If using Tailscale access rules, allow only the guest to the relay on TCP
47831 and the server to the gaming PC on TCP 47831 for this game. Keep
the guest away from unrelated server ports. No public port forwarding
or changes to the ERP are needed. The relay uses the local Tailscale CLI
and requires a visible gaming PC with a standard Tailscale IPv4 address.
The invite is a secret. Keep both links private. The relay can see game
orders. If both players already have direct Tailscale access, the guest
can use the original host invite and skip the server.

## Building a release

Publish a stable release with a new increasing vMAJOR.MINOR.PATCH tag on the updated main branch.
The Windows campaign download workflow adds the ZIP after checking the
bundled runtime and engine on Windows. The automatic source archives
contain source only. For a local build on Linux, install the MinGW x64
POSIX compiler and run `OA_HOST_OA_TOOL="" bash tools/build_windows.sh --no-tests --target oa-game`
then `python tools/coop/package_windows.py` with Python 3.12.
Install NSIS and run `RELEASE_TAG=v1.0.0 python tools/coop/installer.py`
with the target version. Untagged test builds identify as v0.0.0.
The packager includes the locally built engine and uses the pinned upstream
archive for supporting files. No original game archives go into the release.

## Start browser mode from source on Windows

1. Install [Open Annihilation 0.9.7](https://github.com/open-annihilation/open-annihilation/releases/tag/v0.9.7)
   and [Python 3.12 or later](https://www.python.org/downloads/windows/) with Tcl/Tk.
   Keep your own Total Annihilation data on the host. No Python packages are needed.
2. Keep this folder together and double-click [launch.py](launch.py).
   Alternatively run `py launch.py` from this folder.
3. Browse to **open-annihilation.exe**. Leave the second field empty if your
   game already opens the campaign normally. For loose original files, choose
   the folder containing your HPI and CCX archives. Use one copy of each.
4. Pick the host PC's private LAN address for a second computer.
   The default **127.0.0.1** is for testing in a browser on the host.
   Click **Launch game**. If Windows asks, allow access on your private network only.
5. Click **Copy link** and give the full link to your partner. They open it
   in a desktop browser. They need no game install. On the host, go to
   **Single Player → New Campaign**, choose ARM or CORE, then start the mission
   from its briefing. The guest screen waits for play to begin.
6. The host handles briefings, pausing, saves and mission changes. Keep the
   game focused or set its inactive-window option to **Keep playing**.
   Exit the game to expire the invite.

The link grants control to anyone who has it for this game session. Use
only a trusted LAN. Traffic uses plain HTTP. Do not forward the port.
The link also works in a local skirmish. Close this session before playing
online. The game control pipe stays on the host.

## Guest controls

- Green marks your army. Other visible units are red. Gold dots show
  metal on maps with sparse deposits. Shading shows current sight. Terrain
  is a height overview of the whole map, including unexplored terrain.
- Click or drag to select up to 64 units. Shift adds units. Esc clears.
  Use the wheel to zoom, middle-drag to pan, or **Find army** to recentre.
- Right-click to move or attack. Choose an order button to use the next
  left click as its destination or target. Hold Shift to queue. **Stop**
  acts immediately on selected units.
- Select one builder and choose a structure, then click its site.
  A factory's production menu queues one unit at a time. The game decides
  whether the site and orders are legal.
- Start by splitting the scouting and base-building duties. The guest
  has a tactical view with periodic updates, without the native game
  graphics, cinematics, build previews or every command.

## Command line

From this folder, with a configured installation on the same PC, run

```sh
python host.py /path/to/open-annihilation
```

For loose archives and a second PC, substitute your paths and host address.

```powershell
py host.py "C:\Games\OA\open-annihilation.exe" --archives "C:\Games\TA" --bind 192.168.1.20
```

Use `--game-dir` instead of `--archives` for a regular installation.
The launcher passes each loose archive to the engine separately. It does
not copy original game files into this repository.

## Check both campaigns

Run [check_missions.py](check_missions.py) with the game executable and
archive directory as arguments. It uses dummy video and audio, isolated
preferences and the [game protocol](../../docs/mcp.md). It checks the
menu, authentication, map and visibility data, refused commands, movement
and stop in the opening ARM and CORE missions. It exits without saving.

```sh
python check_missions.py /path/to/open-annihilation /path/to/archives
```
