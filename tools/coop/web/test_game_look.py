# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""The window's game look (game_look.py), over archives made here: no game art."""

from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parent))
import game_look

WALL = 7  # the palette entry the made pictures are filled with
INK = 9  # the palette entry the made lettering is drawn in


def scrambled(data, key):
    """An archive's bytes as a keyed archive stores them past its header."""
    byte = ~((key * 4) | (key >> 6)) & 0xFF
    out = bytearray(data)
    for at in range(20, len(out)):
        out[at] ^= 0xFF ^ ((at ^ byte) & 0xFF)
    return bytes(out)


def packed(body):
    """One file's data as the archive stores it packed: a zlib chunk, mixed by position."""
    chunk = bytearray(zlib.compress(body))
    for at in range(len(chunk)):
        chunk[at] = ((chunk[at] ^ at) + at) & 0xFF
    head = struct.pack("<4sBBBIII", b"SQSH", 2, 2, 1, len(chunk), len(body), 0)
    return struct.pack("<I", len(head) + len(chunk)) + head + bytes(chunk)


def make_archive(files, key=0, pack=()):
    """An archive of `files` (path -> bytes), keyed when `key` is not zero."""
    out = bytearray(20)

    def add(data):
        out.extend(data)
        return len(out) - len(data)

    tree = {}
    for path, body in files.items():
        folder = tree
        *folders, name = path.split("/")
        for part in folders:
            folder = folder.setdefault(part, {})
        folder[name] = (path, body)

    def directory(folder):
        rows = []
        for name, item in folder.items():
            name_at = add(name.upper().encode() + b"\0")
            if isinstance(item, dict):
                rows.append((name_at, directory(item), 1))
            else:
                path, body = item
                stored = packed(body) if path in pack else body
                data_at = add(stored)
                rows.append(
                    (
                        name_at,
                        add(struct.pack("<IIB", data_at, len(body), path in pack)),
                        0,
                    )
                )
        table = add(b"".join(struct.pack("<IIB", *row) for row in rows))
        return add(struct.pack("<II", len(rows), table))

    start = directory(tree)
    out[:20] = struct.pack("<4sIIII", b"HAPI", 0x00010000, len(out), key, start)
    return scrambled(out, key) if key else bytes(out)


def make_pcx(width, height, fill):
    head = bytearray(128)
    head[0:4] = bytes((10, 5, 1, 8))
    struct.pack_into("<4H", head, 4, 0, 0, width - 1, height - 1)
    head[65] = 1
    struct.pack_into("<H", head, 66, width)
    row = b"".join(
        bytes((0xC0 | min(63, width - at), fill)) for at in range(0, width, 63)
    )
    colours = b"".join(bytes((n, n, n)) for n in range(256))
    return bytes(head) + row * height + b"\x0c" + colours


def make_gaf(sequences):
    """A GAF file of `sequences`: name -> frames of (width, height, pixels)."""
    out = bytearray(12 + 4 * len(sequences))
    struct.pack_into("<III", out, 0, 0x00010100, len(sequences), 0)
    for number, (name, frames) in enumerate(sequences.items()):
        frame_ats = []
        for width, height, pixels in frames:
            pixels_at = len(out)
            out.extend(pixels)
            frame_ats.append(len(out))
            out.extend(
                struct.pack(
                    "<HHhhBBHIII", width, height, 0, height, 0, 0, 0, 0, pixels_at, 0
                )
            )
        struct.pack_into("<I", out, 12 + 4 * number, len(out))
        out.extend(struct.pack("<HHI32s", len(frames), 1, 0, name.encode()))
        for at in frame_ats:
            out.extend(struct.pack("<II", at, 0))
    return bytes(out)


def game_files():
    """The six files the look is drawn from, in plain colours."""
    button = (120, 20, bytes([WALL]) * 2400)
    narrow = (96, 20, bytes([WALL]) * 1920)
    glyph = (6, 10, bytes([INK]) * 60)
    font = make_gaf({"menu font": [glyph] * 256})
    return {
        game_look.BACKGROUND: make_pcx(640, 480, WALL),
        game_look.TITLE: make_pcx(640, 480, WALL),
        game_look.GADGETS: make_gaf(
            {"BUTTONS0": [button] * 12 + [narrow] * 4, "stagebuttn1": [button] * 5}
        ),
        game_look.LETTERING: font,
        game_look.SMALL_LETTERING: font,
        game_look.COLOURS: b"".join(bytes((n, n, n, 0)) for n in range(256)),
    }


class Archives(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)

    def read(self, data, name):
        path = self.folder / "made.hpi"
        path.write_bytes(data)
        archive = game_look.Archive(path)
        self.addCleanup(archive.close)
        return archive.read(name)

    def test_a_file_is_read_by_its_lower_case_path(self):
        data = make_archive({"bitmaps/one.pcx": b"first", "two.txt": b"second"})
        self.assertEqual(self.read(data, "bitmaps/one.pcx"), b"first")
        self.assertEqual(self.read(data, "two.txt"), b"second")

    def test_a_keyed_archive_and_a_packed_file_read_the_same(self):
        body = bytes(range(256)) * 40
        data = make_archive({"anims/art.gaf": body}, key=0x7D, pack={"anims/art.gaf"})
        self.assertEqual(self.read(data, "anims/art.gaf"), body)

    def test_a_file_that_is_no_archive_is_refused(self):
        path = self.folder / "totala1.hpi"
        path.write_bytes(b"HAPI fixture")
        with self.assertRaises(ValueError):
            game_look.Archive(path)


class Looks(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)

    def test_a_folder_with_the_menu_art_draws_the_window(self):
        (self.folder / "TOTALA1.HPI").write_bytes(make_archive(game_files(), key=0x31))
        look = game_look.load(self.folder)
        self.assertIsNotNone(look)
        picture = look.picture(
            [
                ("Game Folder", "C:/Games/Total Annihilation", True),
                ("Link To Play", "", False),
                ("Password", "", False),
            ],
            [("START SERVER", "red"), ("CHOOSE FOLDER", "raised")],
            "A note under the boxes.",
            "v1.2.3    Server stopped",
        )
        self.assertEqual(
            (picture.width, picture.height), (game_look.WIDTH, game_look.HEIGHT)
        )
        self.assertTrue(
            picture.ppm().startswith(
                b"P6 %d %d 255\n" % (game_look.WIDTH, game_look.HEIGHT)
            )
        )
        # The label is written in the lettering's colour, left of the first box.
        left, top, _, _ = game_look.BOXES[0]
        row = picture.row(top + 12, 0, left)
        self.assertIn(
            bytes((INK, INK, INK)),
            [bytes(row[at : at + 3]) for at in range(0, len(row), 3)],
        )

    def test_the_art_may_be_spread_over_the_folders_archives(self):
        files = game_files()
        font = {
            name: files.pop(name)
            for name in (game_look.LETTERING, game_look.SMALL_LETTERING)
        }
        (self.folder / "totala1.hpi").write_bytes(make_archive(files))
        (self.folder / "totala2.hpi").write_bytes(make_archive(font))
        self.assertIsNotNone(game_look.load(self.folder))

    def test_a_folder_without_the_art_has_no_look(self):
        self.assertIsNone(game_look.load(self.folder))
        (self.folder / "totala1.hpi").write_bytes(b"HAPI fixture")
        self.assertIsNone(game_look.load(self.folder))
        files = game_files()
        del files[game_look.TITLE]
        (self.folder / "totala1.hpi").write_bytes(make_archive(files))
        self.assertIsNone(game_look.load(self.folder))

    def test_the_browsers_page_is_given_its_art_as_pictures(self):
        import json

        (self.folder / "totala1.hpi").write_bytes(make_archive(game_files()))
        art = game_look.page_art(self.folder)
        self.assertEqual(
            sorted(art),
            [
                "big.png",
                "buttons.png",
                "look.json",
                "menu.png",
                "slot.png",
                "small.png",
            ],
        )
        for name, body in art.items():
            if name.endswith(".png"):
                self.assertEqual(body[:8], b"\x89PNG\r\n\x1a\n", name)
        # A PNG's size is the two numbers after its first chunk's name.
        self.assertEqual(struct.unpack(">II", art["menu.png"][16:24]), (640, 480))
        self.assertEqual(struct.unpack(">II", art["buttons.png"][16:24]), (96, 60))
        places = json.loads(art["look.json"])
        self.assertEqual((places["width"], places["height"]), (640, 480))
        self.assertEqual(len(places["slots"]), 4)
        # Each character is found in its font's sheet by its code.
        left, width, height, _, _ = places["fonts"]["big"]["glyphs"][str(ord("A"))]
        self.assertEqual((width, height), (6, 10))
        self.assertEqual(left, (ord("A") - 32) * 6)

    def test_a_folder_without_the_art_gives_the_page_none(self):
        self.assertIsNone(game_look.page_art(self.folder))
        files = game_files()
        del files[game_look.GADGETS]
        (self.folder / "totala1.hpi").write_bytes(make_archive(files))
        self.assertIsNone(game_look.page_art(self.folder))

    def test_a_long_value_is_shortened_to_its_box(self):
        (self.folder / "totala1.hpi").write_bytes(make_archive(game_files()))
        font = game_look.load(self.folder).lettering
        short = font.fitted(
            "C:/a/very/long/way/down/to/Total Annihilation", 160, keep_end=True
        )
        self.assertTrue(short.startswith("...") and short.endswith("Annihilation"))
        self.assertLessEqual(font.width(short), 160)
        self.assertEqual(
            len(font.wrapped("one two three four five six seven", 60, 2)), 2
        )


if __name__ == "__main__":
    unittest.main()
