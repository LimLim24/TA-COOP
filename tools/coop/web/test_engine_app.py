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
    """The room's "engine" mode (room.py) serves the page with the folder."""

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
        shown = host.start(str(self.game), "engine", said.append)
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
        self.assertTrue(any("original engine" in line for line in said))

    def test_engine_mode_without_a_build_says_so(self):
        import room

        (self.site / "open-annihilation.wasm").unlink()
        host = room.Room(engine_app=self.site)
        with self.assertRaisesRegex(ValueError, "has not been built"):
            host.start(str(self.game), "engine", lambda line: None)
        host.stop()


if __name__ == "__main__":
    unittest.main()
