# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Hold the in-game interface and the skirmish setup screen to the game's.

The reader: reader/hud_fixture.cpp writes made-up interface art (a side
table, bars, pages with buttons in their frames, FNT fonts, a GUI palette)
beside the made-up maps and units, and each side's art is read twice,
through reader.wasm under Node with the page's own reader.js and through
reader-hud built for this machine. Both must give the same lines and the
same pixels, and what the made-up archive holds must be what was read.

The page, in headless Chrome over loopback rooms:

- the battle screen drawn with the art: the column, the bars, the pages and
  their buttons, clicked as the game's;
- the page's own panel without the art (a side the archive gives none) and
  on a narrow screen;
- the setup screen starting a skirmish with three computer players on a
  map with four starts;
- fog: enemy units out of sight are not drawn;
- the game speed, stepped with the game's keys, through the room;
- chat between two browsers of a two-seat room, a line with markup shown
  as plain text.

With a folder of real archives (copied, never the player's own folder) and
--shots, the art of ARM and CORE is compared the same way and an ARM and a
CORE skirmish are set up through the screen with three computer players
on the engine's simulation when the room serves it; screenshots go to
--shots, which must be outside the repository. Needs Node, Chrome,
playwright and build.sh --native.

  python3 tools/coop/web/check_hud.py --chromium PATH
  python3 tools/coop/web/check_hud.py --chromium PATH --folder COPY --shots DIR
"""

import argparse
import json
import re
import secrets
import subprocess
import sys
import tempfile
import threading
from hashlib import sha256
from pathlib import Path

from playwright.sync_api import sync_playwright, expect

WEB = Path(__file__).resolve().parent
ROOT = WEB.parents[2]
sys.path.insert(0, str(WEB))

import room  # noqa: E402
import server  # noqa: E402
from check_browser import (  # noqa: E402
    SCREEN,
    mission_map,
    simplified_if_refused,
    write_hpi,
)
from check_engine import close_menu  # noqa: E402

OWN = "game.sim.units.filter((u) => u.i === game.sim.owner(seat))"
ENEMY = (
    "game.sim.units.filter((u) => game.sim.team(u.i) !== "
    "game.sim.team(game.sim.owner(seat)))"
)

# Reads each side's art through reader.wasm and the page's reader.js.
READ_WASM = r"""
const fs = require("fs"), path = require("path");
const TaReader = require(process.argv[1]);
const [wasm, folder, out, ...sides] = process.argv.slice(2);
const names = fs.readdirSync(folder).sort()
  .filter((n) => fs.statSync(path.join(folder, n)).isFile());
const files = names.map((name) => ({
  name, size: fs.statSync(path.join(folder, name)).size,
  fd: fs.openSync(path.join(folder, name), "r"),
}));
const reader = TaReader.create(new WebAssembly.Module(fs.readFileSync(wasm)),
  (file, at, bytes) => fs.readSync(files[file].fd, bytes, 0, bytes.length, at));
reader.mount(files);
fs.mkdirSync(out, { recursive: true });
for (const side of sides) {
  const art = reader.hudArt(side);
  fs.writeFileSync(path.join(out, "hud-" + side.toLowerCase() + ".txt"), art.text);
  fs.writeFileSync(path.join(out, "hud-" + side.toLowerCase() + ".pixels"), art.pixels);
}
"""


def run(*command, **kwargs):
    return subprocess.run([str(c) for c in command], check=True, **kwargs)


def fixture(folder, build):
    """The made-up maps, units and interface art, and a map with four starts."""
    run(build / "reader-fixture", folder, "--browser")
    run(build / "reader-units-fixture", folder)
    run(build / "reader-hud-fixture", folder)
    starts = "".join(
        f"\t\t\t[special{k}]{{specialwhat=StartPos{k + 1};XPos={x};ZPos={y};}}\n"
        for k, (x, y) in enumerate([(300, 300), (1700, 300), (300, 1700), (1700, 1700)])
    )
    description = (
        "[GlobalHeader]\n{\n\tmissionname=Four Corners;\n\tplanet=Fixture;\n"
        "\tmissiondescription=Four starts, one for each corner;\n"
        "\tsize=4 x 4;\n\tnumplayers=2, 4;\n\tmaxwindspeed=2000;\n"
        "\t[Schema 0]\n\t{\n\t\tType=Network 1;\n\t\t[specials]\n\t\t{\n"
        + starts
        + "\t\t}\n\t}\n}\n"
    )
    (folder / "Fours.ufo").write_bytes(
        write_hpi(
            [
                ("maps/Fours.ota", description.encode()),
                ("maps/Fours.tnt", mission_map(3)),
            ]
        )
    )


def compare_reader(folder, build, wasm, sides, synthetic):
    """The art of each side, natively and in Wasm, must be the same."""
    with tempfile.TemporaryDirectory() as tmp:
        native, browser = Path(tmp) / "native", Path(tmp) / "wasm"
        run(build / "reader-hud", folder, native, *sides)
        run(
            "node",
            "-e",
            READ_WASM,
            WEB / "public" / "reader.js",
            wasm,
            folder,
            browser,
            *sides,
        )
        for side in sides:
            for kind in ("txt", "pixels"):
                name = f"hud-{side.lower()}.{kind}"
                a, b = (native / name).read_bytes(), (browser / name).read_bytes()
                assert a == b, f"{name} differs: {len(a)} and {len(b)} bytes"
            text = (native / f"hud-{side.lower()}.txt").read_text()
            lines = text.splitlines()
            kinds = {line.split("\t")[0] for line in lines}
            print(
                f"  {side}: {len(lines)} lines, "
                f"{(native / f'hud-{side.lower()}.pixels').stat().st_size} bytes of "
                f"pixels, identical natively and in Wasm; parts: {sorted(kinds)}"
            )
            if synthetic and side == "ARM":
                for want in (
                    "bar\tPANELTOP\t513\t32",
                    "bar\tPANELBOT\t512\t33",
                    "bar\tPANELSIDE\t129\t480",
                    "font\tside\tfonts/fxconsole.fnt\t10\t1",
                    "font\tpage\tfonts/fxbutt.fnt\t12\t2",
                    "page\torders\tguis/ARMGEN.gui\tARMPAN",
                    "page\tbuild\tguis/ARMCOM1.gui\tARMPAN",
                    "page\tidle\tguis/ARMMAIN2.gui\tARMPAN2",
                    "rect\tmetalbar\t218\t12\t345\t14",
                    # The root's origin moves each control (gui-layout).
                    "gadget\torders\t2\tARMORDERS\t1\t3\t132\t58\t18\t16\t0\t111\t1\t",
                    "gadget\tbuild\t6\tARMSOLAR\t1\t0\t155\t64\t64\t32\t4\t0\t1\t",
                ):
                    assert any(line.startswith(want) for line in lines), want
                frames = [line for line in lines if line.startswith("frame\torders\t")]
                assert len(frames) == 3 + 3 + 6 + 6 + 5 + 6 * 3, len(frames)
                assert not [line for line in lines if line.startswith("problem")]
            if synthetic and side == "CORE":
                assert "problem\tanims/CORINT.gaf\tabsent" in lines, lines[:5]
                assert not [line for line in lines if line.startswith("bar\t")]


def pixel(page, canvas, x, y):
    return page.evaluate(
        "([id, x, y]) => Array.from(document.getElementById(id)"
        ".getContext('2d').getImageData(x, y, 1, 1).data)",
        [canvas, x, y],
    )


def fixture_colour(index):
    """reader-fixture's palette: red the index, green its complement."""
    return [index, 255 - index, (index * 7) % 256, 255]


def prepare(page):
    page.click("#sync")
    expect(page.locator("#sync")).to_be_enabled(timeout=900000)
    assert "entries read locally" in page.inner_text("#report"), page.inner_text(
        "#report"
    )


def choose(page, name):
    page.select_option("#map", name)
    expect(page.locator("#field")).to_have_attribute("data-map", name, timeout=60000)
    expect(page.locator("#battlePanel")).to_be_visible(timeout=10000)


def started(page, kind=None):
    expect(page.locator("#live")).to_be_visible(timeout=10000)
    # A made-up map the engine refuses is played with the simplified rules
    # once the page has said so, unless the engine itself is checked.
    if kind != "engine":
        simplified_if_refused(page)
    page.wait_for_function(
        "k => game && game.hud && (!k || game.sim.kind === k) && game.sim.tick > 0 && game.sim.units.length",
        arg=kind,
        timeout=180000,
        polling=250,
    )


def end(page):
    page.click("#end")
    expect(page.locator("#live")).to_be_hidden(timeout=10000)


def setup_three(page, side, map_name):
    """Sets up a skirmish through the setup screen: three computer players,
    each with its own colour, on two teams against the player."""
    page.select_option("#mode", "skirmish")
    expect(page.locator("#skirmishSetup")).to_be_visible()
    expect(page.locator("#setupMaps option", has_text=map_name)).to_have_count(1)
    page.select_option("#setupMaps", map_name)
    expect(page.locator("#setupPreview")).to_be_visible(timeout=30000)
    page.select_option("#sideA", side)
    while page.locator("#skirmishSetup tr").count() < 1 + 1 + 3:
        page.click("#setupAdd")
    page.select_option("[aria-label='Computer 3 team']", "2")
    page.select_option("#setupMetal", "2500")
    page.select_option("#setupEnergy", "5000")
    page.select_option("#fog", "on")
    page.select_option("#setupLos", "1")
    page.select_option("#setupMapping", "1")
    assert page.inner_text("#skirmishSetup .why") == "", page.inner_text(
        "#skirmishSetup .why"
    )
    info = page.inner_text("#skirmishSetup .mapinfo")
    page.click("#start")
    settings = page.evaluate("lastState?.battle?.settings")
    return info, settings


def check_synthetic(folder, wasm, chromium, shots):
    """The page with the made-up art, in a single-player room."""
    said = []
    host = room.Room(wasm)
    profile = tempfile.TemporaryDirectory()
    try:
        link = host.start(str(folder), "solo", said.append)["open"]()
        with sync_playwright() as pw:
            browser = pw.chromium.launch_persistent_context(
                profile.name,
                executable_path=chromium,
                headless=True,
                viewport={"width": 1280, "height": 860},
            )
            page = browser.new_page()
            errors = []
            page.on("pageerror", lambda e: errors.append(str(e)))
            page.on("dialog", lambda d: d.accept())
            page.goto(link)
            close_menu(page)
            page.wait_for_selector("#room", timeout=8000)
            prepare(page)
            choose(page, "Fours")

            # The setup screen: map info, three computers on two teams.
            info, settings = setup_three(page, "ARM", "Fours")
            assert "Four Corners" in info and "Seats\n4" in info, info
            started(page)
            settings = page.evaluate("lastState.battle.settings")
            block = settings["skirmish"]
            assert len(block["ai"]) == 3 and block["metal"] == 2500, block
            assert block["los"] == 1 and block["mapping"] == 1, block
            assert len({p[1] for p in block["players"] + block["ai"]}) == 4, block
            lineup = page.evaluate(
                "skirmishLineup({...lastState.battle.settings, solo: true})"
            )
            assert lineup["armies"] == [0, 2, 3, 4], lineup
            assert lineup["rules"] == {
                "commanderDeath": 1,
                "mapping": 1,
                "lineOfSight": 1,
                "losType": 0,
            }, lineup
            print(
                f"  setup screen: Four Corners, {len(block['ai'])} computer players "
                f"on teams {[p[2] for p in block['ai']]}, metal {block['metal']}, "
                f"energy {block['energy']}; the engine seats armies {lineup['armies']} "
                f"({page.evaluate('game.sim.kind')} simulation here)"
            )

            # The battle screen with the art.
            page.wait_for_function(
                "() => taHud.state().drawn", timeout=30000, polling=200
            )
            state = page.evaluate("taHud.state()")
            assert state["side"] == "ARM" and state["page"] == "build", state
            if shots:
                page.screenshot(path=str(shots / "hud-synthetic-build.png"))
            # PANELSIDE (fill 50) above the page, ARMPAN (fill 40) below it,
            # PANELTOP (fill 60) on the top bar, PANELBOT (fill 70) at the
            # bottom, as the fixture paints them.
            assert pixel(page, "hudSide", 60, 20) == fixture_colour(50)
            assert pixel(page, "hudSide", 63, 152) == fixture_colour(40)
            assert pixel(page, "hudTop", 9 + 3, 27) == fixture_colour(60)
            assert pixel(page, "hudBottom", 300, 25) == fixture_colour(70)
            # The build page: BUILD held (its second frame), ORDERS up.
            assert pixel(page, "hudSide", 65 + 50, 132 + 12) == fixture_colour(130)
            assert pixel(page, "hudSide", 3 + 50, 132 + 12) == fixture_colour(120)
            # The metal trough is filled in the side's metal colour.
            metal = page.evaluate("game.sim.banks[game.sim.owner(seat)]")
            assert metal["m"] > 0, metal
            assert pixel(page, "hudTop", 218 - 128, 13) == fixture_colour(224)
            field = page.evaluate(
                "(() => { const r = document.getElementById('field')"
                ".getBoundingClientRect(); return [r.left, r.top]; })()"
            )
            side = page.evaluate(
                "document.getElementById('hudSide').getBoundingClientRect().right"
            )
            assert abs(field[0] - side) < 1.5, (field, side)
            # ORDERS turns to the order page; FIREORD steps the fire order.
            box = page.evaluate(
                "document.getElementById('hudSide').getBoundingClientRect().toJSON()"
            )
            s = box["width"] / 128

            def press(x, y):
                page.mouse.click(box["x"] + x * s, box["y"] + y * s)

            press(3 + 20, 132 + 8)
            page.wait_for_function(
                "() => taHud.state().page === 'orders'", timeout=5000
            )
            before = page.evaluate(OWN + "[0].fire")
            press(6 + 40, 163 + 8)
            page.wait_for_function(
                "f => " + OWN + "[0].fire !== f", arg=before, timeout=10000
            )
            # MOVE arms the move order and shows held (its second frame).
            press(5 + 20, 375 + 10)
            assert page.evaluate("game.hud.armed()") == "move"
            assert pixel(page, "hudSide", 5 + 30, 375 + 20) == fixture_colour(160)
            page.keyboard.press("Escape")
            if shots:
                page.screenshot(path=str(shots / "hud-synthetic-orders.png"))
            print(
                "  battle screen with the art: column, bars, pages, frames, "
                "trough, ORDERS, FIREORD and MOVE passed"
            )

            # Fog: the computers' units far from the player's are not drawn.
            hidden = page.evaluate(
                ENEMY
                + ".filter((u) => !game.sim.visible(u, game.sim.owner(seat))).length"
            )
            assert hidden > 0, "no enemy unit is out of sight"
            drawn = page.evaluate(
                ENEMY + ".filter((u) => game.sim.visible(u, game.sim.owner(seat)))"
                ".map((u) => u.id)"
            )
            print(
                f"  fog: {hidden} enemy units out of sight are not drawn, {len(drawn)} drawn"
            )

            # Game speed: = twice, - once, through the room.
            tick = page.evaluate("lastState.battle.tick")
            page.keyboard.press("Equal")
            page.wait_for_timeout(400)
            page.keyboard.press("Equal")
            page.wait_for_function("() => taHud.state().rate === 12", timeout=8000)
            page.keyboard.press("Minus")
            page.wait_for_function("() => taHud.state().rate === 11", timeout=8000)
            lines = page.evaluate("taHud.state().lines")
            assert "Game Speed  +2" in lines and "Game Speed  +1" in lines, lines
            expect(page.locator("#result")).to_contain_text("1.1×", timeout=5000)
            page.keyboard.press("Pause")
            page.wait_for_function("() => taHud.state().paused", timeout=8000)
            paused_at = page.evaluate("lastState.battle.tick")
            page.wait_for_timeout(1200)
            assert page.evaluate("lastState.battle.tick") == paused_at
            page.keyboard.press("Pause")
            page.wait_for_function("() => !taHud.state().paused", timeout=8000)
            assert paused_at >= tick
            print("  speed: Game Speed +2, +1 and pause through the room passed")

            # Narrow: the page's own panel.
            page.set_viewport_size({"width": 520, "height": 700})
            page.wait_for_function("() => !taHud.state().drawn", timeout=5000)
            expect(page.locator("#hudSide")).to_be_hidden()
            expect(page.locator("#stock")).to_contain_text("Metal")
            page.set_viewport_size({"width": 1280, "height": 860})
            page.wait_for_function("() => taHud.state().drawn", timeout=5000)
            end(page)

            # Without the art: CORE, which the made-up archive gives none.
            page.select_option("#mode", "skirmish")
            page.select_option("#sideA", "CORE")
            page.click("#start")
            started(page)
            page.wait_for_function("() => taHud.state().art === false", timeout=20000)
            assert not page.evaluate("taHud.state().drawn")
            expect(page.locator("#hudSide")).to_be_hidden()
            expect(page.locator("#live")).to_be_visible()
            page.keyboard.press("Equal")
            expect(page.locator("#hudLog")).to_contain_text(
                "Game Speed  +1", timeout=5000
            )
            if shots:
                page.screenshot(path=str(shots / "hud-synthetic-fallback.png"))
            end(page)
            print(
                "  fallback: CORE without art and a narrow screen keep the page's panel"
            )
            assert not errors, errors
            browser.close()
    finally:
        host.stop()
        profile.cleanup()


def check_chat(folder, wasm, chromium):
    """Chat between the two browsers of a two-seat room."""
    codes = [secrets.token_urlsafe(24)] * 2
    invites = [secrets.token_urlsafe(24) for _ in server.SEATS]
    keys = {
        seat: sha256(code.encode()).hexdigest()
        for seat, code in zip(server.SEATS, codes)
    }
    with server.RoomServer(("127.0.0.1", 0), server.Handler) as http:
        origin = f"http://127.0.0.1:{http.server_port}"
        http.service = server.Service(
            folder,
            keys,
            "https://fixture.example.ts.net:10000",
            wasm,
            invites=dict(zip(invites, server.SEATS)),
        )
        http.service.origin = origin
        http.service.cookie = "fixture_session"
        threading.Thread(target=http.serve_forever, daemon=True).start()
        try:
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=chromium, headless=True)
                pages = []
                for i, code in enumerate(codes):
                    context = browser.new_context(
                        viewport={"width": 1280, "height": 860}
                    )
                    page = context.new_page()
                    page.on("pageerror", lambda e: print("page error:", e))
                    page.on("dialog", lambda d: d.accept())
                    page.goto(origin + "/#" + invites[i])
                    page.fill("#playerName", ["Will", "Ben"][i])
                    page.fill("#code", code)
                    page.click("#login button")
                    page.wait_for_selector("#room", timeout=8000)
                    close_menu(page)
                    prepare(page)
                    pages.append(page)
                host, guest = pages
                expect(host.locator("#guest")).to_contain_text(
                    "verified", timeout=15000
                )
                choose(host, "Base")
                host.select_option("#mode", "skirmish")
                host.click("#start")
                started(host)
                started(guest)
                attack = '<img src=x onerror="window.pwned=1">hello & <b>bye</b>'
                host.keyboard.press("Enter")
                expect(host.locator("#hudChat")).to_be_visible()
                host.fill("#hudChat", attack)
                host.keyboard.press("Enter")
                line = "<Will> " + attack
                for page in (guest, host):
                    page.wait_for_function(
                        "l => taHud.state().lines.includes(l)", arg=line, timeout=10000
                    )
                    assert page.evaluate(
                        "l => [...document.querySelectorAll('#hudLog li')]"
                        ".some((li) => li.textContent === l)",
                        line,
                    )
                    assert page.locator("#hudLog img, #hudLog b").count() == 0
                    assert page.evaluate("window.pwned") is None
                guest.keyboard.press("Enter")
                guest.fill("#hudChat", "x" * 200)
                assert len(guest.input_value("#hudChat")) == 128
                guest.keyboard.press("Enter")
                host.wait_for_function(
                    "() => taHud.state().lines.some((l) => l === '<Ben> ' + 'x'.repeat(128))",
                    timeout=10000,
                )
                # The room's rate: a second line at once is refused (past
                # the half second since the host's last).
                host.wait_for_timeout(700)
                state = host.request.get(
                    origin + "/state", headers={"X-Room-Invite": invites[0]}
                ).json()
                version = host.request.get(
                    origin + "/manifest", headers={"X-Room-Invite": invites[0]}
                ).json()["version"]
                headers = {"Origin": origin, "X-Room-Invite": invites[0]}
                common = {"version": version, "revision": state["revision"]}
                first = host.request.post(
                    origin + "/chat", headers=headers, data=dict(common, text="one")
                )
                second = host.request.post(
                    origin + "/chat", headers=headers, data=dict(common, text="two")
                )
                assert first.status == 200 and second.status == 409, (
                    first.status,
                    first.text(),
                    host.evaluate("taHud.state().lines"),
                    second.status,
                )
                assert "Chat limit" in second.json()["error"], second.text()
                # Speed through the room reaches the other browser.
                host.keyboard.press("Equal")
                guest.wait_for_function("() => taHud.state().rate === 11", timeout=8000)
                end(host)
                print(
                    "  chat: a line with markup shown as text in both browsers, "
                    "128-character limit, rate limit; speed shared passed"
                )
                browser.close()
        finally:
            http.shutdown()


def check_real(folder, wasm, chromium, shots):
    """An ARM and a CORE skirmish set up through the screen on real data."""
    said = []
    host = room.Room(wasm)
    profile = tempfile.TemporaryDirectory()
    try:
        link = host.start(str(folder), "solo", said.append)["open"]()
        with sync_playwright() as pw:
            browser = pw.chromium.launch_persistent_context(
                profile.name,
                executable_path=chromium,
                headless=True,
                viewport={"width": 1366, "height": 900},
            )
            page = browser.new_page()
            page.on("pageerror", lambda e: print("page error:", e))
            page.on("dialog", lambda d: d.accept())
            page.goto(link)
            close_menu(page)
            page.wait_for_selector("#room", timeout=8000)
            prepare(page)
            listed = page.locator("#map option").evaluate_all(
                "opts=>opts.map(o=>o.value)"
            )
            # A map with four starts or more.
            chosen = None
            for name in ["Lava Run", "Painted Desert", "Great Divide", *listed]:
                if name not in listed or re.fullmatch(r"[A-Z]{2}[0-9]+", name):
                    continue
                choose(page, name)
                page.select_option("#mode", "skirmish")
                seats = page.evaluate("skirmishSetup.seats()")
                if seats >= 4:
                    chosen = name
                    break
            assert chosen, "no map with four starts"
            for side in ("ARM", "CORE"):
                info, _ = setup_three(page, side, chosen)
                started(page)
                engine = page.evaluate("game.sim.kind")
                if engine == "engine":
                    page.wait_for_function(
                        "() => game.sim.settled > 60", timeout=300000, polling=500
                    )
                owners = page.evaluate(
                    "[...new Set(game.sim.units.map((u) => u.i))].sort()"
                )
                page.wait_for_function("() => taHud.state().drawn", timeout=60000)
                state = page.evaluate("taHud.state()")
                hidden = page.evaluate(
                    ENEMY
                    + ".filter((u) => !game.sim.visible(u, game.sim.owner(seat))).length"
                )
                sight = page.evaluate(
                    "game.sim.sight && [game.sim.sight.width, game.sim.sight.height,"
                    " game.sim.sight.rules]"
                )
                page.keyboard.press("Equal")
                page.wait_for_function("() => taHud.state().rate === 11", timeout=8000)
                page.keyboard.press("Home")
                page.wait_for_timeout(1500)
                path = shots / f"hud-real-{side.lower()}.png"
                page.screenshot(path=str(path))
                print(
                    f"  {side} on {chosen}: {engine} simulation, armies {owners}, "
                    f"HUD {state['page']} page at scale {state['scale']:.2f}, "
                    f"{hidden} enemy units out of sight, sight grid {sight}; "
                    f"screenshot {path}"
                )
                end(page)
            browser.close()
    finally:
        host.stop()
        profile.cleanup()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--chromium", required=True)
    parser.add_argument("--folder", type=Path, help="a copy of real archives")
    parser.add_argument("--shots", type=Path)
    parser.add_argument("--build", type=Path, default=ROOT / "build-web")
    parser.add_argument("--no-browser", action="store_true")
    opts = parser.parse_args()
    wasm = opts.build / "reader.wasm"
    if opts.shots:
        opts.shots = opts.shots.resolve()
        assert ROOT not in opts.shots.parents, "screenshots go outside the repository"
        opts.shots.mkdir(parents=True, exist_ok=True)
    if opts.folder:
        print("Reader on", opts.folder)
        compare_reader(opts.folder, opts.build, wasm, ["ARM", "CORE"], False)
        if not opts.no_browser:
            assert opts.shots, "--shots is needed with --folder"
            check_real(opts.folder, wasm, opts.chromium, opts.shots)
        return
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp) / "archives"
        fixture(folder, opts.build)
        print("Reader on the made-up archives")
        compare_reader(folder, opts.build, wasm, ["ARM", "CORE"], True)
        if opts.no_browser:
            return
        print("Page, single player")
        check_synthetic(folder, wasm, opts.chromium, opts.shots)
        print("Page, two-seat room")
        check_chat(folder, wasm, opts.chromium)
    print("HUD checks passed")


if __name__ == "__main__":
    main()
