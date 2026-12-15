# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""The host's window: choose the archives, open the room, hand out its links, end it.

One window in the browser room's colours takes the place of the console and
the system dialogs. It has three screens: setup, opening (with the lines
Tailscale prints, so a first-time approval address is not lost) and open
(links, password, who is connected). The window only draws and asks; room.py
gives it the work to run. Run this file for a preview of each screen with
made-up values: `python room_window.py [setup|opening|open]`.
"""

import math
import os
import queue
import re
import sys
import threading
from pathlib import Path


def _point_tk_at_its_scripts():
    """The portable Python keeps Tcl and Tk beside it; say so before tkinter loads."""
    for variable, name in (("TCL_LIBRARY", "tcl8.6"), ("TK_LIBRARY", "tk8.6")):
        folder = Path(sys.base_prefix) / "tcl" / name
        if variable not in os.environ and folder.is_dir():
            os.environ[variable] = str(folder)


_point_tk_at_its_scripts()
import tkinter as tk
from tkinter import filedialog
from tkinter import font as tkfont

# The browser room's palette (public/style.css).
PAGE = "#0e1418"
CARD = "#192329"
WELL = "#10181d"
LINE = "#34444b"
EDGE = "#53646b"
TEXT = "#eef4f5"
MUTED = "#b3c3c9"
AMBER = "#ffb54a"
AMBER_LIT = "#ffc672"
INK = "#181c20"
CONTOUR = "#2b4049"
ALERT = "#ffc4a2"
GREEN = "#7fd6a0"

ADDRESS = re.compile(r"https://[^\s]+")


class RoomWindow:
    """The window and its three screens.

    `start(folder, online, say)` runs on a worker thread, reports lines
    through `say` and returns what the open screen shows: a dict with `rows`
    (label, value pairs), `note`, `open` (the address the host's browser
    goes to) and `seats` (a callable giving each seat's name and state). It
    raises ValueError or OSError with a message for the host. `stop()` ends
    whatever start began; it is called once, from the window's thread.
    """

    def __init__(self, start, stop):
        self.start, self.stop = start, stop
        self.events = queue.Queue()
        self.room = None
        self.folder = None
        self.online = True
        self.closing = False
        self._sharpen()
        self.root = tk.Tk()
        self.root.title("TA-COOP  ·  Host server")
        self.root.configure(bg=PAGE)
        self.unit = self.root.winfo_fpixels("1p")  # screen pixels to a point
        families = set(tkfont.families(self.root))
        pick = lambda names: next((n for n in names if n in families), names[-1])
        self.sans = pick(("Segoe UI", "Inter", "DejaVu Sans", "Helvetica"))
        self.mono = pick(("Cascadia Mono", "Consolas", "DejaVu Sans Mono", "Courier"))
        self.root.minsize(self.px(560), self.px(430))
        self.root.protocol("WM_DELETE_WINDOW", self.close)
        self._frame()
        self.show_setup()
        self.root.after(100, self._drain)

    @staticmethod
    def _sharpen():
        """Ask Windows to draw the window at the screen's own scale."""
        try:
            import ctypes

            ctypes.windll.shcore.SetProcessDpiAwareness(1)
        except (ImportError, AttributeError, OSError):
            pass

    def px(self, points):
        return int(round(points * self.unit))

    def font(self, size, weight="normal", mono=False):
        return (self.mono if mono else self.sans, size, weight)

    # The frame every screen sits in.

    def _frame(self):
        outer = tk.Frame(self.root, bg=PAGE)
        outer.pack(fill="both", expand=True, padx=self.px(18), pady=self.px(14))
        head = tk.Frame(outer, bg=PAGE)
        head.pack(fill="x", pady=(0, self.px(10)))
        brand = tk.Frame(head, bg=PAGE)
        brand.pack(side="left")
        for text, colour in (("TA", TEXT), (" / ", AMBER), ("CO-OP", TEXT)):
            tk.Label(
                brand, text=text, bg=PAGE, fg=colour, font=self.font(13, "bold")
            ).pack(side="left")
        tk.Label(
            head,
            text="H O S T   S E R V E R",
            bg=PAGE,
            fg=MUTED,
            font=self.font(8, "bold", mono=True),
        ).pack(side="right")
        card = tk.Frame(outer, bg=CARD, highlightthickness=1, highlightbackground=LINE)
        card.pack(fill="both", expand=True)
        self.body = tk.Frame(card, bg=CARD)
        self.body.pack(
            fill="both", expand=True, padx=self.px(22), pady=(0, self.px(20))
        )
        tk.Label(
            outer,
            bg=PAGE,
            fg=MUTED,
            font=self.font(8),
            anchor="w",
            text="Game files are never included. End the room to stop sharing.",
        ).pack(fill="x", pady=(self.px(8), 0))

    def _contours(self, canvas, width, height):
        """The browser room's contour lines, across the right of a heading."""
        canvas.delete("contour")
        cx, cy = width * 0.84, height * 0.3
        scale = width / 1000
        for n in range(34):
            points = []
            for j in range(0, 301, 5):
                a = j * math.pi / 150
                r = (32 + 13 * n) * (
                    1 + 0.12 * math.sin(a * 4 + n / 14) + 0.08 * math.cos(7 * a)
                )
                points += [
                    cx + r * math.cos(a) * scale,
                    cy + 0.75 * r * math.sin(a) * scale,
                ]
            # Fainter toward the left, where the title is read.
            shade = "#22323a" if n > 22 else CONTOUR
            canvas.create_line(*points, fill=shade, smooth=True, tags="contour")
        canvas.tag_lower("contour")

    def _clear(self):
        for child in self.body.winfo_children():
            child.destroy()

    # Parts the screens are made of.

    def _heading(self, badge, title, lead):
        band = tk.Canvas(
            self.body, bg=CARD, height=self.px(84), highlightthickness=0, bd=0
        )
        band.pack(fill="x")
        band.create_text(
            0,
            self.px(30),
            text=badge,
            fill=AMBER,
            anchor="w",
            font=self.font(8, "bold", mono=True),
        )
        band.create_text(
            0,
            self.px(58),
            text=title,
            fill=TEXT,
            anchor="w",
            font=self.font(22, "bold"),
        )
        band.bind("<Configure>", lambda e: self._contours(band, e.width, e.height))
        tk.Label(
            self.body,
            text=lead,
            bg=CARD,
            fg=MUTED,
            anchor="w",
            justify="left",
            font=self.font(10),
            wraplength=self.px(500),
        ).pack(fill="x", pady=(0, self.px(12)))

    def _caption(self, parent, text):
        return tk.Label(
            parent,
            text=text.upper(),
            bg=parent["bg"],
            fg=MUTED,
            anchor="w",
            font=self.font(8, "bold", mono=True),
        )

    def _button(self, parent, text, command, primary=False, width=None):
        colours = (AMBER, INK, AMBER_LIT) if primary else (WELL, TEXT, LINE)
        button = tk.Button(
            parent,
            text=text,
            command=command,
            bg=colours[0],
            fg=colours[1],
            activebackground=colours[2],
            activeforeground=colours[1],
            disabledforeground=EDGE,
            relief="flat",
            bd=0,
            cursor="hand2",
            highlightthickness=0 if primary else 1,
            highlightbackground=EDGE,
            font=self.font(10, "bold"),
            padx=self.px(14),
            pady=self.px(7),
        )
        if width:
            button.configure(width=width)
        button.bind(
            "<Enter>",
            lambda _e: button["state"] != "disabled"
            and button.configure(bg=colours[2]),
        )
        button.bind("<Leave>", lambda _e: button.configure(bg=colours[0]))
        return button

    # Setup: which archives, and for whom.

    def show_setup(self, problem=""):
        self._clear()
        self._heading(
            "01   /   SET UP",
            "Open a battle room",
            "Choose the game archives both players may download, then how they reach this computer.",
        )
        self._caption(self.body, "Game archives").pack(fill="x")
        line = tk.Frame(self.body, bg=CARD)
        line.pack(fill="x", pady=(self.px(4), self.px(12)))
        self.folder_label = tk.Label(
            line,
            bg=WELL,
            fg=TEXT if self.folder else MUTED,
            anchor="w",
            text=self.folder or "No folder chosen",
            font=self.font(10),
            padx=self.px(10),
            pady=self.px(8),
            highlightthickness=1,
            highlightbackground=EDGE,
            width=44,
        )
        self.folder_label.pack(side="left", fill="x", expand=True)
        self._button(line, "Choose…", self._choose).pack(
            side="left", padx=(self.px(8), 0)
        )

        self._caption(self.body, "Who can join").pack(fill="x")
        choices = tk.Frame(self.body, bg=CARD)
        choices.pack(fill="x", pady=(self.px(4), self.px(4)))
        self.choice = {}
        for column, (online, title, detail) in enumerate(
            (
                (
                    True,
                    "Internet invitation",
                    "A temporary Tailscale Funnel. Anyone with a link and the password can download and keep the archives.",
                ),
                (
                    False,
                    "Local preview",
                    "This computer only. Open the room in two browser profiles to try it.",
                ),
            )
        ):
            tile = tk.Frame(choices, bg=WELL, highlightthickness=2, cursor="hand2")
            tile.grid(
                row=0,
                column=column,
                sticky="nsew",
                padx=(0 if column == 0 else self.px(8), 0),
            )
            choices.columnconfigure(column, weight=1, uniform="choice")
            head = tk.Label(
                tile,
                text=title,
                bg=WELL,
                fg=TEXT,
                anchor="w",
                font=self.font(11, "bold"),
            )
            head.pack(fill="x", padx=self.px(12), pady=(self.px(10), 0))
            text = tk.Label(
                tile,
                text=detail,
                bg=WELL,
                fg=MUTED,
                anchor="w",
                justify="left",
                font=self.font(9),
                wraplength=self.px(215),
            )
            text.pack(fill="x", padx=self.px(12), pady=(self.px(2), self.px(10)))
            for widget in (tile, head, text):
                widget.bind("<Button-1>", lambda _e, value=online: self._pick(value))
            self.choice[online] = (tile, head)
        self._pick(self.online)

        self.problem = tk.Label(
            self.body,
            text=problem,
            bg=CARD,
            fg=ALERT,
            anchor="w",
            justify="left",
            font=self.font(10),
            wraplength=self.px(500),
        )
        self.problem.pack(fill="x", pady=(self.px(6), 0))
        self._button(self.body, "Open room  →", self._open, primary=True).pack(
            fill="x", pady=(self.px(8), 0)
        )

    def _pick(self, online):
        self.online = online
        for value, (tile, head) in self.choice.items():
            tile.configure(highlightbackground=AMBER if value == online else LINE)
            head.configure(fg=AMBER if value == online else TEXT)

    def _choose(self):
        folder = filedialog.askdirectory(
            parent=self.root,
            mustexist=True,
            title="Choose the TA archives both players may download",
        )
        if folder:
            self.folder = folder
            self.folder_label.configure(text=folder, fg=TEXT)
            self.problem.configure(text="")

    def _open(self):
        if not self.folder:
            self.problem.configure(
                text="Choose the folder that holds the game archives first."
            )
            return
        self.show_opening()
        threading.Thread(target=self._work, daemon=True).start()

    def _work(self):
        try:
            room = self.start(
                self.folder, self.online, lambda line: self.events.put(("say", line))
            )
        except (ValueError, OSError) as problem:
            self.events.put(("failed", str(problem) or type(problem).__name__))
        except (
            Exception
        ) as problem:  # shown to the host; there is no console to print to
            self.events.put(("failed", f"{type(problem).__name__}: {problem}"))
        else:
            self.events.put(("open", room))

    # Opening: what is happening, and anything Tailscale asks for.

    def show_opening(self):
        self._clear()
        self._heading(
            "02   /   OPENING",
            "Opening the room…",
            "Reading the archives and, for an invitation, starting the Tailscale link. "
            "If Tailscale asks for a first-time approval, its address appears below.",
        )
        self.log = self._log(self.body, height=9)
        self.approve = self._button(
            self.body, "Open the approval page", lambda: None, primary=True
        )
        self._button(self.body, "Cancel", self.close).pack(
            anchor="e", pady=(self.px(10), 0)
        )

    def _log(self, parent, height):
        log = tk.Text(
            parent,
            height=height,
            width=62,
            bg=WELL,
            fg=MUTED,
            bd=0,
            wrap="word",
            font=self.font(9, mono=True),
            padx=self.px(10),
            pady=self.px(8),
            highlightthickness=1,
            highlightbackground=LINE,
            insertwidth=0,
            selectbackground=EDGE,
            cursor="arrow",
        )
        log.pack(fill="both", expand=True)
        log.bind(
            "<Key>", lambda event: None if event.state & 4 else "break"
        )  # copy, not type
        return log

    def _say(self, line):
        line = line.rstrip()
        if not line or not getattr(self, "log", None) or not self.log.winfo_exists():
            return
        self.log.insert("end", line + "\n")
        self.log.see("end")
        found = ADDRESS.search(line)
        approve = getattr(self, "approve", None)
        if (
            found
            and "login.tailscale.com" in found[0]
            and approve
            and approve.winfo_exists()
        ):
            import webbrowser

            approve.configure(command=lambda: webbrowser.open(found[0]))
            approve.pack(fill="x", pady=(self.px(10), 0))

    # Open: the links to hand out and who has arrived.

    def show_open(self, room):
        self.room = room
        self._clear()
        self._heading("03   /   LIVE", "Room open", room["note"])
        self.approve = None
        seats = tk.Frame(self.body, bg=CARD)
        seats.pack(fill="x", pady=(0, self.px(12)))
        self.seat = {}
        for column, key in enumerate(("host", "guest")):
            tile = tk.Frame(seats, bg=WELL)
            tile.grid(
                row=0,
                column=column,
                sticky="ew",
                padx=(0 if column == 0 else self.px(8), 0),
            )
            seats.columnconfigure(column, weight=1, uniform="seat")
            name = tk.Label(
                tile, text=key.title(), bg=WELL, fg=TEXT, font=self.font(10, "bold")
            )
            name.pack(side="left", padx=self.px(12), pady=self.px(9))
            state = tk.Label(
                tile, text="offline", bg=WELL, fg=MUTED, font=self.font(9, mono=True)
            )
            state.pack(side="right", padx=self.px(12))
            self.seat[key] = (name, state)
        grid = tk.Frame(self.body, bg=CARD)
        grid.pack(fill="x")
        grid.columnconfigure(1, weight=1)
        for row, (label, value) in enumerate(room["rows"]):
            self._caption(grid, label).grid(
                row=row, column=0, sticky="w", padx=(0, self.px(10))
            )
            well = tk.Frame(
                grid, bg=WELL, highlightthickness=1, highlightbackground=EDGE
            )
            well.grid(row=row, column=1, sticky="ew", pady=self.px(4))
            field = tk.Entry(
                well,
                readonlybackground=WELL,
                fg=TEXT,
                bd=0,
                relief="flat",
                font=self.font(10, mono=True),
                highlightthickness=0,
                width=44,
            )
            field.insert(0, value)
            field.configure(state="readonly")
            field.pack(fill="x", padx=self.px(8), pady=self.px(6))
            button = self._button(grid, "Copy", lambda: None, width=7)
            button.configure(command=lambda b=button, v=value: self._copy(b, v))
            button.grid(row=row, column=2, padx=(self.px(8), 0))
        self.log = self._log(self.body, height=3)
        self.log.pack_configure(pady=(self.px(12), 0))
        for line in room.get("lines", ()):
            self._say(line)
        bar = tk.Frame(self.body, bg=CARD)
        bar.pack(fill="x", pady=(self.px(12), 0))
        import webbrowser

        self._button(
            bar, "Open my room  →", lambda: webbrowser.open(room["open"]), primary=True
        ).pack(side="left", fill="x", expand=True)
        self._button(bar, "End room", self.close).pack(
            side="left", padx=(self.px(8), 0)
        )
        self._watch()

    def _copy(self, button, value):
        self.root.clipboard_clear()
        self.root.clipboard_append(value)
        button.configure(text="Copied", fg=GREEN)
        self.root.after(
            1400,
            lambda: button.winfo_exists() and button.configure(text="Copy", fg=TEXT),
        )

    def _watch(self):
        if self.closing or self.room is None:
            return
        try:
            seats = self.room["seats"]()
        except ValueError as problem:
            self.events.put(("ended", str(problem)))
            return
        for key, (name, state) in self.seat.items():
            who, how = seats[key]
            name.configure(text=f"{key.title()}  ·  {who}" if who else key.title())
            state.configure(
                text=how,
                fg=MUTED if how == "offline" else GREEN if how == "ready" else AMBER,
            )
        self.root.after(1000, self._watch)

    # Events from the worker thread, and the way out.

    def _drain(self):
        try:
            while True:
                kind, value = self.events.get_nowait()
                if kind == "say":
                    self._say(value)
                elif kind == "open":
                    self.show_open(value)
                elif kind in ("failed", "ended"):
                    self._halt()
                    self.show_setup(value)
        except queue.Empty:
            pass
        if not self.closing:
            self.root.after(100, self._drain)

    def _halt(self):
        self.room = None
        threading.Thread(target=self.stop, daemon=True).start()

    def close(self):
        if self.closing:
            return
        self.closing = True
        self.root.withdraw()
        try:
            self.stop()
        finally:
            self.root.destroy()

    def run(self):
        self.root.mainloop()


def _preview(screen):
    """Show one screen with made-up values and no server."""
    window = RoomWindow(lambda *_: None, lambda: None)
    lines = [
        "Preparing room...",
        "Starting the game link. Follow any first-time approval instructions below.",
        "To enable Funnel on your tailnet, visit:",
        "https://login.tailscale.com/f/funnel?node=example",
    ]
    if screen == "opening":
        window.folder = "C:\\Games\\Total Annihilation"
        window.show_opening()
        for line in lines:
            window._say(line)
    elif screen == "open":
        window.show_open(
            dict(
                rows=[
                    (
                        "Guest link",
                        "https://server.example.ts.net:10000/#Q2hhbmdlTWVQbGVhc2U",
                    ),
                    ("Room password", "3fa91c-77b0e2-c41d09"),
                    (
                        "Your private link",
                        "https://server.example.ts.net:10000/#T25seUZvckhvc3Q",
                    ),
                ],
                note="Send the guest link and password separately. Keep your private link to yourself.",
                open="https://example.invalid/",
                seats=lambda: {"host": ("Jess", "ready"), "guest": ("", "offline")},
                lines=[
                    "Available on the internet:",
                    "https://server.example.ts.net:10000",
                ],
            )
        )
    window.run()


if __name__ == "__main__":
    _preview(sys.argv[1] if len(sys.argv) > 1 else "setup")
