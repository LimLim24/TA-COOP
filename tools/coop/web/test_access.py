# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the private room through HTTP on loopback with simulated Serve headers."""

from hashlib import sha256
from http.client import HTTPConnection
import json
from pathlib import Path
import secrets
from tempfile import TemporaryDirectory
import threading
import unittest
from unittest.mock import patch

import server
import room

ORIGIN = "https://room.example.ts.net:8443"
HOST = "one@example.org"
GUEST = "two@example.org"


class AccessTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        folder = Path(temp.name)
        (folder / "data.hpi").write_bytes(b"HAPI\x00\x00\x01\x00fixture")
        wasm = folder / "reader.wasm"
        wasm.write_bytes(b"fixture")
        self.codes = {s: secrets.token_urlsafe(24) for s in server.SEATS}
        keys = {k: sha256(v.encode()).hexdigest() for k, v in self.codes.items()}
        self.http = server.RoomServer(("127.0.0.1", 0), server.Handler)
        self.addCleanup(self.http.server_close)
        self.http.service = server.Service(folder, keys, ORIGIN, wasm, HOST, GUEST)
        self.chunk = "/chunk/" + next(iter(self.http.service.locations))
        threading.Thread(
            target=self.http.serve_forever, kwargs={"poll_interval": 0.02}, daemon=True
        ).start()
        self.addCleanup(self.http.shutdown)

    def request(self, login, path, body=None, cookie="", origin=ORIGIN, invite=None):
        conn = HTTPConnection(*self.http.server_address, timeout=3)
        try:
            conn.putrequest("POST" if body is not None else "GET", path, skip_host=True)
            conn.putheader("Host", ORIGIN.split("//")[1])
            for value in login if isinstance(login, list) else [login]:
                if value:
                    conn.putheader("Tailscale-User-Login", value)
            if invite:
                conn.putheader("X-Room-Invite", invite)
            if cookie:
                conn.putheader("Cookie", cookie)
            payload = None
            if body is not None:
                payload = json.dumps(body).encode()
                conn.putheader("Content-Type", "application/json")
                conn.putheader("Origin", origin)
                conn.putheader("Content-Length", str(len(payload)))
            conn.endheaders(payload)
            r = conn.getresponse()
            r.read()
            return r.status, r.getheader("Set-Cookie", "")
        finally:
            conn.close()

    def login(self, user, seat):
        status, cookie = self.request(user, "/login", {"code": self.codes[seat]})
        self.assertEqual(status, 200)
        for flag in ("Secure", "HttpOnly", "SameSite=Strict", "__Host-ta_room="):
            self.assertIn(flag, cookie)
        return cookie.split(";")[0]

    def test_missing_unknown_or_ambiguous_identity(self):
        cookie = self.login(HOST, "host")
        for user in (None, "third@example.org", [HOST, GUEST], HOST + ",other"):
            for path in ("/", "/manifest", "/reader.wasm", "/state", self.chunk):
                self.assertEqual(self.request(user, path, cookie=cookie)[0], 403)
            self.assertEqual(
                self.request(user, "/login", {"code": self.codes["host"]})[0], 403
            )

    def test_session_bound_to_account(self):
        self.assertEqual(
            self.request(GUEST, "/login", {"code": self.codes["host"]})[0], 401
        )
        cookie = self.login(HOST, "host")
        for path in ("/manifest", "/reader.wasm", self.chunk):
            self.assertEqual(self.request(GUEST, path, cookie=cookie)[0], 401)
            self.assertEqual(self.request(HOST, path, cookie=cookie)[0], 200)
        self.assertEqual(self.request(GUEST, "/logout", {}, cookie)[0], 401)
        self.assertEqual(
            self.request(HOST, "/logout", {}, cookie, origin="https://wrong.invalid")[
                0
            ],
            403,
        )
        self.assertEqual(self.request(HOST, "/logout", {}, cookie)[0], 200)
        self.assertEqual(self.request(HOST, self.chunk, cookie=cookie)[0], 401)

    def test_presence_does_not_renew(self):
        cookie = self.login(GUEST, "guest")
        start = self.http.service.sessions["guest"]["activity"]
        with patch.object(server.time, "monotonic", return_value=start + 1799):
            self.assertEqual(self.request(GUEST, "/state", cookie=cookie)[0], 200)
        with patch.object(server.time, "monotonic", return_value=start + 1801):
            self.assertEqual(self.request(GUEST, self.chunk, cookie=cookie)[0], 401)

    def test_remote_configuration(self):
        for host, guest in (
            (None, None),
            (HOST, None),
            (HOST, HOST.upper()),
            ("*", GUEST),
        ):
            with self.assertRaises(ValueError):
                server.player_logins(ORIGIN, host, guest)
        self.assertEqual(
            server.player_logins(ORIGIN, HOST, GUEST), {HOST: "host", GUEST: "guest"}
        )

    def test_separate_limits_and_replacement(self):
        for _ in range(12):
            self.request(HOST, "/login", {"code": "wrong"})
        self.assertEqual(
            self.request(HOST, "/login", {"code": self.codes["host"]})[0], 401
        )
        old = self.login(GUEST, "guest")
        self.login(GUEST, "guest")
        self.assertEqual(self.request(GUEST, "/manifest", cookie=old)[0], 401)

    def test_invite_room(self):
        svc = self.http.service
        svc.accounts = {}
        svc.invites = {"first": "host", "second": "guest"}
        svc.keys["guest"] = svc.keys["host"]
        data = {"code": self.codes["host"], "name": "Ben"}
        for key, body in [
            (None, data),
            ("old", data),
            ("second", dict(data, code="wrong")),
            ("second", dict(data, name=" ")),
            ("second", dict(data, name="<script>")),
        ]:
            self.assertEqual(self.request(None, "/login", body, invite=key)[0], 401)
        status, cookie = self.request(None, "/login", data, invite="second")
        self.assertEqual(status, 200)
        self.assertIn("Secure", cookie)
        cookie = cookie.split(";")[0]
        self.assertEqual(svc.sessions["guest"]["name"], "Ben")
        self.assertEqual(self.request(None, "/login", data, invite="second")[0], 409)
        for route in [self.chunk, "/manifest", "/reader.wasm", "/state"]:
            for key in [None, "old", "first"]:
                self.assertEqual(
                    self.request(None, route, cookie=cookie, invite=key)[0], 401
                )
            self.assertEqual(self.request(None, route, invite="second")[0], 401)
            self.assertEqual(
                self.request(None, route, cookie=cookie, invite="second")[0], 200
            )
        self.assertEqual(
            self.request(None, "/login", dict(data, name="Will"), invite="first")[0],
            200,
        )
        self.assertEqual(
            self.request(None, "/logout", {}, cookie, invite="second")[0], 200
        )
        self.assertEqual(self.request(None, "/login", data, invite="second")[0], 200)

    def test_reserved_ports(self):
        self.assertEqual(room.choose_port({"TCP": {"443": {}}}), 10000)
        self.assertEqual(
            room.choose_port({"Foreground": {"a": {"Web": {"abc.ts.net:10000": {}}}}}),
            8443,
        )
        with self.assertRaises(ValueError):
            room.choose_port({"TCP": {"10000": {}, "8443": {}}})

    def test_battle_commands(self):
        svc = self.http.service
        host = self.login(HOST, "host")
        guest = self.login(GUEST, "guest")
        common = {"version": svc.manifest["version"], "revision": 0}

        def post(path, player=HOST, **data):
            return self.request(
                player, path, dict(common, **data), host if player == HOST else guest
            )[0]

        self.assertEqual(post("/ready"), 200)
        self.assertEqual(post("/select", map="Test"), 200)
        common["revision"] = svc.revision
        options = dict(
            mode="duel",
            difficulty="Medium",
            host="ARM",
            guest="CORE",
            fog=True,
            resources=500,
            limit=100,
            victory="commander",
            speed=1,
        )
        self.assertEqual(post("/start", settings=options), 409)
        self.assertEqual(post("/ready", GUEST), 200)
        self.assertEqual(post("/start", GUEST, settings=options), 409)
        self.assertEqual(post("/start", settings=dict(options, limit=999)), 409)
        self.assertEqual(post("/start", settings=options), 200)
        self.assertEqual(post("/turn", cursor=0), 409)
        common["revision"] = svc.revision
        self.assertEqual(post("/select", map="Other"), 409)
        self.assertEqual(post("/turn", cursor=0), 200)
        order = dict(op="move", ids=[1, 2], point=[300, 900], kind="")
        self.assertEqual(post("/order", GUEST, **dict(order, ids=[False])), 409)
        self.assertEqual(post("/order", GUEST, **dict(order, point=[0, -1])), 409)
        self.assertEqual(post("/order", GUEST, seat="host", **order), 200)
        self.assertEqual(svc.battle.orders[0][1], "guest")
        self.assertEqual(post("/turn", cursor=2), 409)
        self.assertEqual(post("/pause", GUEST), 200)
        self.assertEqual(post("/order", **order), 409)
        self.assertEqual(post("/end", GUEST), 409)
        self.assertEqual(post("/end"), 200)
        self.assertIsNone(svc.battle)


class LocalRoomTests(unittest.TestCase):
    """The launcher's room without its window: a local preview opens, serves and ends."""

    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.wasm = self.folder / "reader.wasm"
        self.wasm.write_bytes(b"fixture")

    def test_local_preview(self):
        (self.folder / "data.hpi").write_bytes(b"HAPI\x00\x00\x01\x00fixture")
        said = []
        local = room.Room(self.wasm)
        self.addCleanup(local.stop)
        shown = local.start(str(self.folder), False, said.append)
        labels = [label for label, _ in shown["rows"]]
        self.assertEqual(labels, ["Local address", "Host password", "Guest password"])
        origin = dict(shown["rows"])["Local address"]
        self.assertRegex(origin, r"^http://127[.]0[.]0[.]1:[0-9]+$")
        self.assertEqual(shown["open"], origin)
        self.assertTrue(any("1 archive(s)" in line for line in said), said)
        host, port = origin.split("//")[1].split(":")
        conn = HTTPConnection(host, int(port), timeout=3)
        conn.request("GET", "/")
        self.assertEqual(conn.getresponse().status, 200)
        conn.close()
        offline = {seat: ("", "offline") for seat in server.SEATS}
        self.assertEqual(shown["seats"](), offline)
        code = dict(shown["rows"])["Host password"]
        self.assertTrue(local.http.service.login(code, "local"))
        self.assertEqual(shown["seats"]()["host"], ("Host", "online"))
        local.stop()
        local.stop()  # ending twice is harmless
        with self.assertRaises(OSError):
            HTTPConnection(host, int(port), timeout=1).request("GET", "/")

    def test_folder_without_archives(self):
        local = room.Room(self.wasm)
        with self.assertRaises(ValueError):
            local.start(str(self.folder), False, lambda line: None)
        local.stop()
        self.assertIsNone(local.http)
