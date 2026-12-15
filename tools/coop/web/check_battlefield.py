# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Hold the browser's battlefield reader to the same reader built for this machine.

Builds reader.wasm and the native programs, writes reader-units-fixture's
made-up archive of units and reader-battlefield-fixture's made-up archive of
battlefield data into one folder, and reads it twice: through reader.wasm
under Node with the page's own reader.js, and through reader-battlefield.
The effects catalog (weapons, units' sounds and wrecks, sound categories,
wreck features, colours), a map's features and metal, GAF sequences' frames
and sounds' samples must be the same in both, and what the made-up archive
is known to hold must be what was read. Needs Node and
`pip install ziglang==0.14.1`; no game data.

With a folder of real archives as the argument, the same comparison runs on
it in place of the made-up one, for each --map, --sheet ARCHIVE:SEQUENCE and
--sound given.
"""

import argparse
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

WEB = Path(__file__).resolve().parent
ROOT = WEB.parents[2]
BUILD = ROOT / "build-web"

FIXTURE_ITEMS = [
    "map:Field",
    "map:NoSuchMap",
    "sheet:fx:explode1",
    "sheet:fx:cannonshell",
    "sheet:FXFEAT:FxTree",
    "sheet:fxfeat:fxtreeshad",
    "sheet:fx:nosuchsequence",
    "sound:FXSELECT",
    "sound:fxok.wav",
    "sound:FXBUILD",
    "sound:nosuchsound",
]


def run(*command):
    subprocess.run([str(part) for part in command], check=True, cwd=ROOT)


def blob(path):
    """The description and bytes of a sheet or sound file, or None."""
    data = path.read_bytes()
    if data == b"error\n":
        return None
    head, payload = data.split(b"\n", 1)
    return json.loads(head), payload


def check_fixture(out):
    """Fail unless the made-up archives read as they were written."""
    effects = json.loads((out / "effects.json").read_text(encoding="utf8"))
    gun = effects["weapons"]["fxgun"]
    assert gun["rendertype"] == "4" and gun["explosionart"] == "explode1", gun
    assert gun["soundstart"] == "FXSHOT" and gun["weaponvelocity"] == "300", gun
    assert effects["weapons"]["fxlaser"]["color"] == "2", effects["weapons"]
    assert effects["units"]["armpw"] == {
        "soundcategory": "FXBOT",
        "corpse": "FXBOT_DEAD",
        "explodeas": "FXDEATH",
        "selfdestructas": "FXDEATH",
    }, effects["units"]["armpw"]
    assert effects["sounds"]["fxcom"]["select"] == ["FXSELECT", "FXOK"], effects
    assert effects["sounds"]["fxbot"]["unitcomplete"] == ["FXDONE"], effects
    # The wreck and the heap it leaves.
    assert sorted(effects["features"]) == ["fxbot_dead", "fxbot_heap"], effects
    assert effects["features"]["fxbot_dead"]["object"] == "FXBOT"
    assert len(effects["colours"]) == 256 and len(effects["palette"]) == 256
    # Without a GUI palette a colour maps to itself: reader-fixture's
    # palette has no two entries alike.
    assert effects["colours"][2] == effects["palette"][2] == [2, 253, 14]

    field = json.loads((out / "map-Field.json").read_text(encoding="utf8"))
    assert (field["width"], field["height"], field["sea"]) == (64, 64, 5), field
    assert [k["name"] for k in field["kinds"]] == [
        "FxTree",
        "FxRock",
        "FxMetal",
        "NoSuchFeature",
        "FXBOT_DEAD",
    ]
    assert field["kinds"][0]["seqnameshad"] == "fxtreeshad", field["kinds"][0]
    assert field["missing"] == ["NoSuchFeature"], field["missing"]
    # Every placement but the undefined one, row by row; the tree at
    # (10, 10) is lifted by half the mean of heights 20, 21, 21 and 22.
    assert field["features"] == [
        [0, 10, 10, 10],
        [4, 50, 10, 10],
        [0, 14, 12, 13],
        [2, 30, 20, 5],
        [1, 20, 30, 5],
        [0, 40, 50, 5],
    ], field["features"]
    metal = field["metal"]
    assert len(metal) == 64 * 64 * 2
    painted = {i // 2 for i in range(0, len(metal), 2) if metal[i : i + 2] != "--"}
    # Only the metal patch paints: 200 over its 2 x 2 plots.
    assert painted == {20 * 64 + 30, 20 * 64 + 31, 21 * 64 + 30, 21 * 64 + 31}
    assert metal[(20 * 64 + 30) * 2 :][:2] == "c8"
    missing = json.loads((out / "map-NoSuchMap.json").read_text(encoding="utf8"))
    assert missing["features"] == [] and missing["width"] == 0

    head, pixels = blob(out / "sheet-fx-explode1.bin")
    assert head == {
        "width": 40,
        "height": 200,
        "originX": 20,
        "originY": 20,
        "frames": 5,
        "duration": [2, 2, 2, 2, 2],
    }, head
    assert len(pixels) == 40 * 200 * 4
    # The last frame's centre is its disc's colour, 216, in the palette.
    centre = ((4 * 40 + 20) * 40 + 20) * 4
    assert pixels[centre : centre + 4] == bytes([216, 39, 232, 255])
    assert pixels[3] == 0  # a corner stays clear
    head, _ = blob(out / "sheet-FXFEAT-FxTree.bin")
    assert head["frames"] == 2 and head["duration"] == [6, 6], head
    assert blob(out / "sheet-fx-nosuchsequence.bin") is None

    head, samples = blob(out / "sound-FXSELECT.bin")
    assert head == {"rate": 11025, "bits": 8, "channels": 1} and len(samples) == 1100
    head, samples = blob(out / "sound-fxok_wav.bin")
    assert head["bits"] == 16 and len(samples) == 2200, head
    # A headerless file is 11025 Hz, 8-bit and mono, all of it samples.
    head, samples = blob(out / "sound-FXBUILD.bin")
    assert head == {"rate": 11025, "bits": 8, "channels": 1} and len(samples) == 900
    assert blob(out / "sound-nosuchsound.bin") is None


def same(a, b):
    if a.suffix == ".json":
        return json.loads(a.read_text(encoding="utf8")) == json.loads(
            b.read_text(encoding="utf8")
        )
    first, second = blob(a), blob(b)
    if first is None or second is None:
        return first is None and second is None
    return first[0] == second[0] and first[1] == second[1]


def check(folder, items, build):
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
            run(BUILD / "reader-battlefield-fixture", folder)
            items = FIXTURE_ITEMS
        wasm, native = scratch / "wasm", scratch / "native"
        run(
            "node",
            WEB / "check_battlefield.cjs",
            BUILD / "reader.wasm",
            folder,
            wasm,
            *items,
        )
        run(BUILD / "reader-battlefield", folder, native, *items)
        names = sorted(p.name for p in native.iterdir())
        assert names == sorted(p.name for p in wasm.iterdir()), names
        for name in names:
            assert same(native / name, wasm / name), name
        if made_up:
            check_fixture(native)
        effects = json.loads((native / "effects.json").read_text(encoding="utf8"))
        maps = [
            json.loads(p.read_text(encoding="utf8"))
            for p in sorted(native.glob("map-*.json"))
        ]
        print(
            f"{len(effects['weapons'])} weapons, {len(effects['units'])} units, "
            f"{len(effects['sounds'])} sound categories, "
            f"{len(effects['features'])} wreck features, "
            f"{sum(len(m['features']) for m in maps)} placed features on {len(maps)} maps "
            f"and {len(items) - len(maps)} sequences and sounds identical in WebAssembly "
            "and natively"
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument(
        "folder", type=Path, nargs="?", help="real archives in place of the made-up one"
    )
    parser.add_argument("--map", action="append", default=[], help="a map to compare")
    parser.add_argument(
        "--sheet", action="append", default=[], help="a GAF sequence, ARCHIVE:SEQUENCE"
    )
    parser.add_argument(
        "--sound", action="append", default=[], help="a sound to compare"
    )
    parser.add_argument(
        "--no-build", action="store_true", help="use what build.sh --native last built"
    )
    opts = parser.parse_args()
    check(
        opts.folder,
        [f"map:{m}" for m in opts.map]
        + [f"sheet:{s}" for s in opts.sheet]
        + [f"sound:{s}" for s in opts.sound],
        not opts.no_build,
    )
