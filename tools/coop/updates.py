# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Look for a newer stable TA-COOP installer and verify it before launch."""

import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
from urllib.error import HTTPError
from urllib.request import Request, urlopen

REPO = "LimLim24/TA-COOP"
ASSET = "TA-COOP-Setup.exe"
LIMIT = 256 * 1024**2


def version(tag):
    if not isinstance(tag, str) or not re.fullmatch(
        r"v?[0-9]{1,8}(?:\.[0-9]{1,8}){2}", tag
    ):
        raise ValueError("Expected a release like v1.0.0")
    return tuple(map(int, tag.lstrip("v").split(".")))


def available(release, current, asset_name=ASSET):
    """The newer stable release's (tag, url, size, sha256), or None.

    asset_name is the file to look for: the desktop setup by default, or
    another of the release's downloads (the browser game's single EXE).
    """
    tag = release["tag_name"]
    if (
        release.get("draft")
        or release.get("prerelease")
        or version(tag) <= version(current)
    ):
        return None
    url = f"https://github.com/{REPO}/releases/download/{tag}/{asset_name}"
    for asset in release["assets"]:
        if asset["name"] != asset_name:
            continue
        digest = asset.get("digest") or ""
        size = asset["size"]
        if (
            asset["browser_download_url"] != url
            or not re.fullmatch("sha256:[a-f0-9]{64}", digest)
            or type(size) is not int
            or not 0 < size <= LIMIT
        ):
            raise ValueError("Missing or invalid GitHub installer details.")
        return tag, url, size, digest[7:]
    raise ValueError("This release has no Windows installer yet.")


def latest(current, asset_name=ASSET):
    request = Request(
        f"https://api.github.com/repos/{REPO}/releases/latest",
        headers={"User-Agent": "TA-COOP", "Accept": "application/vnd.github+json"},
    )
    try:
        with urlopen(request, timeout=8) as response:
            return available(
                json.loads(response.read(2 * 1024**2)), current, asset_name
            )
    except HTTPError as error:
        if error.code == 404:
            raise ValueError("No public release found yet.") from error
        raise


def download(update, folder, report, name=ASSET):
    _, url, size, expected = update
    path = Path(folder) / name
    digest = hashlib.sha256()
    received = 0
    with urlopen(
        Request(url, headers={"User-Agent": "TA-COOP"}), timeout=45
    ) as response, path.open("xb") as target:
        while block := response.read(512 * 1024):
            received += len(block)
            if received > size:
                raise ValueError("Download is larger than expected.")
            digest.update(block)
            target.write(block)
            report(received * 100 // size)
    if received != size or digest.hexdigest() != expected:
        raise ValueError("Incomplete download or checksum mismatch.")
    return path


# The helper that puts a downloaded program in the running one's place: a
# command prompt that tries the move once a second for two minutes and, when
# Windows allows it, starts the new program and ends. The two paths reach it
# in its environment (TA_COOP_NEW, TA_COOP_OLD), not in this line, so that no
# character of a path is read as part of the command.
SWAP = (
    'cmd /d /s /c "for /l %i in (1,1,120) do '
    '(move /y "%TA_COOP_NEW%" "%TA_COOP_OLD%" >nul 2>&1 '
    '&& (start "" "%TA_COOP_OLD%" & exit) '
    '|| ping -n 2 127.0.0.1 >nul)"'
)


def waiting_place(running):
    """Where a downloaded program waits beside the running one: NAME.new."""
    return Path(running).with_name(Path(running).name + ".new")


def set_aside(new, running):
    """Move the downloaded program beside the running one, as NAME.new."""
    waiting = waiting_place(running)
    Path(new).replace(waiting)
    return waiting


def swap_after_exit(running, start=subprocess.Popen):
    """Have NAME.new take the running program's place once it has exited.

    The single EXE keeps its own file open for as long as it runs, and
    Windows lets a file held so be neither renamed nor overwritten. So the
    swap is left to a helper that outlives this program (SWAP): it has no
    window, waits for the file to come free, moves the new program onto it
    and starts it. The caller then closes.
    """
    running = Path(running)
    environment = dict(
        os.environ, TA_COOP_NEW=str(waiting_place(running)), TA_COOP_OLD=str(running)
    )
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0) | getattr(
        subprocess, "CREATE_NEW_PROCESS_GROUP", 0
    )
    return start(
        SWAP,
        env=environment,
        # Not this program's own folder: the EXE removes that as it exits.
        cwd=str(running.parent),
        creationflags=flags,
        close_fds=True,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def clear_replaced(running):
    """Remove a program left waiting or set aside beside this one; True if one was.

    NAME.new is a download whose swap never happened; NAME.old is what an
    earlier version left.
    """
    removed = False
    for suffix in (".new", ".old"):
        try:
            Path(running).with_name(Path(running).name + suffix).unlink()
            removed = True
        except OSError:
            pass
    return removed
