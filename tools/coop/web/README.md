# TA-COOP browser room

## Play together

1. Start the Windows room on the server, choose your installed game folder and select **Host online**. Leave the window running. Only the server needs Tailscale and Funnel.
2. Open your private link. Send the guest link and the password separately to your teammate. Anyone with both can download and keep the game archives.
3. In Chrome or Edge, enter a name and the password and choose **Join and load game**. Wait for both seats to show verified.
4. The host chooses **Multi → Co-op**, selects a campaign and starts from the mission briefing. Both players can command the same army. The host advances to the next mission after victory.
5. For separate bases, choose **Allied** or **Deathmatch** and a multiplayer map. The battle panel identifies simplified rules when the engine cannot run a setup. In that mode a missing faction may use the other side’s commander.
6. Choose **Options → Audio** on each computer for your own music. End the room on the server after playing.

Run `python tools/coop/web/check_coop_campaign.py` after building the native fixtures, browser reader and WebAssembly simulation. It verifies a guest-issued winning order, matching checksums and both players entering mission two.

## Battlefield graphics

Choose **Options → Graphics → Classic** or **Remastered**. The button beside zoom shows the current mode and switches it immediately. Classic is the default. Each browser remembers its choice for this site when local storage is available. Teammates can use different settings.

Remastered draws units, effects and selection markers at up to twice the resolution on each axis, capped at 8,294,400 pixels, and adds soft shadows beneath visible, completed ground models. It adds mild terrain contrast, moving highlights on submerged map cells, brief explosion lighting and sparks. Selection corners and health bars have dark outlines, and low health turns red below 25%. Switching back restores the original terrain pixels. The underlying map, models and menu artwork still come from the installed game. Try Classic if large battles slow down.

Remastered gives units four stable metal finishes and brings out seams in their existing artwork. It enlarges small build pictures and uses model previews for missing or identical pictures when the corresponding model is available. Terrain shading varies over several distances, anchored to the map so the pattern stays in place during a pan. A separate browser worker processes the latest view. During rapid scrolling the original terrain can appear briefly before the detail arrives.

Run `CHROMIUM=/path/to/chromium python tools/coop/web/check_graphics.py` with Playwright for a synthetic comparison. With installed archives, the real-map run of `check_visuals.py` also writes paired battlefield images and JSON with the camera, tick and median and 95th percentile drawing times to the chosen screenshots folder. These measure canvas drawing calls, excluding display and simulation time. Keep captures local.

## Computer opponents

In **Single → Skirmish** or **Multi → Allied**, the host chooses **Computer style**. New skirmishes default to **Adaptive**. Pick **Classic** for the previous behaviour. Difficulty still controls the underlying game and how often the adaptive controller makes decisions. Campaigns and deathmatches keep their existing rules.

Adaptive sends out scouts, follows up on sighted bases, splits off fast raiders and recalls troops when a base is threatened. When fog is on, the controller uses the computer player’s visible contacts and remembered positions. On the engine it adds orders to the built-in AI, leaving construction and pathfinding to the engine. It fills idle factories using the unit menus from your archives. In simplified battles the computer pays for reinforcements and builds resource structures. The simplified rules still run one computer army.

On **Hard**, select tactics beside each computer’s side. **Adaptive** is the default. **Blitz** sends small groups early and favours speed. **Fortress** waits for a larger force and holds a reserve. **Industrialist** invests in a constructor when the factory menu permits and expands resource production earlier under simplified rules. **Admiral** favours fast boats first and longer range later. It needs access to a naval or hovercraft factory to use those units. The native AI still chooses which factories to build.

Hard computer teammates share sightings and prioritise a common target unless their own bases need help. They remember repeated approaches for two game minutes, react to recent aircraft sightings, and can draw back from slower units between attacks. Idle engine constructors can reclaim nearby visible features named with the usual wreck suffixes. No transport drops are issued.

The controller runs on simulation ticks so a guest can replay the match. Run `node tools/coop/web/check_opponent.cjs` for synthetic scenarios and repeatability checks. Loading a native save uses its native AI. Adaptive scouting memory is local to the running skirmish.

## Unit guide

After a map loads, open **Units** to search the definitions from your game folder by name, builder or side. A build chain begins with a commander. A missing build menu entry can mean a unit appears only in missions. During an engine battle, the list shows which definitions the current match loaded. Select a builder before opening the guide to jump to a product’s build page. The battle continues while the guide is open.

To compare every unit’s artwork and catalog between the native and browser readers, run `python tools/coop/web/check_units.py --all-units --no-build "/path/to/game"` after building both readers.

## What runs today

The host selects a map and both browsers display the same terrain from
local archives. Drag or use the arrow keys to pan. Scroll to zoom, click
the overview to recenter, or choose Fit to see the whole map. Each player
has one shared pin. Click to place it, click elsewhere to move it, or
remove it with the button under the map. The host's pin is gold and the
guest's is blue. Switching maps clears both pins.

Once both players prepare the archives, the host chooses a map and starts
a battle. Three modes share the invitation system.

- **Campaign co-op** uses the mission's starting units for the selected
  difficulty. Both players control the same army. On the engine, Start
  battle plays the selected map as the first campaign mission played on it
  (campaign, mission and side join the battle's settings), so the engine's
  own mission conditions alone decide victory and defeat; the simplified
  rules decide basic reach-location and destroy-target objectives. After
  victory, Next mission selects a matching numbered successor when present.
- **Campaigns** (public/campaign.js, on the engine's simulation): with
  Campaign chosen, the host picks any campaign the archives hold (ARM,
  CORE, Core Contingency, Battle Tactics, Krogoth Encounter), its side
  where it names both, a mission and the difficulty. Mission briefing shows
  the mission's text, with its highlights, and plays its narration, both
  read from the archives by the engine's campaign loader; sound starts from
  that click. Start mission starts it as the game's campaign start does:
  only the types its use-only file lists exist, the mission's own
  conditions decide victory and defeat, and its header funds both players.
  Each browser remembers the missions won and offers the next one after a
  victory; Any mission opens the rest. Saving and loading are single
  player's only: during an engine battle Save writes the match in the
  game's save format into this browser's IndexedDB, and the saved games
  list Load, Delete and Export, and a save of the game (.sav) can be
  imported. The engine's README describes how a
  loaded match plays on.
- **Allied skirmish** gives each player a base, commander and resources.
  One computer army attacks and reinforces from its factory.
- **Deathmatch** puts the players on opposing teams. Skirmish and deathmatch
  support ARM and CORE choices, commander loss or annihilation, starting
  resources, unit caps, fog and two clock speeds.

**Units.** Each browser reads the real units of its own archives through
the Wasm reader, with the engine's TDF, 3DO, GAF and PCX parsers: every
unit file's name, description, costs, build time, health, speed, sight,
builder and economy fields and its weapons' range, damage, reload and
area; each side's commander from `gamedata/sidedata.tdf`; each builder's
build menu as the player's pages show it (the `guis/` pages and the
`download/` menus, as the engine gathers them); the build pictures from
`unitpics/`; and each unit's model from `objects3d/` with its textures,
team colours and the game's palette, drawn from above in sixteen
headings. The pointers are the game's own (`anims/cursors.gaf`). Units
are drawn as tactical symbols when the view is zoomed far out, when a
model or the unit files are missing (then a small made-up roster plays),
or with **Symbols**.

**Controls.** The battle follows the engine's default controls for 3.1c:
the left-click interface, which the engine starts with.

- Left click selects a unit, or orders the selection under the cursor:
  move on open ground, attack on an enemy. Shift-click adds or removes a
  unit; a double-click selects that type on screen; a left drag selects
  the units inside it, buildings too (Shift toggles them).
- Right click cancels an armed order, or else drops the selection.
  Ctrl and right drag move the view, as do the arrow keys and the minimap.
- M move, A attack, P patrol and G guard arm an order for the next
  click; S stops at once; F and V step the fire and move states (hold,
  return fire, fire at will; hold position, manoeuvre, roam); Ctrl-click
  forces fire; Shift queues orders and keeps an armed order armed; Escape
  cancels; Ctrl+D starts or stops self-destruct.
- Ctrl+1 to 9 makes a group, Alt+1 to 9 selects it (a second press within
  half a second centres the view), Alt+Shift+number adds it. Ctrl+A all,
  Ctrl+B builders, Ctrl+F factories, Ctrl+V aircraft, Ctrl+S on screen,
  Ctrl+C the commander, Ctrl+Z the selected types; Home centres; F5 to F8
  recall a view and Ctrl+F5 to F8 store one; Pause pauses.
- Build menu: 1 to 9 or comma and full stop change page, B and O switch
  build and orders. A factory's picture adds one (Shift five), its right
  click takes one off; a builder's picture places the building, Shift for
  more. On the engine's simulation the building's ghost asks the engine
  whether the site is clear, as the game's build cursor does: it is red,
  and takes no click, on a slope, in water, over a blocking feature, where
  units stand or on ground not yet explored. Browsers may keep Ctrl or Alt
  with a number for their own tabs; full screen asks the browser to pass
  them on.

**Battlefield.** The map's features (trees, rocks, metal deposits and
wrecks) stand where the engine's map loader places them from the map
file's feature table and `features/**/*.tdf`, drawn with their GAF
sequences and shadows or their models, animated ones moving. **Metal**
shows the map's metal (the schema's SurfaceMetal and what metal features
paint), as does placing an extractor, which shows what it would take
there. Shots fly with their weapons' own effects (lasers and lightning in
the weapon's colours, plasma and flames from `anims/fx.gaf`, missiles as
their models) and burst with their explosion art; the dead burst as their
ExplodeAs weapon and leave their wrecks; builders spray nano-lathe
particles. Units sound from `sounds/*.wav` through their sound category in
`gamedata/sound.tdf`: select, order, weapons, explosions and finished
builds. Nothing plays before the first click; the volume is the music's
when the page has music, otherwise **Sound** under the commands. The panel
under the selection shows a single unit's picture, name, description,
health, economy, weapons and what it builds.

On the engine's simulation (below) the battlefield shows the engine's own
state through the same drawing (`public/fx.js`; `engine_sim.js` hands it
what changed with each state): its shots where the engine has them, each
burst where the engine ends it; the units it removed bursting; and its
features as it reports them, so a wreck is the engine's own, blocks
movement and can be reclaimed, and a reclaimed tree disappears. With the
script rules shots fly from the shooter to the target and wrecks are
drawn only.

Not in the browser yet: assist, load and unload, cloak, on and off, area
orders and the megamap; with the script rules also D-gun, reclaim, repair
and capture.

**Battle screen.** With the game's interface art in the archives, the
battlefield is drawn inside the game's own frame (`public/hud.js`, art read
by `reader/hud_art.cpp`): the side column with the minimap and the order,
build and idle pages and their buttons in their frames, the top bar's
metal and energy readouts and the bottom bar's unit line, in the side's
FNT font. On the engine's simulation the fog, line of sight and radar
contacts come from the engine. `=` and `-` step the game speed and Pause
pauses, both through the room; Enter opens the chat line (128 characters,
rate-limited by the room). Without the art, or below 560 by 400 pixels,
the page's own panel stays. The skirmish setup screen (`public/setup.js`)
picks the map, sides, colours, teams, up to nine computer players, metal,
energy, mapping and line of sight; the computers share one difficulty, as
in the game. `check_hud.py` checks all of it.

**Engine simulation.** When the room serves the engine module
(`engine/build.sh` builds it; `server.py --engine` and the launcher's room
find it in `build-web/engine-wasm`), battles play on the engine's own
simulation instead: `public/engine_sim.js` runs it in the reader worker
over the archives already in the browser's storage, with its pathfinding,
terrain, metal map, weapons, unit scripts, economy and the built-in
computer player, and the page draws its state each frame. D (D-gun), E
(reclaim), R (repair) and C (capture) then work too. Without the module
the battle plays the simplified rules below, and the battle panel says so.
When the engine refuses the battle's map, the page never switches rules
unasked: a dialog names the map and the engine's reason, and the host may
end the battle and choose another map, or either seat may play that map
with the simplified rules. A skirmish needs a map with a multiplayer
schema ("Network 1" to "Network 4" with start positions): the worker
lists those maps (`skirmishMaps`), SINGLE then SKIRMISH picks the first of
them, and the setup screen marks the others "(mission map)", such as
Battle Tactics' "A Gentle Time". Both
have the interface documented at the top of `public/engine_sim.js`. Both
human seats of a two-player battle are seated in the engine as players on
this machine: in lockstep every browser plays every player's units, and
the engine runs some rules (retaliation, paralysis, the computer's
reports) only for players on this machine or the computer. A player of
another machine would skip them in every browser alike, so the seating
changes no result between the browsers; it keeps the guest's units under
the same rules as the host's.

**Animated units.** On the engine, units are drawn as their unit scripts
pose them: legs walk, turrets and arms aim and recoil, factory doors and
cranes open, nanolathes turn, aircraft bank, and pieces a script hides, such
as muzzle flashes, show only while the script shows them. Each snapshot
carries every unit's piece translations, rotations and flags and its bank,
heading and pitch; the reader draws the model in that pose
(`reader/units.hpp` `paint_posed`) with the engine's own transform rebuild
(`src/sim/model-runtime`) and the projection of its model drawing
(`src/present/model`), and `public/units.js` keeps one picture for each
distinct pose, asking only for units on screen. A far view asks for fewer,
coarser pictures. `check_animation.py` holds the poses and pictures of a
made-up animated walker to the native build and plays it in headless
Chrome. Each of the sixteen still headings is drawn as the engine's projection
shows the model at that heading, and on the engine the still picture
follows the unit's own heading, so a unit keeps its facing when its posed
picture replaces the still one. The simplified rules still draw the models still, in sixteen
headings.

**Compatibility.** The script rules stay simplified and do not match the engine:
units move in straight lines with no pathfinding, collisions, terrain
height or water; every shot hits, with an area of effect on enemies only;
the economy uses the unit files' income and costs per second and the map's
metal (an extractor makes its extraction times the metal under it plus
one a plot, as the engine sets it, or 2000 times its extraction without a
readable map) but no wind or tide (wind 10 and tide 15 a second), and
charges energy upkeep only to metal makers; features and wrecks are drawn
but do not block, burn or yield metal; a
builder pays as it builds and builds alone; units have no scripts, so
models stand still and pieces a script would move can sit apart. The
computer uses timed reinforcements of its side's first factory's armed
units. The script rules also lack naval simulation, scripted mission
events, saves and complete campaign progression, which the engine's
campaigns above have. Unsupported missions
can play differently or fail. Keep the Windows game for native play.

**Synchronization.** The browsers play in deterministic lockstep
(`public/lockstep.js`, `battle.py`). Each browser runs the same simulation
from the same starting state and applies the same orders at the same ticks.
The server runs no simulation: it owns the seats, the order log and the
clock.

- Each order is stamped with the seat of the signed-in session, never one
  the request names, and with the tick it takes effect: three ticks after
  the highest tick any browser has been allowed to reach, so it is in every
  browser's future. Every browser's simulation acts on an order only for
  units that seat owns. The server knows no units, so it cannot refuse an
  order that names another seat's units; both simulations ignore them alike.
- Before tick zero each seat reports its starting state: the kind of
  simulation (the engine's or the script rules), hashes of the map, the
  battle settings, the archive version, the unit catalog read from its own
  archives and the simulation's code, and the server's random seed. The
  clock stays at zero until both agree. If they differ the battle does not
  start, and both players see a message that names what differs; one
  browser on the engine and the other on the script rules gets its own
  message.
- On the engine's simulation the checksum is the state digest a saved game
  carries, made in the worker after each tick. It arrives a moment after
  the step, and the browser sends it when it has. The browser reports the
  tick its engine has reached, so the clock waits for a slow engine, and
  steps at most 30 ticks ahead of it.
- The clock runs at most 15 ticks ahead of the slower browser, so the faster
  one waits and says for whom. A browser that falls behind, or reloads and
  replays the battle from its start, steps up to 240 ticks a request until
  it catches up.
- Every 20 ticks each browser sends a checksum of its state. If two
  checksums for one tick differ, both browsers stop and show "Out of sync at
  tick N", and orders are refused. The host's **Resync** makes both browsers
  rebuild the battle from the starting state and replay the server's order
  log, which is deterministic and needs no snapshot from either browser.
  Then they compare checksums again.
- Pause and resume work from either seat. End battle is the host's.
- The room takes a run of up to 20 orders from a seat at once, refilled at
  20 a second. The page sends its orders one at a time and sends one refused
  for coming too quickly again after a moment, so quick play never shows the
  limit.

The simulation sits behind one interface (`step()`, `apply(order)`, `tick`,
`winner`, optional `checksum()`), described at the top of
`public/lockstep.js`, so another simulation with the same shape plays in
lockstep unchanged. This is suitable for trusted friends: a modified browser
can still lie about its own state. Fog is a display feature. Nothing
survives a server restart.

### Single player

Run **Start battle room.cmd** (or the portable executable), choose the
archive folder and **Single player**, then **Play**. The default browser
opens the room on 127.0.0.1 already signed in: no password, display name,
Tailscale, Funnel, guest seat or second tab. Skirmish puts your base
against one computer army; campaign plays a mission's starting units at
the chosen difficulty, with Next mission after a victory. Pause, Restart
and End battle work with the one seat. Deathmatch, the guest seat and
markers are hidden.

The launcher remembers the last working game folder on this computer.
Solo play tries port 47816 first so the browser can reuse cached files.
If another program holds that port, the launcher picks a free one.

The window makes a fresh launch link each time it opens the browser:
`http://127.0.0.1:PORT/#launch=TOKEN`. The page exchanges the token once
for a session cookie within two minutes and removes it from the address.
Any second use, wrong token or late token is refused, and Open game in the
window makes a new one. Single player is a property the server is started
with (`Service(..., solo=True)`, only for a 127.0.0.1 origin). No request
can turn it on. A single-player room has no password sign-in and refuses
any request with the wrong Host or Origin, or with Tailscale identity,
invitation or forwarding headers.

### Music

The page plays the player's own soundtrack as the engine's CD
music does (`src/audio/README.md`): `music/2.mp3` up to the first missing
number are the tracks (0 and 1 never play), files 2-8 are battle and 9 on
calm, menus are silent, a battle starts calm and heavy fighting switches to
battle. Open **♪ Music** to pick a music folder or files (MP3, OGG, FLAC,
WAV) in each browser; they stay in that browser. The host window's
single-player room and local two-player preview also play the `music`
folder beside the chosen archives, and a loopback room started with
`server.py` the `--data` folder's (or `--music`), to their own signed-in
browsers; Serve and invite rooms never serve music. Nothing plays before a click. Volume and mute are kept per
browser. A missing or undecodable track is skipped with a note.
`window.TaMusic` is the page's music interface, documented in
`public/music.js`. Run `python tools/coop/web/check_music.py --chromium
/path/to/chrome` for the synthetic-audio browser check, adding `--install
"/path/to/Total Annihilation"` to play an installation's music folder in
place. Unverified: Firefox and Safari, Windows, a Funnel room and the
saved folder permission of the File System Access API (the folder is
picked again on each visit).

### Main menu

The host meets the game's main menu on entering the room; a guest goes
straight to the room and can open it with **Menu** in the header. Its
four buttons sit where MAINMENU.GUI places them. **Single** leads to
Campaign and Skirmish, **Multi** to Campaign co-op, Allied skirmish and
Deathmatch, **Options** to Audio, and **Quit** signs out. A multiplayer
entry sets the room's game mode and closes the menu. In a single-player
room, Campaign opens the campaign chooser with the next mission picked and
Mission briefing focused, and Skirmish opens the skirmish setup screen on
the first map that is not a mission, at Start battle; before the files are
prepared they wait for the check.
There, Multi says it needs Host online, and Quit says to close the tab.
A two-seat room's Single entries say that single player starts from the
TA-COOP window. Audio opens the music options. Other parts plug in with
`TaMenu.provide("single", kind => …)` and `TaMenu.provide("audio", …)`;
an entry whose part is absent says it is not available yet.
The arrow keys move between buttons, a button's first letter presses it,
and Escape goes back or closes the menu. The 640x480 screen keeps its
shape at the window's largest size, with the background blurred at the
sides.

Each browser reads the art from its own archives: FrontendX, MAINMENU.GUI,
the buttons' GAF frames, the caption font and the button sounds. Nothing is
extracted or served. On a first visit, before any files are prepared, the
menu draws its own art. Later visits read the cached archives before the
check, without verifying or downloading them. Captions show this page's
labels, not the game's. Credits is drawn and does nothing. The game's
focus rings, quick-key underlines and grayed buttons are not drawn.

### Windows server shortcut

Run **TA-COOP-Browser-Battles.exe** on the Windows server. The portable
executable unpacks into a temporary directory for the session. Only the
server needs Tailscale. For the ZIP alternative, follow these steps.
Extract it on the server. Run **Start battle room.cmd**. The host sees one
window and no console: choose the archive folder and **Host online**, then
**Open room**. Only the server needs Tailscale. On
first use the window shows Tailscale's Funnel approval address and a button
that opens it. The launcher checks existing routes, chooses free HTTPS port
10000 or 8443 and runs a foreground [Funnel](https://tailscale.com/docs/features/tailscale-funnel)
to a loopback port. The login page is publicly reachable.

Every room the launcher opens listens on loopback port 47816 while it is
free (`room.py`), and on another free port only when something else holds
it. A browser keeps the archives it prepared for each address and checks
them against the manifest's version, which comes from the reader and the
archives' names, sizes and block hashes alone. So a second room on the
same folder, single player or local preview, finds its 850 MB already
prepared instead of copying them again.
If both ports are occupied the launcher stops. It never resets Serve.

Copy **Guest link** in full, including everything after the hash. Send the
password separately. Open **Your private link** on the host's gaming PC.
Both players enter a display name and the same generated password. The
link selects the seat. Display names confer no permissions. Do not use
both links in one browser profile. Sign out before changing computers.

Anyone with both secrets can claim the corresponding free seat and keep
the archives. Only share files both people may use. Links and passwords
rotate on restart. **End room** closes the listener and stops the Funnel
process. Cached files persist. Use **Clear local files** before leaving
a shared PC. Funnel bandwidth limits may slow the first download.

Choose **Local two-player preview** for a local-only room with separate
passwords.

Choose **Experimental: the original engine in your browser** to play the
game's own engine, with its own menus, skirmish and campaign
([engine-app/](engine-app/README.md)), in Chrome or Edge 137 or newer. The
window starts `engine-app/serve.py` on loopback port 47817 (or another free
port) over the chosen folder, with the isolation headers the engine's
threads need, and opens the page. The page keeps the folder's archives in
the browser the first time and reuses them later. Nothing listens beyond
127.0.0.1, and a request naming another host is refused. The package ships
the engine app's build (`build-web/engine-app/site`); a package built
without it says so when this choice is made.

Build
the package with `python tools/coop/web/package_room.py` after building
the reader. The manual server below retains the older private Serve mode.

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
session. Sessions expire after 30 minutes without interaction or archive transfers, after eight hours total, or on restart. Status polling does not extend them.

Open **http://127.0.0.1:8085** on the server for local testing. Sign in,
press **Prepare this computer**, then choose a map: its minimap is drawn from
this browser's files. Reload and run the check again.
The second check should fetch no archive chunks. Local files persist after
logout. Use **Clear local files** before signing out on a shared device.
Browser storage can be evicted. A different origin or profile gets a new cache.

### Optional manual private mode with Tailscale on both PCs

Keep the service on loopback. Inspect `tailscale serve status` first.
Choose an unused HTTPS port on the tailnet. For example, on a machine where
8443 is free, an operator can run this in a separate terminal.

```sh
tailscale serve --https=8443 http://127.0.0.1:8085
```

Enter the exact HTTPS origin printed by Serve, including any nonstandard
port and no trailing slash. Enter the host and guest Tailscale **login**
emails in that order. Use two separate accounts and user-owned devices.
For the manual server, add all three options to the command above.

```sh
--origin https://machine.example.ts.net:8443 --host-login first@example.com --guest-login second@example.com
```

**Access boundary.** Only Tailscale Serve should forward to the loopback
listener. It supplies the authenticated Tailscale-User-Login header. The
server checks that value against the two accounts on every request, including
static files. Each account needs its own player code to obtain a session.
The other account cannot reuse the session. Missing or duplicate login
headers are denied, including clients on tagged devices with no user identity.
Local preview has no remote identity check. Never proxy local preview.

Keep port 8085 on 127.0.0.1. Do not expose it on the LAN or via a public
proxy, Funnel or port forwarding. Trust administrators and processes on the
server itself, which can contact loopback directly. Avoid running untrusted
services on that machine. Keep the room separate from ERP. Restrict the
chosen HTTPS port to the two players in Tailscale policy and check for
broader existing grants. The application does not edit tailnet policies.
See [Serve identity headers](https://tailscale.com/docs/features/tailscale-serve#identity-headers).

Before sharing real data, try the HTTPS link from both approved devices
and from an unapproved one. The third should get a network denial or HTTP
403 even with a player code. Stop the proxy and the room to revoke access,
then rotate player codes before reopening. Previously downloaded files stay
on each PC. Use Clear local files on each device to remove its browser cache.
For the simulated proxy regression tests run
`python -m unittest discover -s tools/coop/web`.

## Engineering map

| Area | Starting point | Contract |
|---|---|---|
| Distribution | `server.py` | Exact static allowlist. Login, logout and ready are same-origin JSON POSTs. State, manifest, reader and chunk GETs require a session. A chunk request carries only a SHA-256 digest. |
| Local storage | `public/worker.js` | Origin-private file system (OPFS), keyed by normalised filename hash. Recheck each 4 MiB block with Web Crypto. Fetch and verify changed blocks only. The worker keeps every verified file open for the reader until the page ends it. |
| Mounts | `reader/mounts.hpp` | A folder's archives in the engine's order: the revision archive, `*.CCX`, `*.UFO`, then ten `*.HPI`, each group as Windows lists a folder, and last every `*.hpi` still unmounted, as the game scans an install without discs. A path resolves in the first mount holding it. Reads are ranges of a file, never a whole archive. No file system and no threads, so the same code runs in the worker and natively. |
| Main menu | `reader/menu_art.hpp`, `public/menu.js` | MAINMENU.GUI from the first archive that also holds FrontendX. Buttons are bound and fitted to their GAF frames as the engine does it. Every picture is coloured through FrontendX's palette. Missing or unreadable files are listed and the page uses its own art. |
| Map picture | `reader/map_picture.hpp` | One map's description (at most 1 MiB), the minimap its map file stores and the palette. Of the map file only the header and the minimap are read. The overview clips unused margins with the same dimensions as the engine. |
| C++ boundary | `reader/wasm.cpp`, `public/reader.js`, `build.sh` | The module's calls and the only JavaScript that makes them. An ArchiveSource reads synchronously from the worker's local handle. The build compiles the engine's sources unchanged. The module has no unwinder: a C++ throw stops it, reader.js lets that surface as a WebAssembly.RuntimeError, and the worker reports it and makes a new module on the next check. `single/` stands in for the engine's lock in this build only. |
| Lockstep | `battle.py`, `public/lockstep.js` | The server stamps each order with its seat and a tick past every granted tick, holds the clock within 15 ticks of the slowest seat, compares the starting states and the checksums made every 20 ticks, and stops both seats on drift until the host resyncs. Browsers apply orders only at their tick, through the simulation interface lockstep.js describes. |
| Units | `reader/units.hpp`, `public/units.js`, `public/battle.js`, `public/play.js` | The catalog, pictures, models and pointers are read in the worker with the engine's parsers and drawn on the page; the battle rules and the controls, each citing the engine source it follows. |
| Battlefield | `reader/battlefield.hpp`, `public/fx.js`, `public/sounds.js` | A map's features and metal through the engine's map preparation, the weapons' effects, the units' sounds and wrecks, GAF sequences and wave samples, read in the worker with the engine's parsers; drawn and played on the page, which never feeds them back to the rules but for an extractor's metal. |
| Terrain | `public/worker.js`, `public/atlas.js` | Read grid indices and 64 KiB pixel blocks through the Wasm reader. Average palette colours for reduced zoom levels and render only the camera viewport. Each browser keeps its own camera. |
| Room | `server.py` | POST /select from the verified host changes map revision. POST /mark places or removes the caller's pin. Stale revisions are rejected. The browser polls every 1.5 seconds. These endpoints are for planning only. |
| UI | `public/app.js` | Sign-in, presence, the map list and the minimap. A verified seat reports the manifest version. That flag is client-provided and cannot authorise gameplay or prove an honest simulation. |
| Native reference | `src/app/campaign_link.cpp`, `tools/coop/native.py`, `tools/coop/check_native_pair.py` | Same seed, shared army, host orders before guest orders, one barrier every four ticks. Selection and camera stay local. |

## Native engine in the browser

[engine/](engine/README.md) builds the engine's own simulation for
WebAssembly with Emscripten, apart from this page and its reader. It also
builds the same code for this machine, and `engine/check.py` compares the
two each tick. A scripted match without game data gives the same
digests natively, under Node and in headless Chrome. The first two ARM
missions from a retail folder give the same digests natively and under
Node. `engine/bridge.cpp` puts the same simulation behind a small C
interface that the page's battles use (see Engine simulation above), and
`engine/check_bridge.cjs` and `check_engine.py` hold it to the native build
and play it in headless Chrome. `engine/check_campaign.cjs` holds its
campaigns, briefings and saves to the native build, and
`check_campaign_page.py` plays them in the page, both on a made-up
campaign with no game data or on a game folder. The tracker there lists what is missing
against the Windows engine and how the main loop would split.

## Fable's next PRs, in order

1. **Terrain follow-up.** The three original demo maps now load and
   their minimap pixels match the native reader. Verify the retail campaigns
   on the owner's archives. Compare the terrain with native rendering,
   including height, water and features. For large maps profile the block
   cache and downsampled tiles. The current view draws the flat tile layer.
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

To build the portable executable, extract TA-COOP-Browser-Battles.zip to a
fresh folder. From the repository root run the following with absolute paths.

```sh
makensis -DPAYLOAD=/absolute/folder -DOUTPUT=/absolute/TA-COOP-Browser-Battles.exe tools/coop/web/battle_room.nsi
```

The Windows browser room workflow builds both this way and plays them on a
Windows runner over made-up archives (`check_windows.py fixture OUT`):
Start battle room.cmd, single player and the local two-player preview
through the room's own window, whose buttons `check_windows_driver.py`
presses, in the runner's Chrome, then the EXE. `check_windows.py run` holds
each to a clean exit: no console, no process left and the port freed.

## Regression check

Run `node tools/coop/web/check_battle.cjs` for production, combat, fog,
ownership, AI and replay, with the fallback roster and a made-up catalog.
`python -m unittest discover -s tools/coop/web` includes `test_lockstep.py`:
order validation, order ticks, the clock's lead over the slowest seat,
starting-state agreement and its messages, checksums, drift and resync,
through the room's HTTP service too. It runs `check_lockstep.cjs` under Node
when Node is installed. That check feeds two simulations the same order log
in different batches and compares their checksums at every checkpoint and
after a replay. It also checks that a changed state changes the checksum,
that an order for another seat's units changes nothing, that late orders
stop a simulation, and when orders apply.

`python tools/coop/web/check_lockstep.py [folder] --chromium /path/to/chrome`
plays an allied skirmish and a deathmatch in two browsers with profiles on
disk. Every request waits 40 to 160 milliseconds each way. Both seats give
orders. The check compares the browsers' checksums over the first 300 ticks
and stalls the guest so that the host waits. It pauses from the guest and
resumes from the host. It changes the guest's simulation so that both stop
at the tick named. The host resyncs, the guest reloads and replays the
battle, a third browser is refused and the host ends the battle. With no
folder it uses the made-up archives of `check_browser.py`. `--profiles` keeps
the two profiles and `--shots` saves screenshots.
`python tools/coop/web/check_units.py` builds `reader-units-fixture`'s
made-up archive of units (sides, menus with a download entry, weapons,
PCX pictures, 3DO models with a team texture, pointers) and holds the
catalog, pictures, models and pointers from reader.wasm under Node to
`reader-units` built for this machine; give a folder of real archives and
`--unit OBJECT[:TEAM]` to compare those too. The browser test additionally
exercises the three modes on demo AC01 and checks the transition to AC02
when both maps exist. Its made-up folder gains that archive of units, and
single player places the commander's first building, checks that units are
drawn with their models, and plays the controls: right-click deselect,
click, Shift-click, double-click and box selection, groups and their
recall, an armed Move and its cancel, a move and a Shift-queued one, stop,
fire states, Ctrl+A, Ctrl+C and the game's pointers.

`python tools/coop/web/check_battlefield.py` does the same for the
battlefield reader with `reader-battlefield-fixture`'s made-up archive
(a map with a feature table, features in a subfolder, an effects archive,
weapons, sound categories and sounds of each form the engine's loader
reads): the effects catalog, the map's features and metal, sequences and
sounds must match `reader-battlefield`, and what the archive holds; give
real archives with `--map`, `--sheet ARCHIVE:SEQUENCE` and `--sound`.
`python tools/coop/web/check_visuals.py --chromium /path/to/chrome` plays
single player on that archive in headless Chromium: features drawn, an
extractor on the metal patch, shots, bursts, wrecks and spray, the unit
panel, the sounds only after a click, CORE's commander and menu, and the
frame time with some hundreds of units. With a folder of real archives,
`--map` and `--shots`, it plays a skirmish as ARM and as CORE and saves
screenshots.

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
maps that lack a description that parses, a map file or a minimap, and a
main menu's art, read again from a folder without it. Pass
a folder of real archives, and `--path` for each file to compare, to run the
same comparison on them.

```sh
python -m pip install playwright
python -m playwright install chromium
python tools/coop/web/check_browser.py
python tools/coop/web/check_browser.py /path/to/private-archives
python -m unittest discover -s tools/coop
```

The smoke test uses two isolated headless Chromium contexts on loopback,
then plays single player in one more, opened through a launch link from
the launcher's own `Room`: sign-in without a prompt, a refused second use
of the link, skirmish against the computer only, pause, restart, defeat,
campaign difficulty, victory, Next mission and defeat. The made-up folder
gains two numbered missions, FX01 and FX02, so the two-player battles run
too. With AC01 present they use AC01 and AC02. `--solo-only` skips the
two-player part, which downloads the folder twice. The single-player
browser keeps its files in a profile on disk, because a private context's
storage can be too small for a whole installation.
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

```sh
python tools/coop/web/check_menu.py
python tools/coop/web/check_menu.py /path/to/private-archives --shots /tmp/shots
```

The menu check runs headless Chromium over two made-up folders. One has menu
art drawn by reader-fixture and the other has none. It checks host and guest
entry, both kinds of art, and the background against the native reader pixel
for pixel. It also checks button places, keys, mode choices, placeholders,
sign-out, and the 4:3 screen in wide and tall windows. It ran on a retail
3.1c install with Core Contingency and Battle Tactics on Linux in
headless Chrome. Windows browsers and two machines over a network were
not tested. Keep screenshots of real art out of the repository.

With no folder argument, the browser check builds a temporary test folder
using reader-fixture --browser. The separate reader test retains its
intentionally invalid archive. The browser test checks a known terrain
pixel, separate camera zoom, the host-only map change, both players' pins,
removal and stale updates. The demo check uses the TADemo.hpi unpacked by
the native engine in its Games/totala-demo folder, never the installer EXE.
