# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Build a per-user Windows installer from this build's checked portable package."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile

from package_windows import HERE, OUTPUT
from updates import ASSET, version


def build():
    tag = os.environ.get("RELEASE_TAG") or "v0.0.0"
    version(tag)
    with tempfile.TemporaryDirectory() as work:
        root = Path(work) / "TA-COOP"
        with zipfile.ZipFile(OUTPUT) as package:
            package.extractall(work)
        for module in ("desktop.py", "updates.py"):
            shutil.copyfile(HERE / module, root / "coop" / module)
        (root / "version.txt").write_text(tag, encoding="ascii")
        cleanup = Path(work) / "cleanup.nsh"
        with cleanup.open("w", encoding="utf-8") as out:
            for entry in sorted(root.rglob("*"), reverse=True):
                action = "RMDir" if entry.is_dir() else "Delete"
                name = (
                    str(entry.relative_to(root)).replace("/", "\\").replace("$", "$$")
                )
                print(f'{action} "$INSTDIR\\{name}"', file=out)
        subprocess.run(
            [
                "makensis",
                "-V2",
                f"-DVERSION={tag}",
                f"-DOUTPUT={Path(ASSET).resolve()}",
                f"-DPAYLOAD={root}",
                f"-DCLEANUP={cleanup}",
                str(HERE / "setup.nsi"),
            ],
            check=True,
        )


if __name__ == "__main__":
    build()
