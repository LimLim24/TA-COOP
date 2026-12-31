# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Open the game's page in a browser that can play it.

The game needs Chrome or Edge, and Windows opens an address in whatever
browser is the default. On Windows the game is therefore opened in Chrome,
or in Edge, which every Windows has: the default one where it is either of
them. Elsewhere, and where neither is found, the default browser is asked.
"""

import os
import subprocess
import sys
import webbrowser
from pathlib import Path

# The program, the name its pages go by when it is the default browser, and
# where it installs itself.
BROWSERS = (
    ("chrome.exe", "ChromeHTML", "Google/Chrome/Application/chrome.exe"),
    ("msedge.exe", "MSEdgeHTM", "Microsoft/Edge/Application/msedge.exe"),
)
APP_PATHS = r"Software\Microsoft\Windows\CurrentVersion\App Paths"
DEFAULT = r"Software\Microsoft\Windows\Shell\Associations\UrlAssociations\http\UserChoice"
FOLDERS = ("PROGRAMFILES", "PROGRAMFILES(X86)", "LOCALAPPDATA")


def _registry(path, name):
    """A text value of the user's registry, or the computer's; None without one."""
    import winreg

    for hive in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        try:
            with winreg.OpenKey(hive, path) as key:
                value = winreg.QueryValueEx(key, name)[0]
        except OSError:
            continue
        if isinstance(value, str) and value:
            return value
    return None


def find_browser(registry=_registry, environ=os.environ):
    """The path of the Chrome or Edge to play in, or None."""
    default = registry(DEFAULT, "ProgId") or ""
    # The default one first; sorted keeps Chrome before Edge otherwise.
    for program, pages, place in sorted(
        BROWSERS, key=lambda browser: not default.startswith(browser[1])
    ):
        found = [(registry(rf"{APP_PATHS}\{program}", "") or "").strip('"')]
        found += [
            str(Path(environ[name]) / place) for name in FOLDERS if environ.get(name)
        ]
        for path in found:
            if path and Path(path).is_file():
                return path
    return None


def open_game(address):
    """Open the game's address; signed in, where the address carries the key."""
    if sys.platform == "win32":
        try:
            browser = find_browser()
            if browser:
                subprocess.Popen([browser, address], close_fds=True)
                return
        except OSError:
            pass  # the default browser is better than none
    webbrowser.open(address)
