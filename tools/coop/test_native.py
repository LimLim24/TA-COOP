# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise two engine mailboxes and the private relay through real HTTP."""

import http.client
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from urllib.parse import urlsplit

import host
import native
import relay
import tailnet

HEADER = "1 0 0 333\n"
MOVE = "0 1 0 0 0 0 0 0 0 1 123 0 456\n"
STOP = "13 2 0 0 0 0 0 0 0 0 0 0 0\n"


class NativeTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.a, self.b = Path(tmp.name) / "a", Path(tmp.name) / "b"
        self.a.mkdir()
        self.b.mkdir()
        self.turns = native.Turns(self.a, "ok", lambda _: None)
        self.identity = dict(player="a" * 32, digest="ok")

    def listen(self, mission):
        server, link = host.serve(mission, ("127.0.0.1", 0))
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return server.server_address, urlsplit(link).fragment

    def test_two_engines_through_relay(self):
        origin, key = self.listen(self.turns)
        real = http.client.HTTPConnection
        routes = {"100.90.1.1": origin}

        def route(peer, port, **options):
            self.assertEqual(port, tailnet.PORT)
            return real(*routes[peer], **options)

        with patch.object(http.client, "HTTPConnection", side_effect=route):
            upstream = relay.Forward("http://100.90.1.1:47831/#" + key)
            upstream.native = upstream.handle("/state", {})["native"]
            routes["100.90.1.2"], second = self.listen(upstream)
            guest = relay.Forward("http://100.90.1.2:47831/#" + second)
            guest.native = True
            self.assertTrue(guest.handle("/turn", self.identity)["ready"])
            (self.a / "out").write_text(HEADER + MOVE)
            (self.b / "out").write_text(HEADER + STOP)
            request = dict(self.identity, batch=HEADER + STOP)
            result = guest.handle("/turn", request)
            (self.a / "in").rename(self.a / "consumed")
            self.assertEqual(result, guest.handle("/turn", request))
            self.assertFalse((self.a / "in").exists())
            native.deliver(self.b, HEADER + STOP, result["batch"], True)
            self.assertEqual(
                (self.a / "consumed").read_bytes(), (self.b / "in").read_bytes()
            )
            self.assertEqual((self.b / "in").read_text(), "1 0 2\n" + MOVE + STOP)

    def test_wrong_data_and_second_guest(self):
        with self.assertRaises(ValueError):
            self.turns.handle("/turn", dict(self.identity, digest="other"))
        self.turns.handle("/turn", self.identity)
        with self.assertRaises(ValueError):
            self.turns.handle("/turn", dict(self.identity, player="b" * 32))

    def test_mismatch_holds_simulation(self):
        (self.a / "out").write_text(HEADER)
        with self.assertRaisesRegex(ValueError, "Games differ"):
            self.turns.handle("/turn", dict(self.identity, batch="1 0 0 444\n"))
        self.assertFalse((self.a / "in").exists())

    def test_invalid_order(self):
        for bad in [
            HEADER + "bad\n",
            HEADER + MOVE.replace("123", "9999999999"),
            HEADER + STOP * 4097,
        ]:
            with self.assertRaises(ValueError):
                native.parse(bad)
