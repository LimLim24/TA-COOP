# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Check that the battle draws units as the engine's unit scripts pose them.

Without game data:

- the engine's animation scene (engine/bridge.cpp), whose walkers' script
  swings their legs, spins their turrets, kicks their barrels back and
  shows and hides their muzzle flash: every tick's piece words of the
  native build (oa-web-animation) and of the WebAssembly build
  (check_animation.cjs, through public/engine_host.js) must be identical;
- each unit's picture in each of those poses, drawn natively
  (reader-poses) and by reader.wasm through public/reader.js, must be
  identical byte for byte;
- the pictures must change as the script animates, and the flash's colour
  must show in some and not in others;
- with --chromium, in headless Chrome: a single-player room over the units
  fixture's archive; the page's worker plays the animation scene and
  units.js draws each pose as the battle does; the pixels must change from
  tick to tick and the flash show only when the script shows it. With
  --walkers N it then plays N walkers at once and reports how fast their
  pictures are drawn and painted.

With --game-dir and --shots (screenshots go outside the repository): the
alpha page over a game folder, on the engine: campaign mission AC02, where
the ARM commander walks, builds a kbot lab that opens and builds, and the
army attacks the CORE base, whose units walk and turrets turn and fire.

Needs the reader (build.sh --native) and the engine (engine/build.sh).

  python3 tools/coop/web/check_animation.py [--chromium PATH]
      [--game-dir FOLDER --shots DIR] [--walkers N]
"""

import argparse
import math
import subprocess
import sys
import tempfile
import time
from pathlib import Path

WEB = Path(__file__).resolve().parent
ROOT = WEB.parents[2]
BUILD = ROOT / "build-web"
OBJECT = "FXWALK"
TICKS = 150
# The flash's colour in the fixture's palette (animation_fixture.hpp
# flash_colour 252: 252, 3, 228), lit at any shade.
FLASH = (252, 3, 228)


def read_rgba(path):
    data = path.read_bytes()
    head, _, pixels = data.partition(b"\n")
    if head == b"error":
        return None
    width, height, x, y = map(int, head.split())
    assert len(pixels) == width * height * 4, path
    return width, height, x, y, pixels


def flash_pixels(pixels):
    """Pixels of the flash's hue: red and blue high, green near zero."""
    count = 0
    for at in range(0, len(pixels), 4):
        r, g, b, a = pixels[at : at + 4]
        if a and g < 12 and r > 120 and b > 100 and abs(r * 228 - b * 252) < 40 * 252:
            count += 1
    return count


def check_synthetic(work):
    """Native and WebAssembly engine and pictures, without game data."""
    data = work / "data"
    subprocess.run([str(BUILD / "reader-units-fixture"), str(data)], check=True)
    native = subprocess.run(
        [str(BUILD / "engine-native/oa-web-animation"), str(TICKS)],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    wasm_out = work / "wasm"
    subprocess.run(
        [
            "node",
            str(WEB / "check_animation.cjs"),
            str(BUILD / "reader.wasm"),
            str(BUILD / "engine-wasm"),
            str(data),
            OBJECT,
            "0",
            "2",
            str(TICKS),
            str(wasm_out),
        ],
        check=True,
    )
    wasm = (wasm_out / "lines.txt").read_text()
    native_lines, wasm_lines = native.splitlines(), wasm.splitlines()
    assert len(native_lines) == len(wasm_lines) == TICKS
    for tick, (a, b) in enumerate(zip(native_lines, wasm_lines)):
        assert a == b, f"tick {tick} differs:\n native {a[:300]}\n wasm   {b[:300]}"
    poses = len(set(line.split(" ", 2)[2] for line in native_lines))
    print(
        f"Animation scene: {TICKS} ticks of piece transforms identical natively "
        f"and in WebAssembly, {poses} distinct poses",
        flush=True,
    )

    native_out = work / "native"
    started = time.monotonic()
    subprocess.run(
        [
            str(BUILD / "reader-poses"),
            str(data),
            OBJECT,
            "0",
            "2",
            str(native_out),
        ],
        input=native,
        text=True,
        check=True,
    )
    spent = time.monotonic() - started
    names = sorted(p.name for p in native_out.glob("pose-*.rgba"))
    assert names == sorted(p.name for p in wasm_out.glob("pose-*.rgba"))
    for name in names:
        assert (native_out / name).read_bytes() == (
            wasm_out / name
        ).read_bytes(), f"{name} differs"
    first = sorted((int(n.split("-")[1]), n) for n in names if n.endswith("-1.rgba"))
    pictures = [read_rgba(native_out / n) for _, n in first]
    assert all(pictures), "a pose was not drawn"
    distinct = len({p[4] for p in pictures})
    flashes = [flash_pixels(p[4]) for p in pictures]
    shown = sum(1 for f in flashes if f)
    print(
        f"Posed pictures: {len(names)} identical natively and in WebAssembly "
        f"({spent * 1000 / len(names):.2f} ms each natively, with files); the first "
        f"walker's {len(pictures)} pictures hold {distinct} distinct images, the "
        f"flash in {shown}",
        flush=True,
    )
    assert distinct > len(pictures) // 2, "the pictures do not follow the script"
    assert 0 < shown < len(pictures), "the flash does not come and go"
    return data


PAGE_POSES = """async ([ticks, walkers, kept]) => {
  // With `kept`, units.js keeps that few pictures, so that the pictures
  // units still show are let go (closed) as new ones arrive.
  const keptBefore = unitArt.posesKept;
  if (kept) unitArt.posesKept = kept;
  const ask = (request) =>
    new Promise((answer) =>
      engineSim.ask((m) => worker.postMessage({ engine: m }), request, answer));
  const started = await ask({ op: "start",
    setup: { kind: "animation", walkers },
    plan: { seatPlayer: { host: 0 }, team: [0, 1], width: 512, height: 512 } });
  if (started.error) throw Error(started.error);
  const canvas = document.createElement("canvas");
  canvas.width = canvas.height = 96;
  const ctx = canvas.getContext("2d", { willReadFrequently: true });
  const until = async (done) => {
    for (let k = 0; k < 2000 && !done(); k++)
      await new Promise((r) => setTimeout(r, 5));
    return done();
  };
  const frames = [];
  let paint = 0, painted = 0, drawn = 0, waited = 0, kinds = 0;
  for (let tick = 1; tick <= ticks; tick++) {
    const reply = await ask({ op: "run", pieces: true,
      batches: [{ tick, orders: [], ticks: 3 }] });
    if (reply.error) throw Error(reply.error);
    const state = decodeEngineSnapshot(reply.words);
    kinds += new Set(state.units.map((u) => u.poseWords.join())).size;
    const now = performance.now();
    // As play.js draws: every unit's pose asked for, its picture painted.
    const pose = (u) => unitArt.pose(u.id, "FXWALK", 0, u, 2, 0, now);
    state.units.forEach(pose);
    const asked = performance.now();
    await until(() => state.units.every((u) => !unitArt.posing(u.id)));
    waited += performance.now() - asked;
    const begun = performance.now();
    for (const u of state.units) {
      const p = pose(u);
      if (!p) continue;
      ctx.clearRect(0, 0, 96, 96);
      ctx.drawImage(p.bitmap, 48 - p.originX / 2, 48 - p.originY / 2,
        p.bitmap.width / 2, p.bitmap.height / 2);
      drawn++;
    }
    paint += performance.now() - begun;
    painted++;
    if (kept) continue;
    const first = pose(state.units[0]);
    ctx.clearRect(0, 0, 96, 96);
    ctx.drawImage(first.bitmap, 48 - first.originX, 48 - first.originY);
    const pixels = ctx.getImageData(0, 0, 96, 96).data;
    let hash = 2166136261, flash = 0;
    for (let k = 0; k < pixels.length; k += 4) {
      hash = Math.imul(hash ^ pixels[k] ^ (pixels[k + 1] << 8) ^ (pixels[k + 2] << 16), 16777619) >>> 0;
      if (pixels[k + 3] && pixels[k + 1] < 12 && pixels[k] > 120 && pixels[k + 2] > 100) flash++;
    }
    frames.push([hash, flash]);
  }
  worker.postMessage({ engine: { op: "close", id: 0 } });
  unitArt.posesKept = keptBefore;
  return { frames, units: walkers, waited: waited / ticks, paint: paint / painted, drawn,
    kinds: kinds / ticks };
}"""


def check_page(data, chromium, walkers):
    """The page's worker plays the scene and units.js draws its poses."""
    import room
    from check_engine import close_menu
    from playwright.sync_api import sync_playwright, expect

    host = room.Room(BUILD / "reader.wasm", engine=BUILD / "engine-wasm")
    profile = tempfile.TemporaryDirectory(prefix="anim-profile-")
    try:
        shown = host.start(str(data), "solo", lambda *_: None)
        with sync_playwright() as pw:
            browser = pw.chromium.launch_persistent_context(
                profile.name, executable_path=chromium, headless=True
            )
            page = browser.new_page()
            errors = []
            page.on("pageerror", lambda e: errors.append(str(e)))
            page.goto(shown["open"]())
            page.wait_for_selector("#room", timeout=8000)
            close_menu(page)
            page.click("#sync")
            expect(page.locator("#sync")).to_be_enabled(timeout=120000)
            result = page.evaluate(PAGE_POSES, [40, 2, 0])
            frames = result["frames"]
            distinct = len({h for h, _ in frames})
            shown_flash = sum(1 for _, f in frames if f)
            print(
                f"Headless Chrome: the page's worker played the animation scene; the "
                f"first walker's picture over {len(frames)} battle ticks: {distinct} "
                f"distinct, the flash in {shown_flash}",
                flush=True,
            )
            assert distinct > len(frames) // 2, "the page's pictures do not animate"
            assert 0 < shown_flash < len(frames), "the flash does not come and go"
            # Pictures the cache let go are never drawn: a long battle
            # with many units drew closed ones and every frame threw.
            tight = page.evaluate(PAGE_POSES, [12, 4, 2])
            print(
                f"Headless Chrome, 4 walkers with 2 pictures kept: "
                f"{tight['drawn']} pictures painted, none closed",
                flush=True,
            )
            if walkers:
                many = page.evaluate(PAGE_POSES, [30, walkers, 0])
                print(
                    f"Headless Chrome, {many['units']} walkers animating at once in "
                    f"{many['kinds']:.0f} distinct poses a battle tick: "
                    f"{many['waited']:.0f} ms a battle tick for the worker to draw "
                    f"every new pose, {many['paint']:.1f} ms to paint them all on "
                    f"the page ({many['drawn']} pictures painted)",
                    flush=True,
                )
            assert not errors, errors
            browser.close()
    finally:
        host.stop()
        profile.cleanup()


# Units of one army, of the other, a unit's pieces' words, and a picture of
# part of the field.
OWN = "game.sim.units.filter((u) => u.i === game.sim.owner(seat))"
ENEMY = "game.sim.units.filter((u) => game.sim.team(u.i) !== game.sim.team(game.sim.owner(seat)))"
WORDS = "(u) => u && u.engine.poseWords ? Array.from(u.engine.poseWords).join(',') : ''"


def check_game(folder, chromium, shots):
    """AC02 from a game folder: walking, a factory, turrets."""
    import room
    from check_engine import close_menu
    from playwright.sync_api import sync_playwright, expect
    from check_browser import SCREEN
    from check_engine import settle, start, choose

    def shot(page, name, around=None):
        path = shots / f"{name}.png"
        clip = None
        if around:
            x, y = page.evaluate(SCREEN, around)
            clip = dict(x=max(0, x - 200), y=max(0, y - 150), width=400, height=300)
        page.screenshot(path=str(path), clip=clip)
        print("  screenshot", path, flush=True)

    def focus(page, unit, zoom=2.5):
        page.evaluate("([x, y]) => atlas.focus(x, y)", [unit["x"], unit["y"]])
        while page.evaluate("atlas.view().scale") < zoom:
            page.click("#plus")
        page.evaluate("([x, y]) => atlas.focus(x, y)", [unit["x"], unit["y"]])

    def changes(page, which, ticks=12):
        """Distinct piece words of the unit `which` picks over some ticks."""
        seen = set()
        for _ in range(ticks):
            settle(page, 1)
            seen.add(page.evaluate(f"({WORDS})({which})"))
        return len(seen - {""})

    shots.mkdir(parents=True, exist_ok=True)
    host = room.Room(BUILD / "reader.wasm", engine=BUILD / "engine-wasm")
    profile = tempfile.TemporaryDirectory(prefix="anim-profile-")
    try:
        shown = host.start(str(folder), "solo", lambda *_: None)
        with sync_playwright() as pw:
            browser = pw.chromium.launch_persistent_context(
                profile.name,
                executable_path=chromium,
                headless=True,
                viewport={"width": 1440, "height": 900},
            )
            page = browser.new_page()
            errors = []
            page.on("pageerror", lambda e: errors.append(str(e)))
            page.on("dialog", lambda d: d.accept())
            page.goto(shown["open"]())
            page.wait_for_selector("#room", timeout=8000)
            close_menu(page)
            page.click("#sync")
            expect(page.locator("#sync")).to_be_enabled(timeout=1800000)
            choose(page, "AC02")
            start(page, "campaign")
            commander = f"{OWN}.find((u) => u.t.commander)"
            com = page.evaluate(commander)
            focus(page, com)
            settle(page, 3)
            page.wait_for_timeout(800)
            posed = page.evaluate("[game.posed, game.models]")
            print(f"  AC02: {posed[0]} of {posed[1]} models drawn posed")
            assert posed[0] > 0, "no unit was drawn posed"
            shot(page, "ac02-commander-standing", [com["x"], com["y"]])

            # The commander walks: its legs' pieces move.
            page.keyboard.press("Control+c")
            page.keyboard.press("m")
            target = [com["x"] + 160, com["y"] + 40]
            page.mouse.click(*page.evaluate(SCREEN, target))
            walking = changes(page, commander)
            com = page.evaluate(commander)
            focus(page, com)
            page.wait_for_timeout(500)
            shot(page, "ac02-commander-walking", [com["x"], com["y"]])
            print(f"  the commander walking: {walking} distinct poses in 12 ticks")
            assert walking > 3, "the commander's walk does not animate"

            # A kbot lab: the commander builds it, then it opens and builds.
            page.keyboard.press("Control+c")
            menu = page.locator("#choices [data-product]")
            expect(menu.first).to_be_visible(timeout=10000)
            lab = None
            for _ in range(4):
                names = menu.evaluate_all("bs => bs.map((b) => b.dataset.product)")
                lab = next((n for n in names if n.endswith("lab")), None)
                if lab:
                    break
                page.keyboard.press(".")
                page.wait_for_timeout(300)
            assert lab, names
            page.click(f'#choices [data-product="{lab}"]')
            com = page.evaluate(commander)
            site = [com["x"] + 120, com["y"] - 80]
            page.mouse.move(*page.evaluate(SCREEN, site))
            page.mouse.click(*page.evaluate(SCREEN, site))
            focus(page, {"x": site[0], "y": site[1]})
            page.wait_for_function(
                "n => game.sim.units.some((u) => u.name === n)", arg=lab, timeout=120000
            )
            settle(page, 20)
            shot(page, "ac02-lab-building", site)
            nano = changes(page, commander, 10)
            print(f"  the commander building: {nano} distinct poses in 10 ticks")
            page.wait_for_function(
                "n => game.sim.units.some((u) => u.name === n && u.done)",
                arg=lab,
                timeout=900000,
                polling=1000,
            )
            factory = f"game.sim.units.find((u) => u.name === {lab!r} && u.done)"
            built = page.evaluate(factory)
            page.mouse.click(*page.evaluate(SCREEN, [built["x"], built["y"]]))
            menu = page.locator("#choices [data-product]")
            expect(menu.first).to_be_visible(timeout=10000)
            first = menu.first.get_attribute("data-product")
            page.click(f'#choices [data-product="{first}"]')
            opening = changes(page, factory, 30)
            shot(page, "ac02-lab-open", [built["x"], built["y"]])
            print(f"  the lab building a {first}: {opening} distinct poses in 30 ticks")
            assert opening > 1, "the factory does not open"
            page.wait_for_function(
                "([n, x, y]) => game.sim.units.some((u) => u.name === n && !u.done)",
                arg=[first, built["x"], built["y"]],
                timeout=120000,
            )
            settle(page, 30)
            shot(page, "ac02-lab-making", [built["x"], built["y"]])

            # The army attacks: the CORE turrets turn and fire, its units walk.
            page.keyboard.press("Escape")
            page.click("#army")
            target = page.evaluate(f"""() => {{
                const own = {OWN}.filter((u) => u.speed);
                const cx = own.reduce((s, u) => s + u.x, 0) / own.length,
                  cy = own.reduce((s, u) => s + u.y, 0) / own.length;
                return {ENEMY}.sort((a, b) => (a.x - cx) ** 2 + (a.y - cy) ** 2
                  - (b.x - cx) ** 2 - (b.y - cy) ** 2)[0];
            }}""")
            page.keyboard.press("a")
            page.mouse.click(*page.evaluate(SCREEN, [target["x"], target["y"]]))
            turned = 0
            for _ in range(160):
                settle(page, 3)
                if page.evaluate("game.sim.shots.length"):
                    break
            enemy_poses = {}
            for _ in range(20):
                settle(page, 1)
                for unit in page.evaluate(
                    f"{ENEMY}.map((u) => [u.id, u.name, u.speed, ({WORDS})(u)])"
                ):
                    enemy_poses.setdefault((unit[0], unit[1], unit[2]), set()).add(
                        unit[3]
                    )
            turned = sorted(
                {
                    name
                    for (_, name, speed), seen in enemy_poses.items()
                    if len(seen) > 1 and not speed
                }
            )
            walked = sorted(
                {
                    name
                    for (_, name, speed), seen in enemy_poses.items()
                    if len(seen) > 1 and speed
                }
            )
            # The fight, around the CORE unit nearest the army's leader.
            fight = page.evaluate(f"""() => {{
                const own = {OWN}.filter((u) => u.speed);
                const a = own[0] || {{ x: 0, y: 0 }};
                return {ENEMY}.sort((p, q) => (p.x - a.x) ** 2 + (p.y - a.y) ** 2
                  - (q.x - a.x) ** 2 - (q.y - a.y) ** 2)[0] || a;
            }}""")
            focus(page, fight, 1.5)
            page.wait_for_timeout(500)
            shot(page, "ac02-combat")
            print(f"  CORE structures whose pieces moved: {' '.join(turned) or 'none'}")
            print(f"  CORE units whose pieces moved: {' '.join(walked) or 'none'}")
            assert turned or walked, "no CORE unit animated"
            assert not errors, errors
            browser.close()
    finally:
        host.stop()
        profile.cleanup()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--chromium")
    parser.add_argument("--game-dir", type=Path)
    parser.add_argument("--shots", type=Path)
    parser.add_argument("--walkers", type=int, default=0)
    parser.add_argument("--keep", type=Path, help="a folder to keep the pictures in")
    opts = parser.parse_args()
    if opts.game_dir and not (opts.shots and opts.chromium):
        parser.error("--game-dir needs --shots and --chromium")
    if opts.shots and ROOT in opts.shots.resolve().parents:
        parser.error("keep screenshots of game art outside the repository")
    for needed in (
        "reader.wasm",
        "reader-poses",
        "reader-units-fixture",
        "engine-native/oa-web-animation",
        "engine-wasm/oa-web-bridge.wasm",
    ):
        if not (BUILD / needed).is_file():
            parser.error(
                f"{BUILD / needed} is missing: run build.sh --native and engine/build.sh"
            )
    sys.path.insert(0, str(WEB))
    with tempfile.TemporaryDirectory(prefix="anim-check-") as temporary:
        work = opts.keep or Path(temporary)
        data = check_synthetic(work)
        if opts.chromium:
            check_page(data, opts.chromium, opts.walkers)
        else:
            print("Headless Chrome: not run (no --chromium)")
    if opts.game_dir:
        check_game(opts.game_dir, opts.chromium, opts.shots)
    else:
        print("Game data: not run (no --game-dir)")
    print("Animation checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
