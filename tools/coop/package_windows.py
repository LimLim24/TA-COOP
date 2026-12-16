# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Assemble the portable Windows x64 game from verified upstream binaries."""

import hashlib
from pathlib import Path, PurePosixPath
import shutil
import tarfile
import urllib.request
import zipfile

HERE = Path(__file__).resolve().parent
CACHE = Path("cache")
GAME = "https://github.com/open-annihilation/open-annihilation/releases/download/v0.9.7/open-annihilation-v0.9.7-windows-x64.zip"
PYTHON = "https://github.com/astral-sh/python-build-standalone/releases/download/20261211/cpython-3.12.16%2B20261211-x86_64-pc-windows-msvc-install_only_stripped.tar.gz"
OUTPUT = Path("TA-COOP-Windows-x64.zip")


def obtain(name, url, digest):
    CACHE.mkdir(exist_ok=True)
    path = CACHE / name
    if not path.exists():
        with urllib.request.urlopen(url, timeout=120) as response, path.open("wb") as out:
            shutil.copyfileobj(response, out)
    with path.open("rb") as source:
        if hashlib.file_digest(source, "sha256").hexdigest() != digest:
            path.unlink()
            raise ValueError("Checksum failed for " + name)
    return path


def build():
    binary = HERE.parents[1] / "build-windows/open-annihilation.exe"
    if not binary.is_file():
        raise FileNotFoundError("Build oa-game with tools/build_windows.sh first.")
    engine = obtain("game.zip", GAME, "c07221e73b213ef8d1f030ac27710c75d3eb19f4f20c15fd07ea7922c31efd58")
    runtime = obtain("runtime.tar.gz", PYTHON, "7e10570ab4d0c7b21560f86ddf8b2214f4192a9ec4428c57b8250adab68755cd")
    root = "TA-COOP/"
    with zipfile.ZipFile(OUTPUT, "w", zipfile.ZIP_DEFLATED, compresslevel=5) as out:
        with zipfile.ZipFile(engine) as game:
            for entry in game.infolist():
                if not entry.is_dir() and not entry.filename.endswith("/open-annihilation.exe"):
                    out.writestr(root + "engine/" + entry.filename.split("/", 1)[1], game.read(entry))
        out.write(binary, root + "engine/open-annihilation.exe")
        with tarfile.open(runtime) as archive:
            for entry in archive:
                if entry.isfile():
                    out.writestr(root + entry.name, archive.extractfile(entry).read())
        for name in ("editions.py", "native.py", "relay.py", "tailnet.py", "game_data.py", "portable.py", "guest.html", "host.py", "launch.py", "README.md"):
            out.write(HERE / name, root + "coop/" + name)
        out.write(HERE.parents[1] / "LICENSE", root + "coop/LICENSE")
        for name, option in (("Host native co-op", "--native-host"), ("Join native co-op", "--native-join"), ("Tailscale relay", "--relay"), ("Make game data", "--pack"), ("Play", ""), ("Host co-op", "--host"), ("Change game folder", "--choose")):
            script = ('@echo off\r\nsetlocal\r\ncd /d "%~dp0"\r\n'
                      'if not exist "python\\pythonw.exe" (echo Extract the entire ZIP first. & pause & exit /b 1)\r\n'
                      'set "PYTHONHOME="\r\nset "PYTHONPATH="\r\n'
                      'set "TCL_LIBRARY=%~dp0python\\tcl\\tcl8.6"\r\n'
                      'set "TK_LIBRARY=%~dp0python\\tcl\\tk8.6"\r\n'
                      'start "" "python\\pythonw.exe" -E -s -B "coop\\portable.py" ' + option + '\r\n')
            out.writestr(root + name + ".cmd", script)
        out.writestr(root + "Game Data/Put your original archives here.txt",
                     "Optional. Play can also open your existing Total Annihilation folder.\r\n")
        out.writestr(root + "Start here.txt",
                     "Extract everything first. Double-click Play for single player.\r\n"
                     "Put TA-Data.zip beside Play.cmd or run Make game data.cmd once. Keep TA-Data.zip private.\r\n"
                     "Native beta: run Host native co-op.cmd and Join native co-op.cmd on separate Tailscale PCs.\r\n"
                     "Use matching TA-Data.zip files. Copy the private invite into Join. Optional: pass it through Tailscale relay.cmd first.\r\n"
                     "Both choose Single Player > New Campaign, same side and difficulty. Leave launchers running.\r\n"
                     "Share one army. Avoid saves, cheats and queue edits. Restart both games if disconnected.\r\n"
                     "Browser mode only - Host co-op: choose Tailscale or a LAN address. To use a separate server, open Tailscale relay.cmd there and paste the host link.\r\n"
                     "Copy the invite to player two. The guest uses a browser tactical map.\r\n"
                     "Choose Single Player > New Campaign on the host. Exit the game to stop sharing.\r\n"
                     "This build uses a custom Open Annihilation build and portable Python 3.12.16.\r\n"
                     "Engine source: https://github.com/LimLim24/TA-COOP/tree/native-campaign\r\n"
                     "Runtime: " + PYTHON + "\r\n")
    with zipfile.ZipFile(OUTPUT) as package:
        names = set(package.namelist())
        for path in ("coop/editions.py", "Host native co-op.cmd", "Join native co-op.cmd", "coop/native.py", "Tailscale relay.cmd", "coop/relay.py", "coop/tailnet.py", "Make game data.cmd", "coop/game_data.py", "Play.cmd", "Host co-op.cmd", "engine/open-annihilation.exe", "python/pythonw.exe",
                     "python/python.exe", "python/DLLs/_tkinter.pyd", "python/tcl/tcl8.6/init.tcl",
                     "python/tcl/tk8.6/tk.tcl", "coop/portable.py", "coop/guest.html"):
            if root + path not in names:
                raise ValueError("Incomplete bundle: " + path)
        if any(".." in PurePosixPath(p).parts or not p.startswith(root) for p in names):
            raise ValueError("Unexpected archive path")
        if package.testzip() is not None:
            raise ValueError("Corrupt ZIP")


if __name__ == "__main__":
    build()
