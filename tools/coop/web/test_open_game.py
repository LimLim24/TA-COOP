# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Which browser the game is opened in (open_game.py)."""

import tempfile
import unittest
from pathlib import Path
from unittest import mock

import open_game


class OpenGame(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.environ = {"PROGRAMFILES": folder.name}

    def install(self, place):
        path = self.folder / place
        path.parent.mkdir(parents=True)
        path.touch()
        return str(path)

    def find(self, default=None, **paths):
        def registry(path, name):
            if name == "ProgId":
                return default
            return paths.get(path.rsplit("\\", 1)[1].split(".")[0])

        return open_game.find_browser(registry, self.environ)

    def test_chrome_before_edge_when_firefox_is_the_default(self):
        chrome = self.install("Google/Chrome/Application/chrome.exe")
        self.install("Microsoft/Edge/Application/msedge.exe")
        self.assertEqual(self.find("FirefoxURL-308046B0AF4A39CB"), chrome)

    def test_edge_when_it_is_the_default_or_the_only_one(self):
        edge = self.install("Microsoft/Edge/Application/msedge.exe")
        self.assertEqual(self.find("FirefoxURL"), edge)
        self.install("Google/Chrome/Application/chrome.exe")
        self.assertEqual(self.find("MSEdgeHTM"), edge)

    def test_the_registry_says_where_it_is(self):
        path = self.install("elsewhere/chrome.exe")
        self.assertEqual(self.find(chrome=f'"{path}"'), path)
        self.assertIsNone(self.find(chrome=str(self.folder / "gone.exe")))

    def test_opened_with_the_address_and_otherwise_by_the_default(self):
        with (
            mock.patch.object(open_game.sys, "platform", "win32"),
            mock.patch.object(open_game, "find_browser") as find,
            mock.patch.object(open_game.subprocess, "Popen") as run,
            mock.patch.object(open_game.webbrowser, "open") as default,
        ):
            find.return_value = "C:/chrome.exe"
            open_game.open_game("http://127.0.0.1:1/?k=a")
            self.assertEqual(
                run.call_args.args[0], ["C:/chrome.exe", "http://127.0.0.1:1/?k=a"]
            )
            default.assert_not_called()
            run.side_effect = OSError
            open_game.open_game("one")
            find.return_value = None
            open_game.open_game("two")
            self.assertEqual([c.args[0] for c in default.call_args_list], ["one", "two"])


if __name__ == "__main__":
    unittest.main()
