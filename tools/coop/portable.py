# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Windows entry point for the portable campaign package."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
from tkinter import Tk, filedialog, messagebox

from game_data import NAME, find_pack, make_pack, unpack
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
    if "--relay" in sys.argv:
        from relay import desktop
        desktop()
        return
    if not ENGINE.is_file():
        raise FileNotFoundError("Extract the complete TA-COOP ZIP before playing.")
    if "--check" in sys.argv:
        root = Tk()
        root.withdraw()
        root.update()
        root.destroy()
        subprocess.run([str(ENGINE), "--version"], check=True, cwd=ENGINE.parent)
        return
    if "--installed-folder" in sys.argv:
        folder = Path(sys.argv[sys.argv.index("--installed-folder") + 1])
        if not usable(folder):
            raise ValueError("The selected game folder is unavailable.")
        play(folder)
        return
    pack = find_pack(ROOT)
    if "--pack" in sys.argv:
        folder = next((p for p in candidates() if usable(p)), None) or pick()
        if folder:
            make_pack(folder, ROOT / NAME)
            messagebox.showinfo("TA-COOP", f"Created {NAME} beside Play.cmd. Keep it for future releases.")
        return
    if pack and "--choose" not in sys.argv:
        with tempfile.TemporaryDirectory(prefix="ta-data-") as directory:
            unpack(pack, directory)
            play(Path(directory))
        return
    folder = next((p for p in candidates() if usable(p)), None)
    if "--choose" in sys.argv:
        folder = pick()
    if folder is None:
        messagebox.showinfo("TA-COOP", f"Place {NAME} next to Play.cmd or run Make game data.cmd once.")
        return
    play(folder)


def play(folder):
    if "--native-host" in sys.argv or "--native-join" in sys.argv:
        from native import desktop
        desktop(ENGINE, folder, "--native-join" in sys.argv)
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
