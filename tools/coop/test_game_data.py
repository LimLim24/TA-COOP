# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise portable data loading without a game installation."""

from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from zipfile import ZipFile

import game_data
import portable


class PortableTest(unittest.TestCase):
    def test_both_entry_points(self):
        with TemporaryDirectory() as work:
            base = Path(work)
            root = base / "TA-COOP"
            root.mkdir()
            engine = root / "engine.exe"
            engine.touch()
            (base / "TotalA1.HPI").write_bytes(b"base")
            (base / "CCMISS.CCX").write_bytes(b"campaign")
            pack = root / game_data.NAME
            game_data.make_pack(base, pack)
            with ZipFile(pack) as z:
                self.assertEqual(sorted(z.namelist()), ["ccmiss.ccx", "totala1.hpi"])
            with patch.object(portable, "ROOT", root), patch.object(portable, "ENGINE", engine), \
                    patch.object(portable, "pick", side_effect=AssertionError("picker opened")):
                with patch.object(portable.sys, "argv", ["portable"]), \
                        patch.object(portable.subprocess, "run") as run:
                    portable.start()
                    cmd = run.call_args.args[0]
                    self.assertEqual(cmd.count("--archive"), 2)
                    self.assertNotIn("--mcp", cmd)
                    self.assertFalse(Path(cmd[-1]).exists())
                pack.rename(base / game_data.NAME)
                def host(executable, folder):
                    self.assertEqual(executable, engine)
                    self.assertEqual((folder / "ccmiss.ccx").read_bytes(), b"campaign")
                with patch.object(portable.sys, "argv", ["portable", "--host"]), \
                        patch.object(portable, "show_host", side_effect=host) as launch:
                    portable.start()
                    launch.assert_called_once()

    def test_bad_pack(self):
        for name in ("../escape.hpi", "sub/TOTALA1.hpi", "C:/drive.hpi", "CON.hpi"):
            with self.assertRaises(ValueError):
                game_data.validate([("totala1.hpi", 4, None), (name, 3, None)])
        with self.assertRaises(ValueError):
            game_data.validate([("worlds.hpi", 10, None)])


if __name__ == "__main__":
    unittest.main()
