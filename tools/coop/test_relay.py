# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Check the two game endpoints over real loopback sockets with simulated tailnet discovery."""

import http.client
import json
import unittest
from unittest.mock import Mock, patch
from urllib.parse import urlsplit

from host import serve
import relay
import tailnet


class RelayTests(unittest.TestCase):
    def test_discovery(self):
        with patch.object(tailnet, "status_info", return_value=None):
            with self.assertRaises(ValueError):
                tailnet.require_ip()
        with patch.object(tailnet, "status_info", return_value={
                "TailscaleIPs": ["fd7a::1", "100.90.80.1"],
                "Peer": {"one": {"TailscaleIPs": ["100.90.80.2"]}}}):
            self.assertEqual(tailnet.require_ip(), "100.90.80.1")
            self.assertIn("100.90.80.2", tailnet.peers())

    def test_rejections(self):
        for host in ("localhost:47831", "100.90.80.1:80", "192.168.1.1:47831",
                     "100.90.80.1:47831/other", "user@100.90.80.1:47831"):
            with self.assertRaises(ValueError):
                relay.Forward("http://" + host + "/#" + "a" * 32)
        with patch.object(tailnet, "require_ip", return_value="100.90.80.1"), \
                patch.object(tailnet, "peers", return_value=set()):
            with self.assertRaises(ValueError):
                relay.connect("http://100.90.80.2:47831/#" + "a" * 32)

    def test_relay(self):
        game = Mock()
        game.handle.side_effect = lambda path, data: {"path": path, "data": data}
        origin, direct = serve(game, ("127.0.0.1", 0))
        self.addCleanup(origin.server_close)
        self.addCleanup(origin.shutdown)
        invite = "http://100.90.80.2:47831/#" + urlsplit(direct).fragment
        real = http.client.HTTPConnection

        def route(peer, port, **options):
            self.assertEqual((peer, port), ("100.90.80.2", tailnet.PORT))
            return real(*origin.server_address, **options)

        with patch.object(tailnet, "require_ip", return_value="127.0.0.1"), \
                patch.object(tailnet, "peers", return_value={"100.90.80.2"}), \
                patch.object(http.client, "HTTPConnection", side_effect=route):
            server, link = relay.connect(invite)
            self.addCleanup(server.server_close)
            self.addCleanup(server.shutdown)
            secret = urlsplit(link).fragment
            self.assertNotEqual(secret, urlsplit(direct).fragment)
            for path, key, expected in [("/state", secret, 200), ("/order", secret, 200),
                                        ("/order", "wrong", 403), ("/other", secret, 404)]:
                conn = real(*server.server_address, timeout=4)
                conn.request("POST", path, '{"epoch":1}', {"Authorization": "Bearer " + key})
                response = conn.getresponse()
                self.assertEqual(response.status, expected)
                body = json.loads(response.read())
                if expected == 200:
                    self.assertEqual(body, {"path": path, "data": {"epoch": 1}})
                conn.close()
            self.assertEqual(game.handle.call_count, 3)


if __name__ == "__main__":
    unittest.main()
