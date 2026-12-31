# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""The host's window: choose the game's folder, start the server, hand out the link.

One window with no console (a windowed Python has none) and three screens:
set up, starting, and running, where the link and the password are shown
for the people who will play. Where the chosen folder holds the game's menu
art the window is drawn with it (game_look.py): the game's logo, boxes, pipes,
buttons and lettering, read from the player's own files. Otherwise it is drawn
plain, as dark steel panels with bevelled edges.

Run it alone for a preview of a screen:
    python room_window.py [setup|starting|running]
"""

import math
import os
import queue
import re
import sys
import tempfile
import threading
import webbrowser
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
from tkinter import messagebox
import queue

import game_look
import open_game

# Dark steel, pale blue lettering and one bright colour for what to press.
PAGE = "#05070a"
PANEL = "#1d2731"
WELL = "#06090d"
STEEL = "#34434f"
STEEL_LIT = "#435565"
TEXT = "#c8dcec"
MUTED = "#8ea4b5"
WHITE = "#ffffff"
CYAN = "#7fe3ff"
CYAN_INK = "#06222c"
AMBER = "#ffcf7a"
ALERT = "#ffb199"

ADDRESS = re.compile(r"https://[^\s]+")

# What the game's look says under the link and the password while the
# server runs.
RUNNING_NOTE = (
    "Click the link or the password to copy it. "
    "Share them only with the people you play with."
)

# The packaged build's version (package_room.py writes version.txt at the
# package's root) and the release download that replaces it. A checkout has
# no version and never looks for updates.
UPDATE_ASSET = "TA-COOP-Browser-Battles.exe"
try:
    VERSION = (Path(__file__).resolve().parents[3] / "version.txt").read_text().strip()
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    import updates as UPDATES

    UPDATES.version(VERSION)
except (OSError, ImportError, ValueError):
    VERSION, UPDATES = "development build", None
# The single EXE the player started, which hands its own path on
# (battle_room.nsi); unset when the extracted ZIP was started instead.
RUNNING_EXE = os.environ.get("TA_COOP_EXE") or None


def recent_folder():
    root = os.getenv("LOCALAPPDATA")
    return Path(root) / "TA-COOP" / "last-folder.txt" if root else None


def previous_game():
    path = recent_folder()
    try:
        if path:
            folder = path.read_text(encoding="utf8")
            if Path(folder).is_absolute() and Path(folder).is_dir():
                return folder
    except (OSError, ValueError):
        pass
    return None


class RoomWindow:
    """The window and its three screens.

    `start(folder, say)` runs on a worker thread, reports lines through
    `say` and returns what the running screen shows: a dict with `rows`
    (label, value pairs, each with a Copy button), `note`, `open` (the
    address this computer's browser goes to) and `watch` (a callable that
    raises ValueError once the server can no longer be reached). It raises
    ValueError or OSError with a message for the host. `stop()` ends
    whatever start began.
    """

    def __init__(self, start, stop, look_for_update=False):
        self.start, self.stop = start, stop
        self.events = queue.Queue()
        self.room = None
        self.closing = False
        self.folder = previous_game() or ""
        self._sharpen()
        self.root = tk.Tk()
        self.root.title("TA-COOP")
        self.root.configure(bg=PAGE)
        self.unit = max(1.0, self.root.winfo_fpixels("1i") / 96)
        families = set(tkfont.families(self.root))
        pick = lambda names: next((n for n in names if n in families), names[-1])
        self.sans = pick(("Trebuchet MS", "Segoe UI", "DejaVu Sans", "Helvetica"))
        self.mono = pick(("Consolas", "Cascadia Mono", "DejaVu Sans Mono", "Courier"))
        self.root.protocol("WM_DELETE_WINDOW", self.close)
        self.update = None  # (tag, url, size, sha256) of a newer release
        self.updating = False
        self._dress(game_look.load(self.folder) if self.folder else None)
        self.show_setup()
        self.root.after(100, self._drain)
        if look_for_update:
            self._look_for_update()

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

    # The window in the game's own menu art, where the chosen folder has it:
    # one picture, drawn afresh whenever what it shows changes, and clicked
    # where its boxes and buttons are.

    def _dress(self, look):
        """Build the window's parts: the game's look where there is one, else the plain one."""
        for child in self.root.winfo_children():
            child.destroy()
        self.look = look
        if look is None:
            self.root.resizable(True, True)
            self.root.minsize(self.px(600), self.px(470))
            self._frame()
            self._show_version()
            return
        # The picture is shown at its own size, 772 by 550, which suits a
        # small window on most screens, and at a whole multiple of it on a
        # screen so fine that it would be tiny: twice from 2000 pixels of
        # height. A whole multiple keeps its lettering sharp.
        self.zoom = max(1, self.root.winfo_screenheight() // 1000)
        width, height = game_look.WIDTH * self.zoom, game_look.HEIGHT * self.zoom
        self.root.minsize(width, height)
        self.root.geometry(f"{width}x{height}")
        self.root.resizable(False, False)
        self.canvas = tk.Canvas(
            self.root, width=width, height=height, bg=PAGE, bd=0, highlightthickness=0
        )
        self.canvas.pack()
        self.shown = self.canvas.create_image(0, 0, anchor="nw")
        self.screen, self.note, self.foot = "setup", "", None
        self.approval = None  # Tailscale's first-time approval page, once it is named
        self.pressed = None  # the button held down
        self.canvas.bind("<ButtonPress-1>", self._press)
        self.canvas.bind("<ButtonRelease-1>", self._release)
        self.canvas.bind("<Motion>", self._hover)
        self._show_version()

    def _parts(self):
        """What the picture shows now: the boxes' values, the buttons, and what each click does."""
        rows = dict(self.room["rows"]) if self.screen == "running" else {}
        boxes = [
            ("Game Folder", self.folder or "No folder chosen", True),
            ("Link To Play", rows.get("Link", ""), False),
            ("Password", rows.get("Password", ""), False),
        ]
        if self.screen == "setup":
            state = "Server stopped"
            buttons = [
                ("START SERVER", "red" if self.folder else "greyed", self._open),
                ("CHOOSE FOLDER", "raised", self._choose),
            ]
            clicks = [self._choose, None, None]
        elif self.screen == "starting":
            state = "Starting"
            address = self.approval
            buttons = [
                ("CANCEL", "raised", self.close),
                address
                and ("APPROVE LINK", "raised", lambda: webbrowser.open(address)),
            ]
            clicks = [None, None, None]
        else:
            state = "Server running"
            room = self.room
            buttons = [
                ("PLAY HERE", "raised", lambda: open_game.open_game(room["open"])),
                ("STOP SERVER", "green", self.close),
            ]
            clicks = [None] + [
                (
                    (lambda label=label: self._copy_value(label, rows[label]))
                    if label in rows
                    else None
                )
                for label in ("Link", "Password")
            ]
        return boxes, buttons, clicks, self.foot or f"{VERSION}    {state}"

    def _paint(self):
        boxes, buttons, _, foot = self._parts()
        faces = [
            button
            and (
                button[0],
                (
                    "pressed"
                    if index == self.pressed and button[1] == "raised"
                    else button[1]
                ),
            )
            for index, button in enumerate(buttons)
        ]
        picture = self.look.picture(boxes, faces, self.note, foot)
        image = tk.PhotoImage(master=self.root, data=picture.ppm(), format="ppm")
        if self.zoom > 1:
            image = image.zoom(self.zoom)
        self.canvas.itemconfigure(self.shown, image=image)
        self.image = image  # Tk shows a picture only while Python keeps it

    def _under(self, event):
        """What is at the pointer: ("button", index), ("box", index), ("foot", 0) or None."""
        x, y = event.x // self.zoom, event.y // self.zoom
        inside = lambda box: box[0] <= x < box[2] and box[1] <= y < box[3]
        _, buttons, clicks, _ = self._parts()
        for index, box in enumerate(game_look.BUTTONS):
            if inside(box) and buttons[index] and buttons[index][1] != "greyed":
                return "button", index
        for index, box in enumerate(game_look.BOXES):
            if inside(box) and clicks[index]:
                return "box", index
        if self.update and x < game_look.WIDTH // 2 and y >= game_look.FOOT_AT[1] - 4:
            return "foot", 0
        return None

    def _hover(self, event):
        self.canvas.configure(cursor="hand2" if self._under(event) else "")

    def _press(self, event):
        under = self._under(event)
        if under and under[0] == "button":
            self.pressed = under[1]
            self._paint()

    def _release(self, event):
        under, held, self.pressed = self._under(event), self.pressed, None
        if held is not None:
            self._paint()
        if not under or (under[0] == "button") != (held is not None):
            return
        _, buttons, clicks, _ = self._parts()
        if under[0] == "button" and under[1] == held:
            buttons[held][2]()
        elif under[0] == "box":
            clicks[under[1]]()
        elif under[0] == "foot":
            self._update_clicked()

    def _copy_value(self, label, value):
        self.root.clipboard_clear()
        self.root.clipboard_append(value)
        usual, self.note = self.note, f"Copied the {label.lower()}."
        self._paint()

        def restore():
            if (
                self.look
                and self.screen == "running"
                and self.note.startswith("Copied")
            ):
                self.note = usual if not usual.startswith("Copied") else RUNNING_NOTE
                self._paint()

        self.root.after(1400, restore)

    # The parts every screen of the plain look is made of.

    def _frame(self):
        outer = tk.Frame(self.root, bg=PAGE)
        outer.pack(fill="both", expand=True, padx=self.px(18), pady=self.px(14))
        top = tk.Frame(outer, bg=PAGE)
        top.pack(fill="x", pady=(0, self.px(10)))
        tk.Label(
            top, text="TA-COOP", bg=PAGE, fg=CYAN, font=self.font(10, "bold")
        ).pack(side="left")
        self.lamp = tk.Label(top, bg=PAGE, fg=MUTED, font=self.font(9, "bold"))
        self.lamp.pack(side="right")
        # A raised steel plate holds each screen.
        plate = tk.Frame(outer, bg=PANEL, bd=self.px(2), relief="raised")
        plate.pack(fill="both", expand=True)
        self.body = tk.Frame(plate, bg=PANEL)
        self.body.pack(fill="both", expand=True, padx=self.px(24), pady=self.px(20))
        foot = tk.Frame(outer, bg=PAGE)
        foot.pack(fill="x", pady=(self.px(8), 0))
        tk.Label(
            foot,
            bg=PAGE,
            fg=MUTED,
            font=self.font(8),
            text="Game files are never included with TA-COOP.",
        ).pack(side="left")
        # This build's version; it becomes the way to a newer one when
        # GitHub has it (_look_for_update).
        self.version_label = tk.Label(
            foot, bg=PAGE, fg=MUTED, font=self.font(8), text=VERSION
        )
        self.version_label.pack(side="right")
        self.version_label.bind("<Button-1>", lambda event: self._update_clicked())

    def _status(self, text, colour=MUTED):
        self.lamp.configure(text=text.upper(), fg=colour)

    def _clear(self):
        for child in self.body.winfo_children():
            child.destroy()

    def _heading(self, title, lead):
        tk.Label(
            self.body,
            text=title.upper(),
            bg=PANEL,
            fg=WHITE,
            anchor="w",
            font=self.font(20, "bold"),
        ).pack(fill="x")
        tk.Label(
            self.body,
            text=lead,
            bg=PANEL,
            fg=TEXT,
            anchor="w",
            justify="left",
            wraplength=self.px(520),
            font=self.font(10),
        ).pack(fill="x", pady=(self.px(4), self.px(16)))

    def _caption(self, parent, text):
        tk.Label(
            parent,
            text=text.upper(),
            bg=parent["bg"],
            fg=MUTED,
            anchor="w",
            font=self.font(8, "bold"),
        ).pack(fill="x", pady=(0, self.px(4)))

    def _button(self, parent, text, command, main=False, width=None):
        """A raised steel button; the one to press next is bright."""
        back, lit, ink = (
            (CYAN, "#b4f0ff", CYAN_INK) if main else (STEEL, STEEL_LIT, WHITE)
        )
        button = tk.Button(
            parent,
            text=text.upper(),
            command=command,
            bg=back,
            fg=ink,
            activebackground=lit,
            activeforeground=ink,
            disabledforeground=MUTED,
            relief="raised",
            bd=self.px(2),
            highlightthickness=0,
            cursor="hand2",
            font=self.font(11 if main else 9, "bold"),
            padx=self.px(16),
            pady=self.px(9 if main else 5),
        )
        if width:
            button.configure(width=width)
        return button

    def _well(self, parent, text, colour=TEXT, mono=True):
        """A sunken well holding one value."""
        well = tk.Frame(parent, bg=WELL, bd=self.px(2), relief="sunken")
        label = tk.Label(
            well,
            text=text,
            bg=WELL,
            fg=colour,
            anchor="w",
            font=self.font(11, mono=mono),
            padx=self.px(10),
            pady=self.px(7),
        )
        label.pack(fill="x")
        return well, label

    # Set up: the folder, and one way to play.

    def show_setup(self, problem=""):
        if self.look:
            self.screen = "setup"
            self.note = problem or (
                "Start the server to get a link and a password for the people you play with."
                if self.folder
                else "Choose your Total Annihilation folder, then start the server."
            )
            self._paint()
            # The picture has room for two lines; a longer problem is shown whole.
            if (
                problem
                and len(self.look.small.wrapped(problem, game_look.NOTE_WIDTH, 99)) > 2
            ):
                self.root.after(
                    50,
                    lambda: messagebox.showerror("TA-COOP", problem, parent=self.root),
                )
            return
        self._clear()
        self._status("Stopped")
        self._heading(
            "Total Annihilation",
            "Choose your Total Annihilation folder and start the server. "
            "You get a link and a password: anyone you give them to plays "
            "from this computer, in their own browser.",
        )
        self._caption(self.body, "Game folder")
        row = tk.Frame(self.body, bg=PANEL)
        row.pack(fill="x")
        self._button(row, "Choose…", self._choose).pack(
            side="right", padx=(self.px(8), 0)
        )
        well, self.folder_label = self._well(
            row,
            self.folder or "No folder chosen",
            TEXT if self.folder else MUTED,
            mono=False,
        )
        well.pack(side="left", fill="x", expand=True)
        self.problem = tk.Label(
            self.body,
            text=problem,
            bg=PANEL,
            fg=ALERT,
            anchor="w",
            justify="left",
            wraplength=self.px(520),
            font=self.font(9),
        )
        self.problem.pack(fill="x", pady=(self.px(10), 0))
        self.play = self._button(self.body, "Start the server", self._open, main=True)
        self.play.pack(side="bottom", fill="x")
        self.play.configure(state="normal" if self.folder else "disabled")

    def _choose(self):
        picked = filedialog.askdirectory(
            parent=self.root,
            title="Choose your Total Annihilation folder",
            initialdir=self.folder or None,
        )
        if not picked:
            return
        self.folder = picked
        # The new folder's own art dresses the window; a folder without it
        # leaves the window as it is.
        look = game_look.load(picked)
        if look:
            self._dress(look)
        if self.look:
            self.show_setup()
        else:
            self.folder_label.configure(text=picked, fg=TEXT)
            self.problem.configure(text="")
            self.play.configure(state="normal")

    def _open(self):
        if not self.folder:
            return
        self.room = False  # starting
        self.show_starting()
        threading.Thread(target=self._work, daemon=True).start()

    def _work(self):
        try:
            room = self.start(self.folder, lambda line: self.events.put(("say", line)))
        except (ValueError, OSError) as problem:
            self.events.put(("failed", str(problem) or type(problem).__name__))
        except (
            Exception
        ) as problem:  # shown to the host; there is no console to print to
            self.events.put(("failed", f"{type(problem).__name__}: {problem}"))
        else:
            path = recent_folder()
            try:
                if path:
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(self.folder, encoding="utf8")
            except OSError:
                pass
            self.events.put(("open", room))

    # Starting: what is happening, and anything Tailscale asks for.

    def show_starting(self):
        if self.look:
            self.screen, self.approval = "starting", None
            self.note = "Reading the game files and starting the link."
            self._paint()
            return
        self._clear()
        self._status("Starting", AMBER)
        self._heading(
            "Starting the server",
            "Reading the game files and starting the link. If Tailscale asks "
            "for a first-time approval, its address appears below.",
        )
        self.log = tk.Text(
            self.body,
            height=9,
            width=62,
            bg=WELL,
            fg=TEXT,
            bd=self.px(2),
            relief="sunken",
            wrap="word",
            font=self.font(9, mono=True),
            padx=self.px(10),
            pady=self.px(8),
            highlightthickness=0,
            insertwidth=0,
            cursor="arrow",
        )
        self.log.pack(fill="both", expand=True)
        self.log.bind("<Key>", lambda event: None if event.state & 4 else "break")
        row = tk.Frame(self.body, bg=PANEL)
        row.pack(fill="x", pady=(self.px(10), 0))
        self._button(row, "Cancel", self.close).pack(side="right")
        self.approve = self._button(
            row, "Open the approval page", lambda: None, main=True
        )

    def _say(self, line):
        if self.look:
            if self.screen != "starting" or not line.strip():
                return
            self.note = line.strip()
            found = ADDRESS.search(line)
            if found and "login.tailscale.com" in found.group(0):
                self.approval = found.group(0)
                self.note = (
                    "Tailscale asks for a first-time approval: press Approve Link."
                )
            self._paint()
            return
        log = getattr(self, "log", None)
        if not log or not log.winfo_exists():
            return
        log.insert("end", line.rstrip() + "\n")
        log.see("end")
        found = ADDRESS.search(line)
        if found and "login.tailscale.com" in found.group(0):
            address = found.group(0)
            self.approve.configure(command=lambda: webbrowser.open(address))
            self.approve.pack(side="left")

    # Running: the link, the password and the way in for this computer.

    def show_running(self, room):
        self.room = room
        if self.look:
            self.screen = "running"
            rows = dict(room["rows"])
            self.note = RUNNING_NOTE if "Password" in rows else room.get("note", "")
            self._paint()
            self.root.after(1000, self._watch)
            open_game.open_game(room["open"])
            return
        self._clear()
        self._status("Server running", CYAN)
        self._heading("Server running", room.get("note", ""))
        for label, value in room["rows"]:
            self._caption(self.body, label)
            row = tk.Frame(self.body, bg=PANEL)
            row.pack(fill="x", pady=(0, self.px(12)))
            copy = self._button(row, "Copy", lambda: None, width=7)
            copy.configure(command=lambda b=copy, v=value: self._copy(b, v))
            copy.pack(side="right", padx=(self.px(8), 0))
            well, _ = self._well(row, value, CYAN)
            well.pack(side="left", fill="x", expand=True)
        row = tk.Frame(self.body, bg=PANEL)
        row.pack(side="bottom", fill="x")
        self._button(row, "Stop the server", self.close).pack(side="right")
        self._button(
            row,
            "Play on this computer",
            lambda: open_game.open_game(room["open"]),
            main=True,
        ).pack(side="left", fill="x", expand=True, padx=(0, self.px(10)))
        self.root.after(1000, self._watch)
        open_game.open_game(room["open"])

    def _copy(self, button, value):
        self.root.clipboard_clear()
        self.root.clipboard_append(value)
        button.configure(text="COPIED")
        self.root.after(
            1400, lambda: button.winfo_exists() and button.configure(text="COPY")
        )

    def _watch(self):
        if self.closing or not self.room:
            return
        try:
            self.room["watch"]()
        except ValueError as ended:
            self.events.put(("ended", str(ended)))
            return
        self.root.after(1000, self._watch)

    def _drain(self):
        try:
            while True:
                kind, value = self.events.get_nowait()
                if kind == "say":
                    self._say(value)
                elif kind == "open":
                    self.show_running(value)
                elif kind in ("failed", "ended"):
                    self._halt()
                    self.show_setup(value)
                elif kind == "update":
                    self.update = value
                    self._show_version()
                elif kind == "updating":
                    if self.look:
                        self.foot = value.replace("·", "-")
                        self._paint()
                    else:
                        self.version_label.configure(text=value, fg=MUTED, cursor="")
                elif kind == "updated":
                    self._restart_into(value)
                elif kind == "update failed":
                    self.updating = False
                    self._show_version()
                    messagebox.showerror(
                        "TA-COOP",
                        "The update could not be installed. You can keep playing.\n\n"
                        + value,
                        parent=self.root,
                    )
        except queue.Empty:
            pass
        if not self.closing:
            self.root.after(100, self._drain)

    # Updates. A packaged build knows its version (version.txt, written by
    # package_room.py) and asks GitHub once, at the start, for a newer
    # stable release; a checkout has none and never asks.

    def _look_for_update(self):
        if not UPDATES:
            return
        if RUNNING_EXE:
            UPDATES.clear_replaced(RUNNING_EXE)

        def look():
            try:
                found = UPDATES.latest(VERSION, UPDATE_ASSET)
            except Exception:  # offline, or no release: say nothing
                return
            if found:
                self.events.put(("update", found))

        threading.Thread(target=look, daemon=True).start()

    def _show_version(self):
        if self.look:
            self.foot = (
                self.update
                and f"{VERSION}  -  click here to update to {self.update[0]}"
            )
            self._paint()
        elif self.update:
            self.version_label.configure(
                text=f"{VERSION}  ·  Update to {self.update[0]}  →",
                fg=CYAN,
                cursor="hand2",
            )
        else:
            self.version_label.configure(text=VERSION, fg=MUTED, cursor="")

    def _update_clicked(self):
        if not self.update or self.updating:
            return
        tag = self.update[0]
        if self.room is not None:
            messagebox.showinfo(
                "TA-COOP", "Stop the server first, then update.", parent=self.root
            )
            return
        if not RUNNING_EXE:
            # Run from the extracted ZIP: there is no one file to replace.
            webbrowser.open(f"https://github.com/{UPDATES.REPO}/releases/tag/{tag}")
            return
        if not messagebox.askyesno(
            "TA-COOP",
            f"Download {tag} from GitHub and restart TA-COOP?",
            parent=self.root,
        ):
            return
        self.updating = True
        update = self.update

        def install():
            try:
                with tempfile.TemporaryDirectory(
                    dir=Path(RUNNING_EXE).parent, prefix="TA-COOP update "
                ) as work:
                    new = UPDATES.download(
                        update,
                        work,
                        lambda n: self.events.put(
                            ("updating", f"Downloading {tag}  ·  {n}%")
                        ),
                        UPDATE_ASSET,
                    )
                    UPDATES.set_aside(new, RUNNING_EXE)
            except Exception as error:
                self.events.put(("update failed", str(error)))
            else:
                self.events.put(("updated", RUNNING_EXE))

        threading.Thread(target=install, daemon=True).start()

    def _restart_into(self, exe):
        """Leave the downloaded build to take this one's place, and close.

        The swap happens once this program has exited (updates.py), and the
        new build then starts by itself.
        """
        try:
            UPDATES.swap_after_exit(exe)
        except OSError as error:
            self.updating = False
            self._show_version()
            messagebox.showerror("TA-COOP", str(error), parent=self.root)
            return
        self.close()

    def _halt(self):
        self.room = None
        threading.Thread(target=self.stop, daemon=True).start()

    def close(self):
        """Stop the server; from the running or starting screen go back to set up."""
        if self.room is not None:
            self._halt()
            self.show_setup()
            return
        self.closing = True
        try:
            self.stop()
        finally:
            self.root.destroy()

    def run(self):
        self.root.mainloop()


def main():
    """A preview of one screen, with nothing behind it."""
    screen = sys.argv[1] if len(sys.argv) > 1 else "setup"
    window = RoomWindow(lambda *_: None, lambda: None)
    if screen == "starting":
        window.show_starting()
        for line in (
            "Starting the game over C:/Games/Total Annihilation",
            "The game is served at http://127.0.0.1:47817/",
            "Starting the game link. Follow any first-time approval instructions below.",
            "To approve, visit: https://login.tailscale.com/f/funnel?node=example",
        ):
            window._say(line)
    elif screen == "running":
        open_game.open_game = lambda address: None
        window.show_running(
            dict(
                rows=[
                    ("Link", "https://server.example.ts.net:10000"),
                    ("Password", "Storm-Ridge-482"),
                ],
                note="Give the link and the password to the people you are playing with. They sign in with the password and play in Chrome or Edge 137 or newer.",
                open="https://example.invalid/",
                watch=lambda: None,
            )
        )
    window.run()


if __name__ == "__main__":
    main()
