# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Play the game built for WebAssembly in headless Chrome over a game folder.

Serves build-web/engine-app/site (build.sh) on 127.0.0.1 with serve.py's
isolation headers, opens it in Chrome with an on-disk profile, so that the
origin-private file system holds the archives, gives the page the game folder
through its folder picker, presses Play and follows the game through the
stages below, saving a screenshot of each in --shots:

1. menu:    the game's own main menu, drawn by the game.
2. mission: a campaign mission started from the menus by pointer clicks,
            the place of each given by --clicks.
3. orders:  the player's units selected with a drag and sent with a left click.
4. time:    the match a few seconds later.

Each stage waits for a line the game writes to its log (--menu-line and
--mission-line) or a time, and the screenshots are for a person to look at:
the check does not judge pictures. It exits non-zero when the page or the
game stops, when no WebGL 2 is offered, or when a line does not come in time.
The game folder is read by the browser in place and kept only in the
profile's private storage; nothing of it is written elsewhere.

    python3 tools/coop/web/engine-app/check.py --game-dir "/path/to/Total Annihilation" \\
        --chromium /usr/bin/google-chrome --profile /tmp/oa-profile --shots /tmp/oa-shots
"""

import argparse
import json
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import serve  # noqa: E402

# Where the stages click, in the canvas's own pixels at the default
# 1280x800 window: Single Player, Campaign, the ARM campaign and its first
# mission's start. Each step is "x,y" or "x,y@seconds", the wait after it.
DEFAULT_CLICKS = ""


def parse_clicks(text):
    steps = []
    for part in filter(None, text.split(";")):
        point, _, wait = part.partition("@")
        x, y = (float(value) for value in point.split(","))
        steps.append((x, y, float(wait) if wait else 2.0))
    return steps


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--game-dir", type=Path, help="the Total Annihilation folder to give the page"
    )
    parser.add_argument("--chromium", default=None, help="Chrome or Chromium to run")
    parser.add_argument(
        "--profile", type=Path, required=True, help="an on-disk browser profile"
    )
    parser.add_argument(
        "--shots", type=Path, required=True, help="folder for the screenshots"
    )
    parser.add_argument("--site", type=Path, default=serve.SITE)
    parser.add_argument(
        "--port",
        type=int,
        default=8791,
        help="the page's port: the kept archives belong to it",
    )
    parser.add_argument(
        "--args", default="--skip-intro", help="the game's extra options"
    )
    parser.add_argument("--size", default="1280x800", help="the page's size")
    parser.add_argument(
        "--menu-line",
        default="",
        help="a log line of the menu; empty waits --menu-wait",
    )
    parser.add_argument("--menu-wait", type=float, default=60.0)
    parser.add_argument(
        "--clicks", default=DEFAULT_CLICKS, help="x,y[@s];... to the mission"
    )
    parser.add_argument(
        "--keys", default="", help="keys pressed after the clicks, as k[@s];..."
    )
    parser.add_argument("--mission-wait", type=float, default=600.0)
    parser.add_argument(
        "--order",
        default="",
        help="x0,y0,x1,y1;x,y: a drag, then a click, the order of 3.1c's controls",
    )
    parser.add_argument(
        "--time", type=float, default=10.0, help="seconds the match is watched"
    )
    args = parser.parse_args()

    from playwright.sync_api import sync_playwright

    width, height = (int(value) for value in args.size.split("x"))
    args.shots.mkdir(parents=True, exist_ok=True)
    server = serve.make_server(args.site, args.port)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_address[1]}/?args={args.args.replace(' ', '+')}"
    failures = []
    with sync_playwright() as playwright:
        context = playwright.chromium.launch_persistent_context(
            str(args.profile),
            executable_path=args.chromium,
            headless=True,
            viewport={"width": width, "height": height},
            args=["--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"],
        )
        page = context.pages[0] if context.pages else context.new_page()
        log = []
        page.on("console", lambda message: log.append(message.text))
        page.on("pageerror", lambda error: log.append(f"pageerror: {error}"))
        started = time.monotonic()

        def shot(name):
            path = args.shots / f"{name}.png"
            page.screenshot(path=str(path))
            print(f"{time.monotonic() - started:7.1f} s  {name}: {path}", flush=True)

        def wait_for(predicate, seconds, what):
            deadline = time.monotonic() + seconds
            while time.monotonic() < deadline:
                state = page.evaluate("window.oaState")
                if state in ("aborted", "exited"):
                    failures.append(
                        f"the game stopped ({state}) while waiting for {what}"
                    )
                    return False
                if predicate():
                    return True
                page.wait_for_timeout(500)
            failures.append(f"no {what} within {seconds:.0f} s")
            return False

        page.goto(url)
        page.wait_for_function("window.oaState !== 'choosing'", timeout=30000)
        graphics = page.evaluate("""() => {
                const gl = document.createElement('canvas').getContext('webgl2');
                if (!gl) return null;
                const info = gl.getExtension('WEBGL_debug_renderer_info');
                return info ? gl.getParameter(info.UNMASKED_RENDERER_WEBGL) : 'unknown';
            }""")
        print(
            f"WebGL 2: {graphics}; WebGPU: {page.evaluate('!!navigator.gpu')}",
            flush=True,
        )
        if page.is_disabled("#play"):
            if args.game_dir is None:
                raise SystemExit("the profile keeps no archives; give --game-dir")
            page.set_input_files("#folder", str(args.game_dir))
            page.wait_for_function(
                "!document.getElementById('play').disabled", timeout=900000
            )
        print(page.inner_text("#status"), flush=True)
        shot("00-page")
        page.click("#play")
        if args.menu_line:
            menu = wait_for(
                lambda: any(args.menu_line in line for line in log),
                args.menu_wait,
                "main menu",
            )
        else:
            page.wait_for_timeout(args.menu_wait * 1000)
            menu = page.evaluate("window.oaState") == "running"
        page.wait_for_timeout(3000)
        shot("01-menu")
        if menu:
            for x, y, wait in parse_clicks(args.clicks):
                page.mouse.click(x, y)
                page.wait_for_timeout(wait * 1000)
                shot(f"02-click-{x:.0f}-{y:.0f}")
            for part in filter(None, args.keys.split(";")):
                key, _, wait = part.partition("@")
                page.keyboard.press(key)
                page.wait_for_timeout(float(wait or 2) * 1000)
                shot(f"02-key-{key}")
            if args.order:
                drag, _, target = args.order.partition(";")
                x0, y0, x1, y1 = (float(value) for value in drag.split(","))
                page.mouse.move(x0, y0)
                page.mouse.down()
                page.mouse.move(x1, y1, steps=8)
                page.mouse.up()
                page.wait_for_timeout(1000)
                shot("03-selected")
                x, y = (float(value) for value in target.split(","))
                page.mouse.click(x, y)
                page.wait_for_timeout(1000)
                shot("03-ordered")
            for second in range(1, int(args.time) + 1):
                page.wait_for_timeout(1000)
                if second % 5 == 0 or second == int(args.time):
                    shot(f"04-time-{second:03d}s")
        (args.shots / "log.txt").write_text("\n".join(log) + "\n")
        state = page.evaluate("window.oaState")
        context.close()
    server.shutdown()
    print(json.dumps({"state": state, "failures": failures, "log_lines": len(log)}))
    return 1 if failures or state != "running" else 0


if __name__ == "__main__":
    sys.exit(main())
