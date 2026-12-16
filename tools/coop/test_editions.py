# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise installation layouts and shared campaign data selection."""

from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import editions
import host
import native
import portable


class EditionsTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.engine = self.root / "engine.exe"
        self.engine.write_bytes(b"fixture")

    def make(self, path):
        path.mkdir(parents=True)
        (path / "TotalA1.HPI").write_bytes(b"original")
        return path

    def test_second_steam_library(self):
        lib = self.root / "Other disk"
        steam = self.root / "Steam"
        config = steam / "steamapps"
        config.mkdir(parents=True)
        (config / "libraryfolders.vdf").write_text(
            f'"1" {{ "path" "{lib.as_posix()}" }}'
        )
        folder = self.make(lib / "steamapps/common/TA custom")
        (lib / "steamapps/appmanifest_298030.acf").write_text(
            '"appid" "298030" "installdir" "TA custom"'
        )
        self.assertIn(folder, list(editions.steam_folders(steam)))
        with patch.object(editions, "registry", return_value=[("steam", steam)]):
            self.assertIn(folder, list(portable.candidates()))

    def test_custom_and_gog(self):
        for name in ("TOTALA", "Total Annihilation - Commander Pack", "Game Data"):
            parent = self.root / name
            folder = self.make(parent / name)
            self.assertEqual(editions.resolve(parent), folder)
            self.assertIn("3.1 patch not detected", editions.description(folder))
            for file in ("rev31.GP3", "ccmiss.ccx", "TACTICS6.hpi"):
                (folder / file).write_bytes(b"x")
            for part in ("3.1 archive", "Core Contingency", "Battle Tactics"):
                self.assertIn(part, editions.description(folder))

    def test_base_only_retains_checks(self):
        one = self.make(self.root / "one")
        two = self.make(self.root / "two")
        for d in (one, two):
            (d / "rev31.gp3").write_bytes(b"patch")
        (two / "mod.ufo").write_bytes(b"extras")
        (two / "CCDATA.CCX").write_bytes(b"expansion")

        def key(folder, base):
            return native.fingerprint(
                host.command(
                    self.engine, None, folder, self.root, guest=False, base_only=base
                )
            )

        self.assertNotEqual(key(one, False), key(two, False))
        self.assertEqual(key(one, True), key(two, True))
        (two / "rev31.gp3").write_bytes(b"different")
        self.assertNotEqual(key(one, True), key(two, True))

    def test_invalid_demo(self):
        with self.engine.open("wb") as fake:
            fake.truncate(editions.DEMO_SIZE)
        self.assertFalse(portable.installed(self.root))
        self.assertIsNone(editions.resolve(self.root))

    def test_saved_folder_first(self):
        selected = self.make(self.root / "selected")
        setting = self.root / "folder.txt"
        setting.write_text(str(selected), encoding="utf-8")
        with patch.object(portable, "SETTING", setting):
            self.assertEqual(next(portable.candidates()), selected)
