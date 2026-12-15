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
    + ["records 43"]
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
        mounts = (outs["native"] / "mounts.txt").read_text(encoding="utf8").splitlines()
        maps = (outs["native"] / "maps.txt").read_text(encoding="utf8").splitlines()
        drawn = len(list(outs["native"].glob("map-*.rgba")))
        print(
            f"{len(mounts) - 1} archives mounted in the engine's order, {mounts[-1]}, "
            f"{len(maps)} maps listed, {drawn} minimaps and {len(paths)} paths "
            "identical in WebAssembly and natively"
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
