# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Play single-player battles in headless Chrome on the engine's own simulation.

Opens a single-player room over a game folder, as the launcher does, with
the engine module that tools/coop/web/engine/build.sh builds, and plays
through the alpha page with its own controls:

- a skirmish against the computer player: the commander places a
  structure from its build menu, then walks across that structure's far
  side, and its path must go round it; the computer player must build;
- campaign mission AC02: the army attacks the CORE base, and enemy units
  must lose health or die to the engine's weapons.

The game folder is the player's own and is read in place; its archives are
copied into the browser profile's private storage only. Screenshots go to
--shots, which must be outside the repository. Needs the reader
(build.sh --native) and the engine (engine/build.sh).

  python3 tools/coop/web/check_engine.py FOLDER --chromium PATH --shots DIR
"""

import argparse
import math
import sys
import tempfile
import time
from pathlib import Path

from playwright.sync_api import sync_playwright, expect

import room
import server
from check_browser import SCREEN

WEB = Path(__file__).resolve().parent
OWN = "game.sim.units.filter((u) => u.i === game.sim.owner(seat))"
ENEMY = "game.sim.units.filter((u) => game.sim.team(u.i) !== game.sim.team(game.sim.owner(seat)))"


def close_menu(page):
    """Leaves the main menu (public/menu.js) the room opens with."""
    menu = page.locator("#taMenu")
    try:
        menu.wait_for(state="visible", timeout=5000)
    except Exception:
        return
    page.keyboard.press("Escape")
    expect(menu).to_be_hidden()


def shot(page, shots, name):
    path = shots / f"{name}.png"
    page.screenshot(path=str(path))
    print("  screenshot", path, flush=True)


def settle(page, ticks, timeout=120000):
    """Wait until the engine's state shows `ticks` more battle ticks."""
    target = page.evaluate("game.sim.settled") + ticks
    page.wait_for_function(
        "t => game.sim.settled >= t", arg=target, timeout=timeout, polling=200
    )


def start(page, mode, difficulty="Medium"):
    page.select_option("#mode", mode)
    page.select_option("#difficulty", difficulty)
    page.select_option("#speed", "2")
    # No fog, so that the screenshots show the computer's base.
    page.select_option("#fog", "off")
    page.click("#start")
    expect(page.locator("#live")).to_be_visible(timeout=8000)
    page.wait_for_function(
        "() => game && game.sim.kind === 'engine' && game.sim.settled > 0",
        timeout=120000,
        polling=250,
    )
    started = page.evaluate(
        "[game.sim.units.length, game.sim.objective, document.querySelector('footer').textContent]"
    )
    # The footer tells what the engine's simulation plays, and does not say
    # that it is missing.
    assert "need the engine module" not in started[2], started[2]
    print(f"  {mode} on the engine: {started[0]} units; {started[1]}; {started[2]}")


def choose(page, name):
    page.select_option("#map", name)
    expect(page.locator("#field")).to_have_attribute("data-map", name, timeout=60000)
    expect(page.locator("#battlePanel")).to_be_visible(timeout=10000)


# A site near a point that the engine refuses for a type while no
# structure stands on it: a slope, water, a feature or the map's edge.
REFUSED_SITE = """async ([name, x, y]) => {
  const s = game.sim, t = s.typeOf(name);
  const answer = async (site) => {
    for (let k = 0; k < 400; k++) {
      const a = s.placeable(t, site);
      if (a !== undefined) return a;
      await new Promise((r) => setTimeout(r, 10));
    }
    return undefined;
  };
  const W = mapData.world.width, H = mapData.world.height;
  for (let r = 64; r < 2400; r += 48)
    for (let k = 0; k < 24; k++) {
      const a = (k / 24) * 2 * Math.PI;
      const at = { x: Math.round(x + r * Math.cos(a)), y: Math.round(y + r * Math.sin(a)) };
      if (at.x < 0 || at.y < 0 || at.x >= W || at.y >= H) continue;
      const site = s.site(t, at);
      if (s.blocked(site)) continue;
      if ((await answer(site)) === false) return [at.x, at.y];
    }
  return null;
}"""


def refused_by_engine(page, name, com):
    """The ghost asks the engine: a site the engine refuses is red and takes
    no click, though no structure stands on it."""
    at = page.evaluate(REFUSED_SITE, [name, com["x"], com["y"]])
    assert at, "no site the engine refuses near the commander"
    before = page.evaluate(
        "name => game.sim.units.filter((u) => u.name === name).length", name
    )
    page.evaluate("([x, y]) => atlas.focus(x, y)", at)
    page.mouse.move(*page.evaluate(SCREEN, at))
    page.mouse.click(*page.evaluate(SCREEN, at))
    expect(page.locator("#hint")).to_contain_text("Cannot build")
    settle(page, 20)
    after = page.evaluate(
        "name => game.sim.units.filter((u) => u.name === name).length", name
    )
    assert after == before, "a structure was started on a refused site"
    print(
        f"  the engine refuses {name} at {at[0]},{at[1]}: the ghost is red and takes no click"
    )
    page.keyboard.press("Home")
    page.click(f'#choices [data-product="{name}"]')


def build_and_walk_round(page, shots):
    """Place a structure, then walk the commander through where it stands."""
    page.keyboard.press("Home")
    menu = page.locator("#choices [data-product]")
    expect(menu.first).to_be_visible(timeout=10000)
    names = menu.evaluate_all("bs => bs.map((b) => b.dataset.product)")
    # A solar collector or the first entry: a structure of a few cells.
    name = next((n for n in names if n.endswith("solar")), names[0])
    page.click(f'#choices [data-product="{name}"]')
    com = page.evaluate(f"{OWN}.find((u) => u.t.commander)")
    refused_by_engine(page, name, com)
    site = [com["x"] + 112, com["y"]]
    page.mouse.move(*page.evaluate(SCREEN, site))
    page.mouse.click(*page.evaluate(SCREEN, site))
    page.wait_for_function(
        "name => game.sim.units.some((u) => u.name === name)",
        arg=name,
        timeout=60000,
        polling=200,
    )
    shot(page, shots, "skirmish-frame")
    page.wait_for_function(
        "name => game.sim.units.some((u) => u.name === name && u.done)",
        arg=name,
        timeout=180000,
        polling=500,
    )
    built = page.evaluate("name => game.sim.units.find((u) => u.name === name)", name)
    print(f"  built {built['title']} at {built['x']:.0f},{built['y']:.0f}")
    # Through the structure to its far side: a straight walk would cross it.
    com = page.evaluate(f"{OWN}.find((u) => u.t.commander)")
    far = [2 * built["x"] - com["x"], 2 * built["y"] - com["y"]]
    page.keyboard.press("Control+c")
    page.keyboard.press("m")
    page.mouse.click(*page.evaluate(SCREEN, far))
    path = []
    half = max(built["t"]["footprint"]) * 8
    for _ in range(400):
        settle(page, 2)
        at = page.evaluate(f"{OWN}.find((u) => u.t.commander)")
        path.append((at["x"], at["y"]))
        if math.dist(path[-1], far) < 24:
            break
    shot(page, shots, "skirmish-walked-round")
    closest = min(math.dist(p, (built["x"], built["y"])) for p in path)

    # The straight line's farthest point from it, against the path's.
    def off_line(p):
        (ax, ay), (bx, by) = (com["x"], com["y"]), far
        return abs((bx - ax) * (ay - p[1]) - (ax - p[0]) * (by - ay)) / math.dist(
            (ax, ay), (bx, by)
        )

    detour = max(off_line(p) for p in path)
    print(
        f"  walk: {len(path)} samples, ends {math.dist(path[-1], far):.0f} px from the point, "
        f"never nearer the structure's centre than {closest:.0f} px "
        f"(half its footprint is {half}), {detour:.0f} px off the straight line"
    )
    assert math.dist(path[-1], far) < 48, "the commander did not arrive"
    assert closest >= half, "the commander walked through the structure"
    assert detour >= half, "the path did not go round"


def computer_builds(page, shots):
    """The computer player's base grows."""
    page.evaluate("game.sim.wantPieces = false")
    before = page.evaluate(f"{ENEMY}.length")
    page.wait_for_function(
        f"n => {ENEMY}.length > n + 2", arg=before, timeout=240000, polling=1000
    )
    enemy = page.evaluate(f"{ENEMY}.map((u) => u.name)")
    print(
        f"  the computer player has {len(enemy)} units: {' '.join(sorted(set(enemy)))}"
    )
    com = page.evaluate(f"{ENEMY}.find((u) => u.t.commander)")
    page.evaluate("([x, y]) => atlas.focus(x, y)", [com["x"], com["y"]])
    page.wait_for_timeout(1500)
    shot(page, shots, "skirmish-computer-base")


def attack(page, shots):
    """The army attacks the nearest enemy; the enemy takes damage."""
    hp = f"{ENEMY}.reduce((s, u) => s + u.hp, 0)"
    before = page.evaluate(f"[{ENEMY}.length, {hp}]")
    page.click("#army")
    army = page.evaluate(f"{OWN}.filter((u) => u.speed && !u.t.commander).length")
    target = page.evaluate(f"""() => {{
        const own = {OWN}.filter((u) => u.speed);
        const cx = own.reduce((s, u) => s + u.x, 0) / own.length,
          cy = own.reduce((s, u) => s + u.y, 0) / own.length;
        return {ENEMY}.sort((a, b) => (a.x - cx) ** 2 + (a.y - cy) ** 2 - (b.x - cx) ** 2 - (b.y - cy) ** 2)[0];
    }}""")
    page.evaluate("([x, y]) => atlas.focus(x, y)", [target["x"], target["y"]])
    page.wait_for_timeout(300)
    page.keyboard.press("a")
    page.mouse.click(*page.evaluate(SCREEN, [target["x"], target["y"]]))
    print(
        f"  {army} units ordered to attack {target['title']} at {target['x']:.0f},{target['y']:.0f}"
    )
    seen_shots = 0
    for _ in range(240):
        settle(page, 5)
        seen_shots = max(seen_shots, page.evaluate("game.sim.shots.length"))
        now = page.evaluate(f"[{ENEMY}.length, {hp}]")
        if now[0] < before[0] or now[1] < before[1] - 200:
            break
    page.evaluate("([x, y]) => atlas.focus(x, y)", [target["x"], target["y"]])
    page.wait_for_timeout(600)
    shot(page, shots, "ac02-combat")
    print(
        f"  enemy units {before[0]} -> {now[0]}, enemy health {before[1]:.0f} -> {now[1]:.0f}, "
        f"up to {seen_shots} shots in flight"
    )
    assert now[0] < before[0] or now[1] < before[1], "no enemy took damage"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("folder", type=Path)
    parser.add_argument("--chromium")
    parser.add_argument("--wasm", type=Path, default=Path("build-web/reader.wasm"))
    parser.add_argument("--engine", type=Path, default=server.ENGINE)
    parser.add_argument("--shots", type=Path, required=True)
    parser.add_argument(
        "--profile", type=Path, help="a browser profile to keep between runs"
    )
    parser.add_argument("--skirmish", default="Metal Heck")
    parser.add_argument("--mission", default="AC02")
    opts = parser.parse_args()
    if WEB.parents[2] in opts.shots.resolve().parents:
        parser.error("keep screenshots of game art outside the repository")
    for file in server.ENGINE_FILES.values():
        if not (opts.engine / file[0]).is_file():
            parser.error(f"{opts.engine / file[0]} is missing: run engine/build.sh")
    opts.shots.mkdir(parents=True, exist_ok=True)
    temporary = None if opts.profile else tempfile.TemporaryDirectory()
    profile = opts.profile or Path(temporary.name)
    host = room.Room(opts.wasm, engine=opts.engine)
    try:
        shown = host.start(str(opts.folder), "solo", print)
        with sync_playwright() as pw:
            browser = pw.chromium.launch_persistent_context(
                str(profile),
                executable_path=opts.chromium,
                headless=True,
                viewport={"width": 1440, "height": 900},
            )
            page = browser.new_page()
            errors = []
            page.on("pageerror", lambda e: errors.append(str(e)))
            page.on("dialog", lambda d: d.accept())
            page.on(
                "console",
                lambda m: m.type in ("error", "warning")
                and print("  console:", m.text),
            )
            page.goto(shown["open"]())
            page.wait_for_selector("#room", timeout=8000)
            started = time.monotonic()
            close_menu(page)
            page.click("#sync")
            expect(page.locator("#sync")).to_be_enabled(timeout=1800000)
            print(
                f"Prepared in {time.monotonic() - started:.0f} s:",
                page.inner_text("#report"),
                flush=True,
            )
            listed = page.locator("#map option").evaluate_all(
                "opts=>opts.map(o=>o.value)"
            )

            print("Skirmish on", opts.skirmish, flush=True)
            assert opts.skirmish in listed, listed[:20]
            choose(page, opts.skirmish)
            start(page, "skirmish")
            shot(page, opts.shots, "skirmish-start")
            build_and_walk_round(page, opts.shots)
            computer_builds(page, opts.shots)
            page.click("#end")
            expect(page.locator("#live")).to_be_hidden()

            print("Campaign mission", opts.mission, flush=True)
            choose(page, opts.mission)
            start(page, "campaign")
            page.keyboard.press("Home")
            page.wait_for_timeout(800)
            shot(page, opts.shots, "ac02-start")
            attack(page, opts.shots)
            page.click("#end")
            expect(page.locator("#live")).to_be_hidden()
            assert not errors, errors
            browser.close()
        print("Engine battles in the browser passed")
    finally:
        host.stop()
        if temporary:
            temporary.cleanup()
    return 0


if __name__ == "__main__":
    sys.exit(main())
