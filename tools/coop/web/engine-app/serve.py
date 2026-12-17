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
room starts it this way (start()).

    python3 tools/coop/web/engine-app/serve.py [--port 8790] [--site DIR] [--game-dir DIR]
"""

import argparse
import functools
import hmac
import http.server
import json
import re
import shutil
import sys
import threading
from pathlib import Path
from urllib.parse import unquote

sys.path.insert(0, str(Path(__file__).resolve().parent))
import page_network  # noqa: E402

ROOT = Path(__file__).resolve().parents[4]
SITE = ROOT / "build-web" / "engine-app" / "site"
# The page keeps the archives per address, so a fixed port finds them again.
ROOM_PORT = 47817
# The files of a game folder the page keeps, as app.js names them.
ARCHIVE = re.compile(r"[^/]+\.(hpi|ufo|ccx|gpf|gp3|gp4|sd7)", re.IGNORECASE)
MUSIC = re.compile(r"music/[^/]+\.(mp3|ogg|wav)", re.IGNORECASE)


def game_files(folder):
    """{kept name: path} for the archives and music of a game folder.

    Symbolic links are left out, as the room's own server leaves them out.
    """
    found = {}
    if folder is None:
        return found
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


class Access:
    """Who may use a server that is reached from outside this computer.

    invites maps a link's secret to its seat, "host" or "guest". A browser
    that opens /?k=SECRET is given the secret as a cookie and sent to the
    page; every other request must carry the cookie. hosts are the names the
    server answers to besides this computer's own (the Tailscale name).
    Without invites the server is for this computer alone, as before.
    """

    COOKIE = "oa_seat"

    def __init__(self, invites=None, hosts=()):
        self.invites = dict(invites or {})
        self.hosts = set(hosts)

    def seat_for(self, secret):
        for known, seat in self.invites.items():
            if secret and hmac.compare_digest(known.encode(), secret.encode()):
                return seat
        return None

    def seat_of(self, headers):
        """The seat a request's cookie names, None without a valid one."""
        for part in (headers.get("Cookie") or "").split(";"):
            name, _, value = part.strip().partition("=")
            if name == self.COOKIE:
                return self.seat_for(value)
        return None


class IsolatedHandler(http.server.SimpleHTTPRequestHandler):
    """Static files with the isolation headers, never cached."""

    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".wasm": "application/wasm",
        ".js": "text/javascript",
        ".data": "application/octet-stream",
    }

    def __init__(self, *args, offered=None, network=None, access=None, **kwargs):
        self.offered = offered or {}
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

    def _seat(self):
        """This request's seat: "solo" on a server without invitations."""
        if not self.access.invites:
            return "solo"
        return self.access.seat_of(self.headers)

    def _enter(self):
        """Answer /?k=SECRET: keep a valid secret as a cookie and go to the page."""
        query = self.path.partition("?")[2]
        secret = next(
            (part[2:] for part in query.split("&") if part.startswith("k=")), ""
        )
        if self.access.seat_for(secret) is None:
            self.send_error(403, "This link is not an invitation to this game.")
            return
        local = (self.headers.get("Host") or "").startswith(("127.0.0.1", "localhost"))
        self.send_response(303)
        self.send_header("Location", "/")
        self.send_header(
            "Set-Cookie",
            f"{Access.COOKIE}={secret}; Path=/; HttpOnly; SameSite=Strict"
            + ("" if local else "; Secure"),
        )
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_GET(self):
        if not self._host_allowed():
            self.send_error(403)
            return
        # Always the files as they are now: a copy kept from an earlier
        # visit is never confirmed by date, which an older build may share.
        del self.headers["If-Modified-Since"]
        path = unquote(self.path.split("?", 1)[0])
        if self.access.invites and path == "/" and "k=" in self.path:
            self._enter()
            return
        seat = self._seat()
        if seat is None:
            self.send_error(403, "Open the link the host sent you.")
            return
        if path == "/seat.json":
            body = json.dumps({"seat": seat}).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if path == "/net" and self.network is not None:
            self.network.serve(self, host=seat == "host")
            return
        if path == "/game-files.json" and self.offered:
            files = [
                {"name": name, "size": source.stat().st_size}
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
        if not self._host_allowed() or self._seat() is None:
            self.send_error(403)
            return
        super().do_HEAD()

    def log_message(self, format, *args):
        pass


def make_server(site, port, game_dir=None, access=None):
    """A server for site on 127.0.0.1; port 0 takes a free one.

    It listens on this computer alone either way: with invitations (access)
    it is a Tailscale link on this computer that carries the others to it.
    """
    handler = functools.partial(
        IsolatedHandler,
        directory=str(site),
        offered=game_files(game_dir),
        network=page_network.Relay(),
        access=access,
    )
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), handler)
    server.daemon_threads = True
    return server


def built(site=SITE):
    """Whether the game has been built into site."""
    return (Path(site) / "open-annihilation.wasm").is_file()


def start(game_dir, site=SITE, port=ROOM_PORT, access=None):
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
        server = make_server(site, port, game_dir, access)
    except OSError:
        server = make_server(site, 0, game_dir, access)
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
