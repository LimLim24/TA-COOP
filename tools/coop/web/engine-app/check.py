# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Play the game built for WebAssembly in headless Chrome over a game folder.

Serves build-web/engine-app/site (build.sh) with serve.py, opens it in Chrome
with an on-disk profile, so that the origin-private file system keeps the
archives, gives the page the game folder through its folder picker (the
first time only), presses Play and follows the game through these stages,
saving a screenshot of each in --shots and timing each from the game's own
log (window.oaGameLog()):

1. menu:     the game's main menu, after the first-run window's Skip.
2. keys:     S at the main menu opens SINGLE PLAYER, Escape goes back.
3. sound:    the page's audio context runs and SDL fills it with sound.
4. skirmish: (--skirmish) Skirmish, then Start, from the game's own menus;
             the match is watched for --time seconds.
5. campaign: (--campaign) New Campaign and the first ARM mission's Start;
             the match is watched for --time seconds.

The page's memory (the proportional set size of Chrome's processes, read
from /proc through psutil when it is installed) is sampled each second and
its peak reported, with the game's own timings. The check exits non-zero
when the page or the game stops, or a stage does not come in time.
Screenshots are for a person to look at: the check does not judge pictures.
The game folder is read by the browser in place and kept only in the
profile's private storage; nothing of it is written elsewhere.

    python3 tools/coop/web/engine-app/check.py --game-dir "/path/to/Total Annihilation" \\
        --chromium /usr/bin/google-chrome --profile /tmp/oa-profile --shots /tmp/oa-shots \\
        [--skirmish] [--campaign]
"""

import argparse
import json
import re
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import serve  # noqa: E402

# Where the stages click, in the page's pixels at its 1280x800 size: the
# first-run window's Skip; SINGLE PLAYER's New Campaign and Skirmish; the
# skirmish setup's Start; the campaign's ARM side and its Start buttons.
SKIP = (38, 782)
NEW_CAMPAIGN = (950, 242)
SKIRMISH = (950, 312)
SKIRMISH_START = (1022, 742)
CAMPAIGN_STEPS = ((995, 718), (1020, 745))


class MemorySampler(threading.Thread):
    """The summed proportional set size of the Chrome processes on a profile."""

    def __init__(self, profile):
        super().__init__(daemon=True)
        self.profile = str(profile)
        self.peak = self.now = 0
        self.running = True

    def run(self):
        try:
            import psutil
        except ImportError:
            return
        while self.running:
            total = 0
            for process in psutil.process_iter(["cmdline"]):
                command = " ".join(process.info["cmdline"] or [])
                # Chrome's own browser process on the profile; its helpers
                # (renderer, GPU, utilities) are counted as its children.
                if f"--user-data-dir={self.profile}" not in command:
                    continue
                if "--type=" in command:
                    continue
                for member in [process, *process.children(recursive=True)]:
                    try:
                        total += member.memory_full_info().pss
                    except psutil.Error:
                        pass
            self.now = total
            self.peak = max(self.peak, total)
            time.sleep(1)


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
    parser.add_argument("--args", default="", help="the game's extra options")
    parser.add_argument("--skirmish", action="store_true", help="play a skirmish")
    parser.add_argument(
        "--campaign", action="store_true", help="play the first ARM mission"
    )
    parser.add_argument(
        "--time", type=float, default=30.0, help="seconds each match is watched"
    )
    parser.add_argument(
        "--load-wait", type=float, default=600.0, help="seconds a match may load"
    )
    args = parser.parse_args()

    from playwright.sync_api import sync_playwright

    args.shots.mkdir(parents=True, exist_ok=True)
    server = serve.make_server(args.site, args.port)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    query = f"?args={args.args.replace(' ', '+')}" if args.args else ""
    url = f"http://127.0.0.1:{server.server_address[1]}/{query}"
    memory = MemorySampler(args.profile)
    memory.start()
    report = {"failures": [], "timings_ms": {}, "checks": {}}
    with sync_playwright() as playwright:
        context = playwright.chromium.launch_persistent_context(
            str(args.profile),
            executable_path=args.chromium,
            headless=True,
            viewport={"width": 1280, "height": 800},
            args=["--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"],
        )
        page = context.pages[0] if context.pages else context.new_page()
        console = []
        page.on("console", lambda message: console.append(message.text))
        page.on("pageerror", lambda error: console.append(f"pageerror: {error}"))
        started = time.monotonic()

        def say(line):
            print(
                f"{time.monotonic() - started:7.1f} s  {line}"
                f"  [{memory.now / 2**20:.0f} MB]",
                flush=True,
            )

        def shot(name):
            path = args.shots / f"{name}.png"
            page.screenshot(path=str(path))
            say(f"{name}: {path}")

        def game_log():
            return page.evaluate("window.oaGameLog ? window.oaGameLog() : ''")

        def wait_for(pattern, seconds, what):
            deadline = time.monotonic() + seconds
            while time.monotonic() < deadline:
                if page.evaluate("window.oaState") in ("aborted", "exited"):
                    report["failures"].append(f"the game stopped waiting for {what}")
                    return None
                found = re.findall(pattern, game_log())
                if found:
                    return found[-1]
                page.wait_for_timeout(500)
            report["failures"].append(f"no {what} within {seconds:.0f} s")
            return None

        def lines_since(text):
            return game_log().count(text)

        page.goto(url)
        page.wait_for_function(
            "['ready', 'unsupported'].includes(window.oaState)", timeout=120000
        )
        if page.evaluate("window.oaState") == "unsupported":
            raise SystemExit(f"unsupported: {page.inner_text('#status')}")
        if page.is_visible("#choose"):
            if args.game_dir is None:
                raise SystemExit("the profile keeps no archives; give --game-dir")
            page.set_input_files("#folder", str(args.game_dir))
            page.wait_for_function(
                "!document.getElementById('ready').hidden", timeout=1800000
            )
            report["timings_ms"]["keep_folder"] = round(
                (time.monotonic() - started) * 1000
            )
        say(page.inner_text("#status"))
        shot("00-page")
        if page.locator("#fullscreen").count():
            page.uncheck("#fullscreen")
        page.click("#play")
        page.wait_for_function("window.oaState !== 'loading'", timeout=120000)
        report["timings_ms"].update(page.evaluate("window.oaTimes || {}"))

        # 1. The main menu, after the first-run window if it shows.
        menu = wait_for(r"main menu first frame (\d+)", 120, "main menu")
        if menu:
            report["timings_ms"]["game_main_menu"] = int(menu)
        page.wait_for_timeout(2000)
        if "first-run: showing" in game_log() and "first-run: done" not in game_log():
            shot("01-first-run")
            page.mouse.click(*SKIP)
            page.wait_for_timeout(2000)
        shot("01-menu")

        # 2. Keys: S opens SINGLE PLAYER, Escape goes back to the main menu.
        menus = lines_since("screen main menu begin")
        page.keyboard.press("s")
        single = wait_for(r"screen single player first frame", 20, "S key")
        shot("02-key-s")
        page.keyboard.press("Escape")
        page.wait_for_timeout(1500)
        back = lines_since("screen main menu begin") > menus
        shot("02-key-escape")
        report["checks"]["key_s_opens_single_player"] = bool(single)
        report["checks"]["key_escape_goes_back"] = back
        if not back:
            report["failures"].append("Escape did not go back to the main menu")

        # 3. Sound: the context runs and SDL's samples are not silent.
        page.evaluate("""() => {
            const node = Module.SDL3?.audio_playback?.scriptProcessorNode;
            window.oaSound = { calls: 0, loud: 0 };
            if (!node) return;
            const fill = node.onaudioprocess;
            node.onaudioprocess = (event) => {
              fill(event);
              const samples = event.outputBuffer.getChannelData(0);
              oaSound.calls++;
              if (samples.some((value) => Math.abs(value) > 0.001)) oaSound.loud++;
            };
        }""")
        page.wait_for_timeout(3000)
        sound = page.evaluate(
            "({state: Module.SDL3?.audioContext?.state, ...window.oaSound})"
        )
        report["checks"]["sound"] = sound
        if sound.get("state") != "running" or not sound.get("calls"):
            report["failures"].append(f"no sound: {sound}")

        def watch(name):
            for second in range(5, int(args.time) + 1, 5):
                page.wait_for_timeout(5000)
                if second % 15 == 0 or second == int(args.time):
                    shot(f"{name}-{second:03d}s")

        # 4. A skirmish from the game's own menus.
        if args.skirmish:
            page.keyboard.press("s")
            wait_for(r"screen single player first frame", 20, "single player")
            page.mouse.click(*SKIRMISH)
            wait_for(r"screen skirmish first frame", 20, "skirmish setup")
            shot("04-skirmish-setup")
            clicked = time.monotonic()
            page.mouse.click(*SKIRMISH_START)
            if wait_for(r"Offline match world prepared", args.load_wait, "skirmish"):
                report["timings_ms"]["skirmish_load"] = round(
                    (time.monotonic() - clicked) * 1000
                )
            watch("04-skirmish")

        # 5. The first ARM mission from the campaign menus.
        if args.campaign:
            if args.skirmish:
                page.keyboard.press("F2")
                page.wait_for_timeout(1000)
                shot("05-game-menu")
                report["checks"]["campaign_after_skirmish"] = "not run"
            else:
                page.keyboard.press("s")
                wait_for(r"screen single player first frame", 20, "single player")
                page.mouse.click(*NEW_CAMPAIGN)
                page.wait_for_timeout(2000)
                for x, y in CAMPAIGN_STEPS:
                    clicked = time.monotonic()
                    page.mouse.click(x, y)
                    page.wait_for_timeout(2500)
                    shot(f"05-campaign-{x}-{y}")
                if wait_for(
                    r"match world prepared|mission .* prepared",
                    args.load_wait,
                    "mission",
                ):
                    report["timings_ms"]["mission_load"] = round(
                        (time.monotonic() - clicked) * 1000
                    )
                watch("05-campaign")

        report["checks"]["first_run_shown"] = "first-run: showing" in game_log()
        # The game's own folder is written back to the browser's storage
        # every few seconds; once more now, so the next visit finds it.
        page.evaluate("window.oaSaveUserFolder && window.oaSaveUserFolder()")
        (args.shots / "console.txt").write_text("\n".join(console) + "\n")
        (args.shots / "game.log").write_text(game_log())
        report["state"] = page.evaluate("window.oaState")
        report["reads"] = page.evaluate("window.oaReads")
        context.close()
    server.shutdown()
    memory.running = False
    report["peak_memory_mb"] = round(memory.peak / 2**20)
    print(json.dumps(report, indent=1))
    return 1 if report["failures"] or report["state"] != "running" else 0


if __name__ == "__main__":
    sys.exit(main())
