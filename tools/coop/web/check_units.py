# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Hold the browser's units reader to the same reader built for this machine.

Builds reader.wasm and the native programs, writes a made-up archive of units
with reader-units-fixture, and reads it twice: through reader.wasm under Node
with the page's own reader.js, and through reader-units. The unit catalog
(sides, units, weapons and build menus), the build pictures, the models drawn
in sixteen headings and the pointer pictures must be the same in both, and
what the made-up archive is known to hold must be what was read. Needs Node
and `pip install ziglang==0.14.1`; no game data.

With a folder of real archives as the argument, the same comparison runs on
it in place of the made-up one, for each model given with --unit.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

WEB = Path(__file__).resolve().parent
ROOT = WEB.parents[2]
BUILD = ROOT / "build-web"

FIXTURE_UNITS = ["FXBOT", "FXBOX:3", "ARMCOM", "CORLAB"]
FIXTURE_MENUS = {
    "armcom": [["armsolar", "armmex", "armlab", "armllt"], ["armrad"]],
    "armlab": [["armpw", "armck"]],
    "armck": [["armsolar", "armmex", "armllt"]],
    "corcom": [["corsolar", "cormex", "corlab", "corllt"]],
    "corlab": [["corak", "corck"]],
    "corck": [["corsolar", "cormex", "corllt"]],
}


def run(*command):
    subprocess.run([str(part) for part in command], check=True, cwd=ROOT)


def image(path):
    """The width, height, anchor and pixels of an image file, or None."""
    data = path.read_bytes()
    if data == b"error\n":
        return None
    head, pixels = data.split(b"\n", 1)
    width, height, x, y = map(int, head.split())
    assert len(pixels) == width * height * 4, path
    return width, height, x, y, pixels


def check_fixture(out):
    """Fail unless the made-up archive read as it was written."""
    catalog = json.loads((out / "catalog.json").read_text(encoding="utf8"))
    assert catalog["sides"] == [
        {"name": "ARM", "prefix": "ARM", "commander": "armcom"},
        {"name": "CORE", "prefix": "COR", "commander": "corcom"},
    ], catalog["sides"]
    assert len(catalog["units"]) == 16, sorted(catalog["units"])
    assert catalog["menus"] == FIXTURE_MENUS, catalog["menus"]
    com = catalog["units"]["armcom"]
    assert com["commander"] == "1" and com["weapon1"] == "FXLASER", com
    assert catalog["weapons"]["fxlaser"] == {
        "name": "Fixture laser",
        "range": "250",
        "reloadtime": "1",
        "areaofeffect": "8",
        "damage": "50",
    }, catalog["weapons"]
    # A 96-square picture through its own colour map; its diagonal is 255.
    width, height, _, _, pixels = image(out / "picture-ARMCOM.rgba")
    assert (width, height) == (96, 96)
    assert pixels[4:8] == bytes([60, 195, 164, 255]), pixels[4:8]
    assert pixels[97 * 4 : 97 * 4 + 4] == bytes([255, 0, 249, 255])
    assert image(out / "picture-CORLAB.rgba") is not None
    # The walker's body is 16 pixels across, twice that in samples; its
    # muzzle flash, 12 pixels ahead, is left out.
    width, height, x, y, pixels = image(out / "model-FXBOT-0.rgba")
    assert height == 16 * (height // 16) and width >= 32, (width, height)
    frame = height // 16
    below = [
        row
        for row in range(frame)
        if any(pixels[(row * width + col) * 4 + 3] for col in range(width))
    ]
    assert below and below[-1] < y + 8 * 2 + 2, (below[-1], y)
    # The box's roof is the team texture's fourth frame: colours 215 and 235.
    width, height, x, y, pixels = image(out / "model-FXBOX-3.rgba")
    centre = ((y - 10) * width + x) * 4
    assert pixels[centre + 3] == 255
    assert pixels[centre] in range(140, 236), pixels[centre : centre + 4]
    assert image(out / "model-ARMCOM-0.rgba") is None
    width, height, x, y, _ = image(out / "pointer-cursormove.rgba")
    assert (width, height, x, y) == (12, 12, 6, 6)


def check(folder, units, build, all_units=False):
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
            run(BUILD / "reader-units-fixture", folder)
            units = FIXTURE_UNITS
        if all_units:
            listing = scratch / "listing"
            run(BUILD / "reader-units", folder, listing)
            records = json.loads((listing / "catalog.json").read_text(encoding="utf8"))
            units = sorted(records["units"])
            if not units or any(not re.fullmatch(r"[a-zA-Z0-9_. -]+", unit) for unit in units):
                raise ValueError("Missing roster or unsafe unit name")
        wasm, native = scratch / "wasm", scratch / "native"
        run(
            "node", WEB / "check_units.cjs", BUILD / "reader.wasm", folder, wasm, *units
        )
        run(BUILD / "reader-units", folder, native, *units)
        names = sorted(p.name for p in native.iterdir())
        assert names == sorted(p.name for p in wasm.iterdir()), names
        for name in names:
            if name == "catalog.json":
                same = json.loads((native / name).read_text(encoding="utf8")) == (
                    json.loads((wasm / name).read_text(encoding="utf8"))
                )
            else:
                same = (native / name).read_bytes() == (wasm / name).read_bytes()
            assert same, name
        if made_up:
            check_fixture(native)
        catalog = json.loads((native / "catalog.json").read_text(encoding="utf8"))
        if all_units:
            missing = []
            for path in wasm.glob("*.rgba"):
                if path.name.startswith("pointer-"):
                    continue
                with path.open("rb") as stream:
                    if stream.read(6) == b"error\n":
                        missing.append(path.name)
            if missing:
                raise ValueError("Missing artwork " + ", ".join(sorted(missing)))
        print(
            f"{len(catalog['units'])} units, {len(catalog['weapons'])} weapons, "
            f"{len(catalog['menus'])} build menus and {len(units)} pictures and models "
            "identical in WebAssembly and natively"
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument(
        "folder", type=Path, nargs="?", help="real archives in place of the made-up one"
    )
    parser.add_argument(
        "--unit",
        action="append",
        default=[],
        help="a model to compare, OBJECT or OBJECT:TEAM; its build picture too",
    )
    parser.add_argument(
        "--no-build", action="store_true", help="use what build.sh --native last built"
    )
    parser.add_argument(
        "--all-units", action="store_true", help="Compare the whole archive roster"
    )
    opts = parser.parse_args()
    check(opts.folder, opts.unit, not opts.no_build, opts.all_units)
