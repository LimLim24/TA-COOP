# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the offline viewer without installed game files."""

import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

import large_art
import model_viewer as viewer
from test_unit_references import triangle, portrait


class ViewerTest(unittest.TestCase):
    def test_private_build(self):
        files = {
            "units/t.fbi": b"UnitName=t;Name=</script>;",
            "objects3d/t.3do": triangle(),
            "unitpics/t.pcx": portrait(),
            "palettes/palette.pal": bytes(1024),
        }
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            game = folder / "game"
            game.mkdir()
            (game / "test.hpi").write_bytes(large_art.archive(files))
            output = folder / "viewer.html"
            viewer.build(game, output)
            html = output.read_text(encoding="utf-8")
            raw = html.split('type="application/json">')[1].split("</script>")[0]
            data, images = json.loads(raw)
            self.assertEqual(data[0]["t"][0], "</script>")
            self.assertTrue(images["t"][0])
            self.assertEqual(data[3], {})
            with self.assertRaises(FileExistsError):
                viewer.build(game, output)
            with self.assertRaises(ValueError):
                viewer.build(game, game / "out.html")
            with self.assertRaises(ValueError):
                viewer.build(game, viewer.HERE / "out.html")
            node = shutil.which("node")
            if node and int(subprocess.check_output([node, "-v"])[1:].split(b".")[0]) >= 22:
                image = folder / "test.png"
                subprocess.run(
                    [node, viewer.HERE / "export_model.cjs", output, "T", image],
                    check=True,
                )
                self.assertEqual(struct.unpack_from(">II", image.read_bytes(), 16), (512, 512))

    def test_turns(self):
        data = bytearray(256)
        struct.pack_into("<11i", data, 0, 4, 1, 4, 0, 0, 0, 44, 48, 52, 68, 180)
        struct.pack_into("<6i", data, 44, 0, 180, 183, 189, 195, 201)
        data[180:207] = b"Go\0dish1\0dish2\0dish3\0dish4\0"
        for i in range(4):
            struct.pack_into("<7i", data, 68 + 28 * i, 0x10021001, 10922,
                             0x10021001, -16384, 0x10002000, i, 0)
        self.assertEqual(viewer.hinges(data)["dish1"][1], 90)
        data[68] = 0
        self.assertEqual(viewer.hinges(data), {})
