# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Build an offline model viewer outside the checkout from local game archives."""

import argparse
import base64
from contextlib import ExitStack
import json
from pathlib import Path
import struct

import game_look
import unit_references as refs

HERE = Path(__file__).resolve().parent
EXTRA = ("textures", "palettes", "scripts", "anims")


def encoded(data):
    return base64.b64encode(data).decode("ascii")


def name(data, offset):
    if not offset:
        return ""
    if not 0 < offset < len(data):
        raise ValueError("Invalid name offset")
    return data[offset:data.index(b"\0", offset)].decode("latin1").lower()


def pieces(data, needed):
    """Preserve the pivots and parent indexes of a validated 3DO hierarchy."""
    result = []
    pending = [(0, -1)]
    while pending:
        offset, parent = pending.pop()
        record = struct.unpack_from("<13i", data, offset)
        _, count, faces, selection = record[:4]
        vertices, table, sibling, child = record[9:]
        points = [struct.unpack_from("<3i", data, vertices + 12 * i) for i in range(count)]
        polygons = []
        for i in range(faces):
            colour, size, _, indices, texture = struct.unpack_from("<5i", data, table + 32 * i)
            if i == selection or size < 3:
                continue
            material = name(data, texture)
            if material:
                needed.add(material)
            ids = struct.unpack_from(f"<{size}H", data, indices)
            polygons.append([material or colour % 256, *ids])
        if sibling:
            pending.append((sibling, parent))
        if child:
            pending.append((child, len(result)))
        result.append([name(data, record[7]), parent, record[4:7], points, polygons])
    return result


def hinges(data):
    """Read the four literal turns at the start of the solar collector's Go routine."""
    header = struct.unpack_from("<11i", data)
    word = struct.Struct("<I").unpack_from
    for i in range(min(header[1], 4096)):
        if name(data, word(data, header[7] + 4 * i)[0]) == "go":
            start = header[9] + 4 * word(data, header[6] + 4 * i)[0]
            break
    else:
        return {}
    turns = {}
    for i in range(4):
        push, speed, again, angle, turn, piece, axis = struct.unpack_from(
            "<7i", data, start + 28 * i
        )
        if (push, again, turn) != (0x10021001, 0x10021001, 0x10002000):
            return {}
        if axis not in (0, 1, 2) or not 0 <= piece < header[2] or speed <= 0:
            return {}
        key = name(data, word(data, header[8] + 4 * piece)[0])
        turns[key] = [axis, -angle * 360 / 65536, speed * 360 / 65536]
    return turns if set(turns) == {"dish1", "dish2", "dish3", "dish4"} else {}


def textures(files, needed):
    result = {}
    for path in sorted(files):
        if path.startswith("textures/") and path.endswith(".gaf"):
            for key, frames in game_look.read_gaf(refs.read(files, path)).items():
                if key in needed and frames:
                    width, height, _, _, _, pixels = frames[0]
                    if width * height and len(pixels) == width * height:
                        result[key] = [width, height, encoded(pixels)]
    return result


def pictures(files, row, buttons, palette):
    """Prefer a commander button when present. Otherwise show the PCX portrait."""
    frames = buttons.get(row["id"])
    if frames:
        width, height, _, _, clear, indexes = frames[0]
        if width * height and len(indexes) == width * height:
            pixels = b"".join(palette[i] + bytes([0 if i == clear else 255]) for i in indexes)
            key = game_look.art_key(2, width, height, pixels)
            replacement = HERE / "large-art" / key
            return [
                encoded(game_look.png(width, height, pixels)),
                encoded(replacement.read_bytes()) if replacement.is_file() else None,
                "build menu",
            ]
    if "portrait_source" in row and not any(s.startswith("portrait:") for s in row["issues"]):
        picture = game_look.read_pcx(refs.read(files, row["portrait"]))
        png = game_look.png(picture.width, picture.height, game_look._opaque(picture))
        return [encoded(png), None, "unit portrait"]
    return [None, None, ""]


def collect(files):
    palette = game_look._colours(refs.read(files, "palettes/palette.pal"))
    page = "anims/armcom1.gaf"
    buttons = game_look.read_gaf(refs.read(files, page)) if page in files else {}
    units, images, needed = {}, {}, set()
    definitions = sorted(p for p in files if p.startswith("units/") and p.endswith(".fbi"))
    for path in definitions:
        row, _ = refs.reference(files, path)
        if "model_source" not in row or any(s.startswith("model:") for s in row["issues"]):
            print("Skipping", path, row["issues"])
            continue
        unit = row["id"]
        model = pieces(refs.read(files, row["model"]), needed)
        units[unit] = [row["name"], model]
        images[unit] = pictures(files, row, buttons, palette)
    if not units:
        raise ValueError("No usable models")
    turns = {}
    try:
        turns = hinges(refs.read(files, "scripts/armsolar.cob"))
    except refs.FETCH_ERRORS:
        pass
    if "armsolar" in units and not turns:
        print("No recognised opening sequence. Showing static solar geometry.")
    materials = textures(files, needed)
    if needed - materials.keys():
        print("Missing textures:", sorted(needed - materials.keys()))
    return [[units, materials, [list(c) for c in palette], turns], images]


def build(root, output):
    checkout = HERE.parents[2]
    if output.resolve().is_relative_to(checkout) or output.resolve().is_relative_to(root.resolve()):
        raise ValueError("Choose a new output file outside the checkout and game folder")
    with ExitStack() as stack:
        data = collect(refs.assets(root, stack, EXTRA))
    payload = json.dumps(data, ensure_ascii=True, separators=(",", ":")).replace("<", "\\u003c")
    template = (HERE / "model_viewer.html").read_text(encoding="utf-8")
    renderer = (HERE / "model_renderer.js").read_text(encoding="utf-8")
    document = template.replace("/* RENDERER */", renderer).replace("MODEL_DATA", payload)
    with output.open("x", encoding="utf-8") as stream:
        stream.write(document)
    print(len(data[0][0]), "models,", len(data[0][1]), "textures in", output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build(args.game, args.output)
