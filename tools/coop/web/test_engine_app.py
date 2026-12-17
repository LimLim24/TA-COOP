# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Serve the engine app's page (engine-app/serve.py) on loopback with a fixture game folder."""

from http.client import HTTPConnection
import json
import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent / "engine-app"))
import serve  # noqa: E402


class EngineAppServeTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        base = Path(temp.name)
        self.site = base / "site"
        self.site.mkdir()
        (self.site / "index.html").write_text("<!doctype html>page")
        (self.site / "open-annihilation.wasm").write_bytes(b"\0asm")
        self.game = base / "Total Annihilation"
        (self.game / "music").mkdir(parents=True)
        (self.game / "TOTALA1.HPI").write_bytes(b"HAPI fixture")
        (self.game / "rev31.gp3").write_bytes(b"HAPI gp3")
        (self.game / "readme.txt").write_text("not an archive")
        (self.game / "music" / "3.mp3").write_bytes(b"ID3 track")
        os.symlink(self.game / "rev31.gp3", self.game / "linked.hpi")
        self.server, self.address = serve.start(self.game, self.site, port=0)
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)

    def get(self, path, host=None):
        connection = HTTPConnection("127.0.0.1", self.server.server_address[1])
        self.addCleanup(connection.close)
        headers = {"Host": host} if host else {}
        connection.request("GET", path, headers=headers)
        response = connection.getresponse()
        return response, response.read()

    def test_listens_on_loopback_alone(self):
        self.assertEqual(self.server.server_address[0], "127.0.0.1")
        self.assertTrue(self.address.startswith("http://127.0.0.1:"))

    def test_page_is_isolated(self):
        response, body = self.get("/")
        self.assertEqual(response.status, 200)
        self.assertEqual(body, b"<!doctype html>page")
        self.assertEqual(
            response.getheader("Cross-Origin-Opener-Policy"), "same-origin"
        )
        self.assertEqual(
            response.getheader("Cross-Origin-Embedder-Policy"), "require-corp"
        )
        response, _ = self.get("/open-annihilation.wasm")
        self.assertEqual(response.getheader("Content-Type"), "application/wasm")

    def test_other_hosts_are_refused(self):
        response, _ = self.get("/", host="attacker.example:80")
        self.assertEqual(response.status, 403)
        response, _ = self.get("/game-files.json", host="attacker.example")
        self.assertEqual(response.status, 403)

    def test_offers_archives_and_music_only(self):
        response, body = self.get("/game-files.json")
        self.assertEqual(response.status, 200)
        files = {entry["name"]: entry["size"] for entry in json.loads(body)["files"]}
        self.assertEqual(files, {"totala1.hpi": 12, "rev31.gp3": 8, "music/3.mp3": 9})
        response, body = self.get("/game-files/totala1.hpi")
        self.assertEqual((response.status, body), (200, b"HAPI fixture"))
        response, body = self.get("/game-files/music/3.mp3")
        self.assertEqual((response.status, body), (200, b"ID3 track"))
        for path in (
            "/game-files/readme.txt",
            "/game-files/linked.hpi",
            "/game-files/../site/index.html",
        ):
            response, _ = self.get(path)
            self.assertEqual(response.status, 404, path)

    def test_without_a_folder_nothing_is_offered(self):
        server = serve.make_server(self.site, 0)
        self.addCleanup(server.server_close)
        self.assertEqual(serve.game_files(None), {})

    def test_an_unbuilt_site_is_refused(self):
        with TemporaryDirectory() as empty:
            with self.assertRaises(ValueError):
                serve.start(self.game, Path(empty), port=0)


class RoomEngineChoiceTests(unittest.TestCase):
    """The room (room.py) serves the page with the folder."""

    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        base = Path(temp.name)
        self.site = base / "site"
        self.site.mkdir()
        (self.site / "index.html").write_text("<!doctype html>page")
        (self.site / "open-annihilation.wasm").write_bytes(b"\0asm")
        self.game = base / "Total Annihilation"
        self.game.mkdir()
        (self.game / "TOTALA1.HPI").write_bytes(b"HAPI fixture")

    def test_engine_mode_serves_the_page_isolated_on_loopback(self):
        import room

        said = []
        host = room.Room(engine_app=self.site)
        shown = host.start(str(self.game), "solo", said.append)
        try:
            self.assertTrue(shown["solo"])
            self.assertEqual(shown["seats"](), {})
            self.assertTrue(shown["open"].startswith("http://127.0.0.1:"))
            self.assertEqual(host.http.server_address[0], "127.0.0.1")
            connection = HTTPConnection("127.0.0.1", host.http.server_address[1])
            connection.request("GET", "/game-files.json")
            response = connection.getresponse()
            self.assertEqual(response.status, 200)
            self.assertEqual(
                response.getheader("Cross-Origin-Embedder-Policy"), "require-corp"
            )
            self.assertEqual(
                response.getheader("Cross-Origin-Opener-Policy"), "same-origin"
            )
            self.assertIn("totala1.hpi", response.read().decode())
            connection.close()
        finally:
            host.stop()
        self.assertIsNone(host.http)
        self.assertTrue(any("The game is served" in line for line in said))

    def test_engine_mode_without_a_build_says_so(self):
        import room

        (self.site / "open-annihilation.wasm").unlink()
        host = room.Room(engine_app=self.site)
        with self.assertRaisesRegex(ValueError, "has not been built"):
            host.start(str(self.game), "solo", lambda line: None)
        host.stop()


class InvitedGame(unittest.TestCase):
    """A server with invitations answers only a browser that came by a link."""

    def setUp(self):
        self.temp = TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        self.site = root / "site"
        self.site.mkdir()
        (self.site / "index.html").write_text("page")
        (self.site / "open-annihilation.wasm").write_bytes(b"\0asm")
        self.game = root / "game"
        self.game.mkdir()
        (self.game / "totala1.hpi").write_bytes(b"HAPI archive")
        self.access = serve.Access({"host-secret": "host", "guest-secret": "guest"})
        self.server, _ = serve.start(self.game, self.site, port=0, access=self.access)
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.port = self.server.server_address[1]

    def get(self, path, cookie=None, host=None):
        connection = HTTPConnection("127.0.0.1", self.port)
        headers = {"Host": host or f"127.0.0.1:{self.port}"}
        if cookie:
            headers["Cookie"] = cookie
        connection.request("GET", path, headers=headers)
        response = connection.getresponse()
        body = response.read()
        connection.close()
        return response, body

    def test_nothing_is_served_without_a_link(self):
        for path in (
            "/",
            "/index.html",
            "/game-files.json",
            "/game-files/totala1.hpi",
            "/net",
            "/seat.json",
        ):
            self.assertEqual(self.get(path)[0].status, 403, path)
        self.assertEqual(self.get("/?k=wrong")[0].status, 403)
        self.assertEqual(self.get("/", cookie="oa_seat=wrong")[0].status, 403)

    def test_a_link_gives_its_seat(self):
        for secret, seat in (("host-secret", "host"), ("guest-secret", "guest")):
            response, _ = self.get(f"/?k={secret}")
            self.assertEqual(response.status, 303)
            self.assertEqual(response.getheader("Location"), "/")
            cookie = response.getheader("Set-Cookie")
            self.assertIn("HttpOnly", cookie)
            self.assertNotIn("Secure", cookie)  # this computer's own address
            kept = cookie.split(";")[0]
            response, body = self.get("/seat.json", cookie=kept)
            self.assertEqual(json.loads(body), {"seat": seat})
            self.assertEqual(self.get("/", cookie=kept)[1], b"page")
            self.assertEqual(
                self.get("/game-files/totala1.hpi", cookie=kept)[1], b"HAPI archive"
            )

    def test_another_name_is_answered_only_once_it_is_the_rooms(self):
        name = "server.example.ts.net:10000"
        self.assertEqual(self.get("/?k=guest-secret", host=name)[0].status, 403)
        self.access.hosts.add("server.example.ts.net")
        response, _ = self.get("/?k=guest-secret", host=name)
        self.assertEqual(response.status, 303)
        self.assertIn("Secure", response.getheader("Set-Cookie"))

    def test_a_server_for_this_computer_alone_has_one_seat(self):
        server, _ = serve.start(self.game, self.site, port=0)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        connection = HTTPConnection("127.0.0.1", server.server_address[1])
        connection.request("GET", "/seat.json")
        self.assertEqual(json.loads(connection.getresponse().read()), {"seat": "solo"})
        connection.close()


class PagesNetwork(unittest.TestCase):
    """The relay between pages (page_network.py), without sockets."""

    class Wire:
        def __init__(self):
            self.frames = []

        def write(self, data):
            self.frames.append(data)

        def flush(self):
            pass

        def take(self):
            sent, self.frames = self.frames, []
            # Each is one short unmasked frame: two bytes, then the message.
            return [frame[2:] if frame[1] < 126 else frame[4:] for frame in sent]

    def setUp(self):
        import page_network

        self.net = page_network
        self.relay = page_network.Relay()

    def page(self, host=None):
        wire = self.Wire()
        return self.relay.join(wire, host), wire

    def test_the_host_is_always_first_and_a_guest_never_is(self):
        guest, _ = self.page(host=False)
        self.assertEqual(guest.ip, bytes((10, 77, 0, 2)))
        host, _ = self.page(host=True)
        self.assertEqual(host.ip, bytes((10, 77, 0, 1)))
        self.assertIsNone(self.page(host=True)[0])
        self.assertEqual(self.page(host=False)[0].ip, bytes((10, 77, 0, 3)))

    def test_a_search_reaches_every_other_page_that_listens_for_it(self):
        a, wire_a = self.page()
        b, wire_b = self.page()
        c, wire_c = self.page()
        self.relay.handle(b, b"\x01\xba\x08")
        search = b"\x02\xff\xff\xff\xff\xba\x08\x09\x2e" + b"who"
        self.relay.handle(a, search)
        self.assertEqual(wire_b.take(), [b"\x02" + a.ip + b"\x09\x2e\xba\x08who"])
        self.assertEqual(wire_a.take() + wire_c.take(), [])

    def test_a_connection_carries_bytes_both_ways_and_ends_for_both(self):
        a, wire_a = self.page()
        b, wire_b = self.page()
        self.relay.handle(a, b"\x03\x08\xfc")
        self.relay.handle(b, b"\x04\x00\x00\x00\x07" + a.ip + b"\x08\xfc\xc0\x00")
        (accept,) = wire_a.take()
        self.assertEqual(accept[0], 8)
        number = accept[1:5]
        self.assertEqual(accept[5:], b"\x08\xfc" + b.ip + b"\xc0\x00")
        self.assertEqual(wire_b.take(), [b"\x04\x00\x00\x00\x07"])
        self.relay.handle(b, b"\x05\x00\x00\x00\x07hello")
        self.assertEqual(wire_a.take(), [b"\x05" + number + b"hello"])
        self.relay.handle(a, b"\x05" + number + b"back")
        self.assertEqual(wire_b.take(), [b"\x05\x00\x00\x00\x07back"])
        self.relay.leave(a)
        self.assertEqual(wire_b.take(), [b"\x06\x00\x00\x00\x07"])

    def test_a_connection_to_nothing_is_refused(self):
        a, _ = self.page()
        b, wire_b = self.page()
        self.relay.handle(b, b"\x04\x00\x00\x00\x09" + a.ip + b"\x08\xfc\xc0\x00")
        self.assertEqual(wire_b.take(), [b"\x07\x00\x00\x00\x09"])

    def test_the_handshake_key_is_answered_as_the_standard_says(self):
        self.assertEqual(
            self.net.accept_key("dGhlIHNhbXBsZSBub25jZQ=="),
            "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=",
        )


if __name__ == "__main__":
    unittest.main()
