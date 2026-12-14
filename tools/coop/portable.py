# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Windows entry point for the portable campaign package."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
from tkinter import Tk, filedialog, messagebox

from host import command
from launch import main as show_host

ROOT = Path(__file__).resolve().parent.parent
ENGINE = ROOT / "engine" / "open-annihilation.exe"
SETTING = Path(os.environ.get("LOCALAPPDATA", Path.home())) / "TA-COOP" / "folder.txt"


def usable(folder):
    try:
        return any(p.is_file() and p.name.lower() == "totala1.hpi" for p in folder.iterdir())
    except (OSError, ValueError):
        return False


def candidates():
    yield ROOT / "Game Data"
    yield ROOT
    yield ROOT.parent
    try:
        saved = SETTING.read_text(encoding="utf-8").strip()
        if saved and Path(saved).is_absolute():
            yield Path(saved)
    except (OSError, UnicodeError):
        pass
    for base in ("C:\\", os.environ.get("ProgramFiles(x86)"), os.environ.get("ProgramFiles")):
        if base:
            for name in ("Total Annihilation", "Total Annihilation - Commander Pack",
                         "Total Annihilation - Commander Pack (GOG)"):
                for sub in ("GOG Games", "Steam/steamapps/common", "Cavedog", ""):
                    yield Path(base) / sub / name


def pick():
    root = Tk()
    root.withdraw()
    try:
        while True:
            selected = filedialog.askdirectory(
                title="Select your Total Annihilation folder containing TOTala1.hpi",
                mustexist=True, parent=root)
            if not selected:
                return None
            folder = Path(selected)
            if usable(folder):
                try:
                    SETTING.parent.mkdir(parents=True, exist_ok=True)
                    SETTING.write_text(str(folder), encoding="utf-8")
                except OSError:
                    messagebox.showwarning("TA-COOP", "Could not remember this folder for next time.")
                return folder
            messagebox.showerror("Game data missing", "Select the folder containing totala1.hpi.")
    finally:
        root.destroy()


def start():
    if not ENGINE.is_file():
        raise FileNotFoundError("Extract the complete TA-COOP ZIP before playing.")
    if "--check" in sys.argv:
        root = Tk()
        root.withdraw()
        root.update()
        root.destroy()
        subprocess.run([str(ENGINE), "--version"], check=True, cwd=ENGINE.parent)
        return
    folder = next((p for p in candidates() if usable(p)), None)
    if folder is None or "--choose" in sys.argv:
        folder = pick()
    if folder is None:
        return
    if "--host" in sys.argv:
        show_host(ENGINE, folder)
        return
    with tempfile.TemporaryDirectory(prefix="ta-campaign-") as empty:
        # Use the same archive mounting order as the mission checks, without the guest pipe.
        args = command(ENGINE, None, folder, empty, guest=False)
        subprocess.run(args, cwd=ENGINE.parent, check=True)


if __name__ == "__main__":
    try:
        start()
    except Exception as error:
        if "--check" in sys.argv:
            raise
        messagebox.showerror("TA-COOP could not start", str(error))
        sys.exit(1)
