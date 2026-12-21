# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Serve the game built for WebAssembly on this machine alone.

Serves build-web/engine-app/site (tools/coop/web/engine-app/build.sh) on
127.0.0.1 with the two headers that isolate the page from other origins
(Cross-Origin-Opener-Policy and Cross-Origin-Embedder-Policy): without them
the browser gives the page no shared memory, and the game's threads cannot
start. Nothing is listened for on other addresses, and a request naming
another host (a page elsewhere pointing a name at this address) is refused.

With --game-dir, the page is also offered that Total Annihilation folder's
archives and music (game-files.json, then game-files/<name>), and keeps them
in the browser without asking the player to choose the folder; the TA-COOP
room starts it this way (start()). Where that folder holds the game's menu
art, the page is offered it too (look/<name>, from game_look.py) and draws
itself with it. Like the game's files, the art goes only to a browser that
has signed in: the sign-in page is drawn without it.

    python3 tools/coop/web/engine-app/serve.py [--port 8790] [--site DIR] [--game-dir DIR]
"""

import argparse
import functools
import hmac
import http.server
import json
import secrets
import re
import shutil
import sys
import threading
import time
from pathlib import Path
from urllib.parse import parse_qs, unquote

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import game_look  # noqa: E402
import page_network  # noqa: E402

ROOT = Path(__file__).resolve().parents[4]
# The computer player that plays the Hard seats (brains/warlord). The page
# puts these files in the game's own Brains folder before the game starts.
BRAIN = ROOT / "brains" / "warlord"
BRAIN_FILES = ("oabrain.yaml", "brain.lua")
SITE = ROOT / "build-web" / "engine-app" / "site"
# The page keeps the archives per address, so a fixed port finds them again.
ROOM_PORT = 47817
# The files of a game folder the page keeps, as app.js names them.
ARCHIVE = re.compile(r"[^/]+\.(hpi|ufo|ccx|gpf|gp3|gp4|sd7)", re.IGNORECASE)
MUSIC = re.compile(r"music/[^/]+\.(mp3|ogg|wav)", re.IGNORECASE)


def game_files(folder, extras=()):
    """{kept name: path} for the archives and music of a game folder.

    Symbolic links are left out, as the room's own server leaves them out.
    `extras` are archives outside the folder that are offered with its own,
    such as art made for this player: each is left out where the folder
    holds a file of its name, or where it is no archive.
    """
    found = {}
    if folder is None:
        return found
    for path in extras:
        path = Path(path)
        if path.is_file() and not path.is_symlink() and ARCHIVE.fullmatch(path.name):
            found[path.name.lower()] = path
    for path in sorted(Path(folder).iterdir()):
        if path.is_symlink():
            continue
        if path.is_file() and ARCHIVE.fullmatch(path.name):
            found[path.name.lower()] = path
        elif path.is_dir() and path.name.lower() == "music":
            for track in sorted(path.iterdir()):
                name = f"music/{track.name}".lower()
                if track.is_file() and not track.is_symlink() and MUSIC.fullmatch(name):
                    found[name] = track
    return found


# What an offered file is for, so that a player downloads only what they
# will play: "game" (every battle needs it), "campaign" (missions, their
# briefings and their pictures), "music", and "unused" (what the game never
# reads: the installer's files and the map editor's pieces).
UNUSED_FOLDERS = ("install/", "installres/", "sections/")
MISSION = re.compile(rb"missionfile\s*=\s*([^;\r\n]+)", re.IGNORECASE)


def game_parts(offered, extras=()):
    """{kept name: part} for the files game_files found.

    An archive is "unused" when all it holds is in the installer's or the map
    editor's folders, and "campaign" when all it holds besides those is
    briefings, the maps the campaigns name as their missions, and the
    missions' pictures. Any
    other archive, one that cannot be read, and every extra is "game": a
    file is left out of a download only when it is known what it is.
    """
    extras = {Path(path).name.lower() for path in extras}
    listed = {}
    missions = set()
    for name, path in offered.items():
        if name.startswith("music/") or name in extras:
            continue
        try:
            archive = game_look.Archive(path)
        except (OSError, ValueError):
            continue
        try:
            listed[name] = sorted(archive.entries)
            for inside in listed[name]:
                if inside.startswith("camps/") and inside.endswith(".tdf"):
                    for mission in MISSION.findall(archive.read(inside)):
                        mission = mission.decode("latin-1").strip().lower()
                        missions.add(mission.rsplit(".", 1)[0])
        except game_look.UNREADABLE:
            # What could not be read through is not known: it stays "game".
            listed.pop(name, None)
        finally:
            archive.close()

    def part(name):
        if name.startswith("music/"):
            return "music"
        inside = [entry for entry in listed.get(name, ()) if "/" in entry]
        if not inside:
            return "game"
        if all(entry.startswith(UNUSED_FOLDERS) for entry in inside):
            return "unused"
        # What the game never reads does not make an archive anything else.
        inside = [entry for entry in inside if not entry.startswith(UNUSED_FOLDERS)]
        campaign = all(
            entry.startswith(("camps/", "bitmaps/glamour/"))
            or (
                entry.startswith("maps/")
                and entry[len("maps/") :].rsplit(".", 1)[0] in missions
            )
            for entry in inside
        )
        return "campaign" if campaign else "game"

    return {name: part(name) for name in offered}


# The page a browser sees before it has signed in. It stands alone (no
# other file is served to a stranger) and looks like the game's page.
SIGN_IN_PAGE = """<!doctype html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>TA-COOP</title>
<style>
  html, body { height: 100%; margin: 0; }
  body { background: #05070a radial-gradient(ellipse at 50% 35%, #16222e 0, #05070a 70%);
    color: #c8dcec; font: 15px/1.4 "Trebuchet MS", "Segoe UI", sans-serif;
    display: grid; place-items: center; }
  form { width: min(420px, 88vw); padding: 26px 28px 24px; background: linear-gradient(#27323d, #161d25);
    border: 2px solid; border-color: #6f8496 #1b242d #10161c #5b6f80; box-shadow: 0 0 0 1px #000, 0 18px 50px #000b; }
  h1 { margin: 0 0 4px; font-size: 13px; letter-spacing: .32em; color: #7fe3ff; text-transform: uppercase; }
  h2 { margin: 0 0 18px; font-size: 26px; color: #fff; letter-spacing: .04em; text-transform: uppercase; }
  label { display: block; font-size: 12px; letter-spacing: .14em; text-transform: uppercase; color: #9fb6c8; }
  input { display: block; width: 100%; box-sizing: border-box; margin: 6px 0 16px; padding: 10px 12px;
    background: #05090d; color: #dff6ff; font: 18px Consolas, "Courier New", monospace; letter-spacing: .06em;
    border: 2px solid; border-color: #0c1116 #56697a #6f8496 #10161c; outline: none; }
  input:focus { box-shadow: 0 0 0 1px #7fe3ff; }
  button { width: 100%; padding: 11px; font: bold 15px "Trebuchet MS", sans-serif; letter-spacing: .2em;
    text-transform: uppercase; color: #eaf7ff; background: linear-gradient(#4a5d6e, #2a3743);
    border: 2px solid; border-color: #93a9bb #1b242d #10161c #7b90a2; cursor: pointer; }
  button:hover { background: linear-gradient(#587086, #324250); }
  button:active { border-color: #10161c #7b90a2 #93a9bb #1b242d; }
  .wrong { margin: 0 0 14px; color: #ffb199; }
  small { display: block; margin-top: 14px; color: #7d92a3; }
</style>
<form method="post" action="/sign-in" autocomplete="off">
  <h1>TA-COOP</h1>
  <h2>Sign in</h2>
  <!--wrong-->
  <label for="password">Password from the host</label>
  <input id="password" name="password" type="password" maxlength="64" autofocus required>
  <button>Enter</button>
  <small>You need Chrome or Edge 137 or newer.</small>
</form>
</html>
"""


class Access:
    """Who may use a server that is reached from outside this computer.

    With a password, a browser must sign in before anything else is served:
    the sign-in page takes the password and the server keeps the browser's
    session in a cookie. local_key signs this computer's own browser in
    without typing, by /?k=KEY at this computer's own address alone. hosts
    are the names the server answers to besides this computer's own (the
    Tailscale name). Without a password the server is for this computer
    alone and asks nothing.
    """

    COOKIE = "oa_session"
    # Wrong passwords allowed in WINDOW seconds, from everyone together: the
    # server sits behind one Tailscale link, so every guess looks alike.
    TRIES = 12
    WINDOW = 60.0

    def __init__(self, password=None, local_key=None, hosts=()):
        self.password = password
        self.local_key = local_key
        self.hosts = set(hosts)
        self.sessions = set()
        self.misses = []
        self.lock = threading.Lock()

    @staticmethod
    def _same(a, b):
        return bool(a) and bool(b) and hmac.compare_digest(a.encode(), b.encode())

    def sign_in(self, password, now=None):
        """A new session for the right password; None for a wrong one or too many."""
        now = time.monotonic() if now is None else now
        with self.lock:
            self.misses = [t for t in self.misses if now - t < self.WINDOW]
            if len(self.misses) >= self.TRIES:
                return None
            # Typed by a person: spaces around it and its case do not count.
            if not self._same(self.password.lower(), password.strip().lower()):
                self.misses.append(now)
                return None
            return self._session()

    def sign_in_locally(self, key):
        with self.lock:
            return self._session() if self._same(self.local_key, key) else None

    def _session(self):
        session = secrets.token_urlsafe(24)
        self.sessions.add(session)
        return session

    def signed_in(self, headers):
        if self.password is None:
            return True
        for part in (headers.get("Cookie") or "").split(";"):
            name, _, value = part.strip().partition("=")
            if name == self.COOKIE and value in self.sessions:
                return True
        return False


class IsolatedHandler(http.server.SimpleHTTPRequestHandler):
    """Static files with the isolation headers, never cached."""

    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".wasm": "application/wasm",
        ".js": "text/javascript",
        ".data": "application/octet-stream",
    }

    def __init__(
        self,
        *args,
        offered=None,
        parts=None,
        network=None,
        access=None,
        look=None,
        **kwargs,
    ):
        self.offered = offered or {}
        self.parts = parts or {}
        self.look = look or {}
        self.network = network
        self.access = access or Access()
        super().__init__(*args, **kwargs)

    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def _host_allowed(self):
        host = (self.headers.get("Host") or "").rsplit(":", 1)[0].lower()
        return host in ("127.0.0.1", "localhost") or host in self.access.hosts

    def _local(self):
        host = (self.headers.get("Host") or "").rsplit(":", 1)[0].lower()
        return host in ("127.0.0.1", "localhost")

    def _welcome(self, session):
        """Keep a new session as a cookie and go to the game's page."""
        self.send_response(303)
        self.send_header("Location", "/")
        self.send_header(
            "Set-Cookie",
            f"{Access.COOKIE}={session}; Path=/; HttpOnly; SameSite=Strict"
            + ("" if self._local() else "; Secure"),
        )
        self.send_header("Content-Length", "0")
        self.end_headers()

    def _sign_in_page(self, wrong=False):
        body = SIGN_IN_PAGE.replace(
            "<!--wrong-->",
            (
                '<p class="wrong">That is not the password. Check it with the host.</p>'
                if wrong
                else ""
            ),
        ).encode()
        self.send_response(401 if wrong else 200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _json(self, value):
        body = json.dumps(value).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        if not self._host_allowed():
            self.send_error(403)
            return
        if self.path != "/sign-in" or self.access.password is None:
            self.send_error(404)
            return
        length = int(self.headers.get("Content-Length") or 0)
        if not 0 < length <= 512:
            self.send_error(400)
            return
        fields = parse_qs(self.rfile.read(length).decode("utf-8", "replace"))
        session = self.access.sign_in((fields.get("password") or [""])[0])
        if session:
            self._welcome(session)
        else:
            self._sign_in_page(wrong=True)

    def do_GET(self):
        if not self._host_allowed():
            self.send_error(403)
            return
        # Always the files as they are now: a copy kept from an earlier
        # visit is never confirmed by date, which an older build may share.
        del self.headers["If-Modified-Since"]
        path, _, query = self.path.partition("?")
        path = unquote(path)
        if not self.access.signed_in(self.headers):
            key = (parse_qs(query).get("k") or [""])[0]
            session = self._local() and self.access.sign_in_locally(key)
            if session:
                self._welcome(session)
            elif path == "/":
                self._sign_in_page()
            else:
                self.send_error(403, "Sign in at this address first.")
            return
        if path == "/seat.json":
            self._json({"seat": "solo" if self.access.password is None else "player"})
            return
        if path == "/hosts.json" and self.network is not None:
            self._json({"hosts": self.network.hosting()})
            return
        if path == "/net" and self.network is not None:
            self.network.serve(self)
            return
        if path.startswith("/look/"):
            body = self.look.get(path[len("/look/") :])
            if body is None:
                self.send_error(404)
                return
            kind = "application/json" if path.endswith(".json") else "image/png"
            self.send_response(200)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if path.startswith("/brain/"):
            name = path[len("/brain/") :]
            source = BRAIN / name
            if name not in BRAIN_FILES or not source.is_file():
                self.send_error(404)
                return
            body = source.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if path == "/game-files.json" and self.offered:
            files = [
                {
                    "name": name,
                    "size": source.stat().st_size,
                    "part": self.parts.get(name, "game"),
                }
                for name, source in self.offered.items()
            ]
            body = json.dumps({"files": files}).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if path.startswith("/game-files/"):
            source = self.offered.get(path[len("/game-files/") :])
            if source is None:
                self.send_error(404)
                return
            with open(source, "rb") as stream:
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(source.stat().st_size))
                self.end_headers()
                shutil.copyfileobj(stream, self.wfile, 1 << 20)
            return
        super().do_GET()

    def do_HEAD(self):
        if not self._host_allowed() or not self.access.signed_in(self.headers):
            self.send_error(403)
            return
        super().do_HEAD()

    def log_message(self, format, *args):
        pass


def make_server(site, port, game_dir=None, access=None, extras=()):
    """A server for site on 127.0.0.1; port 0 takes a free one.

    It listens on this computer alone either way: with a password (access)
    it is a Tailscale link on this computer that carries the others to it.
    """
    # What the game never reads is not offered at all.
    found = game_files(game_dir, extras)
    parts = game_parts(found, extras)
    offered = {name: path for name, path in found.items() if parts[name] != "unused"}
    handler = functools.partial(
        IsolatedHandler,
        directory=str(site),
        offered=offered,
        parts=parts,
        network=page_network.Relay(),
        access=access,
        look=game_look.page_art(game_dir, extras) if game_dir else None,
    )
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), handler)
    server.daemon_threads = True
    return server


def built(site=SITE):
    """Whether the game has been built into site."""
    return (Path(site) / "open-annihilation.wasm").is_file()


def start(game_dir, site=SITE, port=ROOM_PORT, access=None, extras=()):
    """Serve the game over game_dir in a thread; returns (server, address).

    Takes ROOM_PORT, where the browser keeps what it copied on the last
    visit, or any free port when that one is busy. server.shutdown() and
    server.server_close() end it.
    """
    if not built(site):
        raise ValueError(
            "The original engine has not been built for the browser "
            "(tools/coop/web/engine-app/build.sh)."
        )
    try:
        server = make_server(site, port, game_dir, access, extras)
    except OSError:
        server = make_server(site, 0, game_dir, access, extras)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server, f"http://127.0.0.1:{server.server_address[1]}/"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port", type=int, default=8790)
    parser.add_argument("--site", type=Path, default=SITE)
    parser.add_argument(
        "--game-dir", type=Path, help="offer this game folder to the page"
    )
    args = parser.parse_args()
    if not built(args.site):
        raise SystemExit(
            f"{args.site} holds no game; run tools/coop/web/engine-app/build.sh"
        )
    server = make_server(args.site, args.port, args.game_dir)
    print(
        f"Open http://127.0.0.1:{server.server_address[1]}/ in Chrome or Edge 137 or newer"
    )
    server.serve_forever()


if __name__ == "__main__":
    main()
