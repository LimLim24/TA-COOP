# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Launch a single-player room, a two-seat invitation room or a loopback preview.

The host sees one window (room_window.py) and no console: every line this
prints, and every line Tailscale prints, goes to the window.
"""

from hashlib import sha256
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import sys
import threading
import time

import music
import server

# The loopback port a room on this computer listens on while it is free.
# A browser keeps the archives it prepared for each address (its
# origin-private storage), so a room started again at the same address
# finds the 850 MB already there instead of copying them again.
ROOM_PORT = 47816


def room_server():
    """The room's HTTP server on ROOM_PORT, or on any free port when that one is busy."""
    try:
        return server.RoomServer(("127.0.0.1", ROOM_PORT), server.Handler)
    except OSError:
        return server.RoomServer(("127.0.0.1", 0), server.Handler)


def choose_port(config):
    # Check nested foreground sessions too. Never replace an existing route.
    if config is not None and not isinstance(config, dict):
        raise ValueError("Unable to check the server routes.")
    for port in (10000, 8443):
        if not re.search(r"(?<![0-9])" + str(port) + r"(?![0-9])", json.dumps(config)):
            return port
    raise ValueError("Both Funnel ports are busy. Existing routes left alone.")


def relay_output(stream, say):
    for line in stream:
        say(line)


def start_funnel(local, say=print):
    exe = (
        str(Path(os.environ["ProgramFiles"]) / "Tailscale" / "tailscale.exe")
        if os.name == "nt"
        else shutil.which("tailscale")
    )
    if not exe or not Path(exe).is_file():
        raise ValueError("Install and sign in to Tailscale on this server first.")
    # No console window of Tailscale's own beside the room's window.
    quiet = dict(creationflags=subprocess.CREATE_NO_WINDOW) if os.name == "nt" else {}
    result = subprocess.run(
        [exe, "serve", "status", "--json"],
        check=True,
        capture_output=True,
        timeout=15,
        **quiet,
    )
    port = choose_port(json.loads(result.stdout))
    say("Starting the game link. Follow any first-time approval instructions below.")
    proc = subprocess.Popen(
        [exe, "funnel", f"--https={port}", local],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
        **quiet,
    )
    try:
        for line in proc.stdout:
            say(line)
            match = re.fullmatch(
                r"(https://[a-z0-9.-]+[.]ts[.]net:" + str(port) + r")/?", line.strip()
            )
            if match:
                threading.Thread(
                    target=relay_output,
                    args=(proc.stdout, say),
                    daemon=True,
                ).start()
                return proc, match[1]
        raise ValueError(
            "Funnel did not return a game address. Check Tailscale permissions."
        )
    except BaseException:
        stop(proc)
        raise


def stop(proc):
    if proc and proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


def seat_states(service):
    """Each seat's display name and whether its browser is away, signed in or prepared."""
    now = time.monotonic()
    seats = {}
    with service.lock:
        for seat in service.seats:
            s = service.sessions.get(seat)
            if not s or now >= s["expiry"] or now - s["last"] > 20:
                seats[seat] = ("", "offline")
            else:
                seats[seat] = (s["name"], "ready" if s["ready"] else "online")
    return seats


# How the host plays: alone on this computer, with a friend over the
# internet, as a two-profile preview on this computer, or (experimental) in
# the original engine running in the browser (engine-app/serve.py).
MODES = ("solo", "online", "local", "engine")


class Room:
    """One room's server and, for an invitation, its Tailscale link."""

    def __init__(self, wasm=None, engine=None, engine_app=None):
        self.wasm = wasm or server.ROOT.parents[2] / "build-web/reader.wasm"
        # The engine's simulation for battles, when it is built.
        self.engine = engine or server.ENGINE
        # The original engine's game for the browser (engine-app/build.sh),
        # which the "engine" mode serves; None takes engine-app/serve.py's.
        self.engine_app = engine_app
        self.http = None
        self.proc = None
        self.lock = threading.Lock()

    def start(self, folder, mode, say):
        """Open the room; called off the window's thread. Returns what the window shows.

        `mode` is one of MODES. A single-player room listens on 127.0.0.1
        only and is entered through one-time links that `open` makes.
        """
        if mode not in MODES:
            raise ValueError("Choose how to play.")
        if mode == "solo":
            return self._start_solo(folder, say)
        if mode == "engine":
            return self._start_engine(folder, say)
        online = mode == "online"
        password = "-".join(secrets.token_hex(3) for _ in range(3))
        invites = {secrets.token_urlsafe(24): seat for seat in server.SEATS}
        codes = {
            seat: password if online else secrets.token_urlsafe(16)
            for seat in server.SEATS
        }
        keys = {s: sha256(c.encode()).hexdigest() for s, c in codes.items()}
        http = room_server()
        with self.lock:
            self.http = http
        origin = f"http://127.0.0.1:{http.server_port}"
        say("Preparing room...")
        if online:
            proc, origin = start_funnel(origin, say)
            with self.lock:
                self.proc = proc
        say("Reading the archives in " + folder)
        # The player's own soundtrack plays only in rooms on this computer:
        # never through an invitation link.
        service = http.service = server.Service(
            Path(folder),
            keys,
            origin,
            self.wasm,
            invites=invites if online else None,
            music=None if online else music.music_folder(Path(folder)),
            engine=self.engine,
        )
        threading.Thread(target=http.serve_forever, daemon=True).start()
        say(f"{len(service.manifest['files'])} archive(s) ready to share.")
        links = {
            seat: origin + "/#" + key if online else origin
            for key, seat in invites.items()
        }
        if online:
            rows = [
                ("Guest link", links["guest"]),
                ("Room password", password),
                ("Your private link", links["host"]),
            ]
            note = "Send the guest link and password separately. Keep your private link to yourself."
        else:
            rows = [
                ("Local address", origin),
                ("Host password", codes["host"]),
                ("Guest password", codes["guest"]),
            ]
            note = "Open the local address in two separate browser profiles."

        def seats():
            if self.proc and self.proc.poll() is not None:
                raise ValueError("The Tailscale connection ended, so the room closed.")
            return seat_states(service)

        return dict(rows=rows, note=note, open=links["host"], seats=seats)

    def _start_solo(self, folder, say):
        http = room_server()
        with self.lock:
            self.http = http
        origin = f"http://127.0.0.1:{http.server_port}"
        say("Reading the archives in " + folder)
        service = http.service = server.Service(
            Path(folder),
            None,
            origin,
            self.wasm,
            solo=True,
            music=music.music_folder(Path(folder)),
            engine=self.engine,
        )
        threading.Thread(target=http.serve_forever, daemon=True).start()
        say(f"{len(service.manifest['files'])} archive(s) ready.")
        return dict(
            rows=[],
            note="Single player on this computer. Nothing is shared and no one else can join.",
            # A fresh one-time link each time the browser is opened.
            open=lambda: origin + "/#launch=" + service.launch_link(),
            seats=lambda: seat_states(service),
            solo=True,
        )

    def _start_engine(self, folder, say):
        sys.path.insert(0, str(Path(__file__).resolve().parent / "engine-app"))
        import serve as engine_app

        site = self.engine_app or engine_app.SITE
        say("Starting the original engine over " + folder)
        http, origin = engine_app.start(Path(folder), site)
        http.service = "engine-app"  # so stop() shuts it down
        with self.lock:
            self.http = http
        say("The original engine is served at " + origin)
        return dict(
            rows=[],
            note="Experimental: the original engine in Chrome or Edge 137 or newer. The first start copies your archives into the browser.",
            open=origin,
            seats=dict,
            solo=True,
        )

    def stop(self):
        """End the server and the link, whichever were started."""
        with self.lock:
            http, proc = self.http, self.proc
            self.http = self.proc = None
        try:
            if http:
                # shutdown() waits for a serving thread, which a room that
                # failed before it served never had.
                if getattr(http, "service", None) is not None:
                    http.shutdown()
                http.server_close()
        finally:
            stop(proc)


def main():
    # Started without a console (pythonw), there is nowhere to print to.
    if sys.stdout is None or sys.stderr is None:
        sys.stdout = sys.stderr = open(os.devnull, "w")
    from room_window import RoomWindow

    room = Room()
    try:
        RoomWindow(room.start, room.stop).run()
    finally:
        room.stop()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
