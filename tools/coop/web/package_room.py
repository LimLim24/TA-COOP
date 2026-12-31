# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Bundle the window and the engine page with portable Windows Python and no player data."""

import os
from pathlib import Path
import sys
import tarfile
import zipfile

WEB = Path(__file__).resolve().parent
ROOT = WEB.parents[2]
sys.path.insert(0, str(WEB.parent))
from package_windows import PYTHON, obtain
import large_art
import updates

# The window and what starts the game's server: never tests or checks.
RUNTIME = (
    "room.py",
    "room_window.py",
    "open_game.py",
    "game_look.py",
    "large_art.py",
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
    # The original engine's own game for the browser (engine-app/build.sh),
    # which the room serves (engine-app/serve.py): its page from the sources
    # and its build's script, module and packed files (fonts and licences,
    # no game data). Without it (--without-engine, for the Windows check,
    # whose job cannot wait for the build) the window opens and Play says
    # the game is not built.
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
        for name in ("LICENSE", "COPYRIGHT"):
            out.write(ROOT / name, name)
        # The release this build belongs to, which the window compares with
        # GitHub's newest; a build outside a release never offers an update.
        tag = os.environ.get("RELEASE_TAG") or "v0.0.0"
        updates.version(tag)
        out.writestr("version.txt", tag)
        out.write(ROOT / "tools/coop/updates.py", "tools/coop/updates.py")
        for path in app:
            out.write(path, path.relative_to(ROOT))
        if app:
            for name in ENGINE_APP_PAGE:
                out.write(
                    WEB / "engine-app" / name, (ENGINE_APP / name).relative_to(ROOT)
                )
        for name in ("serve.py", "page_network.py"):
            out.write(WEB / "engine-app" / name, f"tools/coop/web/engine-app/{name}")
        for name in RUNTIME:
            path = WEB / name
            out.write(path, path.relative_to(ROOT))
        # The computer player the Hard seats play, which the server gives the
        # page (engine-app/serve.py BRAIN).
        for name in ("oabrain.yaml", "brain.lua"):
            out.write(ROOT / "brains" / "warlord" / name, f"brains/warlord/{name}")
        # The larger pictures of the game's menu art, as the one archive the
        # server gives the game (large_art.py). PNG files are packed already.
        pictures = large_art.packed()
        if pictures is not None:
            out.writestr(
                zipfile.ZipInfo(f"tools/coop/web/{large_art.ARCHIVE_NAME}"),
                pictures,
                zipfile.ZIP_STORED,
            )
        with tarfile.open(runtime) as archive:
            for item in archive:
                if item.isfile():
                    out.writestr(item.name, archive.extractfile(item).read())
        out.writestr("Start battle room.cmd", START.replace("\n", "\r\n"))
        out.writestr(
            "Start here.txt",
            """TA-COOP for Windows x64

Extract the whole folder. Run Start battle room.cmd. Choose the folder of
your Total Annihilation game files and click Start the server.

The window shows a link and a password. Give both to the people you are
playing with: they open the link in Chrome or Edge 137 or newer (not
Firefox or Safari), type the password, and play from this computer in their
own browser. Play on this computer opens the game for you in Chrome or
Edge, whichever browser is your default, already signed in.

On the game's page: Play alone is the game's own menu, with skirmish and
the campaigns. Host a multiplayer game opens the battle room; the others
then see Join. In the battle room everyone ticks Go and the host clicks
Start Game. The first start copies the game files into the browser, which
takes a minute. Click in the game for full screen; F11 leaves and returns.

The link needs Tailscale on this computer only (tailscale.com); on first
use the window shows Tailscale's approval page. Without Tailscale the game
still plays on this computer. Anyone with the link and the password can
download your game files, so share them only with the people you play
with. The password is new each time the server starts. Stop the server
ends it.

Game files are not included. Source and licence information:
https://github.com/LimLim24/TA-COOP/tree/main
""" + PYTHON,
        )
    with zipfile.ZipFile("TA-COOP-Browser-Battles.zip") as check:
        if check.testzip() is not None:
            raise ValueError("Corrupt room package")


if __name__ == "__main__":
    build("--without-engine" not in sys.argv[1:])
