# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Play campaigns, briefings and saved games in the page (public/campaign.js).

Opens a single-player room in headless Chrome over a folder, prepares its
files and, on the engine's simulation (build-web/engine-wasm, built by
tools/coop/web/engine/build.sh):

- lists the campaigns the archives hold;
- opens each mission's briefing with a click, which shows its text and plays
  its narration, and starts it from there; the battle runs the engine, its
  objective comes from the mission's conditions and its builders' menus
  hold only the types the mission's use-only file allows;
- wins the first mission where the check can (the made-up campaign's
  MoveUnitToRadius, or ARM's first mission by walking to the gate), which
  the browser remembers and offers the next mission for;
- saves a mission as it plays, ends it, loads the save from the list and
  holds the loaded match's digest to the saved one; deletes the save.

With no folder it plays the made-up campaign oa-web-campaign-fixture writes
(no game data). With a folder it plays ARM missions 1, 2 and 3 and CORE's
first mission. --shots DIR keeps screenshots.

  python3 tools/coop/web/check_campaign_page.py [FOLDER] --chromium PATH [--shots DIR]
"""

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from playwright.sync_api import expect, sync_playwright

WEB = Path(__file__).resolve().parent
ROOT = WEB.parents[2]
sys.path.insert(0, str(WEB))
import room  # noqa: E402
from check_engine import close_menu  # noqa: E402

FIXTURE = ROOT / "build-web" / "engine-native" / "oa-web-campaign-fixture"


def shot(page, shots, name):
    if shots:
        page.screenshot(path=str(shots / (name + ".png")))


def open_briefing(page, campaign, mission, any_mission=False):
    """Chooses a campaign's mission and opens its briefing with a click."""
    page.select_option("#mode", "campaign")
    expect(page.locator("#campaignChooser")).to_be_visible(timeout=10000)
    expect(page.locator("#campaignName option").first).to_be_attached(timeout=60000)
    value = page.evaluate(
        """(name) => [...document.querySelectorAll('#campaignName option')]
        .find((o) => o.textContent === name)?.value""",
        campaign,
    )
    assert value is not None, campaign
    page.select_option("#campaignName", value)
    if any_mission:
        page.check("#campaignAny")
    page.select_option("#campaignMission", str(mission))
    page.click("#campaignBriefing")
    expect(page.locator("#briefing")).to_be_visible(timeout=60000)
    title = page.inner_text("#briefing h2")
    text = page.inner_text("#briefing .text")
    assert len(text) > 20, text
    # The click that opened it lets the narration play.
    expect(page.locator("#briefing")).to_have_attribute(
        "data-speaking", "1", timeout=20000
    )
    marks = page.locator("#briefing mark").count()
    print(
        f"briefing {title}: {len(text)} characters, {marks} highlights, narration playing"
    )
    return title


def start_mission(page):
    page.click("#briefingStart")
    expect(page.locator("#live")).to_be_visible(timeout=60000)
    page.wait_for_function(
        "() => game && game.sim.kind === 'engine' && game.sim.conditions",
        timeout=120000,
    )
    objective = page.inner_text("#objective")
    allowed = page.evaluate("""() => {
        const names = new Set();
        for (const u of game.sim.units) for (const page of u.t.menu || [])
          for (const n of page) names.add(n);
        const all = [...names];
        return [all.length, all.filter((n) => game.sim.buildable(n)).length,
                all.filter((n) => !game.sim.buildable(n)).slice(0, 4)];
    }""")
    print(
        f"battle: {objective}; menus name {allowed[0]} types, {allowed[1]} allowed, e.g. refused {allowed[2]}"
    )
    return objective


def save_and_load(page, shots, label):
    page.wait_for_function("() => game.sim.settled > 60", timeout=120000)
    page.click("#campaignSave")
    expect(page.locator("#campaignSave")).to_have_attribute(
        "data-saved", re.compile(".+"), timeout=60000
    )
    name = page.get_attribute("#campaignSave", "data-saved")
    record = page.evaluate(
        "(n) => campaignSaves.get(n).then((r) => [r.digest, r.summary])", name
    )
    print(
        f"saved {name!r}: {record[1]['type']} {record[1]['mission']!r} at game time {record[1]['tick']}, digest {record[0]}"
    )
    page.click("#end")
    expect(page.locator("#live")).to_be_hidden(timeout=10000)
    expect(page.locator("#campaignSaves")).to_be_visible(timeout=10000)
    row = page.locator("#campaignSaves li", has_text=name)
    expect(row).to_be_visible(timeout=10000)
    shot(page, shots, label + "-saves")
    row.get_by_role("button", name="Load").click()
    expect(page.locator("#live")).to_be_visible(timeout=60000)
    page.wait_for_function("() => game && game.sim.checksum(0)", timeout=120000)
    loaded = page.evaluate("game.sim.checksum(0)")
    assert loaded == record[0], (loaded, record[0])
    print(f"loaded {name!r}: digest {loaded}, the saved match's")
    page.wait_for_function("() => game.sim.settled > 30", timeout=120000)
    shot(page, shots, label + "-loaded")
    page.click("#end")
    expect(page.locator("#live")).to_be_hidden(timeout=10000)
    page.locator("#campaignSaves li", has_text=name).get_by_role(
        "button", name="Delete"
    ).click()
    expect(page.locator("#campaignSaves li", has_text=name)).to_have_count(
        0, timeout=10000
    )


def move_to(page, x, y, kind=""):
    """Orders the player's mobile units of a type (all when empty) to a
    point in map pixels."""
    page.evaluate(
        """([x, y, kind]) => {
        const ids = game.sim.units.filter((u) => u.i === 0 && u.speed &&
          (!kind || u.name === kind)).map((u) => u.id);
        send('/order', { ids, op: 'move', kind: '', queue: false, target: 0,
          point: [Math.round(x * 65535 / mapData.world.width),
                  Math.round(y * 65535 / mapData.world.height)] });
    }""",
        [x, y, kind],
    )


def win_first(page, shots, label, goal):
    x, y, kind = goal
    move_to(page, x, y, kind)
    page.wait_for_function("() => game.sim.winner !== null", timeout=600000)
    assert page.evaluate("game.sim.winner") == 0, "the first mission is lost"
    expect(page.locator("#nextMission")).to_be_visible(timeout=10000)
    shot(page, shots, label + "-won")
    print("first mission won; next mission offered")
    page.click("#nextMission")
    expect(page.locator("#briefing")).to_be_visible(timeout=60000)
    print("next briefing:", page.inner_text("#briefing h2"))


def check(folder, chromium, shots):
    host = room.Room(ROOT / "build-web" / "reader.wasm")
    profile = tempfile.TemporaryDirectory()
    try:
        shown = host.start(str(folder), "solo", print)
        with sync_playwright() as pw:
            browser = pw.chromium.launch_persistent_context(
                profile.name,
                executable_path=chromium,
                headless=True,
                viewport={"width": 1500, "height": 950},
                args=["--autoplay-policy=user-gesture-required"],
            )
            page = browser.new_page()
            errors = []
            page.on("pageerror", lambda e: errors.append(str(e)))
            page.on("dialog", lambda d: d.accept())
            page.goto(shown["open"]())
            close_menu(page)
            page.wait_for_selector("#room", timeout=8000)
            page.click("#sync")
            expect(page.locator("#sync")).to_be_enabled(timeout=900000)
            expect(page.locator("#battlePanel")).to_be_visible(timeout=60000)
            fixture = "FX01" in page.locator("#map option").evaluate_all(
                "opts=>opts.map(o=>o.value)"
            )
            page.select_option("#mode", "campaign")
            expect(page.locator("#campaignName option").first).to_be_attached(
                timeout=120000
            )
            names = page.locator("#campaignName option").all_text_contents()
            print("campaigns:", "; ".join(names))
            shot(page, shots, "chooser")
            if fixture:
                open_briefing(page, "Fixture Campaign", 0)
                shot(page, shots, "fx01-briefing")
                start_mission(page)
                shot(page, shots, "fx01-battle")
                save_and_load(page, shots, "fx01")
                open_briefing(page, "Fixture Campaign", 0)
                start_mission(page)
                win_first(page, shots, "fx01", (800, 800, "armpw"))
                start_mission(page)
                shot(page, shots, "fx02-battle")
            else:
                for wanted in ("Arm Campaign", "Core Campaign", "Krogoth Encounter"):
                    assert wanted in names, wanted
                open_briefing(page, "Arm Campaign", 0)
                shot(page, shots, "ac01-briefing")
                start_mission(page)
                page.wait_for_timeout(4000)
                shot(page, shots, "ac01-battle")
                win_first(page, shots, "ac01", (992, 656, ""))
                shot(page, shots, "ac02-briefing")
                start_mission(page)
                page.wait_for_timeout(4000)
                shot(page, shots, "ac02-battle")
                save_and_load(page, shots, "ac02")
                open_briefing(page, "Arm Campaign", 2, any_mission=True)
                shot(page, shots, "ac03-briefing")
                start_mission(page)
                page.wait_for_timeout(4000)
                shot(page, shots, "ac03-battle")
                page.click("#end")
                expect(page.locator("#live")).to_be_hidden(timeout=10000)
                open_briefing(page, "Core Campaign", 0)
                shot(page, shots, "cc01-briefing")
                start_mission(page)
                sides = page.evaluate(
                    "game.sim.units.filter((u) => u.i === 0).map((u) => u.name)"
                )
                assert all(n.startswith("cor") for n in sides), sides
                page.wait_for_timeout(4000)
                shot(page, shots, "cc01-battle")
            page.click("#end")
            assert not errors, errors
            browser.close()
    finally:
        host.stop()
        profile.cleanup()
    print("campaign page check: passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path, nargs="?")
    parser.add_argument("--chromium")
    parser.add_argument("--shots", type=Path)
    args = parser.parse_args()
    if args.shots:
        args.shots.mkdir(parents=True, exist_ok=True)
    if args.folder:
        return check(args.folder, args.chromium, args.shots)
    made = Path(tempfile.mkdtemp(prefix="campaign-fixture-"))
    try:
        subprocess.run([str(FIXTURE), str(made)], check=True)
        check(made, args.chromium, args.shots)
    finally:
        shutil.rmtree(made, ignore_errors=True)


if __name__ == "__main__":
    main()
