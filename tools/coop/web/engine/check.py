# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Hold the engine's simulation built for WebAssembly to the same build for this machine.

Runs oa-web-match, a scripted match with no game data, from
build-web/engine-native, under Node from build-web/engine-wasm and, unless
--no-browser is given, in headless Chrome or Chromium; every line, a
match-state digest each tick for 360 ticks and where the units stand on a
few, must be the same. With --game-dir it also plays campaign missions from
that folder in place, natively and under Node, and compares them the same
way; nothing of the folder is copied. Exits non-zero on any difference.

Build first with tools/coop/web/engine/build.sh, or pass --build.
"""

import argparse
import functools
import http.server
import subprocess
import sys
import threading
import time
from pathlib import Path

ENGINE = Path(__file__).resolve().parent
ROOT = ENGINE.parents[3]
NATIVE = ROOT / "build-web" / "engine-native"
WASM = ROOT / "build-web" / "engine-wasm"
# The missions the real-data run plays by default: the first of the ARM
# campaign, whose units cannot build, and the second, whose commander can.
MISSIONS = ["", "2: CORE KBot Base, Destroy It!"]

PAGE = """<!DOCTYPE html>
<meta charset="utf-8">
<title>oa-web-match</title>
<script>
var lines = [];
var Module = {
  arguments: [],
  print: (line) => lines.push(line),
  printErr: (line) => console.log(line),
  onExit: (status) => { window.done = {status, lines}; },
};
</script>
<script src="oa-web-match.js"></script>
"""


def run(command, cwd=ROOT):
    started = time.monotonic()
    result = subprocess.run(
        [str(part) for part in command], cwd=cwd, capture_output=True, text=True
    )
    elapsed = time.monotonic() - started
    if result.returncode != 0:
        raise SystemExit(
            f"{command[0]} exited with {result.returncode}:\n{result.stdout}{result.stderr}"
        )
    return result.stdout.splitlines(), result.stderr, elapsed


def compare(name, expected, actual):
    """Prints the first differing line; returns whether the outputs match."""
    for index, (left, right) in enumerate(zip(expected, actual)):
        if left != right:
            print(
                f"{name}: line {index + 1} differs\n  native: {left}\n  wasm:   {right}"
            )
            return False
    if len(expected) != len(actual):
        print(f"{name}: {len(expected)} lines natively, {len(actual)} in wasm")
        return False
    ticks = sum(1 for line in expected if line.startswith("tick "))
    digests = len({line.split()[2] for line in expected if line.startswith("tick ")})
    print(f"{name}: {ticks} ticks, {digests} distinct digests, identical")
    return True


def node():
    return ["node"]


def browser_lines(chromium):
    from playwright.sync_api import sync_playwright

    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *args):
            pass

    handler = functools.partial(Quiet, directory=str(WASM))
    (WASM / "check.html").write_text(PAGE, encoding="utf-8")
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        with sync_playwright() as playwright:
            options = {"headless": True}
            if chromium:
                options["executable_path"] = chromium
            browser = playwright.chromium.launch(**options)
            page = browser.new_page()
            port = server.server_address[1]
            page.goto(f"http://127.0.0.1:{port}/check.html")
            page.wait_for_function("window.done !== undefined", timeout=120000)
            done = page.evaluate("window.done")
            agent = page.evaluate("navigator.userAgent")
            browser.close()
    finally:
        server.shutdown()
        (WASM / "check.html").unlink()
    if done["status"] != 0:
        raise SystemExit(f"oa-web-match exited with {done['status']} in the browser")
    return done["lines"], agent


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build", action="store_true", help="run build.sh first")
    parser.add_argument(
        "--no-browser", action="store_true", help="skip headless Chrome"
    )
    parser.add_argument("--chromium", help="the Chrome or Chromium to run")
    parser.add_argument(
        "--game-dir", type=Path, help="a game folder to play missions from"
    )
    parser.add_argument(
        "--mission",
        action="append",
        help="a mission of the first ARM campaign, as the game lists it (repeatable)",
    )
    opts = parser.parse_args()
    if opts.build:
        subprocess.run(["bash", str(ENGINE / "build.sh")], check=True, cwd=ROOT)

    same = True
    expected, _, native_seconds = run([NATIVE / "oa-web-match"])
    actual, _, wasm_seconds = run(node() + [WASM / "oa-web-match.js"])
    print(f"scripted match: native {native_seconds:.2f} s, Node {wasm_seconds:.2f} s")
    same &= compare("scripted match, Node", expected, actual)
    if not opts.no_browser:
        lines, agent = browser_lines(opts.chromium)
        print(f"browser: {agent}")
        same &= compare("scripted match, browser", expected, lines)

    if opts.game_dir:
        for mission in opts.mission or MISSIONS:
            arguments = [opts.game_dir.resolve(), "", mission]
            expected, native_log, _ = run([NATIVE / "oa-web-mission"] + arguments)
            actual, wasm_log, _ = run(node() + [WASM / "oa-web-mission.js"] + arguments)
            title = next((l for l in expected if l.startswith("mission ")), mission)
            print(f"{title}")
            print("  native: " + " ".join(native_log.split()))
            print("  Node:   " + " ".join(wasm_log.split()))
            for line in expected:
                if line.startswith(("unit 0 mover", "unit 0 builder", "unit 359 ")):
                    print("  " + line)
            same &= compare("  digests", expected, actual)
    return 0 if same else 1


if __name__ == "__main__":
    sys.exit(main())
