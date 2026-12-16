# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Hold the browser's archive reader to the engine, without a browser or game data.

Builds reader.wasm and three native programs, writes a folder of made-up
archives, and reads it three ways: through reader.wasm under Node with the
page's own reader.js, through the same reader compiled for this machine, and
through the engine's AssetStore. The mounted archives and every file read
must be the same bytes in all three, and what the made-up folder is known to
hold must be what was read. Needs Node and `pip install ziglang==0.14.1`.

With a folder of real archives as the argument, the same comparison runs on
it in place of the made-up one, reading each path given with --path.
"""

import argparse
import filecmp
import os
import subprocess
import sys
import tempfile
from pathlib import Path

WEB = Path(__file__).resolve().parent
ROOT = WEB.parents[2]
BUILD = ROOT / "build-web"

FIXTURE_PATHS = [
    "maps/Shared.ota",
    "MAPS\\second.OTA",
    "palettes/palette.pal",
    "data/stored.bin",
    "data/lz77.bin",
    "data/zlib.bin",
    "order/winner.txt",
    "order/zz-plain-09.txt",
    "order/zz-plain-10.txt",
    "nothing/here",
]
FIXTURE_MOUNTS = (
    ["rev31.gp3", "alpha.ccx", "Beta.UFO", "totala1.hpi"]
    + [f"zz-plain-{n:02}.hpi" for n in range(1, 12)]
    + ["records 51"]
)
FIXTURE_MAPS = {
    "Base": "Base, from totala1.hpi",
    "Broken": "error: the map's description does not parse",
    "NoMapFile": "error: the map has no map file",
    "NoMinimap": "error: the map file stores no minimap",
    "Second": "Second, from alpha.ccx",
    "Shared": "Shared, from the revision archive",
    "Third": "Third, from Beta.UFO",
}


def run(*command):
    subprocess.run([str(part) for part in command], check=True, cwd=ROOT)


def same_files(left, right, whole=True):
    """Fail unless every file of the left folder holds the same bytes in the right one.

    With `whole`, the right folder must hold no other file.
    """
    names = sorted(p.name for p in left.iterdir())
    assert names, "nothing was written"
    if whole:
        assert names == sorted(p.name for p in right.iterdir()), (left, right)
    _, mismatch, errors = filecmp.cmpfiles(left, right, names, shallow=False)
    assert not mismatch and not errors, (left, right, mismatch, errors)


def check_fixture(native):
    """Fail unless the made-up folder read as it was written."""
    lines = lambda name: (native / name).read_text(encoding="utf8").splitlines()
    assert lines("mounts.txt") == FIXTURE_MOUNTS, lines("mounts.txt")
    maps = [name[:-4] for name in lines("maps.txt")]
    assert maps == sorted(FIXTURE_MAPS), maps
    for i, name in enumerate(maps):
        told = lines(f"map-{i}.txt")
        assert told[:2] == [name, FIXTURE_MAPS[name]], told
        drawn = (native / f"map-{i}.rgba").exists()
        assert drawn != told[1].startswith("error"), told
        if drawn:
            assert told[-1] == "minimap 13x7", told
            indices = (native / f"map-{i}.idx").read_bytes()
            rgba = (native / f"map-{i}.rgba").read_bytes()
            assert len(indices) == 13 * 7 and len(rgba) == 13 * 7 * 4
            # The fixture's palette: red is the index, green its complement.
            for at, index in enumerate(indices):
                assert rgba[at * 4 : at * 4 + 4] == bytes(
                    [index, 255 - index, index * 7 % 256, 255]
                )
    outcomes = dict(line.split(": ") for line in lines("outcomes.txt"))
    assert (
        outcomes["aaa-broken.hpi"] == "rejected"
        and outcomes["notes.txt"] == "not named"
    )
    # Ten plain archives mount under the limit; the game's last scan of the
    # folder then mounts the two it left out.
    assert all(outcomes[f"zz-plain-{n:02}.hpi"] == "mounted" for n in range(1, 12))
    read = lambda i: (native / f"file-{i}.bin").read_bytes()
    assert b"Shared, from the revision archive" in read(0)
    assert b"Second, from alpha.ccx" in read(1)
    assert len(read(2)) == 1024
    assert [len(read(i)) for i in (3, 4, 5)] == [70000, 200000, 300000]
    assert read(6) == read(7)[:9] + b"01" and read(7) == b"zz-plain-09"
    assert read(8) == b"zz-plain-10" and (native / "file-9.missing").exists()


MENU_PROBLEMS = [
    "problem\tguis/mainmenu.gui\tabsent",
    "problem\tgamedata/allsound.tdf\tabsent",
    "problem\tbitmaps/frontendx.pcx\tabsent",
]


def pixel(art, line, x, y):
    """The RGBA bytes of one pixel of a described picture."""
    left, top, width, height, offset = map(int, line.split("\t")[-5:])
    at = offset + (y * width + x) * 4
    return tuple(art[at : at + 4])


def check_menu(native, with_art):
    """Fail unless the made-up menu art read as the fixture drew it."""
    lines = (native / "menu.txt").read_text(encoding="utf8").splitlines()
    art = (native / "menu.rgba").read_bytes()
    if not with_art:
        assert lines == MENU_PROBLEMS and not art, lines
        return
    find = lambda start: next(line for line in lines if line.startswith(start))
    # The layout is the one beside FrontendX, not alpha.ccx's overlay.
    buttons = [line.split("\t")[1:7] for line in lines if line.startswith("button\t")]
    assert [b[0] for b in buttons] == ["SINGLE", "MULTI", "INTRO", "EXIT", "Credits"]
    # Fitted to the shared group nearest their 100x30, or to their own frames.
    assert buttons[0] == ["SINGLE", "96", "372", "110", "28", "83"], buttons[0]
    assert buttons[3][3:5] == ["110", "28"], buttons[3]
    # The fixture's FrontendX palette: index i is (i/4, i/2, i).
    assert pixel(art, find("background"), 0, 0) == (50, 100, 200, 255)
    assert pixel(art, find("background"), 1, 1) == (4, 8, 16, 255)
    assert pixel(art, find("resting\tSINGLE"), 50, 14) == (30, 60, 120, 255)
    assert pixel(art, find("pressed\tSINGLE"), 50, 14) == (10, 20, 40, 255)
    assert pixel(art, find("resting\tSINGLE"), 0, 0) == (0, 0, 0, 0)
    assert pixel(art, find("resting\tEXIT"), 50, 14) == (45, 90, 180, 255)
    assert find("font") == "font\t11"
    assert pixel(art, find("glyph\t65\t"), 0, 0) == (255, 230, 90, 255)
    assert find("sound") == "sound\tclick\tsounds/fixclick.wav"
    assert "problem\tsounds/fixback.wav\tabsent" in lines
    assert not any(line.startswith("sound\tback") for line in lines)


def check(folder, paths, build):
    if build:
        subprocess.run(
            ["bash", str(WEB / "build.sh"), "--native"],
            check=True,
            cwd=ROOT,
            env={**os.environ, "PYTHON": sys.executable},
        )
    with tempfile.TemporaryDirectory() as scratch:
        scratch = Path(scratch)
        made_up = folder is None
        if made_up:
            folder = scratch / "archives"
            run(BUILD / "reader-fixture", folder)
            paths = FIXTURE_PATHS
        outs = {name: scratch / name for name in ("wasm", "native", "engine")}
        run(
            "node",
            WEB / "check_reader.cjs",
            BUILD / "reader.wasm",
            folder,
            outs["wasm"],
            *paths,
        )
        run(BUILD / "reader-native", folder, outs["native"], *paths)
        run(BUILD / "reader-engine", folder, outs["engine"], *paths)
        same_files(outs["native"], outs["wasm"])
        # The engine's program writes the mounts and the paths, not the maps.
        same_files(outs["engine"], outs["native"], whole=False)
        if made_up:
            check_fixture(outs["native"])
            check_menu(outs["native"], True)
            # The same comparison over archives that hold no menu art.
            bare = scratch / "bare"
            run(BUILD / "reader-fixture", bare, "--no-menu-art")
            for name in ("bare-wasm", "bare-native"):
                program = (
                    ["node", WEB / "check_reader.cjs", BUILD / "reader.wasm"]
                    if name == "bare-wasm"
                    else [BUILD / "reader-native"]
                )
                run(*program, bare, scratch / name)
            same_files(scratch / "bare-native", scratch / "bare-wasm")
            check_menu(scratch / "bare-native", False)
        mounts = (outs["native"] / "mounts.txt").read_text(encoding="utf8").splitlines()
        maps = (outs["native"] / "maps.txt").read_text(encoding="utf8").splitlines()
        drawn = len(list(outs["native"].glob("map-*.rgba")))
        menu = (outs["native"] / "menu.txt").read_text(encoding="utf8").splitlines()
        menu_buttons = sum(line.startswith("button\t") for line in menu)
        menu_problems = sum(line.startswith("problem\t") for line in menu)
        print(
            f"{len(mounts) - 1} archives mounted in the engine's order, {mounts[-1]}, "
            f"{len(maps)} maps listed, {drawn} minimaps, the main menu's art "
            f"({menu_buttons} buttons, {menu_problems} files absent or undecodable) "
            f"and {len(paths)} paths identical in WebAssembly and natively"
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument(
        "folder",
        type=Path,
        nargs="?",
        help="real archives in place of the made-up ones",
    )
    parser.add_argument(
        "--path", action="append", default=[], help="a path in the archives to compare"
    )
    parser.add_argument(
        "--no-build", action="store_true", help="use what build.sh --native last built"
    )
    opts = parser.parse_args()
    if sys.version_info < (3, 10):
        parser.error("Python 3.10 or later is required")
    check(opts.folder, opts.path, not opts.no_build)
