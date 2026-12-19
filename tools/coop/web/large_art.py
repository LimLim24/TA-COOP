# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""The larger pictures of the game's menu art, packed as one game archive.

The folder large-art beside this file holds the pictures the game draws its
menus larger from (src/ui/frontend-renderer/README.md, "A larger frame"):
PNG files named by the key of the art each is of, and scale.txt, how many
times larger they are. The game reads them from bitmaps/large/ of its
files, so they are given to it as an archive of the game's own form. A
package holds that archive ready beside this file (package_room.py); from
the sources it is made each time the server starts.
"""

import os
from pathlib import Path
import re
import struct
import tempfile

FOLDER = Path(__file__).resolve().parent / "large-art"
# The archive's name among the game's files. Archives are read in the order
# of their names; no file of this one is in any other.
ARCHIVE_NAME = "TA-COOP-large-art.ufo"
INSIDE = "bitmaps/large/"
PICTURE = re.compile(r"[0-9a-f]{16}\.png")
SCALE = "scale.txt"

# Every archive ends with this text; the year's four characters are free.
TRAILER = b"Copyright 0000 Cavedog Entertainment"


def pictures(folder=None):
    """{name: path} of a folder's larger pictures and their scale.txt.

    The large-art folder when none is named. Empty without scale.txt:
    pictures of an unknown size are none.
    """
    folder = Path(FOLDER if folder is None else folder)
    if not (folder / SCALE).is_file():
        return {}
    found = {SCALE: folder / SCALE}
    for path in sorted(folder.iterdir()):
        if path.is_file() and not path.is_symlink() and PICTURE.fullmatch(path.name):
            found[path.name] = path
    return found


def archive(files):
    """The bytes of a game archive holding files, stored as they are.

    `files` is {path inside the archive: bytes}, the paths with forward
    slashes. The archive is not scrambled and its files are not packed (a
    PNG is packed already).
    """
    tree = {}
    for path in files:
        parts = path.split("/")
        if not all(parts):
            raise ValueError("A path inside an archive has an empty part.")
        folder = tree
        for part in parts[:-1]:
            folder = folder.setdefault(part, {})
            if not isinstance(folder, dict):
                raise ValueError("A file inside an archive is used as a folder.")
        folder[parts[-1]] = path

    def directory_bytes(folder):
        size = 8 + len(folder) * 9
        for name, child in folder.items():
            size += len(name.encode("latin-1")) + 1
            size += directory_bytes(child) if isinstance(child, dict) else 9
        return size

    data_at = {}
    cursor = 20 + directory_bytes(tree)
    directory_end = cursor
    for path, content in files.items():
        data_at[path] = cursor
        cursor += len(content)

    out = bytearray(struct.pack("<4sIIII", b"HAPI", 0x00010000, directory_end, 0, 20))

    def emit(folder):
        at = len(out)
        entries = at + 8
        out.extend(struct.pack("<II", len(folder), entries))
        out.extend(bytes(len(folder) * 9))
        for index, (name, child) in enumerate(folder.items()):
            entry = entries + index * 9
            struct.pack_into("<I", out, entry, len(out))
            out.extend(name.encode("latin-1") + b"\0")
            struct.pack_into("<I", out, entry + 4, len(out))
            if isinstance(child, dict):
                out[entry + 8] = 1
                emit(child)
            else:
                out.extend(struct.pack("<IIB", data_at[child], len(files[child]), 0))

    emit(tree)
    if len(out) != directory_end:
        raise ValueError("The archive's directory is not the size reckoned.")
    for content in files.values():
        out.extend(content)
    out.extend(TRAILER)
    return bytes(out)


def packed(folder=None):
    """The archive of a folder's larger pictures, or None when it has none."""
    found = pictures(folder)
    if not found:
        return None
    return archive({INSIDE + name: path.read_bytes() for name, path in found.items()})


def archive_file():
    """Path of the archive of larger pictures, or None when there are none.

    The archive beside this file where a package put one. Otherwise the
    large-art folder's pictures packed now into this computer's folder for
    passing files, over the one packed before.
    """
    shipped = FOLDER.parent / ARCHIVE_NAME
    if shipped.is_file():
        return shipped
    data = packed()
    if data is None:
        return None
    path = Path(tempfile.gettempdir()) / ARCHIVE_NAME
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as made:
            made.write(data)
        os.replace(made.name, path)
    except OSError:
        # A computer that will not keep the file plays with the menus as drawn.
        return None
    return path
