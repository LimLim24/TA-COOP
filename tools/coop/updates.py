# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Look for a newer stable TA-COOP installer and verify it before launch."""

import hashlib
import json
from pathlib import Path
import re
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


def replace_running(new, running):
    """Put the downloaded program in the running one's place.

    Windows does not let a running program be overwritten, but does let it
    be renamed, so the running one steps aside as NAME.old (removed by
    clear_replaced at the next start) and the new one takes its name.
    """
    new, running = Path(new), Path(running)
    aside = running.with_name(running.name + ".old")
    aside.unlink(missing_ok=True)
    running.rename(aside)
    try:
        new.replace(running)
    except OSError:
        aside.rename(running)
        raise
    return running


def clear_replaced(running):
    """Remove what replace_running left beside the program; True if it did."""
    aside = Path(running).with_name(Path(running).name + ".old")
    try:
        aside.unlink()
        return True
    except OSError:
        return False
