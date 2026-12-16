# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the private room through HTTP on loopback with simulated Serve headers."""

from hashlib import sha256
from http.client import HTTPConnection
import json
from pathlib import Path
import secrets
import socket
from tempfile import TemporaryDirectory
import threading
import unittest
from unittest.mock import patch

import battle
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

    def test_no_single_player_in_two_seat_rooms(self):
        svc = self.http.service
        self.assertFalse(svc.solo)
        with self.assertRaises(ValueError):
            svc.launch_link()
        self.assertIsNone(svc.enter("anything"))
        self.assertEqual(self.request(HOST, "/launch", {"launch": "x"})[0], 404)
        svc.accounts = {}
        svc.invites = {"first": "host", "second": "guest"}
        self.assertEqual(
            self.request(None, "/launch", {"launch": "x"}, invite="first")[0], 404
        )
        # A remote address never makes a single-player room.
        folder = Path(svc.locations[next(iter(svc.locations))][0]).parent
        for origin in (ORIGIN, "http://localhost:8085", "http://127.0.0.1"):
            with self.assertRaises(ValueError):
                server.Service(folder, None, origin, folder / "reader.wasm", solo=True)
        with self.assertRaises(ValueError):
            server.Service(
                folder,
                None,
                "http://127.0.0.1:8085",
                folder / "reader.wasm",
                invites={"a": "host", "b": "guest"},
                solo=True,
            )
        self.assertFalse(
            server.Service(
                folder,
                svc.keys,
                "http://127.0.0.1:8085",
                folder / "reader.wasm",
                solo=1,
            ).solo
        )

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
        self.assertEqual(post("/start", settings=dict(options, solo=True)), 409)
        # A campaign's keys come together and only in a campaign; a saved
        # game loads only in single player.
        chosen = dict(options, mode="campaign", campaign="Arm Campaign", mission=2)
        self.assertEqual(post("/start", settings=chosen), 409)
        self.assertEqual(
            post("/start", settings=dict(chosen, side="CORE", mission=256)), 409
        )
        self.assertEqual(
            post("/start", settings=dict(chosen, side="CORE", campaign="a/b")), 409
        )
        self.assertEqual(post("/start", settings=dict(options, side="ARM")), 409)
        self.assertEqual(
            post("/start", settings=dict(chosen, side="ARM", save="AC03 1")), 409
        )
        self.assertEqual(post("/start", settings=dict(chosen, side="ARM")), 200)
        self.assertEqual(svc.battle.settings["campaign"], "Arm Campaign")
        common["revision"] = svc.revision
        self.assertEqual(post("/end"), 200)
        common["revision"] = svc.revision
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
        self.assertEqual(post("/restart"), 409)
        self.assertEqual(post("/pause", GUEST), 200)
        self.assertEqual(post("/order", **order), 409)
        self.assertEqual(post("/end", GUEST), 409)
        self.assertEqual(post("/end"), 200)
        self.assertIsNone(svc.battle)


class OrderLimitTests(unittest.TestCase):
    """Quick play never meets the order limit; a client sending in a loop does."""

    def setUp(self):
        settings = dict(
            mode="skirmish",
            difficulty="Medium",
            host="ARM",
            guest="CORE",
            fog=True,
            resources=1000,
            limit=100,
            victory="commander",
            speed=1,
        )
        self.battle = battle.Battle(settings, 0.0)
        self.battle.update(0.0, True)
        self.order = dict(op="move", ids=[1], point=[10, 10], kind="")

    def test_quick_play(self):
        # Shift-placing a row of buildings, then an order every 60 ms.
        for n in range(battle.ORDER_BURST):
            self.battle.command("host", self.order, 1.0 + n * 0.001)
        for n in range(200):
            self.battle.command("host", self.order, 1.1 + n * 0.06)
        # The other seat has its own allowance.
        for n in range(battle.ORDER_BURST):
            self.battle.command("guest", self.order, 13.1)
        self.assertEqual(len(self.battle.orders), 220 + battle.ORDER_BURST)

    def test_flood(self):
        refused = 0
        for n in range(1000):
            try:
                self.battle.command("host", self.order, 1.0 + n * 0.001)
            except ValueError as error:
                self.assertEqual(str(error), "Order limit reached.")
                refused += 1
        # One second: the burst and a second's refill, and no more.
        self.assertLessEqual(1000 - refused, battle.ORDER_BURST + battle.ORDER_RATE + 1)
        self.assertGreater(refused, 900)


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
        shown = local.start(str(self.folder), "local", said.append)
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
            local.start(str(self.folder), "solo", lambda line: None)
        local.stop()
        self.assertIsNone(local.http)


class RoomAddressTests(unittest.TestCase):
    """A room started again keeps its address and its archive version.

    A browser keeps the archives it prepared per address and checks them
    against the manifest's version, so a second start reuses them.
    """

    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        (self.folder / "data.hpi").write_bytes(b"HAPI\x00\x00\x01\x00fixture")
        self.wasm = self.folder / "reader.wasm"
        self.wasm.write_bytes(b"fixture")
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]

    def start(self, mode):
        launched = room.Room(self.wasm)
        self.addCleanup(launched.stop)
        launched.start(str(self.folder), mode, lambda line: None)
        started = launched.http.server_port, launched.http.service.manifest["version"]
        launched.stop()
        return started

    def test_second_start_reuses_the_address_and_version(self):
        with patch.object(room, "ROOM_PORT", self.port):
            starts = [self.start(mode) for mode in ("solo", "solo", "local")]
        self.assertEqual(starts, [(self.port, starts[0][1])] * 3)

    def test_busy_port(self):
        with socket.socket() as busy, patch.object(room, "ROOM_PORT", self.port):
            busy.bind(("127.0.0.1", self.port))
            busy.listen()
            port, _ = self.start("solo")
        self.assertNotEqual(port, self.port)

    def test_version_follows_the_files(self):
        version = lambda: server.Service(
            self.folder, None, "http://127.0.0.1:8085", self.wasm, solo=True
        ).manifest["version"]
        first = version()
        self.assertEqual(version(), first)
        (self.folder / "data.hpi").write_bytes(b"HAPI\x00\x00\x01\x00changed")
        self.assertNotEqual(version(), first)


class RoomMusicTests(unittest.TestCase):
    """The launcher's rooms on this computer play the folder's music; an invitation room never does."""

    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        (self.folder / "data.hpi").write_bytes(b"HAPI\x00\x00\x01\x00fixture")
        (self.folder / "Music").mkdir()
        (self.folder / "Music" / "2.mp3").write_bytes(b"ID3fixture")
        self.wasm = self.folder / "reader.wasm"
        self.wasm.write_bytes(b"fixture")

    def service(self, mode):
        launched = room.Room(self.wasm)
        self.addCleanup(launched.stop)
        launched.start(str(self.folder), mode, lambda line: None)
        return launched.http.service

    def test_rooms_on_this_computer(self):
        for mode in ("solo", "local"):
            self.assertEqual(
                self.service(mode).music, {2: self.folder / "Music" / "2.mp3"}, mode
            )

    def test_invitation_room(self):
        with patch.object(room, "start_funnel", return_value=(None, ORIGIN)):
            self.assertEqual(self.service("online").music, {})


class SoloTests(unittest.TestCase):
    """A single-player room as the launcher opens it, reached over HTTP."""

    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        folder = Path(temp.name)
        (folder / "data.hpi").write_bytes(b"HAPI\x00\x00\x01\x00fixture")
        wasm = folder / "reader.wasm"
        wasm.write_bytes(b"fixture")
        self.room = room.Room(wasm)
        self.addCleanup(self.room.stop)
        self.shown = self.room.start(str(folder), "solo", lambda line: None)
        self.service = self.room.http.service
        self.origin = self.shown["open"]().split("/#")[0]

    def link(self):
        url = self.shown["open"]()
        self.assertTrue(url.startswith(self.origin + "/#launch="), url)
        return url.split("#launch=")[1]

    def request(self, path, body=None, cookie="", host=None, origin=None, extra=()):
        conn = HTTPConnection(*self.room.http.server_address, timeout=3)
        try:
            conn.putrequest("POST" if body is not None else "GET", path, skip_host=True)
            conn.putheader("Host", host or self.origin.split("//")[1])
            for key, value in extra:
                conn.putheader(key, value)
            if cookie:
                conn.putheader("Cookie", cookie)
            payload = None
            if body is not None:
                payload = json.dumps(body).encode()
                conn.putheader("Content-Type", "application/json")
                conn.putheader("Origin", origin or self.origin)
                conn.putheader("Content-Length", str(len(payload)))
            conn.endheaders(payload)
            r = conn.getresponse()
            data = r.read()
            return r.status, r.getheader("Set-Cookie", ""), data
        finally:
            conn.close()

    def enter(self, token):
        status, cookie, _ = self.request("/launch", {"launch": token})
        return status, cookie.split(";")[0]

    def test_room(self):
        self.assertTrue(self.service.solo)
        self.assertEqual(self.room.http.server_address[0], "127.0.0.1")
        self.assertRegex(self.origin, r"^http://127[.]0[.]0[.]1:[0-9]+$")
        self.assertEqual(self.shown["rows"], [])
        self.assertEqual(self.shown["seats"](), {"host": ("", "offline")})
        # Every link is new and none is a password shown in the window.
        self.assertNotEqual(self.link(), self.link())

    def test_launch_once(self):
        token = self.link()
        status, cookie = self.enter(token)
        self.assertEqual(status, 200)
        self.assertTrue(cookie.startswith("ta_solo="))
        status, header, _ = self.request("/state", cookie=cookie)
        self.assertEqual(status, 200)
        self.assertEqual(self.enter(token)[0], 401)
        self.assertEqual(self.request("/state", cookie=cookie)[0], 200)
        self.assertEqual(self.shown["seats"](), {"host": ("You", "online")})

    def test_wrong_or_late_token(self):
        token = self.link()
        status, _, body = self.request("/launch", {"launch": token + "x"})
        self.assertEqual((status, json.loads(body)), (401, {"solo": True}))
        # A wrong try uses up the pending link.
        self.assertEqual(self.enter(token)[0], 401)
        for value in (None, 7, ["x"], "é"):
            self.link()
            self.assertEqual(self.enter(value)[0], 401)
        older, newer = self.link(), self.link()
        self.assertEqual(self.enter(older)[0], 401)
        token = self.link()
        late = server.time.monotonic() + server.LAUNCH_SECONDS + 1
        with patch.object(server.time, "monotonic", return_value=late):
            self.assertEqual(self.enter(token)[0], 401)
        self.assertEqual(self.request("/state")[0], 401)
        self.assertEqual(self.request("/manifest")[0], 401)

    def test_remote_requests(self):
        token = self.link()
        port = self.origin.rsplit(":", 1)[1]
        for host in ("localhost:" + port, "127.0.0.1", "example.org:" + port):
            self.assertEqual(
                self.request("/launch", {"launch": token}, host=host)[0], 403
            )
        for origin in ("http://localhost:" + port, "null", "https://example.org"):
            self.assertEqual(
                self.request("/launch", {"launch": token}, origin=origin)[0], 403
            )
        for header in (
            ("Tailscale-User-Login", "one@example.org"),
            ("X-Room-Invite", "first"),
            ("X-Forwarded-For", "203.0.113.9"),
            ("Forwarded", "for=203.0.113.9"),
        ):
            self.assertEqual(
                self.request("/launch", {"launch": token}, extra=[header])[0], 403
            )
        # Refused before the token was looked at, so it still works once.
        status, cookie = self.enter(token)
        self.assertEqual(status, 200)
        for header in (("Tailscale-User-Login", "one@example.org"),):
            for path in ("/", "/state", "/manifest"):
                self.assertEqual(
                    self.request(path, cookie=cookie, extra=[header])[0], 403
                )
        self.assertEqual(self.request("/state", cookie=cookie, host="x:1")[0], 403)
        # No password sign-in, so no guest seat to take.
        body = {"code": "anything", "name": "Ben"}
        self.assertEqual(self.request("/login", body)[0], 404)
        self.assertEqual(self.service.login("anything", "local"), None)
        self.assertEqual(set(self.service.sessions), {"host"})

    def test_battle(self):
        status, cookie = self.enter(self.link())
        svc = self.service
        common = {"version": svc.manifest["version"], "revision": 0}

        def post(path, **data):
            status, _, body = self.request(path, dict(common, **data), cookie)
            return status, json.loads(body or b"{}")

        status, state = post("/ready")
        self.assertEqual(status, 200)
        self.assertTrue(state["solo"])
        self.assertEqual(state["seats"], {"host": "verified"})
        self.assertEqual(post("/select", map="Test")[0], 200)
        common["revision"] = svc.revision
        options = dict(
            mode="duel",
            difficulty="Hard",
            host="CORE",
            guest="ARM",
            fog=True,
            resources=500,
            limit=100,
            victory="commander",
            speed=2,
        )
        status, state = post("/start", settings=options)
        self.assertEqual(
            (status, state["error"]), (409, "Deathmatch needs two players.")
        )
        for mode, extra in (
            ("skirmish", {}),
            ("campaign", {}),
            ("skirmish", dict(save="Metal Heck 12")),
            (
                "campaign",
                dict(campaign="Core Campaign", mission=0, side="CORE", save="CC01"),
            ),
        ):
            status, state = post("/start", settings=dict(options, mode=mode, **extra))
            self.assertEqual(status, 200)
            self.assertEqual(state["battle"]["settings"]["mode"], mode)
            common["revision"] = svc.revision
            order = dict(op="move", ids=[1], point=[300, 900], kind="")
            self.assertEqual(post("/order", **order)[0], 200)
            self.assertEqual(post("/pause")[1]["battle"]["paused"], True)
            self.assertEqual(post("/order", **order)[0], 409)
            self.assertEqual(post("/pause")[1]["battle"]["paused"], False)
            status, state = post("/restart")
            self.assertEqual(status, 200)
            self.assertEqual(state["revision"], common["revision"] + 1)
            self.assertEqual(svc.battle.orders, [])
            self.assertEqual(svc.battle.settings["mode"], mode)
            common["revision"] = svc.revision
            self.assertEqual(post("/turn", cursor=0)[0], 200)
            self.assertEqual(post("/end")[0], 200)
            self.assertIsNone(svc.battle)
            common["revision"] = svc.revision
