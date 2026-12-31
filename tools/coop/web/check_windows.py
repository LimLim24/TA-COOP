# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Check the Windows package on Windows, as a player starts it.

It takes the extracted ZIP and the single EXE:

1. Start battle room.cmd opens the window through pythonw, its command
   window closes, and closing the window ends every process.
2. The EXE unpacks the same files, opens the same window and, closed,
   exits and removes them.

3. An update's swap (updates.py) waits while the running program's file is
   held open, as the EXE holds its own, then puts the new program in its
   place and starts it.

4. The game's address is opened in Chrome or Edge, by the package's own
   Python, whichever browser is the default (open_game.py).

The game itself is not played here: its build takes longer than this job
may. Every wait has a limit. Screenshots go to the output folder.
"""

import argparse
from contextlib import contextmanager
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time
import zipfile

WEB = Path(__file__).resolve().parent
TITLE = "TA-COOP"
# Longest wait for one step of the window, and for the room's process to
# end once its window is closed.
STEP = 60
EXIT = 30


def top_windows():
    """Every visible top-level window: (handle, process id, class, title)."""
    import ctypes
    from ctypes import wintypes

    user32 = ctypes.windll.user32
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def each(hwnd, _):
        if user32.IsWindowVisible(hwnd):
            pid = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            title = ctypes.create_unicode_buffer(512)
            user32.GetWindowTextW(hwnd, title, 512)
            kind = ctypes.create_unicode_buffer(256)
            user32.GetClassNameW(hwnd, kind, 256)
            found.append((hwnd, pid.value, kind.value, title.value))
        return True

    user32.EnumWindows(each, 0)
    return found


CONSOLES = (
    "ConsoleWindowClass",
    "CASCADIA_HOSTING_WINDOW_CLASS",
    "PseudoConsoleWindow",
)


def consoles():
    return {w[0]: w for w in top_windows() if w[2] in CONSOLES}


def room_window(timeout=STEP):
    """The room's window, once it shows."""
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        for window in top_windows():
            if window[3] == TITLE:
                return window
        time.sleep(0.25)
    raise TimeoutError(
        f"No window titled {TITLE!r} within {timeout} s: {top_windows()}"
    )


def close_window(hwnd):
    """Close it as its title bar's X does."""
    import ctypes

    WM_CLOSE = 0x0010
    ctypes.windll.user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)


def kill_tree(pid):
    import psutil

    try:
        parent = psutil.Process(pid)
    except psutil.NoSuchProcess:
        return
    for proc in parent.children(recursive=True) + [parent]:
        try:
            proc.kill()
        except psutil.NoSuchProcess:
            pass


def screenshot(out, name):
    try:
        from PIL import ImageGrab

        ImageGrab.grab(all_screens=True).save(out / f"{name}.png")
    except Exception as problem:  # a screenshot is evidence, not the check
        print("Screenshot", name, "failed:", problem)


def listening(port):
    import psutil

    return [
        c
        for c in psutil.net_connections("tcp")
        if c.laddr and c.laddr.port == port and c.status == psutil.CONN_LISTEN
    ]


def check_port_freed(port):
    assert not listening(port), listening(port)
    with socket.socket() as probe:
        probe.settimeout(3)
        try:
            probe.connect(("127.0.0.1", port))
        except OSError:
            pass
        else:
            raise AssertionError(f"Port {port} still answers")
    print(f"Port {port}: closed, nothing listening", flush=True)


def no_processes_under(folder):
    import psutil

    left = []
    for proc in psutil.process_iter(["exe"]):
        exe = proc.info.get("exe")
        if exe and Path(exe).resolve().is_relative_to(folder.resolve()):
            left.append((proc.pid, exe))
    assert not left, left


def check_cmd(package, out):
    """Start battle room.cmd as a double-click does: its own console, which closes."""
    before = consoles()
    started = subprocess.Popen(
        ["cmd.exe", "/c", "Start battle room.cmd"],
        cwd=package,
        creationflags=subprocess.CREATE_NEW_CONSOLE,
    )
    try:
        assert started.wait(STEP) == 0, started.returncode
        hwnd, pid, _, _ = room_window()
        import psutil

        proc = psutil.Process(pid)
        assert (
            Path(proc.exe()).resolve() == (package / "python" / "pythonw.exe").resolve()
        ), proc.exe()
        print("Start battle room.cmd: window from", proc.cmdline(), flush=True)
        time.sleep(2)
        left = set(consoles()) - set(before)
        screenshot(out, "cmd-window")
        assert not left, [consoles()[h] for h in left]
        close_window(hwnd)
        proc.wait(EXIT)
        assert TITLE not in [w[3] for w in top_windows()]
        no_processes_under(package)
        print(
            "Start battle room.cmd: no console stayed open; closing the window ended pythonw",
            flush=True,
        )
    finally:
        kill_tree(started.pid)


def check_browser(package):
    """A page asked for by open_game.py arrives, whole address and all, from Chrome or Edge."""
    import http.server

    asked = []

    class Page(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            asked.append((self.path, self.headers.get("User-Agent") or ""))
            self.send_response(200)
            self.end_headers()

        def log_message(self, *_):
            pass

    folder = package / "tools" / "coop" / "web"
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Page) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        address = f"http://127.0.0.1:{server.server_address[1]}/?k=key"
        found = subprocess.run(
            [
                str(package / "python" / "python.exe"),
                "-E",
                "-s",
                "-B",
                "-c",
                "import sys; sys.path.insert(0, sys.argv[1]); import open_game;"
                " print(open_game.find_browser()); open_game.open_game(sys.argv[2])",
                str(folder),
                address,
            ],
            capture_output=True,
            text=True,
            timeout=STEP,
        )
        print("open_game.py found", found.stdout.strip(), found.stderr, flush=True)
        assert found.returncode == 0, found.stderr
        assert Path(found.stdout.strip()).name.lower() in ("chrome.exe", "msedge.exe")
        end = time.monotonic() + STEP
        while time.monotonic() < end and not any(p == "/?k=key" for p, _ in asked):
            time.sleep(0.25)
        server.shutdown()
    assert any(p == "/?k=key" and "Chrome/" in agent for p, agent in asked), asked
    print("The game's address opened in", asked[0][1], flush=True)


def check_exe(exe, archive, out):
    """The single EXE: the ZIP's files, unpacked for the session and removed after."""
    import psutil

    before = consoles()
    started = subprocess.Popen([str(exe)], cwd=tempfile.gettempdir())
    try:
        hwnd, pid, _, _ = room_window(STEP * 2)
        proc = psutil.Process(pid)
        python = Path(proc.exe())
        payload = python.parent.parent
        assert python.name.lower() == "pythonw.exe", python
        assert proc.cwd() and Path(proc.cwd()).resolve() == payload.resolve(), (
            proc.cwd(),
            payload,
        )
        assert started.pid in [
            p.pid for p in proc.parents()
        ], "pythonw is not the EXE's child"
        print("EXE: window from", proc.cmdline(), "in", payload, flush=True)
        with zipfile.ZipFile(archive) as zipped:
            names = [n for n in zipped.namelist() if not n.endswith("/")]
            for name in names:
                assert (
                    sha256((payload / name).read_bytes()).digest()
                    == sha256(zipped.read(name)).digest()
                ), name
        print(f"EXE: all {len(names)} files of the ZIP unpacked identical", flush=True)
        time.sleep(2)
        left = set(consoles()) - set(before)
        screenshot(out, "exe-window")
        assert not left, [consoles()[h] for h in left]
        close_window(hwnd)
        code = started.wait(EXIT)
        assert code == 0, code
        assert not payload.exists(), f"{payload} is left after the EXE ended"
        print(
            "EXE: closing the window exited the EXE with 0 and removed",
            payload,
            flush=True,
        )
    finally:
        kill_tree(started.pid)


def check_swap():
    """The update's swap happens once the running program's file comes free."""
    sys.path.insert(0, str(WEB.parent))
    import updates

    # A prompt that Windows has not yet let go of the folder must not fail
    # the check once the swap itself has been seen.
    with tempfile.TemporaryDirectory(
        prefix="TA COOP swap ", ignore_cleanup_errors=True
    ) as folder:
        folder = Path(folder)
        # The "program" is a command file that writes which build it is, so
        # that being started leaves a mark, and then closes its own prompt. Its name has the space and the
        # brackets a browser gives a second download.
        running = folder / "program (1).cmd"
        running.write_text('@echo old> "%~dp0ran.txt"\r\n@exit\r\n')
        new = folder / "download" / "program.cmd"
        new.parent.mkdir()
        new.write_text('@echo new> "%~dp0ran.txt"\r\n@exit\r\n')
        ran = folder / "ran.txt"
        # Held open as the EXE holds itself: Windows then refuses a rename.
        held = open(running, "rb")
        try:
            try:
                os.rename(running, folder / "moved.cmd")
            except PermissionError as error:
                print("Held file refuses a rename:", error, flush=True)
            else:
                raise AssertionError("A file held open could be renamed.")
            updates.set_aside(new, running)
            helper = updates.swap_after_exit(running)
            time.sleep(4)
            if ran.exists() or "old" not in running.read_text():
                raise AssertionError("The swap did not wait for the held file.")
        finally:
            held.close()
        end = time.monotonic() + EXIT
        while time.monotonic() < end and not (ran.exists() and ran.read_text().strip()):
            time.sleep(0.5)
        if not ran.exists() or ran.read_text().strip() != "new":
            raise AssertionError("The new program was not started after the swap.")
        if "new" not in running.read_text() or updates.waiting_place(running).exists():
            raise AssertionError("The new program did not take the old one's place.")
        if helper.wait(timeout=EXIT) != 0:
            raise AssertionError("The swap's helper did not end cleanly.")
        print(
            "Swap after exit: the new program took the place and started.", flush=True
        )
        # The started command file's own prompt lets go of the folder.
        time.sleep(1)


def run(opts):
    out = opts.out
    out.mkdir(parents=True, exist_ok=True)
    package = opts.package.resolve()
    print("Consoles before:", list(consoles().values()), flush=True)
    steps = opts.only or ["cmd", "exe", "swap"]
    if "swap" in steps:
        check_swap()
    if "cmd" in steps:
        check_cmd(package, out)
        check_browser(package)
    if "exe" in steps:
        check_exe(opts.exe.resolve(), opts.zip.resolve(), out)
    print("Windows room checks passed:", ", ".join(steps), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, required=True, help="the extracted ZIP")
    parser.add_argument("--zip", type=Path, required=True)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True, help="screenshots and logs")
    parser.add_argument("--only", action="append", choices=["cmd", "exe", "swap"])
    run(parser.parse_args())
