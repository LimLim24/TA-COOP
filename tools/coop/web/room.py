# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Serve the original engine, built for the browser, behind a link and a password.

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


# The words a password is made of: easy to read out and to type, and none
# of them from the game.
WORDS = (
    "amber anchor arrow basalt beacon birch bridge canyon cedar cinder cobalt comet "
    "copper coral crater delta ember falcon flint forge glacier granite harbor hollow "
    "iron island jasper juniper lantern ledge marble meadow mesa mirror north onyx "
    "orbit pillar pine quartz raven reef ridge river signal silver slate spruce storm "
    "summit thunder tundra valley vector willow winter"
).split()


def new_password():
    """A password like Storm-Ridge-482, from the system's own source of chance.

    `secrets` draws on the operating system's generator (on Windows, the one
    its own cryptography uses), so nothing in this file or about this
    computer predicts it. About 22 bits, behind a limit on guesses.
    """
    first, second = (secrets.choice(WORDS).capitalize() for _ in range(2))
    return f"{first}-{second}-{secrets.randbelow(900) + 100}"


def forget_kept_password():
    """Remove the password an earlier version kept between runs."""
    root = os.getenv("LOCALAPPDATA")
    try:
        if root:
            (Path(root) / "TA-COOP" / "password.txt").unlink()
    except OSError:
        pass


def extra_archives():
    """Archives of the player's own that the game is given with the game folder's.

    Every TA-COOP*.ufo beside the program the player started, and in the
    TA-COOP folder of this computer's settings. The larger menu art made for
    a player is such a file (README.md): it is theirs, made from their game,
    and is never part of this package.
    """
    folders = []
    program = os.environ.get("TA_COOP_EXE")
    if program:
        folders.append(Path(program).parent)
    root = os.getenv("LOCALAPPDATA")
    if root:
        folders.append(Path(root) / "TA-COOP")
    found = []
    for folder in folders:
        try:
            paths = sorted(folder.iterdir())
        except OSError:
            continue
        found += [
            path
            for path in paths
            if path.is_file()
            and not path.is_symlink()
            and path.name.lower().startswith("ta-coop")
            and path.suffix.lower() == ".ufo"
        ]
    return found


class Room:
    """The game's server on this computer, and the link that reaches it."""

    def __init__(self, engine_app=None, funnel=None, password=None):
        # The original engine's game for the browser (engine-app/build.sh);
        # None takes engine-app/serve.py's.
        self.engine_app = engine_app
        # What makes the link: start_funnel, or a test's stand-in.
        self.funnel = funnel or start_funnel
        self.password = password
        self.http = None
        self.proc = None
        self.lock = threading.Lock()

    def start(self, folder, say):
        """Serve the game; called off the window's thread. Returns what the window shows."""
        sys.path.insert(0, str(Path(__file__).resolve().parent / "engine-app"))
        import serve as engine_app

        site = self.engine_app or engine_app.SITE
        # A new password each time the server starts: one given out before
        # stops working when the server stops.
        password = self.password or new_password()
        forget_kept_password()
        # This computer's own browser is signed in by a key in its address,
        # good for this run alone.
        access = engine_app.Access(password, local_key=secrets.token_urlsafe(24))
        say("Starting the game over " + folder)
        http, origin = engine_app.start(
            Path(folder), site, access=access, extras=extra_archives()
        )
        http.service = "engine-app"  # so stop() shuts it down
        with self.lock:
            self.http = http
        say("The game is served at " + origin)
        local = f"{origin}?k={access.local_key}"
        try:
            proc, public = self.funnel(origin.rstrip("/"), say)
        except (ValueError, OSError, subprocess.SubprocessError) as problem:
            # No link: the game still plays on this computer.
            say(f"No link for other computers: {problem}")
            return dict(
                rows=[("Link", "None: " + str(problem))],
                note="The server is running for this computer only. Other people cannot reach it until Tailscale is installed and signed in here.",
                open=local,
                watch=lambda: None,
            )
        with self.lock:
            self.proc = proc
        access.hosts.add(public.split("//", 1)[1].rsplit(":", 1)[0].lower())

        def watch():
            if self.proc and self.proc.poll() is not None:
                raise ValueError("The Tailscale link ended, so the server stopped.")

        return dict(
            rows=[("Link", public), ("Password", password)],
            note="Give the link and the password to the people you are playing with. They sign in, then play in Chrome or Edge 137 or newer. They can download your game files, so share these only with them.",
            open=local,
            watch=watch,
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
