# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Start an extracted Windows room package's room.py and press its window's buttons.

check_windows.py runs this file with the package's own pythonw, with the
launcher's flags, from the package's folder, in place of a person at the
window:

    python\\pythonw.exe -E -s -B check_windows_driver.py PACKAGE FOLDER CONTROL

The room's modules are imported from PACKAGE, never from beside this file.
The folder dialog answers FOLDER and the browser the window opens is
replaced by a file in CONTROL holding the address, which the check opens
in its own browser. Everything else, the window included, is the package's.

Commands arrive in CONTROL as command-N.txt, one word each, and each gets
a reply-N.json: choose (the Choose button), pick:MODE (a tile of How to
play), go (Play or Open room), open (Open game or Open my room), state
(what the window shows) and end (End room). Nothing here is shipped in
the package.
"""

import ctypes
import json
import os
from pathlib import Path
import sys
import time
import traceback

PACKAGE, FOLDER, CONTROL = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3])
# This file's folder holds a checkout's room.py: the package's comes first.
sys.path[0] = str(PACKAGE / "tools" / "coop" / "web")

LOG = open(CONTROL / "driver.log", "a", encoding="utf8", buffering=1)


def note(*words):
    print(time.strftime("%H:%M:%S"), *words, file=LOG)


def write(name, value):
    """Write a JSON file whole, so the check never reads half of one."""
    part = CONTROL / (name + ".part")
    part.write_text(json.dumps(value, indent=1), encoding="utf8")
    os.replace(part, CONTROL / name)


def widgets(parent):
    for child in parent.winfo_children():
        yield child
        yield from widgets(child)


def button(window, *texts):
    import tkinter as tk

    for widget in widgets(window.root):
        if isinstance(widget, tk.Button) and widget.cget("text") in texts:
            return widget
    raise LookupError("No button " + " or ".join(texts))


def shown(window):
    """What the window shows: its heading, rows, seats and log."""
    import tkinter as tk

    texts, rows, log = [], [], ""
    for widget in widgets(window.root):
        if isinstance(widget, tk.Canvas):
            texts += [
                widget.itemcget(item, "text")
                for item in widget.find_all()
                if widget.type(item) == "text"
            ]
        elif isinstance(widget, tk.Label):
            texts.append(widget.cget("text"))
        elif isinstance(widget, tk.Entry):
            rows.append(widget.get())
        elif isinstance(widget, tk.Text):
            log = widget.get("1.0", "end").strip()
    seats = {
        key: [name.cget("text"), state.cget("text")]
        for key, (name, state) in getattr(window, "seat", {}).items()
        if name.winfo_exists()
    }
    return dict(
        title=window.root.title(),
        texts=[t for t in texts if t],
        entries=rows,
        rows=[list(r) for r in (window.room or {}).get("rows", [])],
        seats=seats,
        log=log,
        mode=window.mode,
        folder=window.folder,
        live=window.room is not None,
    )


def run(window, command):
    if command == "choose":
        button(window, "Choose…").invoke()
        assert window.folder == FOLDER, window.folder
    elif command.startswith("pick:"):
        mode = command[5:]
        tile = window.choice[mode][0]
        tile.event_generate("<Button-1>")
        window.root.update()
        assert window.mode == mode, window.mode
    elif command == "go":
        button(window, "Play  →", "Open room  →").invoke()
    elif command == "open":
        button(window, "Open game  →", "Open my room  →").invoke()
    elif command == "end":
        button(window, "End room").invoke()
        return {}
    elif command != "state":
        raise ValueError("Unknown command " + command)
    return shown(window)


def poll(window):
    for path in sorted(CONTROL.glob("command-*.txt")):
        number = path.stem.split("-")[1]
        command = path.read_text(encoding="utf8").strip()
        path.unlink()
        note("command", number, command)
        try:
            reply = dict(ok=True, shown=run(window, command))
        except Exception:
            reply = dict(ok=False, error=traceback.format_exc())
            note(reply["error"])
        write(f"reply-{number}.json", reply)
        if command == "end":
            return
    if not window.closing:
        window.root.after(150, poll, window)


def main():
    import webbrowser
    from tkinter import filedialog

    import room
    import room_window

    opened = []

    def open_in_check(url, *_args, **_kwargs):
        opened.append(url)
        write(f"open-{len(opened) - 1}.json", dict(url=url))
        note("browser asked for", url.split("#")[0])
        return True

    webbrowser.open = open_in_check
    filedialog.askdirectory = lambda **_kwargs: FOLDER
    original = room_window.RoomWindow.__init__

    def start_polling(window, *args, **kwargs):
        original(window, *args, **kwargs)
        window.root.after(150, poll, window)

    room_window.RoomWindow.__init__ = start_polling
    write(
        "started.json",
        dict(
            pid=os.getpid(),
            executable=sys.executable,
            # pythonw has no console: no window behind the room's.
            console=(
                ctypes.windll.kernel32.GetConsoleWindow() if os.name == "nt" else None
            ),
            stdout=sys.stdout is not None,
            room=room.__file__,
            room_window=room_window.__file__,
            flags=dict(
                ignore_environment=sys.flags.ignore_environment,
                no_user_site=sys.flags.no_user_site,
                dont_write_bytecode=sys.flags.dont_write_bytecode,
            ),
            tcl=os.environ.get("TCL_LIBRARY"),
        ),
    )
    room.main()
    note("room.main returned")


if __name__ == "__main__":
    try:
        main()
    except BaseException:
        note(traceback.format_exc())
        raise SystemExit(3)
