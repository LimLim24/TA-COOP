# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Check that a browser battle draws its battlefield and plays its sounds.

Plays single player in headless Chromium, opened the way the launcher opens
it, over reader-units-fixture's and reader-battlefield-fixture's made-up
archives: the Field map's features are drawn from their GAF sequences and
models and its metal patch feeds an extractor; shots fly and burst with the
weapons' own effects, the dead leave wrecks, the commander's spray shows
while it builds, the unit panel describes the selection, and the sounds of
the archives play only after a click, through Web Audio. Then it plays as
CORE, and times the battlefield drawn with some hundreds of units. Needs
`build.sh --native` and playwright; no game data.

With a folder of real archives, it plays a skirmish on --map as ARM and as
CORE instead, saves screenshots to --shots and reports what was drawn and
played and how long a frame takes.
"""

import argparse
import json
import re
import subprocess
import tempfile
import time
from pathlib import Path

from playwright.sync_api import expect, sync_playwright

import room
from check_browser import simplified_if_refused

WEB = Path(__file__).resolve().parent
BUILD = WEB.parents[2] / "build-web"

SCREEN = """([x, y]) => {
  const v = atlas.view(), r = document.getElementById("field").getBoundingClientRect();
  return [r.left + r.width / 2 + ((x - v.x) * v.scale * r.width) / v.width,
          r.top + r.height / 2 + ((y - v.y) * v.scale * r.height) / v.height];
}"""
STATUS = "() => ({fx: game.field.status(), sound: taSounds.status()})"
# Units added to the battle for the timing, and frames timed.
CROWD = 400
FRAMES = 40


def wait(page, test, arg=None, timeout=60000):
    page.wait_for_function(test, arg=arg, timeout=timeout)


def open_room(pw, chromium, link, profile):
    browser = pw.chromium.launch_persistent_context(
        profile,
        executable_path=chromium,
        headless=True,
        viewport={"width": 1400, "height": 900},
    )
    page = browser.new_page()
    errors = []
    page.on("pageerror", lambda e: errors.append(str(e)))
    page.on("dialog", lambda d: d.accept())
    page.goto(link)
    page.wait_for_selector("#room", timeout=8000)
    return browser, page, errors


def close_menu(page):
    """Leaves the main menu (public/menu.js) the room opens with."""
    menu = page.locator("#taMenu")
    try:
        menu.wait_for(state="visible", timeout=5000)
    except Exception:
        return
    page.keyboard.press("Escape")
    expect(menu).to_be_hidden()


def prepare(page, timeout=900000):
    close_menu(page)
    page.click("#sync")
    expect(page.locator("#sync")).to_be_enabled(timeout=timeout)
    assert not page.inner_text("#error"), page.inner_text("#error")


def start(page, name, side, speed="2", fog="off"):
    page.select_option("#map", name)
    expect(page.locator("#field")).to_have_attribute("data-map", name, timeout=120000)
    expect(page.locator("#battlePanel")).to_be_visible(timeout=10000)
    page.select_option("#mode", "skirmish")
    page.select_option("#sideA", side)
    page.select_option("#difficulty", "Hard")
    page.select_option("#fog", fog)
    page.select_option("#speed", speed)
    page.click("#start")
    expect(page.locator("#live")).to_be_visible(timeout=8000)
    simplified_if_refused(page)
    expect(page.locator("#result")).to_contain_text("×", timeout=20000)


def end(page):
    page.click("#end")
    expect(page.locator("#live")).to_be_hidden()


def frame_time(page):
    """Milliseconds the battlefield takes to draw, the median of FRAMES."""
    return page.evaluate(
        """n => {
          const times = [];
          for (let k = 0; k < n; k++) {
            const t = performance.now();
            atlas.repaint();
            times.push(performance.now() - t);
          }
          times.sort((a, b) => a - b);
          return times[n >> 1];
        }""",
        FRAMES,
    )


def crowd(page, count):
    """Adds copies of the battle's armed units round the view, for timing."""
    return page.evaluate(
        """count => {
          const sim = game.sim, v = atlas.view();
          const armed = sim.units.filter((u) => u.speed && u.t.canAttack);
          let id = 1e6;
          for (let k = 0; k < count; k++) {
            const from = armed[k % armed.length];
            const u = { ...from, id: ++id, queue: [], builds: [], cool: from.cool.slice() };
            u.x = v.x + ((k % 20) - 10) * 24;
            u.y = v.y + (Math.floor(k / 20) - 10) * 24;
            sim.units.push(u);
          }
          return sim.units.length;
        }""",
        count,
    )


def check_synthetic(chromium):
    with tempfile.TemporaryDirectory() as scratch:
        folder = Path(scratch) / "archives"
        subprocess.run([str(BUILD / "reader-units-fixture"), str(folder)], check=True)
        subprocess.run(
            [str(BUILD / "reader-battlefield-fixture"), str(folder)], check=True
        )
        host = room.Room(BUILD / "reader.wasm")
        try:
            link = host.start(str(folder), "solo", lambda _: None)["open"]()
            with sync_playwright() as pw:
                browser, page, errors = open_room(
                    pw, chromium, link, str(Path(scratch) / "p")
                )
                # Before any click no audio context exists and nothing plays.
                page.evaluate("() => taSounds.play('FXSELECT')")
                before = page.evaluate("() => taSounds.status()")
                assert before["state"] == "none" and not before["played"], before
                prepare(page)
                start(page, "Field", "ARM")
                fx = page.evaluate("() => game.field.status()")
                assert fx["featuresPlaced"] == 6, fx
                assert page.evaluate("() => mapData.battlefield.missing") == [
                    "NoSuchFeature"
                ]
                # The metal patch: 200 a plot over 2 x 2 plots, plus one each;
                # elsewhere the schema's SurfaceMetal, 3.
                rates = page.evaluate(
                    """() => [game.sim.extraction(game.sim.typeOf("armmex"), 496, 336),
                              game.sim.extraction(game.sim.typeOf("armmex"), 160, 160)]"""
                )
                assert (
                    abs(rates[0] - 0.804) < 1e-9 and abs(rates[1] - 0.016) < 1e-9
                ), rates
                # Features drawn from their sequences and models.
                page.evaluate("() => atlas.focus(13 * 16, 12 * 16)")
                wait(page, "() => game.field.status().features >= 3")
                assert (
                    page.evaluate("() => unitArt.sheet('FXFEAT', 'fxtree')?.frames")
                    == 2
                )
                page.click("#metalMap")
                assert page.evaluate("() => game.field.metalShown")
                page.click("#metalMap")
                # The commander: its panel, and its sounds after the clicks.
                page.keyboard.press("Control+c")
                info = page.locator("#unitInfo")
                expect(info).to_be_visible()
                expect(info).to_contain_text("Fixture ARMCOM")
                expect(info).to_contain_text("Fixture laser")
                expect(info).to_contain_text("Builds 5")
                assert page.evaluate("() => taSounds.status().state") == "running"
                wait(
                    page,
                    "() => taSounds.status().played.some((p) => p.name === 'fxselect')",
                )
                # Build an extractor on the metal patch: the spray shows while
                # the commander builds, and the finished one takes 0.804.
                page.locator('#choices [data-product="armmex"]').click()
                x, y = page.evaluate(SCREEN, [496, 336])
                page.evaluate("() => atlas.focus(496, 336)")
                x, y = page.evaluate(SCREEN, [496, 336])
                page.mouse.move(x, y)
                page.mouse.click(x, y)
                wait(
                    page,
                    "() => taSounds.status().played.some((p) => p.name === 'fxok')",
                )
                wait(page, "() => game.field.status().builders > 0", timeout=90000)
                wait(page, "() => game.field.status().particles > 0", timeout=20000)
                wait(
                    page,
                    """() => game.sim.units.some((u) => u.name === "armmex" && u.done
                       && Math.abs(u.metalMake - 0.804) < 1e-9)""",
                    timeout=120000,
                )
                # The computer's army fights: shots fly, burst, and the dead
                # leave wrecks.
                page.evaluate(
                    """() => { const c = game.sim.units.find((u) => u.i === 2 && u.t.commander);
                               atlas.focus(c.x, c.y); }"""
                )
                page.keyboard.press("Control+a")
                foe = page.evaluate(
                    "() => { const c = game.sim.units.find((u) => u.i === 2 && u.speed); return [c.x, c.y]; }"
                )
                x, y = page.evaluate(SCREEN, foe)
                page.keyboard.press("a")
                page.mouse.click(x, y)
                wait(page, "() => game.field.status().shots > 0", timeout=120000)
                wait(page, "() => game.field.status().bursts > 0", timeout=60000)
                wait(page, "() => game.field.status().wrecks > 0", timeout=180000)
                page.evaluate("() => atlas.focus(...game.field.status().wreckAt)")
                wait(page, "() => game.field.status().wrecksDrawn > 0", timeout=20000)
                played = {
                    p["name"] for p in page.evaluate("() => taSounds.status().played")
                }
                assert {"fxselect", "fxok", "fxboom"} <= played, played
                assert played & {"fxzap", "fxshot"}, played
                assert page.evaluate("() => taSounds.status().state") == "running"
                # One volume for music and sounds: the music's (music.js).
                levels = page.evaluate(
                    """() => { const m = window.TaMusic, was = [m.volume, m.muted];
                       m.volume = 0.25; const a = taSounds.status().level;
                       m.muted = true; const b = taSounds.status().level;
                       [m.volume, m.muted] = was; return [a, b, !!taSounds.control()]; }"""
                )
                assert levels == [0.25, 0, False], levels
                status = page.evaluate(STATUS)
                print(
                    "Field as ARM:",
                    json.dumps(status["fx"]),
                    sorted(played),
                    flush=True,
                )
                end(page)

                # CORE: the player's commander and its menu are CORE's.
                start(page, "Field", "CORE", fog="on")
                com = page.evaluate(
                    """() => game.sim.units.filter((u) => u.i === game.sim.owner(seat))
                       .map((u) => u.name)"""
                )
                assert com == ["corcom"], com
                page.keyboard.press("Control+c")
                expect(page.locator("#unitInfo")).to_contain_text("Fixture CORCOM")
                products = page.locator("#choices [data-product]").evaluate_all(
                    "list => list.map((b) => b.dataset.product)"
                )
                assert products == ["corsolar", "cormex", "corlab", "corllt"], products
                assert page.evaluate("() => game.sim.side(0).name") == "CORE"
                # The battlefield with some hundreds of units.
                alone = frame_time(page)
                total = crowd(page, CROWD)
                many = frame_time(page)
                print(
                    f"Field as CORE: menu {products}; a frame takes {alone:.1f} ms, "
                    f"{many:.1f} ms with {total} units",
                    flush=True,
                )
                end(page)
                assert not errors, errors
                browser.close()
        finally:
            host.stop()
    print(
        "Battlefield features, metal, shots, bursts, wrecks, spray, panel and sounds passed"
    )


def check_real(folder, chromium, name, shots):
    shots.mkdir(parents=True, exist_ok=True)
    host = room.Room(BUILD / "reader.wasm")
    profile = tempfile.TemporaryDirectory(dir="/tmp", prefix="visual-profile-")
    try:
        link = host.start(str(folder), "solo", lambda _: None)["open"]()
        with sync_playwright() as pw:
            browser, page, errors = open_room(pw, chromium, link, profile.name)
            t = time.time()
            prepare(page)
            print(
                f"Prepared in {time.time() - t:.0f} s:",
                page.inner_text("#report"),
                flush=True,
            )
            for side in ("ARM", "CORE"):
                start(page, name, side)
                field = page.evaluate(
                    "() => [mapData.battlefield.features.length, mapData.battlefield.missing]"
                )
                own = page.evaluate(
                    """() => game.sim.units.filter((u) => u.i === game.sim.owner(seat))
                       .map((u) => u.name)"""
                )
                page.keyboard.press("Control+c")
                page.wait_for_timeout(1500)
                products = page.locator("#choices [data-product]").evaluate_all(
                    "list => list.map((b) => b.dataset.product)"
                )
                page.screenshot(path=str(shots / f"{name}-{side}-start.png"))
                # The computer's army comes for the commander: watch it there.
                page.keyboard.press("Home")
                try:
                    wait(page, "() => game.field.status().shots > 0", timeout=180000)
                    page.evaluate(
                        """() => { const c = game.sim.units.find((u) => u.t.commander
                                   && u.i === game.sim.owner(seat)); atlas.focus(c.x, c.y); }"""
                    )
                    page.wait_for_timeout(300)
                except Exception:
                    print("  no shots within three minutes", flush=True)
                page.screenshot(path=str(shots / f"{name}-{side}-combat.png"))
                try:
                    wait(page, "() => game.field.status().wrecks > 0", timeout=180000)
                    page.wait_for_timeout(1500)
                    page.evaluate("() => atlas.focus(...game.field.status().wreckAt)")
                    page.wait_for_timeout(300)
                except Exception:
                    print("  no wrecks within three minutes", flush=True)
                page.screenshot(path=str(shots / f"{name}-{side}-wrecks.png"))
                page.click("#metalMap")
                page.wait_for_timeout(300)
                page.screenshot(path=str(shots / f"{name}-{side}-metal.png"))
                page.click("#metalMap")
                status = page.evaluate(STATUS)
                played = sorted({p["name"] for p in status["sound"]["played"]})
                alone = frame_time(page)
                total = crowd(page, CROWD)
                many = frame_time(page)
                page.screenshot(path=str(shots / f"{name}-{side}-crowd.png"))
                print(
                    f"{name} as {side}: own units {own}, commander menu {len(products)} "
                    f"({', '.join(products[:6])}...), {field[0]} features, missing {field[1]}; "
                    f"drawn {json.dumps(status['fx'])}; audio {status['sound']['state']}, "
                    f"played {played}; frame {alone:.1f} ms, {many:.1f} ms with {total} units",
                    flush=True,
                )
                end(page)
            assert not errors, errors
            browser.close()
    finally:
        host.stop()
        profile.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("folder", type=Path, nargs="?", help="real archives")
    parser.add_argument("--chromium")
    parser.add_argument("--map", default="AC02", help="the real map to play")
    parser.add_argument("--shots", type=Path, help="where real-data screenshots go")
    opts = parser.parse_args()
    if opts.folder:
        check_real(
            opts.folder, opts.chromium, opts.map, opts.shots or Path("visual-shots")
        )
    else:
        check_synthetic(opts.chromium)
