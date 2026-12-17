# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Serve the original engine, built for the browser, to the host and to invited friends.

The host sees one window (room_window.py) and no console: every line this
prints, and every line Tailscale prints, goes to the window.
"""

import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import sys
import threading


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


# How the host plays the original engine in the browser (engine-app/serve.py):
# alone on this computer, or with friends who are sent a link.
MODES = ("solo", "online")


class Room:
    """The engine page's server on this computer."""

    def __init__(self, engine_app=None):
        # The original engine's game for the browser (engine-app/build.sh);
        # None takes engine-app/serve.py's.
        self.engine_app = engine_app
        self.http = None
        self.proc = None
        self.lock = threading.Lock()

    def start(self, folder, mode, say):
        """Serve the game; called off the window's thread. Returns what the window shows."""
        if mode not in MODES:
            raise ValueError("Choose how to play.")
        sys.path.insert(0, str(Path(__file__).resolve().parent / "engine-app"))
        import serve as engine_app

        site = self.engine_app or engine_app.SITE
        online = mode == "online"
        access = None
        if online:
            # One secret link for the host and one for the guests.
            access = engine_app.Access(
                {secrets.token_urlsafe(24): "host", secrets.token_urlsafe(24): "guest"}
            )
        say("Starting the game over " + folder)
        http, origin = engine_app.start(Path(folder), site, access=access)
        http.service = "engine-app"  # so stop() shuts it down
        with self.lock:
            self.http = http
        say("The game is served at " + origin)
        if not online:
            return dict(
                rows=[],
                note="The game opens in Chrome or Edge 137 or newer. The first start copies your archives into the browser.",
                open=origin,
                seats=dict,
                solo=True,
            )
        proc, public = start_funnel(origin.rstrip("/"), say)
        with self.lock:
            self.proc = proc
        access.hosts.add(public.split("//", 1)[1].rsplit(":", 1)[0].lower())
        links = {seat: secret for secret, seat in access.invites.items()}

        def seats():
            if self.proc and self.proc.poll() is not None:
                raise ValueError("The Tailscale connection ended, so the room closed.")
            return {}

        return dict(
            rows=[("Link for your friend", f"{public}/?k={links['guest']}")],
            note="Send your friend the link. Anyone who has it can join and can download your game files, so send it only to them. Both of you need Chrome or Edge 137 or newer.",
            # The host plays at this computer's own address, where the
            # browser already keeps the archives from playing alone.
            open=f"{origin}?k={links['host']}",
            seats=seats,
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
        RoomWindow(room.start, room.stop, look_for_update=True).run()
    finally:
        room.stop()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
