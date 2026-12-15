# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Find Windows installations and describe the archives actually present."""

import hashlib
import os
from pathlib import Path, PureWindowsPath
import re

BASE = {
    "totala1.hpi",
    "totala2.hpi",
    "totala3.hpi",
    "totala4.hpi",
    "worlds.hpi",
    "rev31.gp3",
}
DEMO_SIZE = 21540864
DEMO_DIGEST = "5e41cf05226c274b4ac9e4398f74f6b321506bd7a4317ee1744ff7aceba34c49"
NAMES = (
    "Total Annihilation",
    "Total Annihilation - Commander Pack",
    "Total Annihilation - Commander Pack (GOG)",
    "Total Annihilation Commander Pack",
    "Total Annihilation (Commander Pack)",
    "TA Commander Pack",
    "TotalA",
    "TA",
)


def demo_file(folder):
    """The engine reads this installer as an archive. Never execute it."""
    try:
        for file in folder.iterdir():
            if (
                file.suffix.lower() != ".exe"
                or not file.is_file()
                or file.stat().st_size != DEMO_SIZE
            ):
                continue
            with file.open("rb") as stream:
                if hashlib.file_digest(stream, "sha256").hexdigest() == DEMO_DIGEST:
                    return file
    except (ValueError, OSError):
        pass
    return None


def archives(folder):
    try:
        return {
            p.name.lower()
            for p in folder.iterdir()
            if p.suffix.lower() in (".hpi", ".ccx", ".gp3", ".ufo") and p.is_file()
        }
    except (OSError, ValueError):
        return set()


def description(folder):
    names = archives(folder)
    if "totala1.hpi" not in names:
        return (
            "1997 demo • ARM missions 1–3"
            if demo_file(folder)
            else "Missing totala1.hpi"
        )
    parts = ["Total Annihilation"]
    if names & {"ccdata.ccx", "ccmaps.ccx", "ccmiss.ccx"}:
        parts.append("Core Contingency files")
    if names & {"btdata.ccx", "btmaps.ccx", *(f"tactics{i}.hpi" for i in range(1, 9))}:
        parts.append("Battle Tactics files")
    if "rev31.gp3" not in names:
        parts.append("3.1 patch not detected — older copies may need updating")
    else:
        parts.append("3.1 archive found")
    return " • ".join(parts)


def resolve(folder):
    """Accept the actual installation, a storefront parent or a common nested layout."""
    for p in (
        folder,
        folder / "TOTALA",
        folder / "Game Data",
        folder / "Data",
        *(folder / name for name in NAMES),
    ):
        if "totala1.hpi" in archives(p):
            return p
    return folder if demo_file(folder) else None


def read_config(file):
    try:
        with file.open("rb") as stream:
            return stream.read(2 * 1024 * 1024).decode("utf-8-sig", "replace")
    except OSError:
        return ""


def steam_folders(root):
    vdf = read_config(root / "steamapps" / "libraryfolders.vdf")
    libraries = [root]
    for path in re.findall(r'"(?:path|[0-9]+)"\s*"([^"]+)"', vdf, re.I):
        p = Path(path.replace("\\\\", "\\"))
        if (
            p.is_absolute()
            and not str(p).startswith(("\\\\", "//"))
            and p not in libraries
        ):
            libraries.append(p)
    for lib in libraries[:64]:
        apps = lib / "steamapps"
        manifest = read_config(apps / "appmanifest_298030.acf")
        match = re.search(r'"installdir"\s*"([^"]+)"', manifest, re.I)
        if match and re.search(r'"appid"\s*"298030"', manifest, re.I):
            name = match[1]
            if (
                name not in (".", "..")
                and PureWindowsPath(name).name == name
                and ":" not in name
            ):
                yield apps / "common" / name
        for name in NAMES:
            yield apps / "common" / name


def registry():
    if os.name != "nt":
        return
    import winreg

    for hive in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        for view in (winreg.KEY_WOW64_32KEY, winreg.KEY_WOW64_64KEY):

            def value(key, field):
                try:
                    with winreg.OpenKey(hive, key, 0, winreg.KEY_READ | view) as k:
                        result = winreg.QueryValueEx(k, field)[0]
                        if isinstance(result, str):
                            return os.path.expandvars(result).strip('" ')
                except OSError:
                    pass
                return ""

            for field in ("SteamPath", "InstallPath"):
                path = value(r"Software\Valve\Steam", field)
                if path and Path(path).is_absolute():
                    yield "steam", Path(path)
            for key, field in [
                (r"Software\Cavedog Entertainment\Total Annihilation", "InstallPath"),
                (r"Software\Cavedog Entertainment\Total Annihilation", "Path"),
            ]:
                path = value(key, field)
                if path and Path(path).is_absolute():
                    yield "game", Path(path)
            uninstall = r"Software\Microsoft\Windows\CurrentVersion\Uninstall"
            try:
                with winreg.OpenKey(hive, uninstall, 0, winreg.KEY_READ | view) as k:
                    for i in range(winreg.QueryInfoKey(k)[0]):
                        key = uninstall + "\\" + winreg.EnumKey(k, i)
                        name = value(key, "DisplayName").lower()
                        if (
                            name.startswith("total annihilation")
                            and "kingdoms" not in name
                        ):
                            path = value(key, "InstallLocation")
                            if path and Path(path).is_absolute():
                                yield "game", Path(path)
            except OSError:
                continue


def locations():
    steam = set()
    for kind, path in registry():
        if kind == "steam":
            steam.add(path)
        else:
            yield path
    bases = [Path(os.environ.get("SystemDrive", "C:") + "/")]
    bases.extend(
        Path(os.environ[k])
        for k in ("ProgramFiles(x86)", "ProgramFiles", "ProgramW6432")
        if os.environ.get(k)
    )
    bases.append(Path.home() / "Games")
    for root in dict.fromkeys(bases):
        steam.add(root / "Steam")
        for sub in (
            "GOG Games",
            "GOG Galaxy/Games",
            "GalaxyClient/Games",
            "Cavedog",
            "Games",
            "",
        ):
            parent = root / sub
            if parent.is_dir():
                for name in NAMES:
                    yield parent / name
    for path in sorted(steam):
        yield from steam_folders(path)
