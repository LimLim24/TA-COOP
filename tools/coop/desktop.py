# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Installed Windows launcher. Keep game data and preferences outside each build."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
from tkinter import Tk, StringVar, filedialog, messagebox, ttk

from game_data import unpack
from portable import ROOT, ENGINE, SETTING, candidates, installed
import updates
import editions

VERSION = (ROOT / "version.txt").read_text().strip()
HOME = SETTING.parent
for name, folder in (("TK_LIBRARY", "tk8.6"), ("TCL_LIBRARY", "tcl8.6")):
    os.environ[name] = str(ROOT / "python" / "tcl" / folder)


def remember(path):
    if not installed(path):
        raise ValueError("Choose the original game folder containing totala1.hpi.")
    HOME.mkdir(parents=True, exist_ok=True)
    SETTING.write_text(str(path), encoding="utf-8")


def import_data(pack):
    HOME.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=HOME) as work:
        folder = Path(work) / "data"
        folder.mkdir()
        unpack(pack, folder)
        destination = HOME / ("Data-" + Path(work).name)
        folder.rename(destination)
        remember(destination)
        return destination


def main():
    root = Tk()
    root.title("TA-COOP")
    root.resizable(False, False)
    root.configure(bg="#101920")
    style = ttk.Style()
    style.theme_use("clam")
    style.configure(
        "TButton",
        background="#243642",
        foreground="#ffffff",
        borderwidth=0,
        padding=11,
        font=("Segoe UI", 11, "bold"),
    )
    style.map(
        "TButton",
        background=[("active", "#375365")],
        foreground=[("disabled", "#8195a0")],
    )
    style.configure("Play.TButton", background="#ffb54a", foreground="#101920")
    style.map("Play.TButton", background=[("active", "#ffd18a")])
    style.configure(
        "TLabel", background="#101920", foreground="#b6cbd6", font=("Segoe UI", 10)
    )
    style.configure("TFrame", background="#101920")
    box = ttk.Frame(root, padding=24)
    box.grid()
    for col in (0, 1):
        box.columnconfigure(col, uniform="buttons", minsize=208)
    ttk.Label(
        box, text="TA-COOP", font=("Segoe UI", 25, "bold"), foreground="white"
    ).grid(row=0, column=0, sticky="w")
    ttk.Label(box, text=VERSION, foreground="#ffb54a").grid(row=0, column=1, sticky="e")
    folder = next((p for p in candidates() if installed(p)), None)
    location = StringVar()
    status = StringVar()
    pending = None
    busy = False
    checking = False
    actions = []

    def refresh():
        location.set(
            editions.description(folder) + "\n" + str(folder)
            if folder
            else "Choose a Steam, GOG, disc install or 1997 demo folder."
        )
        for button in actions:
            button.configure(state="disabled" if busy else "normal")
        update.configure(
            state="disabled" if checking or busy else "normal",
            text="Install " + pending[0] if pending else "Check for updates",
        )

    def choose():
        nonlocal folder
        path = filedialog.askdirectory(
            parent=root,
            title="Select a Total Annihilation installation or demo folder",
            mustexist=True,
        )
        if path:
            try:
                found = editions.resolve(Path(path))
                if not found:
                    raise ValueError(
                        "Choose a folder with totala1.hpi or the original 1997 demo installer."
                    )
                remember(found)
                folder = found
                refresh()
            except (OSError, ValueError) as error:
                messagebox.showerror("Game data", str(error), parent=root)

    def job(work, done):
        def run():
            try:
                result = work()
            except Exception as error:
                root.after(0, done, None, str(error))
            else:
                root.after(0, done, result, None)

        threading.Thread(target=run, daemon=True).start()

    def load():
        nonlocal busy
        pack = filedialog.askopenfilename(
            parent=root,
            title="Import existing game data once",
            filetypes=[("Game data", "*.zip")],
        )
        if not pack:
            return
        busy = True
        refresh()
        location.set("Importing archives…")

        def loaded(result, error):
            nonlocal folder, busy
            if error:
                messagebox.showerror("Import failed", error, parent=root)
            else:
                folder = result
            busy = False
            refresh()

        job(lambda: import_data(pack), loaded)

    def launch(mode):
        nonlocal busy
        if mode != "--relay" and (not folder or not installed(folder)):
            choose()
            if not folder or not installed(folder):
                return
        args = [
            str(ROOT / "python" / "pythonw.exe"),
            "-E",
            "-s",
            "-B",
            str(ROOT / "coop" / "portable.py"),
            mode,
        ]
        if mode != "--relay":
            args.extend(["--installed-folder", str(folder)])

        def finish(code, error):
            nonlocal busy
            root.deiconify()
            busy = False
            refresh()
            if error:
                messagebox.showerror("Launch failed", error, parent=root)

        busy = True
        refresh()
        root.withdraw()
        job(lambda: subprocess.call(args, cwd=ROOT), finish)

    def checked(result, error):
        nonlocal pending, checking
        checking = False
        pending = result
        status.set(
            ("GitHub • " + str(error)[:95])
            if error
            else ("Update available • " + result[0] if result else "Up to date")
        )
        refresh()

    def check():
        nonlocal busy, checking
        if pending is None:
            checking = True
            status.set("Checking GitHub…")
            refresh()
            job(lambda: updates.latest(VERSION), checked)
            return
        if not messagebox.askyesno(
            "TA-COOP", f"Download {pending[0]} from GitHub and open setup?", parent=root
        ):
            return
        busy = True
        refresh()

        def install():
            with tempfile.TemporaryDirectory() as work:
                exe = updates.download(
                    pending,
                    work,
                    lambda n: root.after(0, status.set, f"Downloading • {n}%"),
                )
                return subprocess.run([str(exe)], cwd=work, check=True).returncode

        def installed(code, error):
            nonlocal busy
            busy = False
            if error:
                status.set("Update failed. You can keep playing.")
                messagebox.showerror("Update", error, parent=root)
                refresh()
            else:
                root.destroy()

        job(install, installed)

    def button(label, row, col, cmd, wide=False):
        b = ttk.Button(
            box, text=label, command=cmd, style="Play.TButton" if wide else "TButton"
        )
        b.grid(
            row=row,
            column=col,
            columnspan=2 if wide else 1,
            sticky="ew",
            padx=3,
            pady=4,
        )
        actions.append(b)
        return b

    button("Play single player", 1, 0, lambda: launch("--solo"), True)
    button("Host co-op", 2, 0, lambda: launch("--native-host"))
    button("Join co-op", 2, 1, lambda: launch("--native-join"))
    button("Tailscale relay", 3, 0, lambda: launch("--relay"))
    button("Host browser game", 3, 1, lambda: launch("--host"))
    ttk.Label(
        box, text="GAME DATA", foreground="#ffb54a", font=("Segoe UI", 9, "bold")
    ).grid(row=4, column=0, sticky="w", pady=(18, 2))
    ttk.Label(box, textvariable=location, wraplength=410).grid(
        row=5, column=0, columnspan=2, sticky="w", pady=(0, 6)
    )
    button("Choose folder", 6, 0, choose)
    button("Import old ZIP", 6, 1, load)
    ttk.Label(box, textvariable=status, wraplength=195).grid(
        row=7, column=0, sticky="w", pady=(12, 0)
    )
    update = button("Check for updates", 7, 1, check)
    refresh()
    if "--check" in sys.argv:
        root.withdraw()
        root.update()
        root.destroy()
        subprocess.run([str(ENGINE), "--version"], check=True, cwd=ENGINE.parent)
        return
    root.protocol("WM_DELETE_WINDOW", lambda: None if busy else root.destroy())
    root.after(100, check)
    root.mainloop()


if __name__ == "__main__":
    main()
