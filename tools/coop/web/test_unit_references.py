# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Synthetic archives for the unit reference sheets."""

from pathlib import Path
import struct
import tempfile
import unittest

import large_art
import unit_references as refs


def triangle(child=0):
    header = struct.pack("<13i", 1, 3, 1, -1, 0, 0, 0, 0, 0, 52, 88, 0, child)
    vertices = struct.pack("<9i", 0, 0, 0, 5, 0, 0, 2, 6, 1)
    return header + vertices + struct.pack("<8i3H", 0, 3, 0, 120, 0, 0, 0, 0, 0, 1, 2)


def portrait():
    head = bytearray(128)
    head[0], head[3], head[65], head[66] = 10, 8, 1, 1
    return bytes(head) + bytes([0, 12]) + bytes(768)


class ReferenceTest(unittest.TestCase):
    def test_archive_and_batch(self):
        files = {
            "units/a.fbi": b"UnitName=Alpha; Name=<test>; ObjectName=Body.3DO;",
            "objects3d/body.3do": triangle(),
            "unitpics/alpha.pcx": portrait(),
        }
        files.update({f"units/b{i}.fbi": b"Name=Other;" for i in range(6)})
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "test.hpi").write_bytes(large_art.archive(files))
            out = root / "private"
            rows = refs.build(root, out)
            self.assertEqual(rows[0]["issues"], [])
            self.assertEqual(rows[0]["model"], "objects3d/body.3do")
            self.assertEqual(rows[-1]["sheet"], "batch-002.html")
            self.assertEqual(len(rows[-1]["issues"]), 2)
            page = (out / rows[0]["sheet"]).read_text(encoding="utf-8")
            self.assertIn("&lt;test&gt;", page)
            self.assertIn("data:image/png;base64,", page)
            self.assertEqual(page.count("<svg"), 2)
            with self.assertRaises(FileExistsError):
                refs.build(root, out)

    def test_child_and_cycle(self):
        size = len(triangle())
        data = triangle(size) + triangle()
        self.assertEqual(len(refs.faces(data)), 2)
        with self.assertRaises(ValueError):
            refs.faces(triangle(size) + triangle(size))

    def test_angles(self):
        model = refs.faces(triangle())
        self.assertNotEqual(refs.view(model, 1), refs.view(model, -1))
