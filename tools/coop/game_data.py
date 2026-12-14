# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Keep original game data separate from the downloadable engine."""

from pathlib import Path, PureWindowsPath
import shutil
from tempfile import TemporaryDirectory
from zipfile import ZipFile

NAME = "TA-Data.zip"
EXTENSIONS = {".hpi", ".ccx", ".ufo", ".gp3"}
MAX_BYTES = 8 * 1024**3


def find_pack(root):
    return next((p / NAME for p in (root, root / "Game Data", root.parent)
                 if (p / NAME).is_file()), None)


def validate(entries):
    files = {}
    size = 0
    for path, length, source in entries:
        name = PureWindowsPath(path)
        if name.suffix.lower() not in EXTENSIONS or "__MACOSX" in name.parts:
            continue
        if (name.drive or name.root or ".." in name.parts or ":" in path
                or name.is_reserved() or any(c in name.name for c in '<>"|?*')):
            raise ValueError("Invalid archive path in game data.")
        key = name.name.lower()
        if key in files:
            raise ValueError(f"Duplicate archive {key}. Keep only one copy in {NAME}.")
        size += length
        if length <= 0 or size > MAX_BYTES or len(files) >= 256:
            raise ValueError("Invalid game archive size or too many game archives.")
        files[key] = source
    if "totala1.hpi" not in files:
        raise ValueError(f"{NAME} needs totala1.hpi and your original campaign archives.")
    return files


def unpack(pack, directory):
    """Copy only flat game archives into a new temporary directory."""
    with ZipFile(pack) as z:
        files = validate((i.filename, i.file_size, i) for i in z.infolist() if not i.is_dir())
        for name, entry in files.items():
            with z.open(entry) as src, (Path(directory) / name).open("xb") as dst:
                shutil.copyfileobj(src, dst, 1024 * 1024)


def make_pack(folder, destination):
    files = validate((p.name, p.stat().st_size, p) for p in folder.iterdir()
                     if p.is_file() and p.suffix.lower() in EXTENSIONS)
    with TemporaryDirectory(dir=destination.parent) as work:
        temp = Path(work) / NAME
        with ZipFile(temp, "x") as z:
            for name, source in sorted(files.items()):
                z.write(source, name)
        if destination.exists():
            raise FileExistsError(f"{destination} already exists. Move it before creating another.")
        temp.rename(destination)
