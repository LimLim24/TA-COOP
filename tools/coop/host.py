# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Start the native game and share tactical orders with a second player."""

import argparse
import hmac
import ipaddress
import json
import secrets
import subprocess
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import editions
import tailnet


class Game:
    """One private, serial, real-time connection to the local game."""

    def __init__(self, process):
        self.process = process
        self.number = 0
        self.request(
            "initialize",
            {
                "protocolVersion": "2025-06-18",
                "capabilities": {},
                "clientInfo": {"name": "campaign-coop", "version": "1"},
            },
        )
        self.send({"method": "notifications/initialized"})

    def send(self, message):
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", **message}) + "\n")
        self.process.stdin.flush()

    def request(self, method, params):
        self.number += 1
        self.send({"id": self.number, "method": method, "params": params})
        for line in self.process.stdout:
            reply = json.loads(line)
            if reply.get("id") == self.number:
                if "error" in reply:
                    raise ValueError(reply["error"]["message"])
                return reply["result"]
        raise EOFError("Game closed")

    def call(self, tool, **args):
        result = self.request("tools/call", {"name": tool, "arguments": args})
        text = result["content"][0]["text"]
        if result.get("isError"):
            raise ValueError(text)
        return json.loads(text)


class Mission:
    """Keep selection on the guest. Discard old orders when the host changes maps."""

    def __init__(self, game):
        self.game = game
        self.lock = threading.Lock()
        self.key = None
        self.tick = -1
        self.epoch = 0
        self.state = {"waiting": True}
        self.updated = 0

    def refresh(self):
        status = self.game.call("game.status")
        me = status["local_player"]
        players = status["players"]
        if (
            me is None
            or status["game_over"]
            or any(not p["local"] and not p["computer"] for p in players)
        ):
            self.key = None
            self.state = {"waiting": True, "outcome": status.get("outcome")}
            return
        player = next((p for p in players if p["slot"] == me and p["local"]), None)
        if not player:
            self.key = None
            self.state = {"waiting": True}
            return
        info = self.game.call("game.info")
        if not info["in_match"]:
            self.key = None
            self.state = {"waiting": True}
            return
        key = (me, info["map"], info["players"])
        if self.key != key or status["tick"] < self.tick:
            self.key = None
            # game.info uses 16-pixel plots. Keep the grid within the engine limit.
            plots = max(info["map"]["width"], info["map"]["height"])
            terrain = self.game.call("map.info", cell=16 * max(1, (plots + 511) // 512))
            types = self.game.call("units.types")["types"]
            self.catalog = {
                t["type"]: {k: t[k] for k in ("name", "speed", "builds")} for t in types
            }
            self.epoch += 1
            self.map = {
                k: terrain[k]
                for k in (
                    "width",
                    "height",
                    "name",
                    "sea",
                    "cell",
                    "cells_x",
                    "cells_z",
                    "heights",
                    "metal",
                )
            }
            self.key = key
        sight = self.game.call("units.list", owner="all", awareness="player")
        self.tick = status["tick"]
        self.units = {u["id"]: u for u in sight["units"] if u["shown"]}
        fog = self.game.call("map.visibility", layer="sight", awareness="player", cell=64)
        visibility = dict(w=fog["w"], h=fog["h"], runs=fog.get("minimap", fog["rle"]))
        self.state = dict(
            visibility=visibility,
            epoch=self.epoch,
            me=me,
            tick=sight["tick"],
            paused=status["paused"],
            economy=player["economy"],
            units=list(self.units.values()),
        )
        self.updated = time.monotonic()

    def order(self, data):
        self.refresh()
        if self.key is None or data.get("epoch") != self.epoch:
            raise ValueError("Mission changed. Select units again.")
        ids = data.get("units")
        if (
            not isinstance(ids, list)
            or not 1 <= len(ids) <= 64
            or any(
                type(i) is not int
                or i not in self.units
                or self.units[i]["owner"] != self.state["me"]
                for i in ids
            )
            or len(set(ids)) != len(ids)
        ):
            raise ValueError("Select up to 64 of your current units.")
        kind = data.get("kind")
        cmd = dict(kind=kind, units=ids, append=data.get("append") is True)
        if kind in ("guard", "repair") or (kind in ("attack", "reclaim") and "target" in data):
            target = data.get("target")
            if type(target) is not int or target not in self.units or target in ids:
                raise ValueError("Choose a visible target.")
            cmd["target"] = target
        elif kind in ("move", "patrol", "attack", "reclaim", "build"):
            point = data.get("point")
            if (
                not isinstance(point, list)
                or len(point) != 2
                or any(type(x) is not int for x in point)
                or not (0 <= point[0] < self.map["width"] and 0 <= point[1] < self.map["height"])
            ):
                raise ValueError("Choose a point on the map.")
            cmd["point"] = point
        elif kind not in ("factory", "stop"):
            raise ValueError("Unknown order.")
        if kind in ("build", "factory"):
            producer = self.catalog.get(self.units[ids[0]]["type"], {})
            product = data.get("type")
            if (
                len(ids) != 1
                or product not in producer.get("builds", [])
                or (kind == "factory") != (producer["speed"] == 0)
            ):
                raise ValueError("Choose one builder and a product it can build.")
            cmd["type"] = product
            if kind == "factory":
                cmd["count"] = 1
        result = self.game.call("orders.issue", **cmd)
        return {"applied": result["applied_tick"]}

    def handle(self, path, data):
        with self.lock:
            if path == "/order":
                return self.order(data)
            if time.monotonic() - self.updated > 0.15:
                self.refresh()
                self.updated = time.monotonic()
            if self.key is not None and data.get("epoch") != self.epoch:
                return dict(self.state, terrain=self.map, catalog=self.catalog)
            return self.state


class Guest(BaseHTTPRequestHandler):
    """Serve one self-contained tactical screen and two authenticated operations."""

    def log_message(self, *args):
        pass

    def setup(self):
        super().setup()
        self.connection.settimeout(8)

    def reply(self, code, body, mime="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", mime + "; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header(
            "Content-Security-Policy",
            "default-src 'none'; script-src 'unsafe-inline'; "
            "style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'",
        )
        try:
            self.end_headers()
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            self.close_connection = True

    def do_GET(self):
        if self.path != "/":
            return self.reply(404, b"{}")
        self.reply(200, self.server.page, "text/html")

    def do_POST(self):
        auth = self.headers.get("Authorization", "").encode()
        if not hmac.compare_digest(auth, self.server.auth):
            return self.reply(403, b'{"error":"Open the host invite again."}')
        native = getattr(self.server.mission, "native", False) is True
        if self.path not in (("/state", "/turn") if native else ("/state", "/order")):
            return self.reply(404, b"{}")
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= (1048576 if self.path == "/turn" else 4096):
                raise ValueError("Invalid size")
            data = json.loads(self.rfile.read(size))
            if not isinstance(data, dict):
                raise ValueError("Invalid request")
            result = self.server.mission.handle(self.path, data)
            self.reply(200, json.dumps(result, separators=(",", ":")).encode())
        except (ValueError, RecursionError) as error:
            self.reply(400, json.dumps({"error": str(error)}).encode())
        except (EOFError, OSError):
            self.reply(503, b'{"error":"Game closed."}')


def serve(mission, address):
    server = ThreadingHTTPServer(address, Guest)
    server.page = Path(__file__).with_name("guest.html").read_bytes()
    if getattr(mission, "native", False) is True:
        server.page = b"Paste this invite into Join native co-op.cmd on the other PC."
    server.mission = mission
    token = secrets.token_urlsafe(24)
    server.auth = ("Bearer " + token).encode()
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server, f"http://{server.server_address[0]}:{server.server_port}/#{token}"


def command(game, game_dir, archives, empty, *, guest=True, base_only=False):
    """Use the installed game or mount a directory of original archives in name order."""
    cmd = [str(game.resolve())]
    if guest:
        cmd.extend(["--mcp", "--mcp-clock", "realtime"])
    if archives:
        files = sorted(
            (
                p
                for p in archives.resolve().iterdir()
                if p.is_file() and p.suffix.lower() in (".hpi", ".ccx", ".gp3", ".ufo")
            ),
            key=lambda p: p.name.lower(),
        )
        if not any(p.name.lower() == "totala1.hpi" for p in files) and editions.demo_file(archives):
            return cmd + ["--game-dir", str(archives.resolve())]
        if base_only:
            files = [p for p in files if p.name.lower() in editions.BASE]
        if not files:
            raise ValueError("No game archives in that folder")
        cmd.extend(["--game-dir", str(empty)])
        for path in files:
            cmd.extend(["--archive", str(path)])
    elif game_dir:
        cmd.extend(["--game-dir", str(game_dir.resolve())])
    return cmd


def private_address(ip):
    """Only permit private IPv4 networks for remote guests."""
    return any(
        ipaddress.IPv4Address(ip) in ipaddress.ip_network(net)
        for net in ("10.0.0.0/8", "192.168.0.0/16", "172.16.0.0/12")
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path, help="Path to open-annihilation executable")
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--game-dir", type=Path)
    source.add_argument("--archives", type=Path, help="Folder of loose game archives")
    network = parser.add_mutually_exclusive_group()
    network.add_argument("--bind", default="127.0.0.1", help="Host's private LAN IPv4 address")
    network.add_argument("--tailscale", action="store_true", help="Use this machine's Tailscale IP")
    args = parser.parse_args()
    ip = ipaddress.IPv4Address(args.bind)
    if not ip.is_loopback and not private_address(ip):
        parser.error("Choose loopback or a private LAN address.")

    def ready(link):
        print("Player 2 invite (trusted network only):", link, flush=True)
        print("Choose Single Player and start or load a campaign. Exit the game to stop sharing.")

    run(args.game, args.game_dir, args.archives, "Tailscale" if args.tailscale else str(ip), ready)


def run(game, game_dir, archives, address, ready):
    """Keep both the private game pipe and the public invite alive until game exit."""
    endpoint = (tailnet.require_ip(), tailnet.PORT) if address == "Tailscale" else (address, 0)
    with tempfile.TemporaryDirectory(prefix="ta-coop-") as empty:
        cmd = command(game, game_dir, archives, empty)
        with subprocess.Popen(
            cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8"
        ) as process:
            try:
                server, link = serve(Mission(Game(process)), endpoint)
                try:
                    ready(link)
                    process.wait()
                finally:
                    server.shutdown()
                    server.server_close()
            finally:
                process.stdin.close()


if __name__ == "__main__":
    main()
