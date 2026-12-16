# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Private archive service for two seats, or one in single player. Bind only to loopback."""

import argparse
from battle import Battle
import hud_room
from collections import deque
from hashlib import sha256
from http.cookies import SimpleCookie, CookieError
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import music as soundtrack
from pathlib import Path
import re
import secrets
import threading
import time
from urllib.parse import urlsplit

ROOT = Path(__file__).resolve().parent
CHUNK = 4 * 1024**2
STATIC = {
    "/": ("index.html", "text/html"),
    "/app.js": ("app.js", "text/javascript"),
    "/worker.js": ("worker.js", "text/javascript"),
    "/battle.js": ("battle.js", "text/javascript"),
    "/units.js": ("units.js", "text/javascript"),
    "/sounds.js": ("sounds.js", "text/javascript"),
    "/fx.js": ("fx.js", "text/javascript"),
    "/play.js": ("play.js", "text/javascript"),
    "/lockstep.js": ("lockstep.js", "text/javascript"),
    "/atlas.js": ("atlas.js", "text/javascript"),
    "/reader.js": ("reader.js", "text/javascript"),
    "/engine_host.js": ("engine_host.js", "text/javascript"),
    "/engine_sim.js": ("engine_sim.js", "text/javascript"),
    "/style.css": ("style.css", "text/css"),
    "/music.js": ("music.js", "text/javascript"),
    "/draw.js": ("draw.js", "text/javascript"),
    "/cinema.css": ("cinema.css", "text/css"),
    "/signal.mp3": ("signal.mp3", "audio/mpeg"),
    "/c349.webp": ("c349.webp", "image/webp"),
    "/2b45.webp": ("2b45.webp", "image/webp"),
    "/de45.webp": ("de45.webp", "image/webp"),
    "/7d6e.webp": ("7d6e.webp", "image/webp"),
    "/menu.js": ("menu.js", "text/javascript"),
    "/menu_worker.js": ("menu_worker.js", "text/javascript"),
    "/menu.css": ("menu.css", "text/css"),
    "/hud.js": ("hud.js", "text/javascript"),
    "/hud.css": ("hud.css", "text/css"),
    "/setup.js": ("setup.js", "text/javascript"),
    "/campaign.js": ("campaign.js", "text/javascript"),
    "/campaign.css": ("campaign.css", "text/css"),
}
# The engine's simulation for battles, as tools/coop/web/engine/build.sh
# builds it. A room without it plays the script rules of battle.js.
ENGINE = ROOT.parents[2] / "build-web" / "engine-wasm"
ENGINE_FILES = {
    "/engine.js": ("oa-web-bridge.js", "text/javascript"),
    "/engine.wasm": ("oa-web-bridge.wasm", "application/wasm"),
}
SEATS = ("host", "guest")
# A single-player launch link works once, within this many seconds of the
# host window making it.
LAUNCH_SECONDS = 120
# Headers a proxy or a remote client adds. A single-player room is never
# reached through a proxy, so a request carrying any of them is refused.
REMOTE_HEADERS = (
    "Tailscale-User-Login",
    "Tailscale-User-Name",
    "Tailscale-User-Profile-Pic",
    "X-Room-Invite",
    "Forwarded",
    "X-Forwarded-For",
    "X-Forwarded-Host",
    "X-Forwarded-Proto",
    "X-Real-IP",
)


def generate(path):
    codes = {seat: secrets.token_urlsafe(24) for seat in SEATS}
    with path.open("x", encoding="utf8") as output:
        json.dump({k: sha256(v.encode()).hexdigest() for k, v in codes.items()}, output)
    for seat, code in codes.items():
        print(seat, code)


def catalog(folder):
    entries = []
    locations = {}
    seen = set()
    for path in sorted(folder.iterdir(), key=lambda p: p.name.lower()):
        if (
            path.suffix.lower() not in {".hpi", ".gp3", ".ufo", ".ccx"}
            or path.is_symlink()
            or not path.is_file()
        ):
            continue
        name = path.name.lower()
        size = path.stat().st_size
        if name in seen or not 0 < size < 2**32:
            raise ValueError("Duplicate or unsupported archive: " + name)
        seen.add(name)
        hashes = []
        with path.open("rb") as f:
            if f.read(8) != b"HAPI\x00\x00\x01\x00":
                raise ValueError("Expected a TA v1 archive: " + name)
            f.seek(0)
            while block := f.read(CHUNK):
                key = sha256(block).hexdigest()
                locations[key] = (path, len(hashes) * CHUNK, len(block))
                hashes.append(key)
        entries.append(dict(name=name, size=size, hashes=hashes))
    if not entries:
        raise ValueError("No TA archives found in the selected folder.")
    return entries, locations


def player_logins(origin, host=None, guest=None):
    """Remote rooms require two explicit Tailscale accounts. Never infer one from a request."""
    if re.fullmatch(r"http://127[.]0[.]0[.]1:[0-9]{1,5}", origin):
        if host is not None or guest is not None:
            raise ValueError("Player identities require a Tailscale HTTPS address.")
        return {}
    if not re.fullmatch(r"https://[a-z0-9.-]+[.]ts[.]net(?::[0-9]+)?", origin):
        raise ValueError("Expected the HTTPS address of your Tailscale Serve route.")
    seats = {}
    for seat, login in zip(SEATS, (host, guest)):
        if not isinstance(login, str) or not re.fullmatch(
            r"[a-zA-Z0-9._+'%-]+@[a-zA-Z0-9.-]+", login.strip()
        ):
            raise ValueError("Enter the exact Tailscale sign-in email for each player.")
        seats[login.strip().lower()] = seat
    if len(seats) != 2:
        raise ValueError("Use two different Tailscale accounts.")
    return seats


class Service:
    """The room's archives, sessions and battle.

    `solo` makes a single-player room: one seat, no passwords, entered only
    through `launch_link` tokens. It is fixed when the service is made and
    nothing a client sends changes it.
    """

    def __init__(
        self,
        folder,
        keys,
        origin,
        wasm,
        host=None,
        guest=None,
        *,
        invites=None,
        solo=False,
        music=None,
        engine=None,
    ):
        self.invites = invites
        self.solo = solo is True
        self.seats = ("host",) if self.solo else SEATS
        self.launch = None
        if self.solo:
            if (
                not re.fullmatch(r"http://127[.]0[.]0[.]1:[0-9]{1,5}", origin)
                or invites is not None
                or host is not None
                or guest is not None
                or keys is not None
            ):
                raise ValueError("Invalid single-player room")
            self.accounts = {}
        elif invites is not None:
            if (
                not re.fullmatch(r"https://[a-z0-9.-]+[.]ts[.]net:(8443|10000)", origin)
                or set(invites.values()) != set(SEATS)
                or len(invites) != 2
                or host is not None
                or guest is not None
            ):
                raise ValueError("Invalid invite room")
            self.accounts = {}
        else:
            self.accounts = player_logins(origin, host, guest)
        # The player's soundtrack stays on this computer: only a loopback room
        # may serve it, to its own signed-in browsers.
        if music is not None and (self.invites or self.accounts):
            raise ValueError("Music is served only in a loopback room.")
        self.music = soundtrack.scan_disc(music) if music is not None else {}
        self.cookie = (
            "__Host-ta_room"
            if self.accounts or self.invites
            else "ta_solo" if self.solo else "ta_session"
        )
        self.keys = keys
        self.origin = origin
        self.wasm = wasm.read_bytes()
        # The engine module's files, when a folder holding both is given.
        self.engine = {}
        if engine is not None and all(
            (Path(engine) / file).is_file() for file, _ in ENGINE_FILES.values()
        ):
            self.engine = {
                path: ((Path(engine) / file).read_bytes(), mime)
                for path, (file, mime) in ENGINE_FILES.items()
            }
        entries, self.locations = catalog(folder)
        version = sha256(self.wasm + json.dumps(entries).encode()).hexdigest()
        self.manifest = dict(files=entries, chunk=CHUNK, version=version)
        self.battle = None
        self.selection = None
        self.revision = 0
        self.pins = {}
        self.sessions = {}
        self.failures = {key: deque() for key in (*SEATS, "local")}
        self.lock = threading.Lock()

    def launch_link(self):
        """Make a fresh single-player launch token; any earlier one stops working."""
        if not self.solo:
            raise ValueError("Only a single-player room has launch links.")
        token = secrets.token_urlsafe(32)
        with self.lock:
            self.launch = (
                sha256(token.encode()).hexdigest(),
                time.monotonic() + LAUNCH_SECONDS,
            )
        return token

    def enter(self, token):
        """Exchange a launch token for the single seat's session token, once.

        Any attempt uses up the pending token, right or wrong, so a token is
        never tried twice.
        """
        if not self.solo or not isinstance(token, str) or not token.isascii():
            return None
        now = time.monotonic()
        with self.lock:
            pending, self.launch = self.launch, None
            if (
                pending is None
                or now >= pending[1]
                or not secrets.compare_digest(
                    pending[0], sha256(token.encode()).hexdigest()
                )
            ):
                return None
            session = secrets.token_urlsafe(32)
            self.sessions["host"] = dict(
                token=session,
                name="You",
                expiry=now + 8 * 3600,
                last=now,
                activity=now,
                ready=False,
            )
            return session

    def present(self, now):
        """Whether every seat of the room is prepared and here."""
        return all(
            (s := self.sessions.get(k))
            and s["ready"]
            and now - s["last"] < 5
            and now - s["activity"] < 1800
            and now < s["expiry"]
            for k in self.seats
        )

    def login(self, code, identity, name=""):
        if self.solo:
            return None
        if (self.accounts or self.invites) and identity not in SEATS:
            return None
        if not isinstance(name, str):
            return None
        name = name.strip()
        if (self.invites and not name) or (
            name and not re.fullmatch(r"[\w .’-]{1,18}", name)
        ):
            return None
        now = time.monotonic()
        with self.lock:
            attempts = self.failures[identity]
            while attempts and attempts[0] < now - 60:
                attempts.popleft()
            if len(attempts) >= 12:
                return None
            if not isinstance(code, str) or not code.isascii():
                return None
            digest = sha256(code.encode()).hexdigest()
            for seat in SEATS:
                if identity not in ("local", seat):
                    continue
                if secrets.compare_digest(self.keys[seat], digest):
                    previous = self.sessions.get(seat)
                    if (
                        self.invites
                        and previous
                        and previous["expiry"] > now
                        and now - previous["activity"] < 1800
                    ):
                        raise ValueError(
                            "That seat is already in use. Sign out on the other browser or wait for the session to expire."
                        )
                    token = secrets.token_urlsafe(32)
                    self.sessions[seat] = dict(
                        token=token,
                        name=name or seat.title(),
                        expiry=now + 8 * 3600,
                        last=now,
                        activity=now,
                        ready=False,
                    )
                    return token
            attempts.append(now)
            return None

    def state(self, token, identity, action="", version=None, data=None):
        now = time.monotonic()
        with self.lock:
            for seat, current in self.sessions.items():
                if identity != (seat if self.accounts or self.invites else "local"):
                    continue
                if (
                    current["expiry"] <= now
                    or now - current["activity"] >= 1800
                    or not secrets.compare_digest(
                        current["token"].encode(), token.encode()
                    )
                ):
                    continue
                if action == "/logout":
                    del self.sessions[seat]
                    return {"ok": True}
                current["last"] = now
                if action and action != "/turn":
                    current["activity"] = now
                if action == "/ready":
                    current["ready"] = version == self.manifest["version"]
                if self.battle:
                    self.battle.update(now, self.present(now))
                    if action in ("/select", "/mark"):
                        raise ValueError("End the battle before changing the map.")
                if action in (
                    "/start",
                    "/end",
                    "/pause",
                    "/order",
                    "/turn",
                    "/restart",
                    "/agree",
                    "/resync",
                    "/speed",
                    "/chat",
                ):
                    if (
                        version != self.manifest["version"]
                        or data.get("revision") != self.revision
                        or not current["ready"]
                    ):
                        raise ValueError("Refresh the room and prepare both computers.")
                    if seat != "host" and action in (
                        "/start",
                        "/end",
                        "/restart",
                        "/resync",
                    ):
                        raise ValueError("Only the host can start or end battles.")
                    if action == "/restart" and not self.solo:
                        raise ValueError("Restart is only in single player.")
                    if action == "/start":
                        if self.battle or not self.selection or not self.present(now):
                            raise ValueError(
                                "Select a map and prepare your files first."
                                if self.solo
                                else "Select a map and prepare both players first."
                            )
                        settings = data.get("settings")
                        if (
                            self.solo
                            and isinstance(settings, dict)
                            and settings.get("mode") == "duel"
                        ):
                            raise ValueError("Deathmatch needs two players.")
                        if (
                            not self.solo
                            and isinstance(settings, dict)
                            and "save" in settings
                        ):
                            raise ValueError("Saved games load in single player.")
                        self.battle = Battle(settings, now, self.seats)
                        self.pins.clear()
                        self.revision += 1
                    elif not self.battle:
                        raise ValueError("Battle ended.")
                    elif action == "/end":
                        self.battle = None
                        self.revision += 1
                    elif action == "/restart":
                        self.battle = Battle(self.battle.settings, now, self.seats)
                        self.pins.clear()
                        self.revision += 1
                    elif action == "/pause":
                        self.battle.paused = not self.battle.paused
                    elif action == "/order":
                        self.battle.command(seat, data, now)
                    elif action == "/agree":
                        self.battle.agree(seat, data.get("start"))
                    elif action == "/resync":
                        self.battle.resync()
                        self.revision += 1
                    elif action == "/speed":
                        hud_room.change_speed(self.battle, data)
                    elif action == "/chat":
                        hud_room.say(self.battle, seat, data, now)
                    elif action == "/turn":
                        self.battle.report(seat, data.get("tick"), data.get("sums", []))
                        return self.battle.snapshot(data.get("cursor", 0))
                if action in ("/select", "/mark"):
                    if not current["ready"] or version != self.manifest["version"]:
                        raise ValueError("Verify your archives first.")
                    if data.get("revision") != self.revision:
                        raise ValueError("Map changed. Please try again.")
                    if action == "/select":
                        if seat != "host":
                            raise ValueError("Only the host can select a map.")
                        name = data.get("map")
                        if (
                            not isinstance(name, str)
                            or not name.isprintable()
                            or not 1 <= len(name) <= 180
                            or "/" in name
                            or chr(92) in name
                        ):
                            raise ValueError("Invalid map name.")
                        if name != self.selection:
                            self.selection = name
                            self.pins.clear()
                            self.revision += 1
                    else:
                        if self.selection is None:
                            raise ValueError("Choose a map first.")
                        point = data.get("point", False)
                        if point is None:
                            self.pins.pop(seat, None)
                        elif (
                            isinstance(point, list)
                            and len(point) == 2
                            and all(type(n) is int and 0 <= n <= 65535 for n in point)
                        ):
                            self.pins[seat] = point
                        else:
                            raise ValueError("Invalid marker.")
                seats = {}
                for key in self.seats:
                    s = self.sessions.get(key)
                    seats[key] = (
                        "offline"
                        if not s or now >= s["expiry"] or now - s["last"] > 20
                        else ("verified" if s["ready"] else "online")
                    )
                return dict(
                    seat=seat,
                    seats=seats,
                    battle=self.battle.snapshot() if self.battle else None,
                    names={
                        k: v["name"]
                        for k, v in self.sessions.items()
                        if seats[k] != "offline"
                    },
                    selection=self.selection,
                    revision=self.revision,
                    pins=self.pins.copy(),
                    solo=self.solo,
                )
            return None


class RoomServer(ThreadingHTTPServer):
    """Bound resource use on the internet-facing launcher."""

    # On Windows the address-reuse option lets a second server take a port
    # another one is listening on; a busy port must fail there instead.
    allow_reuse_address = os.name != "nt"

    def __init__(self, *args, **kwargs):
        self.slots = threading.BoundedSemaphore(32)
        super().__init__(*args, **kwargs)

    def process_request(self, request, client_address):
        if not self.slots.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request, client_address)
        except BaseException:
            self.slots.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self.slots.release()


class Handler(BaseHTTPRequestHandler):
    def setup(self):
        super().setup()
        self.connection.settimeout(20)

    def log_message(self, *args):
        pass

    def reply(self, status, data, mime="application/json", cookie=None):
        body = data if isinstance(data, bytes) else json.dumps(data).encode()
        self.send_response(status)
        self.send_header("Content-Type", mime)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header(
            "Content-Security-Policy",
            # Pointers drawn from the game's cursors are data: images. The
            # player's own music plays from this room or from picked files.
            "default-src 'self'; img-src 'self' data:; script-src 'self' 'wasm-unsafe-eval'; media-src 'self' blob:; object-src 'none'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'",
        )
        if cookie is not None:
            flags = (
                "; Secure" if self.server.service.origin.startswith("https:") else ""
            )
            self.send_header(
                "Set-Cookie",
                f"{self.server.service.cookie}={cookie}; Path=/; HttpOnly; SameSite=Strict{flags}; Max-Age={28800 if cookie else 0}",
            )
        self.end_headers()
        self.wfile.write(body)

    def token(self):
        try:
            return SimpleCookie(self.headers.get("Cookie", ""))[
                self.server.service.cookie
            ].value
        except (CookieError, KeyError):
            return ""

    def unsigned(self):
        """The body of a refusal for want of a session: a single-player page says so."""
        return {"solo": True} if self.server.service.solo else {}

    def permitted(self):
        service = self.server.service
        if self.client_address[0] != "127.0.0.1" or self.headers.get_all("Host") != [
            urlsplit(service.origin).netloc
        ]:
            return False
        if service.solo:
            self.identity = "local"
            return not any(key in self.headers for key in REMOTE_HEADERS)
        if service.invites:
            # URL fragments stay in the browser. Require the matching secret
            # on every API request, even with a valid session cookie.
            values = self.headers.get_all("X-Room-Invite", [])
            self.identity = service.invites.get(values[0]) if len(values) == 1 else None
            return True
        # Only Tailscale Serve may forward to this local listener. It strips
        # caller-supplied identity headers and writes the authenticated login.
        logins = self.headers.get_all("Tailscale-User-Login", [])
        if not service.accounts:
            self.identity = "local"
            return not logins and not any(
                key in self.headers
                for key in (
                    "Forwarded",
                    "X-Forwarded-For",
                    "X-Forwarded-Host",
                    "X-Forwarded-Proto",
                )
            )
        if len(logins) != 1 or not logins[0].isascii():
            return False
        self.identity = service.accounts.get(logins[0].strip().lower())
        return self.identity is not None

    def do_POST(self):
        service = self.server.service
        if (
            not self.permitted()
            or self.headers.get_all("Origin") != [service.origin]
            or self.headers.get_content_type() != "application/json"
        ):
            return self.reply(403, {})
        try:
            size = int(self.headers.get("Content-Length", 0))
            if not 0 < size <= 1024:
                raise ValueError
            data = json.loads(self.rfile.read(size))
            if not isinstance(data, dict):
                raise ValueError
        except (ValueError, RecursionError):
            return self.reply(400, {})
        if self.path == "/launch":
            if not service.solo:
                return self.reply(404, {})
            token = service.enter(data.get("launch"))
            if not token:
                return self.reply(401, {"solo": True})
            return self.reply(200, {"ok": True}, cookie=token)
        if self.path == "/login":
            if service.solo:
                return self.reply(404, {})
            try:
                token = service.login(
                    data.get("code"), self.identity, data.get("name", "")
                )
            except ValueError as err:
                return self.reply(409, {"error": str(err)})
            if not token:
                return self.reply(401, {})
            return self.reply(200, {"ok": True}, cookie=token)
        if self.path not in (
            "/logout",
            "/ready",
            "/select",
            "/mark",
            "/activity",
            "/start",
            "/order",
            "/turn",
            "/end",
            "/pause",
            "/restart",
            "/agree",
            "/resync",
            "/speed",
            "/chat",
        ):
            return self.reply(404, {})
        try:
            state = service.state(
                self.token(), self.identity, self.path, data.get("version"), data
            )
        except ValueError as error:
            return self.reply(409, {"error": str(error)})
        if not state:
            return self.reply(401, self.unsigned())
        return self.reply(200, state, cookie="" if self.path == "/logout" else None)

    def do_GET(self):
        service = self.server.service
        if not self.permitted():
            return self.reply(403, {})
        if self.path in STATIC:
            file, mime = STATIC[self.path]
            return self.reply(200, (ROOT / "public" / file).read_bytes(), mime)
        local_music = self.path == "/music" or self.path.startswith("/music/")
        if local_music and (
            service.invites or service.accounts or self.identity != "local"
        ):
            return self.reply(403, {})
        if self.path == "/engine.js":
            if self.path not in service.engine:
                return self.reply(404, {})
            return self.reply(200, *service.engine[self.path])
        action = "/transfer" if self.path.startswith("/chunk/") else ""
        state = service.state(self.token(), self.identity, action)
        if not state:
            return self.reply(401, self.unsigned())
        if local_music:
            return self.music()
        if self.path == "/state":
            return self.reply(200, state)
        if self.path == "/manifest":
            return self.reply(200, service.manifest)
        if self.path == "/reader.wasm":
            return self.reply(200, service.wasm, "application/wasm")
        if self.path == "/engine.wasm" and self.path in service.engine:
            return self.reply(200, *service.engine[self.path])
        if self.path.startswith("/chunk/"):
            digest = self.path[7:]
            location = service.locations.get(digest)
            if location:
                path, offset, count = location
                try:
                    if path.is_symlink():
                        raise OSError
                    with path.open("rb") as source:
                        source.seek(offset)
                        block = source.read(count)
                    if sha256(block).hexdigest() != digest:
                        raise OSError
                except OSError:
                    return self.reply(
                        409, {"error": "Archive changed. Restart the server."}
                    )
                return self.reply(200, block, "application/octet-stream")
        return self.reply(404, {})

    def music(self):
        """One track of the loopback room's music folder, by disc track number only."""
        disc = self.server.service.music
        if self.path == "/music":
            return self.reply(200, soundtrack.listing(disc))
        number = self.path[7:]
        valid = number.isascii() and number.isdigit() and len(number) <= 2
        path = disc.get(int(number)) if valid else None
        try:
            if not path or path.is_symlink():
                raise OSError
            with path.open("rb") as source:
                body = source.read(soundtrack.MAX_TRACK_BYTES + 1)
        except OSError:
            return self.reply(404, {})
        if len(body) > soundtrack.MAX_TRACK_BYTES:
            return self.reply(404, {})
        return self.reply(200, body, soundtrack.MIME[path.suffix.lower()])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--keys", type=Path, required=True)
    parser.add_argument("--init", action="store_true")
    parser.add_argument("--data", type=Path)
    parser.add_argument("--port", type=int, default=8085)
    parser.add_argument("--origin")
    parser.add_argument("--host-login")
    parser.add_argument("--guest-login")
    parser.add_argument(
        "--music",
        type=Path,
        help="music folder for a loopback room (default: the --data folder's music folder)",
    )
    parser.add_argument(
        "--wasm", type=Path, default=ROOT.parents[2] / "build-web/reader.wasm"
    )
    parser.add_argument(
        "--engine",
        type=Path,
        default=ENGINE,
        help="the engine module's folder; battles use the script rules without it",
    )
    args = parser.parse_args()
    if args.init:
        generate(args.keys)
        return
    if not args.data:
        parser.error("Choose a private archive directory with --data")
    origin = args.origin or f"http://127.0.0.1:{args.port}"
    if args.origin and not re.fullmatch(
        r"https://[a-z0-9.-]+\.ts\.net(?::[0-9]+)?", origin
    ):
        parser.error("Use the exact Tailscale HTTPS origin without a trailing slash")
    try:
        player_logins(origin, args.host_login, args.guest_login)
    except ValueError as error:
        parser.error(str(error))
    if args.music and args.origin:
        parser.error("Music is served only in a loopback room")
    music = None if args.origin else args.music or soundtrack.music_folder(args.data)
    keys = json.loads(args.keys.read_text())
    if (
        set(keys) != set(SEATS)
        or len(set(keys.values())) != 2
        or not all(re.fullmatch("[0-9a-f]{64}", v) for v in keys.values())
    ):
        parser.error("Expected two distinct generated key hashes")
    with ThreadingHTTPServer(("127.0.0.1", args.port), Handler) as http:
        http.service = Service(
            args.data,
            keys,
            origin,
            args.wasm,
            args.host_login,
            args.guest_login,
            music=music,
            engine=args.engine,
        )
        print("TA-COOP archive prototype ready at", origin, flush=True)
        http.serve_forever()


if __name__ == "__main__":
    main()
