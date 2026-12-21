# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Serve the engine app's page (engine-app/serve.py) on loopback with a fixture game folder."""

from http.client import HTTPConnection
import json
import os
import tempfile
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

    def test_each_file_is_offered_with_what_it_is_for(self):
        import large_art

        campaign = b"[HEADER]\r\n{\r\nmissionfile=First Strike.ota;\r\n}\r\n"
        made = {
            # Briefings, a mission's map and its picture, with installer leftovers.
            "missions.hpi": {
                "camps/arm.tdf": campaign,
                "camps/briefs/arm01.wav": b"brief",
                "maps/first strike.tnt": b"map",
                "maps/first strike.ota": b"ota",
                "bitmaps/glamour/arm01.pcx": b"picture",
                "installres/setup.ini": b"leftover",
            },
            # A map no campaign names makes an archive the game's.
            "maps.ufo": {
                "maps/first strike.tnt": b"map",
                "maps/Green Haven.tnt": b"map",
            },
            "units.ccx": {"units/armcom.fbi": b"unit", "anims/armcom.gaf": b"gaf"},
            # The installer's files and the map editor's pieces.
            "setup.hpi": {"install/setup.exe": b"exe", "installres/a.bmp": b"bmp"},
            "editor.hpi": {"sections/green/a.sct": b"sct", "copyright.txt": b"c"},
        }
        for name, files in made.items():
            (self.game / name).write_bytes(large_art.archive(files))
        found = serve.game_files(self.game)
        parts = serve.game_parts(found)
        self.assertEqual(
            parts,
            {
                "missions.hpi": "campaign",
                "maps.ufo": "game",
                "units.ccx": "game",
                "setup.hpi": "unused",
                "editor.hpi": "unused",
                # An archive that cannot be read stays the game's.
                "totala1.hpi": "game",
                "rev31.gp3": "game",
                "music/3.mp3": "music",
            },
        )
        # An extra is the game's whatever it holds.
        self.assertEqual(
            serve.game_parts(found, [self.game / "missions.hpi"])["missions.hpi"],
            "game",
        )

        server, _ = serve.start(self.game, self.site, port=0)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        connection = HTTPConnection("127.0.0.1", server.server_address[1])
        self.addCleanup(connection.close)

        def fetch(path):
            connection.request("GET", path)
            response = connection.getresponse()
            return response.status, response.read()

        listed = {
            file["name"]: file["part"]
            for file in json.loads(fetch("/game-files.json")[1])["files"]
        }
        # What the game never reads is neither listed nor served.
        self.assertEqual(
            listed, {name: part for name, part in parts.items() if part != "unused"}
        )
        self.assertEqual(fetch("/game-files/missions.hpi")[0], 200)
        self.assertEqual(fetch("/game-files/setup.hpi")[0], 404)

    def test_the_hard_computer_player_is_given_to_the_page(self):
        # The two files of brains/warlord, as the page asks for them, and
        # nothing else from that route.
        for name in serve.BRAIN_FILES:
            response, body = self.get(f"/brain/{name}")
            self.assertEqual(response.status, 200, name)
            self.assertEqual(body, (serve.BRAIN / name).read_bytes())
        manifest = (serve.BRAIN / "oabrain.yaml").read_text()
        self.assertIn("\nid: warlord\n", manifest)
        self.assertIn("entry: brain.lua", manifest)
        for path in ("/brain/", "/brain/README.md", "/brain/../classic/brain.lua"):
            response, _ = self.get(path)
            self.assertEqual(response.status, 404, path)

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

    def test_an_archive_from_outside_the_folder_is_offered_with_it(self):
        extra = self.game.parent / "elsewhere"
        extra.mkdir()
        art = extra / "TA-COOP-menu-art.ufo"
        art.write_bytes(b"HAPI art")
        (extra / "notes.txt").write_text("not an archive")
        offered = serve.game_files(
            self.game, [art, extra / "notes.txt", extra / "gone.ufo"]
        )
        self.assertEqual(offered["ta-coop-menu-art.ufo"], art)
        self.assertNotIn("notes.txt", offered)
        self.assertNotIn("gone.ufo", offered)
        # The folder's own file of a name is the one offered.
        same = extra / "totala1.hpi"
        same.write_bytes(b"HAPI other")
        self.assertEqual(
            serve.game_files(self.game, [same])["totala1.hpi"].parent, self.game
        )

    def test_without_a_folder_nothing_is_offered(self):
        server = serve.make_server(self.site, 0)
        self.addCleanup(server.server_close)
        self.assertEqual(serve.game_files(None), {})

    def test_an_unbuilt_site_is_refused(self):
        with TemporaryDirectory() as empty:
            with self.assertRaises(ValueError):
                serve.start(self.game, Path(empty), port=0)


class RoomTests(unittest.TestCase):
    """The room (room.py): the server, its link and its password."""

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

    def get(self, port, path, cookie=None):
        connection = HTTPConnection("127.0.0.1", port)
        connection.request("GET", path, headers={"Cookie": cookie} if cookie else {})
        response = connection.getresponse()
        body = response.read()
        connection.close()
        return response, body

    def test_with_a_link_it_shows_the_link_and_the_password(self):
        import room

        class Link:
            def poll(self):
                return None

            def terminate(self):
                pass

            def wait(self, timeout=None):
                return 0

        host = room.Room(
            engine_app=self.site,
            funnel=lambda local, say: (Link(), "https://server.example.ts.net:10000"),
            password="Storm-Ridge-482",
        )
        shown = host.start(str(self.game), lambda line: None)
        try:
            self.assertEqual(
                shown["rows"],
                [
                    ("Link", "https://server.example.ts.net:10000"),
                    ("Password", "Storm-Ridge-482"),
                ],
            )
            shown["watch"]()
            port = host.http.server_address[1]
            self.assertEqual(host.http.server_address[0], "127.0.0.1")
            # A stranger gets the sign-in page and nothing else.
            response, body = self.get(port, "/")
            self.assertIn(b"Sign in", body)
            self.assertEqual(self.get(port, "/game-files.json")[0].status, 403)
            # This computer's own browser is let in by its address.
            self.assertTrue(shown["open"].startswith(f"http://127.0.0.1:{port}/?k="))
            response, _ = self.get(port, shown["open"].split(str(port), 1)[1])
            self.assertEqual(response.status, 303)
            cookie = response.getheader("Set-Cookie").split(";")[0]
            response, body = self.get(port, "/game-files.json", cookie)
            # The game folder's archive, and with it the larger menu pictures'.
            names = [listed["name"] for listed in json.loads(body)["files"]]
            self.assertIn("totala1.hpi", names)
            self.assertIn("ta-coop-large-art.ufo", names)
            self.assertEqual(
                response.getheader("Cross-Origin-Opener-Policy"), "same-origin"
            )
        finally:
            host.stop()

    def test_without_tailscale_it_still_plays_on_this_computer(self):
        import room

        def no_link(local, say):
            raise ValueError("Install and sign in to Tailscale on this server first.")

        said = []
        host = room.Room(engine_app=self.site, funnel=no_link, password="A-B-123")
        shown = host.start(str(self.game), said.append)
        try:
            self.assertEqual(len(shown["rows"]), 1)
            self.assertIn("Tailscale", shown["rows"][0][1])
            self.assertTrue(any("No link" in line for line in said))
            shown["watch"]()
            port = host.http.server_address[1]
            response, _ = self.get(port, shown["open"].split(str(port), 1)[1])
            self.assertEqual(response.status, 303)
        finally:
            host.stop()

    def test_an_unbuilt_engine_app_says_what_to_run(self):
        import room

        (self.site / "open-annihilation.wasm").unlink()
        host = room.Room(engine_app=self.site)
        with self.assertRaisesRegex(ValueError, "build.sh"):
            host.start(str(self.game), lambda line: None)

    def test_each_start_gives_a_new_password_and_none_is_kept(self):
        import room

        class Link:
            def poll(self):
                return None

            def terminate(self):
                pass

            def wait(self, timeout=None):
                return 0

        kept = Path(self.site.parent) / "TA-COOP" / "password.txt"
        kept.parent.mkdir()
        kept.write_text("Old-Password-123")
        before = os.environ.get("LOCALAPPDATA")
        os.environ["LOCALAPPDATA"] = str(self.site.parent)
        self.addCleanup(
            lambda: (
                os.environ.pop("LOCALAPPDATA")
                if before is None
                else os.environ.__setitem__("LOCALAPPDATA", before)
            )
        )
        host = room.Room(
            engine_app=self.site,
            funnel=lambda local, say: (Link(), "https://server.example.ts.net:10000"),
        )
        seen = []
        for _ in range(2):
            shown = host.start(str(self.game), lambda line: None)
            try:
                seen.append(dict(shown["rows"])["Password"])
            finally:
                host.stop()
        self.assertNotEqual(seen[0], seen[1])
        self.assertNotIn("Old-Password-123", seen)
        self.assertFalse(kept.exists())

    def test_the_larger_pictures_are_given_as_one_archive(self):
        import large_art
        import room

        folder = Path(self.site.parent) / "large-art"
        folder.mkdir()
        kept = (large_art.FOLDER, tempfile.tempdir)
        self.addCleanup(lambda: setattr(large_art, "FOLDER", kept[0]))
        self.addCleanup(lambda: setattr(tempfile, "tempdir", kept[1]))
        large_art.FOLDER = folder
        tempfile.tempdir = str(self.site.parent)

        # Pictures without their scale are none.
        (folder / "0123456789abcdef.png").write_bytes(b"picture")
        self.assertEqual(room.extra_archives(), [])

        (folder / "scale.txt").write_text("4")
        (folder / "notes.png").write_bytes(b"no")
        (folder / "0123456789ABCDEF.png").write_bytes(b"no")
        found = room.extra_archives()
        self.assertEqual([path.name for path in found], [large_art.ARCHIVE_NAME])
        import game_look

        archive = game_look.Archive(found[0])
        self.addCleanup(archive.close)
        self.assertEqual(
            sorted(archive.entries),
            ["bitmaps/large/0123456789abcdef.png", "bitmaps/large/scale.txt"],
        )
        self.assertEqual(archive.read("bitmaps/large/0123456789abcdef.png"), b"picture")
        self.assertEqual(archive.read("bitmaps/large/scale.txt"), b"4")
        self.assertTrue(found[0].read_bytes().endswith(large_art.TRAILER))

        # A package's ready archive beside the module is used as it is.
        shipped = folder.parent / large_art.ARCHIVE_NAME
        self.assertEqual(found[0], shipped)
        large_art.FOLDER = folder.parent / "inside" / "large-art"
        (folder.parent / "inside").mkdir()
        (folder.parent / "inside" / large_art.ARCHIVE_NAME).write_bytes(b"HAPI ready")
        self.assertEqual(
            room.extra_archives(), [folder.parent / "inside" / large_art.ARCHIVE_NAME]
        )

    def test_an_archive_keeps_folders_and_refuses_bad_paths(self):
        import game_look
        import large_art

        path = Path(self.site.parent) / "made.ufo"
        path.write_bytes(
            large_art.archive(
                {"a/b/one.txt": b"1", "a/two.txt": b"22", "three.txt": b""}
            )
        )
        archive = game_look.Archive(path)
        self.addCleanup(archive.close)
        self.assertEqual(
            sorted(archive.entries), ["a/b/one.txt", "a/two.txt", "three.txt"]
        )
        self.assertEqual(archive.read("a/two.txt"), b"22")
        self.assertEqual(archive.read("three.txt"), b"")
        with self.assertRaises(ValueError):
            large_art.archive({"a//b.txt": b""})
        with self.assertRaises(ValueError):
            large_art.archive({"a": b"", "a/b.txt": b""})

    def test_a_password_is_three_parts_and_new_each_time(self):
        import room

        made = {room.new_password() for _ in range(20)}
        self.assertGreater(len(made), 15)
        for password in made:
            self.assertRegex(password, r"^[A-Z][a-z]+-[A-Z][a-z]+-[0-9]{3}$")


class SignIn(unittest.TestCase):
    """A server with a password answers only a browser that has signed in."""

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
        self.access = serve.Access("Storm-Ridge-482", local_key="local-key")
        self.server, _ = serve.start(self.game, self.site, port=0, access=self.access)
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.port = self.server.server_address[1]

    def ask(self, method, path, cookie=None, host=None, body=None):
        connection = HTTPConnection("127.0.0.1", self.port)
        headers = {"Host": host or f"127.0.0.1:{self.port}"}
        if cookie:
            headers["Cookie"] = cookie
        if body is not None:
            headers["Content-Type"] = "application/x-www-form-urlencoded"
        connection.request(method, path, body=body, headers=headers)
        response = connection.getresponse()
        data = response.read()
        connection.close()
        return response, data

    def sign_in(self, password, host=None):
        return self.ask("POST", "/sign-in", body="password=" + password, host=host)

    def test_a_stranger_sees_only_the_sign_in_page(self):
        response, body = self.ask("GET", "/")
        self.assertEqual(response.status, 200)
        self.assertIn(b'action="/sign-in"', body)
        self.assertNotIn(b"Storm", body)
        for path in (
            "/index.html",
            "/app.js",
            "/game-files.json",
            "/game-files/totala1.hpi",
            "/net",
            "/seat.json",
            "/hosts.json",
        ):
            self.assertEqual(self.ask("GET", path)[0].status, 403, path)
        self.assertEqual(self.ask("GET", "/", cookie="oa_session=made-up")[1], body)

    def test_the_password_signs_a_browser_in(self):
        response, body = self.sign_in("wrong")
        self.assertEqual(response.status, 401)
        self.assertIn(b"not the password", body)
        response, _ = self.sign_in("%20storm-ridge-482%20")  # as a person types it
        self.assertEqual(response.status, 303)
        cookie = response.getheader("Set-Cookie")
        self.assertIn("HttpOnly", cookie)
        kept = cookie.split(";")[0]
        self.assertEqual(self.ask("GET", "/", cookie=kept)[1], b"page")
        self.assertEqual(
            json.loads(self.ask("GET", "/seat.json", cookie=kept)[1]),
            {"seat": "player"},
        )
        self.assertEqual(
            json.loads(self.ask("GET", "/hosts.json", cookie=kept)[1]), {"hosts": []}
        )
        self.assertEqual(
            self.ask("GET", "/game-files/totala1.hpi", cookie=kept)[1], b"HAPI archive"
        )

    def test_the_games_menu_art_goes_only_to_a_signed_in_browser(self):
        import test_game_look

        game = Path(self.temp.name) / "game with art"
        game.mkdir()
        (game / "totala1.hpi").write_bytes(
            test_game_look.make_archive(test_game_look.game_files())
        )
        server, _ = serve.start(game, self.site, port=0, access=self.access)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        ours, self.port = self.port, server.server_address[1]
        self.addCleanup(setattr, self, "port", ours)
        self.assertEqual(self.ask("GET", "/look/menu.png")[0].status, 403)
        self.assertEqual(self.ask("GET", "/look/look.json")[0].status, 403)
        cookie = (
            self.sign_in("Storm-Ridge-482")[0].getheader("Set-Cookie").split(";")[0]
        )
        response, body = self.ask("GET", "/look/menu.png", cookie=cookie)
        self.assertEqual((response.status, body[:8]), (200, b"\x89PNG\r\n\x1a\n"))
        self.assertEqual(response.getheader("Content-Type"), "image/png")
        response, body = self.ask("GET", "/look/look.json", cookie=cookie)
        self.assertEqual(len(json.loads(body)["slots"]), 4)
        self.assertEqual(
            self.ask("GET", "/look/other.png", cookie=cookie)[0].status, 404
        )

    def test_a_folder_without_the_art_offers_none(self):
        cookie = (
            self.sign_in("Storm-Ridge-482")[0].getheader("Set-Cookie").split(";")[0]
        )
        self.assertEqual(
            self.ask("GET", "/look/look.json", cookie=cookie)[0].status, 404
        )

    def test_guessing_is_stopped_for_a_while(self):
        for _ in range(serve.Access.TRIES):
            self.assertIsNone(self.access.sign_in("guess", now=100.0))
        self.assertIsNone(self.access.sign_in("Storm-Ridge-482", now=101.0))
        self.assertTrue(
            self.access.sign_in("Storm-Ridge-482", now=100.0 + serve.Access.WINDOW + 1)
        )

    def test_the_local_key_works_at_this_computers_address_alone(self):
        name = "server.example.ts.net:10000"
        self.access.hosts.add("server.example.ts.net")
        response, body = self.ask("GET", "/?k=local-key", host=name)
        self.assertIn(b"Sign in", body)
        self.assertIsNone(response.getheader("Set-Cookie"))
        response, _ = self.ask("GET", "/?k=local-key")
        self.assertEqual(response.status, 303)
        self.assertNotIn("Secure", response.getheader("Set-Cookie"))
        self.assertEqual(
            self.ask("GET", "/?k=wrong")[0].status, 200
        )  # the sign-in page

    def test_another_name_is_answered_only_once_it_is_the_servers(self):
        name = "server.example.ts.net:10000"
        self.assertEqual(self.sign_in("Storm-Ridge-482", host=name)[0].status, 403)
        self.access.hosts.add("server.example.ts.net")
        response, _ = self.sign_in("Storm-Ridge-482", host=name)
        self.assertEqual(response.status, 303)
        self.assertIn("Secure", response.getheader("Set-Cookie"))

    def test_a_server_without_a_password_asks_nothing(self):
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

    def page(self):
        wire = self.Wire()
        return self.relay.join(wire), wire

    def test_each_page_has_its_own_address_and_a_left_one_is_free_again(self):
        a, _ = self.page()
        b, _ = self.page()
        self.assertEqual((a.ip, b.ip), (bytes((10, 77, 0, 1)), bytes((10, 77, 0, 2))))
        self.relay.leave(a)
        self.assertEqual(self.page()[0].ip, bytes((10, 77, 0, 1)))

    def test_a_page_says_when_it_hosts(self):
        a, _ = self.page()
        b, _ = self.page()
        self.assertEqual(self.relay.hosting(), [])
        self.relay.handle(b, b"\x0aJess")
        self.assertEqual(
            self.relay.hosting(), [{"address": "10.77.0.2", "name": "Jess"}]
        )
        self.relay.handle(b, b"\x0a")
        self.assertEqual(self.relay.hosting(), [])
        self.relay.handle(b, b"\x0aJess")
        self.relay.leave(b)
        self.assertEqual(self.relay.hosting(), [])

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
