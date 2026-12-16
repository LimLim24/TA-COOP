# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Music folder layout, and the room serving music only to its own loopback browsers."""

from hashlib import sha256
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import secrets
import struct
from tempfile import TemporaryDirectory
import threading
import unittest

import music
import server


def tone(path, seconds=0.2, rate=8000):
    """A synthetic 16-bit mono WAVE file: silence, enough to decode."""
    frames = int(seconds * rate)
    data = b"\x00\x00" * frames
    header = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt "
    header += struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16)
    path.write_bytes(header + b"data" + struct.pack("<I", len(data)) + data)


class LayoutTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def test_track_numbers(self):
        for name, number in [
            ("2.mp3", 2),
            ("17.OGG", 17),
            ("02.flac", 2),
            ("9.wav", 9),
            ("100.mp3", 0),
            ("2.wma", 0),
            ("two.mp3", 0),
            ("2", 0),
            ("².mp3", 0),
            (".mp3", 0),
        ]:
            self.assertEqual(music.track_number(name), number, name)

    def test_disc_runs_from_two_to_the_first_gap(self):
        folder = self.root / "MuSiC"
        folder.mkdir()
        for name in ("1.mp3", "2.mp3", "3.wav", "4.ogg", "5.flac", "7.mp3", "x.mp3"):
            tone(folder / name)
        disc = music.scan_disc(folder)
        self.assertEqual(sorted(disc), [2, 3, 4, 5])
        self.assertEqual(disc[5].name, "5.flac")
        self.assertEqual(music.music_folder(self.root), folder)

    def test_preferred_format_and_links(self):
        folder = self.root / "music"
        folder.mkdir()
        for name in ("2.flac", "2.wav", "2.ogg", "2.mp3", "3.wav", "3.flac"):
            tone(folder / name)
        (folder / "4.mp3").mkdir()
        disc = music.scan_disc(folder)
        self.assertEqual({k: v.name for k, v in disc.items()}, {2: "2.mp3", 3: "3.wav"})
        if hasattr(os, "symlink"):
            try:
                os.symlink(folder / "3.wav", folder / "4.wav")
            except OSError:
                return
            self.assertEqual(sorted(music.scan_disc(folder)), [2, 3])

    def test_kinds_of_the_data_disc(self):
        self.assertEqual(
            [music.track_kind(n) for n in range(2, 18)],
            ["battle"] * 7 + ["calm"] * 9,
        )

    def test_folder_detection(self):
        self.assertIsNone(music.music_folder(self.root))
        self.assertIsNone(music.music_folder(self.root / "absent"))
        tone(self.root / "2.mp3")
        self.assertEqual(music.music_folder(self.root), self.root)
        (self.root / "Music").mkdir()
        self.assertEqual(music.music_folder(self.root), self.root / "Music")

    def test_listing_names_no_paths(self):
        folder = self.root / "music"
        folder.mkdir()
        for name in (
            "2.mp3",
            "3.ogg",
            "8.flac",
            "4.wav",
            "5.wav",
            "6.wav",
            "7.wav",
            "9.wav",
        ):
            tone(folder / name)
        listing = music.listing(music.scan_disc(folder))
        self.assertNotIn(str(self.root), json.dumps(listing))
        self.assertEqual(
            listing["tracks"][0], {"track": 2, "format": "mp3", "kind": "battle"}
        )
        self.assertEqual(
            listing["tracks"][-2], {"track": 8, "format": "flac", "kind": "battle"}
        )
        self.assertEqual(listing["tracks"][-1]["kind"], "calm")


class InstallationTests(unittest.TestCase):
    """The music folder of an installed game, when OA_GAME_DIR names one."""

    def test_installed_music_folder(self):
        game = os.environ.get("OA_GAME_DIR")
        if not game:
            self.skipTest("OA_GAME_DIR names no installation")
        folder = music.music_folder(game)
        if folder is None:
            self.skipTest("the installation has no music folder")
        disc = music.scan_disc(folder)
        self.assertEqual(sorted(disc), list(range(2, 2 + len(disc))))
        self.assertNotIn(0, disc)
        self.assertNotIn(1, disc)


class RoomTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        (self.folder / "data.hpi").write_bytes(b"HAPI\x00\x00\x01\x00fixture")
        self.wasm = self.folder / "reader.wasm"
        self.wasm.write_bytes(b"fixture")
        self.music = self.folder / "music"
        self.music.mkdir()
        tone(self.music / "2.wav")
        tone(self.music / "3.wav")
        self.code = secrets.token_urlsafe(24)
        self.keys = {
            "host": sha256(self.code.encode()).hexdigest(),
            "guest": sha256(b"other").hexdigest(),
        }

    def start(self, **options):
        http = server.RoomServer(("127.0.0.1", 0), server.Handler)
        self.addCleanup(http.server_close)
        origin = options.pop("origin", f"http://127.0.0.1:{http.server_port}")
        http.service = server.Service(
            self.folder, dict(self.keys), origin, self.wasm, **options
        )
        threading.Thread(
            target=http.serve_forever, kwargs={"poll_interval": 0.02}, daemon=True
        ).start()
        self.addCleanup(http.shutdown)
        self.http, self.origin = http, origin
        return http.service

    def request(self, path, body=None, cookie="", headers=()):
        conn = HTTPConnection(*self.http.server_address, timeout=3)
        try:
            conn.putrequest("POST" if body is not None else "GET", path, skip_host=True)
            conn.putheader("Host", self.origin.split("//")[1])
            for key, value in headers:
                conn.putheader(key, value)
            if cookie:
                conn.putheader("Cookie", cookie)
            payload = None
            if body is not None:
                payload = json.dumps(body).encode()
                conn.putheader("Content-Type", "application/json")
                conn.putheader("Origin", self.origin)
                conn.putheader("Content-Length", str(len(payload)))
            conn.endheaders(payload)
            r = conn.getresponse()
            return r.status, r.read(), r
        finally:
            conn.close()

    def login(self, headers=()):
        status, _, r = self.request(
            "/login", {"code": self.code, "name": "Jo"}, headers=headers
        )
        self.assertEqual(status, 200)
        return r.getheader("Set-Cookie").split(";")[0]

    def test_loopback_room_serves_its_music_to_a_session(self):
        self.start(music=self.music)
        self.assertEqual(self.request("/music")[0], 401)
        self.assertEqual(self.request("/music/2")[0], 401)
        cookie = self.login()
        status, body, r = self.request("/music", cookie=cookie)
        self.assertEqual(status, 200)
        self.assertEqual(
            [t["track"] for t in json.loads(body)["tracks"]],
            [2, 3],
        )
        status, body, r = self.request("/music/2", cookie=cookie)
        self.assertEqual(status, 200)
        self.assertEqual(r.getheader("Content-Type"), "audio/wav")
        self.assertEqual(body, (self.music / "2.wav").read_bytes())
        self.assertIn("media-src 'self' blob:", r.getheader("Content-Security-Policy"))
        for path in (
            "/music/4",
            "/music/1",
            "/music/../data.hpi",
            "/music/x",
            "/music/02x",
        ):
            self.assertEqual(self.request(path, cookie=cookie)[0], 404, path)
        (self.music / "3.wav").unlink()
        self.assertEqual(self.request("/music/3", cookie=cookie)[0], 404)

    def test_forwarded_or_foreign_requests_are_refused(self):
        self.start(music=self.music)
        cookie = self.login()
        for headers in (
            [("Tailscale-User-Login", "someone@example.org")],
            [("X-Forwarded-For", "203.0.113.9")],
            [("Forwarded", "for=203.0.113.9")],
            [("X-Forwarded-Host", "room.example.ts.net")],
        ):
            for path in ("/music", "/music/2"):
                self.assertEqual(
                    self.request(path, cookie=cookie, headers=headers)[0],
                    403,
                    headers,
                )
        self.origin = "http://room.example.ts.net:10000"
        self.assertEqual(self.request("/music/2", cookie=cookie)[0], 403)

    def test_without_a_music_folder(self):
        self.start()
        cookie = self.login()
        status, body, _ = self.request("/music", cookie=cookie)
        self.assertEqual((status, json.loads(body)), (200, {"tracks": []}))
        self.assertEqual(self.request("/music/2", cookie=cookie)[0], 404)

    def test_invite_and_serve_rooms_never_take_music(self):
        invites = {"first": "host", "second": "guest"}
        with self.assertRaises(ValueError):
            server.Service(
                self.folder,
                self.keys,
                "https://room.example.ts.net:10000",
                self.wasm,
                invites=invites,
                music=self.music,
            )
        with self.assertRaises(ValueError):
            server.Service(
                self.folder,
                self.keys,
                "https://room.example.ts.net:8443",
                self.wasm,
                "one@example.org",
                "two@example.org",
                music=self.music,
            )

    def test_invite_room_refuses_music_even_with_a_session(self):
        service = self.start(
            origin="https://room.example.ts.net:10000",
            invites={
                "first": "host",
                "second": "guest",
            },
        )
        invite = [("X-Room-Invite", "first")]
        cookie = self.login(invite)
        self.assertEqual(self.request("/state", cookie=cookie, headers=invite)[0], 200)
        # Even a music folder set after the room opened is not served.
        service.music = music.scan_disc(self.music)
        for path in ("/music", "/music/2"):
            self.assertEqual(
                self.request(path, cookie=cookie, headers=invite)[0], 403, path
            )
            self.assertEqual(self.request(path)[0], 403, path)

    def test_serve_room_refuses_music_even_with_a_session(self):
        service = self.start(
            origin="https://room.example.ts.net:8443",
            host="one@example.org",
            guest="two@example.org",
        )
        login = [("Tailscale-User-Login", "one@example.org")]
        cookie = self.login(login)
        service.music = music.scan_disc(self.music)
        for path in ("/music", "/music/2"):
            self.assertEqual(
                self.request(path, cookie=cookie, headers=login)[0], 403, path
            )

    def test_music_script_is_served(self):
        self.start()
        status, body, r = self.request("/music.js")
        self.assertEqual(status, 200)
        self.assertIn(b"window.TaMusic", body)


if __name__ == "__main__":
    unittest.main()
