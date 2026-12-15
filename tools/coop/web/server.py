# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Private two-seat archive service. Bind only to loopback behind Tailscale Serve."""

import argparse
from collections import deque
from hashlib import sha256
from http.cookies import SimpleCookie, CookieError
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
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
    "/atlas.js": ("atlas.js", "text/javascript"),
    "/reader.js": ("reader.js", "text/javascript"),
    "/style.css": ("style.css", "text/css"),
}
SEATS = ("host", "guest")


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


class Service:
    def __init__(self, folder, keys, origin, wasm):
        self.keys = keys
        self.origin = origin
        self.wasm = wasm.read_bytes()
        entries, self.locations = catalog(folder)
        version = sha256(self.wasm + json.dumps(entries).encode()).hexdigest()
        self.manifest = dict(files=entries, chunk=CHUNK, version=version)
        self.selection = None
        self.revision = 0
        self.pins = {}
        self.sessions = {}
        self.failures = deque()
        self.lock = threading.Lock()

    def login(self, code):
        now = time.monotonic()
        with self.lock:
            while self.failures and self.failures[0] < now - 60:
                self.failures.popleft()
            if len(self.failures) >= 12:
                return None
            digest = sha256(code.encode()).hexdigest()
            for seat in SEATS:
                if secrets.compare_digest(self.keys[seat], digest):
                    token = secrets.token_urlsafe(32)
                    self.sessions[seat] = dict(
                        token=token, expiry=now + 8 * 3600, last=now, ready=False
                    )
                    return token
            self.failures.append(now)
            return None

    def state(self, token, action="", version=None, data=None):
        now = time.monotonic()
        with self.lock:
            for seat, current in self.sessions.items():
                if current["expiry"] <= now or not secrets.compare_digest(
                    current["token"].encode(), token.encode()
                ):
                    continue
                if action == "/logout":
                    del self.sessions[seat]
                    return {"ok": True}
                current["last"] = now
                if action == "/ready":
                    current["ready"] = version == self.manifest["version"]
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
                for key in SEATS:
                    s = self.sessions.get(key)
                    seats[key] = (
                        "offline"
                        if not s or now >= s["expiry"] or now - s["last"] > 20
                        else ("verified" if s["ready"] else "online")
                    )
                return dict(
                    seat=seat,
                    seats=seats,
                    selection=self.selection,
                    revision=self.revision,
                    pins=self.pins.copy(),
                )
            return None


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
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header(
            "Content-Security-Policy",
            "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; object-src 'none'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'",
        )
        if cookie is not None:
            flags = (
                "; Secure" if self.server.service.origin.startswith("https:") else ""
            )
            self.send_header(
                "Set-Cookie",
                f"ta_session={cookie}; Path=/; HttpOnly; SameSite=Strict{flags}; Max-Age={28800 if cookie else 0}",
            )
        self.end_headers()
        self.wfile.write(body)

    def token(self):
        try:
            return SimpleCookie(self.headers.get("Cookie", ""))["ta_session"].value
        except (CookieError, KeyError):
            return ""

    def permitted(self):
        return self.headers.get("Host") == urlsplit(self.server.service.origin).netloc

    def do_POST(self):
        service = self.server.service
        if (
            not self.permitted()
            or self.headers.get("Origin") != service.origin
            or self.headers.get_content_type() != "application/json"
        ):
            return self.reply(403, {})
        try:
            size = int(self.headers.get("Content-Length", 0))
            if not 0 < size <= 512:
                raise ValueError
            data = json.loads(self.rfile.read(size))
            if not isinstance(data, dict):
                raise ValueError
        except (ValueError, RecursionError):
            return self.reply(400, {})
        if self.path == "/login":
            token = service.login(str(data.get("code", "")))
            if not token:
                return self.reply(401, {})
            return self.reply(200, {"ok": True}, cookie=token)
        if self.path not in ("/logout", "/ready", "/select", "/mark"):
            return self.reply(404, {})
        try:
            state = service.state(self.token(), self.path, data.get("version"), data)
        except ValueError as error:
            return self.reply(409, {"error": str(error)})
        if not state:
            return self.reply(401, {})
        return self.reply(200, state, cookie="" if self.path == "/logout" else None)

    def do_GET(self):
        service = self.server.service
        if not self.permitted():
            return self.reply(403, {})
        if self.path in STATIC:
            file, mime = STATIC[self.path]
            return self.reply(200, (ROOT / "public" / file).read_bytes(), mime)
        state = service.state(self.token())
        if not state:
            return self.reply(401, {})
        if self.path == "/state":
            return self.reply(200, state)
        if self.path == "/manifest":
            return self.reply(200, service.manifest)
        if self.path == "/reader.wasm":
            return self.reply(200, service.wasm, "application/wasm")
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--keys", type=Path, required=True)
    parser.add_argument("--init", action="store_true")
    parser.add_argument("--data", type=Path)
    parser.add_argument("--port", type=int, default=8085)
    parser.add_argument("--origin")
    parser.add_argument(
        "--wasm", type=Path, default=ROOT.parents[2] / "build-web/reader.wasm"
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
    keys = json.loads(args.keys.read_text())
    if (
        set(keys) != set(SEATS)
        or len(set(keys.values())) != 2
        or not all(re.fullmatch("[0-9a-f]{64}", v) for v in keys.values())
    ):
        parser.error("Expected two distinct generated key hashes")
    with ThreadingHTTPServer(("127.0.0.1", args.port), Handler) as http:
        http.service = Service(args.data, keys, origin, args.wasm)
        print("TA-COOP archive prototype ready at", origin, flush=True)
        http.serve_forever()


if __name__ == "__main__":
    main()
