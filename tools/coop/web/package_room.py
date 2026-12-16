# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Bundle the browser test server with portable Windows Python and no player data."""

from pathlib import Path
import sys
import tarfile
import zipfile

WEB = Path(__file__).resolve().parent
ROOT = WEB.parents[2]
sys.path.insert(0, str(WEB.parent))
from package_windows import PYTHON, obtain

sys.path.insert(0, str(WEB))
from server import ENGINE, ENGINE_FILES, STATIC

# The room's programs beside the page files server.py serves: never tests,
# checks or game data.
RUNTIME = (
    "room.py",
    "room_window.py",
    "battle.py",
    "hud_room.py",
    "server.py",
    "music.py",
    "README.md",
)

# The engine app's build (engine-app/build.sh) and the page files its build
# copies beside them, where engine-app/serve.py serves them.
ENGINE_APP = ROOT / "build-web/engine-app/site"
ENGINE_APP_BUILT = (
    "open-annihilation.js",
    "open-annihilation.wasm",
    "open-annihilation.data",
)
ENGINE_APP_PAGE = ("index.html", "app.js")

# pythonw has no console, so the host sees the room's window and nothing
# else; the command window this file opens closes at once. room_window.py
# finds the Tcl and Tk scripts beside the portable Python.
START = r"""@echo off
cd /d "%~dp0"
start "" "python\pythonw.exe" -E -s -B "tools\coop\web\room.py"
"""


def build(with_engine=True):
    # The engine's simulation (engine/build.sh), so packaged rooms play on
    # it: the room finds it in build-web/engine-wasm beside the reader.
    # Without it (--without-engine, for checks over made-up archives, on
    # which the engine cannot start anyway) battles play the script rules.
    engine = [ENGINE / file for file, _ in ENGINE_FILES.values()] if with_engine else []
    missing = [str(path) for path in engine if not path.is_file()]
    if missing:
        raise SystemExit(
            "Build the engine first (bash tools/coop/web/engine/build.sh --wasm-only): "
            + ", ".join(missing)
        )
    # The original engine's own game for the browser (engine-app/build.sh),
    # which the room's "engine" choice serves (engine-app/serve.py): its
    # page from the sources and its build's script, module and packed files
    # (fonts and licences, no game data).
    app = [ENGINE_APP / name for name in ENGINE_APP_BUILT] if with_engine else []
    missing = [str(path) for path in app if not path.is_file()]
    if missing:
        raise SystemExit(
            "Build the engine app first (bash tools/coop/web/engine-app/build.sh): "
            + ", ".join(missing)
        )
    runtime = obtain(
        "runtime.tar.gz",
        PYTHON,
        "7e10570ab4d0c7b21560f86ddf8b2214f4192a9ec4428c57b8250adab68755cd",
    )
    with zipfile.ZipFile(
        "TA-COOP-Browser-Battles.zip", "w", zipfile.ZIP_DEFLATED
    ) as out:
        for name in ("LICENSE", "COPYRIGHT", "build-web/reader.wasm"):
            out.write(ROOT / name, name)
        for path in engine:
            out.write(path, path.relative_to(ROOT))
        for path in app:
            out.write(path, path.relative_to(ROOT))
        if app:
            for name in ENGINE_APP_PAGE:
                out.write(
                    WEB / "engine-app" / name, (ENGINE_APP / name).relative_to(ROOT)
                )
            out.write(WEB / "engine-app/serve.py", "tools/coop/web/engine-app/serve.py")
        for name in RUNTIME + tuple("public/" + file for file, _ in STATIC.values()):
            path = WEB / name
            out.write(path, path.relative_to(ROOT))
        with tarfile.open(runtime) as archive:
            for item in archive:
                if item.isfile():
                    out.writestr(item.name, archive.extractfile(item).read())
        out.writestr("Start battle room.cmd", START.replace("\n", "\r\n"))
        out.writestr(
            "Start here.txt",
            """TA-COOP   /   Browser Battles alpha for Windows x64

Extract the whole folder on your Windows server. Run Start battle room.cmd.
Choose the folder of game archives, then how to play.

Single player: play against the computer on this computer. Click Play and
the game opens in your browser, already signed in. No password, no
Tailscale, nothing shared. Open game in the window opens it again.

Experimental, the original engine in your browser: the game's own engine
with its own menus, skirmish and campaign, in Chrome or Edge 137 or newer
(not Firefox or Safari). Choose it and click Play. The first start copies
your archives into the browser, which takes a minute; later starts reuse
them. It runs on this computer only.

Host online: choose a folder both players may download and keep. Only the
server needs Tailscale. If Tailscale needs first-time Funnel approval, the
window shows its address. Local two-player preview tries the two-player
room on this computer only.

Keep your private link. Send the guest link and password separately.
Each player opens their link in Chrome or Edge, types their display name
and the shared password. Join and load game prepares the local files.

The login page is public while the internet room is running. Anyone with
both secrets can take a free seat and download files. Sign out to switch
devices. End room stops sharing. Restart for new links and a new password.
Use Clear local files before signing out to remove cached downloads.

The game's main menu opens first: Single, then Campaign or Skirmish,
starts single player; Options, then Audio, sets the music. Press Escape to
close the menu, and Menu in the header opens it again. In a local preview,
select Prepare this computer and wait for the check.

Online, the host chooses a map and mode once both players have prepared
their files. Single player prepares files and suggests a map automatically.
Use Campaign co-op on a mission with starting units, Allied skirmish for
two bases against AI, or Deathmatch for a duel. Click Start battle.
Left-click selects, and left-click on the ground or an enemy orders the
selection. Drag to select several. Right-click drops the selection.
Arrow keys or the minimap move the view. Select a commander to build.
Music plays from the music folder beside your archives, if there is one,
or from files you pick under Music.
Battles play on the engine's own simulation: its pathfinding, weapons,
economy, features and wrecks, and its computer player in skirmish. Units
are drawn as their scripts pose them, inside the game's own interface
from your art. Single, then Skirmish opens the skirmish setup screen;
Single, then Campaign opens every campaign your archives hold, with each
mission's briefing and narration, and the mission's own conditions decide
it. In single player, Save keeps the game in this browser and the saved
games list Load. The = and - keys change the game speed for both players,
and Enter opens chat between the two seats.
Game files are not included. Source and licence information:
https://github.com/LimLim24/TA-COOP/tree/main
""" + PYTHON,
        )
    with zipfile.ZipFile("TA-COOP-Browser-Battles.zip") as check:
        if check.testzip() is not None:
            raise ValueError("Corrupt room package")


if __name__ == "__main__":
    build("--without-engine" not in sys.argv[1:])
