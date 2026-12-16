# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Check the Windows room package on Windows, as a player starts it.

`fixture OUT` (on the build machine) writes a made-up archive folder with
the native fixture writers from build.sh --native: no game data.

`run` (on Windows) takes the extracted ZIP, the single EXE and that folder:

1. Start battle room.cmd opens the room's window through pythonw, its
   command window closes, and closing the window ends every process.
2. Single player through the window (check_windows_driver.py presses its
   buttons): the launch link signs the browser in without a password, the
   files are prepared, a skirmish starts and takes orders, and End room
   ends the process and frees the port.
3. The local two-player preview, with two browser contexts.
4. The EXE unpacks the same files, opens the same window and, closed,
   exits and removes them.

Every wait has a limit. Screenshots, the window's text and the logs go to
the output folder.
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
import time
import zipfile

WEB = Path(__file__).resolve().parent
TITLE = "TA-COOP  ·  Host server"
# Longest wait for one step of the window, and for the room's process to
# end once its window is closed.
STEP = 60
EXIT = 30


def make_fixture(out, native):
    """The made-up folder check_browser.py plays: maps, missions and units."""
    from check_browser import mission_archive

    subprocess.run(
        [str(native.with_name("reader-fixture")), str(out), "--browser"], check=True
    )
    mission_archive(out / "Missions.ufo")
    subprocess.run(
        [str(native.with_name("reader-units-fixture")), str(out)], check=True
    )
    print("Fixture:", sorted(p.name for p in out.iterdir()))


# Windows' own view of the desktop.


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


def room_python(package):
    """The interpreter the launcher starts: the package's, with no console."""
    return package / "python" / "pythonw.exe"


# The room started through the window, with check_windows_driver.py at
# its buttons.


class Driven:
    def __init__(self, package, folder, out, name):
        self.package, self.out = package, out
        self.control = Path(tempfile.mkdtemp(prefix=f"room-{name}-"))
        self.number = 0
        self.name = name
        self.before = consoles()
        self.proc = subprocess.Popen(
            [
                str(room_python(package)),
                "-E",
                "-s",
                "-B",
                str(WEB / "check_windows_driver.py"),
                str(package),
                str(folder),
                str(self.control),
            ],
            cwd=package,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        started = self.wait_file("started.json")
        print(name, "room process:", json.dumps(started), flush=True)
        assert started["console"] == (0 if os.name == "nt" else None), started
        assert Path(started["room"]).resolve().is_relative_to(package), started["room"]
        assert all(started["flags"].values()), started["flags"]
        self.window = room_window()
        assert self.window[1] == self.proc.pid, (self.window, self.proc.pid)

    def wait_file(self, name, timeout=STEP):
        path = self.control / name
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if path.exists():
                return json.loads(path.read_text(encoding="utf8"))
            if self.proc.poll() is not None:
                raise RuntimeError(
                    f"The room exited with {self.proc.returncode}: {self.log()}"
                )
            time.sleep(0.2)
        raise TimeoutError(f"No {name} within {timeout} s: {self.log()}")

    def log(self):
        path = self.control / "driver.log"
        return path.read_text(encoding="utf8") if path.exists() else ""

    def send(self, command, timeout=STEP):
        number = self.number
        self.number += 1
        part = self.control / f"command-{number:03}.part"
        part.write_text(command, encoding="utf8")
        os.replace(part, self.control / f"command-{number:03}.txt")
        reply = self.wait_file(f"reply-{number:03}.json", timeout)
        assert reply["ok"], reply["error"]
        return reply["shown"]

    def wait_shown(self, test, timeout=STEP):
        end = time.monotonic() + timeout
        while True:
            shown = self.send("state")
            if test(shown):
                return shown
            if time.monotonic() > end:
                raise TimeoutError(json.dumps(shown, indent=1))
            time.sleep(0.5)

    def link(self, number):
        return self.wait_file(f"open-{number}.json")["url"]

    def snap(self, step):
        (self.out / f"{self.name}-{step}.json").write_text(
            json.dumps(self.send("state"), indent=1), encoding="utf8"
        )
        screenshot(self.out, f"{self.name}-{step}")

    def end(self, port):
        """End room, then hold the process, its port and the desktop to a clean exit."""
        self.send("end")
        try:
            code = self.proc.wait(EXIT)
        except subprocess.TimeoutExpired:
            raise AssertionError(f"The room still runs {EXIT} s after End room")
        assert code == 0, (code, self.log())
        assert TITLE not in [w[3] for w in top_windows()]
        check_port_freed(port)
        no_processes_under(self.package)
        new = set(consoles()) - set(self.before)
        assert not new, [consoles()[h] for h in new]
        print(
            self.name,
            "room: End room exited with 0, no window or console left",
            flush=True,
        )

    def close(self):
        (self.out / f"{self.name}-driver.log").write_text(self.log(), encoding="utf8")
        if self.proc.poll() is None:
            kill_tree(self.proc.pid)


@contextmanager
def driven(package, folder, out, name):
    room = Driven(package, folder, out, name)
    try:
        yield room
    finally:
        room.close()


def page_log(page, out, name):
    lines = []
    page.on("console", lambda m: lines.append(f"{m.type}: {m.text}"))
    page.on("pageerror", lambda e: lines.append(f"pageerror: {e}"))
    page.on(
        "close",
        lambda _p: (out / f"{name}-console.txt").write_text(
            "\n".join(lines), encoding="utf8"
        ),
    )
    return lines


def check_solo(package, folder, out, pw, channel):
    from playwright.sync_api import expect
    from check_browser import check_controls, check_models, place_first_structure

    with driven(package, folder, out, "solo") as room:
        room.snap("1-setup")
        room.send("choose")
        shown = room.send("go")
        link = room.link(0)
        assert re.fullmatch(
            r"http://127[.]0[.]0[.]1:[0-9]+/#launch=[\w-]{43}", link
        ), link
        origin = link.split("/#")[0]
        port = int(origin.rsplit(":", 1)[1])
        room.wait_shown(lambda s: s["live"] and "Playing" in s["texts"])
        room.snap("2-playing")
        with tempfile.TemporaryDirectory() as profile:
            browser = pw.chromium.launch_persistent_context(
                profile,
                channel=channel,
                headless=True,
                viewport=dict(width=1400, height=900),
            )
            page = browser.new_page()
            page_log(page, out, "solo")
            page.on("dialog", lambda d: d.accept())
            page.goto(link)
            page.wait_for_selector("#room", timeout=15000)
            assert page.locator("#login").is_hidden()
            assert "launch" not in page.url, page.url
            expect(page.locator("#badge")).to_have_text("SINGLE PLAYER")
            print(
                "Single player: the launch link signed in without a password",
                flush=True,
            )
            room.wait_shown(lambda s: s["seats"].get("host", ["", ""])[1] == "online")
            entry = lambda caption: page.locator(
                f'#taMenu .ta-menu-entry[data-caption="{caption}"]'
            )
            expect(page.locator("#taMenu")).to_be_visible(timeout=15000)
            page.screenshot(path=out / "solo-1-menu.png")
            entry("SINGLE").click()
            entry("SKIRMISH").click()
            expect(page.locator("#mode")).to_have_value("skirmish")
            expect(page.locator("#sync")).to_be_enabled(timeout=300000)
            report = page.inner_text("#report")
            print("Single player prepare:", report, flush=True)
            assert "entries read locally" in report, report
            assert not page.inner_text("#error"), page.inner_text("#error")
            room.wait_shown(lambda s: s["seats"]["host"][1] == "ready")
            page.screenshot(path=out / "solo-2-prepared.png")
            listed = page.locator("#map option").evaluate_all(
                "opts=>opts.map(o=>o.value)"
            )
            skirmish = (
                "Base"
                if "Base" in listed
                else next(m for m in listed if not re.fullmatch(r"[A-Z]{2}[0-9]+", m))
            )
            page.select_option("#map", skirmish)
            expect(page.locator("#field")).to_have_attribute(
                "data-map", skirmish, timeout=30000
            )
            page.select_option("#mode", "skirmish")
            page.select_option("#difficulty", "Hard")
            page.select_option("#speed", "2")
            page.click("#start")
            expect(page.locator("#live")).to_be_visible(timeout=15000)
            expect(page.locator("#result")).to_contain_text("×", timeout=15000)
            print("Single player: skirmish started on", skirmish, flush=True)
            built = place_first_structure(page)
            print("Single player: the commander placed", built, flush=True)
            check_models(page)
            check_controls(page)
            page.screenshot(path=out / "solo-3-battle.png")
            room.snap("3-battle")
            page.click("#surrender")
            expect(page.locator("#result")).to_have_text("Defeat")
            page.click("#end")
            expect(page.locator("#live")).to_be_hidden()
            # Open game again: a fresh link, the old one spent.
            room.send("open")
            again = room.link(1)
            assert again != link
            second = browser.new_page()
            second.goto(again)
            second.wait_for_selector("#room", timeout=15000)
            assert second.locator("#login").is_hidden()
            second.close()
            print(
                "Single player: Open game gave a fresh link that signs in", flush=True
            )
            page.close()
            browser.close()
        room.end(port)


def check_local(package, folder, out, pw, channel):
    from playwright.sync_api import expect
    from check_browser import check_battles

    with driven(package, folder, out, "local") as room:
        room.send("choose")
        room.send("pick:local")
        room.send("go")
        shown = room.wait_shown(lambda s: s["live"])
        rows = dict(shown["rows"])
        assert set(shown["entries"]) >= set(rows.values()), shown
        origin = rows["Local address"]
        port = int(origin.rsplit(":", 1)[1])
        assert re.fullmatch(r"http://127[.]0[.]0[.]1:[0-9]+", origin), origin
        room.snap("1-open")
        browser = pw.chromium.launch(channel=channel, headless=True)
        pages = []
        for seat, name in (("Host", "Will"), ("Guest", "Ben")):
            context = browser.new_context(viewport=dict(width=1200, height=800))
            page = context.new_page()
            page_log(page, out, f"local-{seat.lower()}")
            page.goto(origin)
            page.fill("#playerName", name)
            page.fill("#code", rows[f"{seat} password"])
            page.click("#login button")
            page.wait_for_selector("#room", timeout=15000)
            if page.locator("#taMenu").is_visible():
                page.keyboard.press("Escape")
            page.click("#sync")
            expect(page.locator("#sync")).to_be_enabled(timeout=300000)
            assert "entries read locally" in page.inner_text("#report")
            assert not page.inner_text("#error"), page.inner_text("#error")
            pages.append(page)
        room.wait_shown(
            lambda s: [v[1] for v in s["seats"].values()] == ["ready", "ready"]
        )
        room.snap("2-both-ready")
        print("Local preview: two browser contexts signed in and prepared", flush=True)
        for i, page in enumerate(pages):
            page.screenshot(path=out / f"local-{i}-prepared.png")
        check_battles(*pages, "FX01", "FX02", 2)
        for i, page in enumerate(pages):
            page.screenshot(path=out / f"local-{i}-after.png")
            page.close()
        browser.close()
        room.end(port)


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


def run(opts):
    from playwright.sync_api import sync_playwright

    out = opts.out
    out.mkdir(parents=True, exist_ok=True)
    package = opts.package.resolve()
    folder = opts.folder.resolve()
    print("Consoles before:", list(consoles().values()), flush=True)
    steps = opts.only or ["cmd", "solo", "local", "exe"]
    if "cmd" in steps:
        check_cmd(package, out)
    with sync_playwright() as pw:
        if "solo" in steps:
            check_solo(package, folder, out, pw, opts.channel)
        if "local" in steps:
            check_local(package, folder, out, pw, opts.channel)
    if "exe" in steps:
        check_exe(opts.exe.resolve(), opts.zip.resolve(), out)
    print("Windows room checks passed:", ", ".join(steps), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    fixture = commands.add_parser("fixture", help="write the made-up archive folder")
    fixture.add_argument("out", type=Path)
    fixture.add_argument("--native", type=Path, default=Path("build-web/reader-native"))
    check = commands.add_parser("run", help="check the package on Windows")
    check.add_argument("--package", type=Path, required=True, help="the extracted ZIP")
    check.add_argument("--zip", type=Path, required=True)
    check.add_argument("--exe", type=Path, required=True)
    check.add_argument(
        "--folder", type=Path, required=True, help="the made-up archives"
    )
    check.add_argument("--out", type=Path, required=True, help="screenshots and logs")
    check.add_argument("--channel", default="chrome", help="chrome or msedge")
    check.add_argument(
        "--only", action="append", choices=["cmd", "solo", "local", "exe"]
    )
    opts = parser.parse_args()
    if opts.command == "fixture":
        opts.out.mkdir(parents=True)
        make_fixture(opts.out, opts.native)
    else:
        run(opts)
