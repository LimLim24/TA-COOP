# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Build private portrait reference sheets from an installed game."""

import argparse
import base64
from contextlib import ExitStack
import html
import json
from pathlib import Path
import re
import struct
import zlib

import game_look

BATCH = 6
FIRST = ("armsolar", "armwin", "armestor", "armmstor", "armmex", "armmakr")
EXTENSIONS = (".gp3", ".ccx", ".ufo", ".hpi")
FETCH_ERRORS = (ValueError, OSError, KeyError, IndexError, struct.error, zlib.error)


def assets(root, stack, extra_folders=()):
    """Index loose assets first, then expansion archives and the base game."""
    files = {}
    folders = {"units", "unitpics", "objects3d", *extra_folders}
    paths = sorted(root.iterdir(), key=lambda path: path.name.lower())
    for folder in paths:
        if folder.is_dir() and folder.name.lower() in folders:
            for path in folder.iterdir():
                if path.is_file():
                    files[f"{folder.name}/{path.name}".lower()] = (path, None)
    for extension in EXTENSIONS:
        for path in paths:
            if path.suffix.lower() != extension or not path.is_file():
                continue
            archive = game_look.Archive(path)
            stack.callback(archive.close)
            for name in archive.entries:
                if name.split("/")[0] in folders:
                    files.setdefault(name, (path, archive))
    return files


def read(files, name):
    path, archive = files[name]
    if archive:
        return archive.read(name)
    if path.stat().st_size > 64 * 1024 * 1024:
        raise ValueError("Oversize loose file")
    return path.read_bytes()


def faces(data):
    """Read the static 3DO hierarchy, leaving out the selection polygon."""
    pending = [(0, (0, 0, 0))]
    visited = set()
    polygons = []
    budget = 500000
    while pending:
        offset, parent = pending.pop()
        if offset in visited or offset < 0 or len(visited) >= 4096:
            raise ValueError("Invalid object hierarchy")
        visited.add(offset)
        record = struct.unpack_from("<13i", data, offset)
        version, vertices, primitives, selection = record[:4]
        points, table, sibling, child = record[9:]
        budget -= vertices + primitives
        if version != 1 or budget < 0 or min(vertices, primitives, *record[9:]) < 0:
            raise ValueError("Invalid object record")
        origin = tuple(a + b for a, b in zip(parent, record[4:7]))
        if sibling:
            pending.append((sibling, parent))
        if child:
            pending.append((child, origin))
        coords = []
        for i in range(vertices):
            point = struct.unpack_from("<3i", data, points + 12 * i)
            coords.append(tuple(a + b for a, b in zip(origin, point)))
        for i in range(primitives):
            _, count, _, indices = struct.unpack_from("<4i", data, table + 32 * i)
            budget -= count
            if count < 0 or indices < 0 or budget < 0:
                raise ValueError("Invalid polygon")
            if i != selection and count >= 3:
                ids = struct.unpack_from(f"<{count}H", data, indices)
                polygons.append([coords[j] for j in ids])
    if not polygons:
        raise ValueError("No visible geometry")
    return polygons


def view(polygons, direction):
    """Two elevated views with depth-sorted, untextured faces."""
    def rotate(x, y, z):
        if direction < 0:
            return -1.4142 * x, -1.225 * y + 0.7071 * z, 1.4142 * z + 0.816 * y
        return x - z, (x + z) * 0.5 - 1.225 * y, x + z + 0.816 * y

    projected = [[rotate(*point) for point in face] for face in polygons]
    xs, ys, _ = zip(*(p for face in projected for p in face))
    scale = 180 / max(max(xs) - min(xs), max(ys) - min(ys), 1)
    cx, cy = (max(xs) + min(xs)) / 2, (max(ys) + min(ys)) / 2
    parts = ['<svg viewBox="0 0 200 200" stroke="#293441" stroke-width=".65">']
    for face in sorted(projected, key=lambda f: sum(p[2] for p in f) / len(f)):
        points = " ".join(f"{100+(x-cx)*scale:.1f},{100+(y-cy)*scale:.1f}" for x, y, _ in face)
        parts.append(f'<polygon fill="#bdcdd9" points="{points}"/>')
    return "".join(parts) + "</svg>"


def reference(files, path):
    """Resolve names through FBI fields and record each asset's source."""
    stem = Path(path).stem
    row = {"id": stem, "definition": path, "issues": []}
    try:
        source = read(files, path).decode("latin1")
        source = re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.S)
        fields = {k.lower(): v.strip().strip('"') for k, v in
                  re.findall(r"(\w+)\s*=\s*([^;]+);", source)}
        unit = fields.get("unitname", stem).lower()
        model = fields.get("objectname", unit).lower().removesuffix(".3do")
        row.update(id=unit, name=fields.get("name", unit))
    except FETCH_ERRORS as error:
        row["issues"].append(f"definition: {error}")
        return row, ""
    picture = next((f"unitpics/{key}.pcx" for key in (unit, stem)
                    if f"unitpics/{key}.pcx" in files), f"unitpics/{unit}.pcx")
    panels = []
    for kind, name in (("portrait", picture), ("model", f"objects3d/{model}.3do")):
        row[kind] = name
        try:
            data = read(files, name)
            row[kind + "_source"] = files[name][0].name
            if kind == "portrait":
                pic = game_look.read_pcx(data)
                png = game_look.png(pic.width, pic.height, game_look._opaque(pic))
                encoded = base64.b64encode(png).decode()
                panels.append(f'<img alt="Original" src="data:image/png;base64,{encoded}">')
            else:
                geometry = faces(data)
                panels.append(view(geometry, 1) + view(geometry, -1))
        except FETCH_ERRORS as error:
            row["issues"].append(f"{kind}: {error}")
            panels.append(f"<strong>Missing {kind}</strong>")
    return row, "".join(panels)


HEADER = """<!doctype html><meta charset="utf-8"><title>Unit references</title>
<style>body{background:#151c22;color:#eee;font:16px system-ui;margin:2em auto;max-width:960px}
section{display:grid;grid-template-columns:24% 24% 26% 26%;align-items:center;border-top:1px solid #456}
img,svg{width:94%;margin:3%}img{image-rendering:pixelated}strong{color:#ffcd77}
small{display:block;color:#abc} @media print{section{break-inside:avoid}}</style>
<h1>Unit references</h1><p>Original portrait · static model from two angles · no textures or script poses</p>
"""


def build(root, output, requested=()):
    with ExitStack() as stack:
        files = assets(root, stack)
        paths = sorted(p for p in files if p.startswith("units/") and p.endswith(".fbi"))
        first = [f"units/{key}.fbi" for key in FIRST]
        paths = [p for p in first if p in paths] + [p for p in paths if p not in first]
        if requested:
            paths = [f"units/{key.lower()}.fbi" for key in requested]
        if not paths:
            raise ValueError("No unit definitions found in the game folder")
        output.mkdir(parents=True, exist_ok=False)
        rows = []
        for start in range(0, len(paths), BATCH):
            sheet = f"batch-{start // BATCH + 1:03}.html"
            page = [HEADER]
            for path in paths[start:start + BATCH]:
                row, panels = reference(files, path)
                row["sheet"] = sheet
                rows.append(row)
                label = html.escape(row["id"])
                title = html.escape(row.get("name", ""))
                status = "Check sources" if row["issues"] else "Ready for review"
                page.append(f"<section><div><b>{label}</b><br>{title}<small>{status}</small></div>{panels}</section>")
            (output / sheet).write_text("\n".join(page), encoding="utf-8")
        (output / "index.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
        return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path)
    parser.add_argument("output", type=Path, help="New private folder outside the repository")
    parser.add_argument("units", nargs="*", help="Optional FBI stems in display order")
    args = parser.parse_args()
    if args.output.resolve().is_relative_to(Path(__file__).resolve().parents[3]):
        parser.error("Choose a folder outside this checkout")
    result = build(args.game, args.output, args.units)
    print(f"{len(result)} units, {sum(bool(r['issues']) for r in result)} with missing or unreadable sources")
