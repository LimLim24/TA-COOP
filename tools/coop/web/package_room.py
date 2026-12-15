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

START = r"""@echo off
setlocal
cd /d "%~dp0"
set "TCL_LIBRARY=%~dp0python\tcl\tcl8.6"
set "TK_LIBRARY=%~dp0python\tcl\tk8.6"
"python\python.exe" -E -s -B "tools\coop\web\room.py"
if errorlevel 1 pause
"""


def build():
    runtime = obtain(
        "runtime.tar.gz",
        PYTHON,
        "7e10570ab4d0c7b21560f86ddf8b2214f4192a9ec4428c57b8250adab68755cd",
    )
    with zipfile.ZipFile("TA-COOP-Map-Room.zip", "w", zipfile.ZIP_DEFLATED) as out:
        for name in ("LICENSE", "COPYRIGHT", "build-web/reader.wasm"):
            out.write(ROOT / name, name)
        for name in (
            "room.py",
            "server.py",
            "README.md",
            "public/index.html",
            "public/app.js",
            "public/atlas.js",
            "public/worker.js",
            "public/reader.js",
            "public/style.css",
        ):
            path = WEB / name
            out.write(path, path.relative_to(ROOT))
        with tarfile.open(runtime) as archive:
            for item in archive:
                if item.isfile():
                    out.writestr(item.name, archive.extractfile(item).read())
        out.writestr("Start map room.cmd", START.replace("\n", "\r\n"))
        out.writestr(
            "Start here.txt",
            """TA-COOP   /   Shared map preview for Windows x64

Extract the entire folder on the server. Double-click Start map room.cmd.
Choose a dedicated folder of TA game archives you can share with both players.
For a local test leave the address blank. Sign in with the displayed host code.
Try the guest code in another browser profile. Select Prepare this computer.

For remote use set up a private Tailscale HTTPS proxy to 127.0.0.1:8085 first.
Enter both players' separate Tailscale sign-in emails when prompted.
Each person needs the matching code too. Use Tailscale Serve only.
See tools/coop/web/README.md. This program makes no network configuration changes.
Each launch generates two new codes. Browser caches persist after logout.
To erase cached files open Archive details and choose Clear local files.

Map viewing and shared pins work. No mission simulation or unit controls yet.
Game files are not included. Source and licence information:
https://github.com/LimLim24/TA-COOP/tree/private-room
""" + PYTHON,
        )
    with zipfile.ZipFile("TA-COOP-Map-Room.zip") as check:
        if check.testzip() is not None:
            raise ValueError("Corrupt room package")


if __name__ == "__main__":
    build()
