# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Run check_fx.cjs: the battlefield's effects from either simulation."""

from pathlib import Path
import shutil
import subprocess
import unittest


class BattlefieldEffectsTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("node"), "Node is not installed")
    def test_effects_js(self):
        subprocess.run(
            ["node", str(Path(__file__).with_name("check_fx.cjs"))],
            check=True,
            timeout=300,
        )


if __name__ == "__main__":
    unittest.main()
