# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Run a two-client smoke test and a single-player test over a private directory.

No data is published: the rooms listen on loopback only.
"""

import argparse
import re
import secrets
import struct
import subprocess
import sys
import tempfile
import threading
from pathlib import Path
from hashlib import sha256
from playwright.sync_api import sync_playwright, expect

import room
import server

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "boneyards"))
from build_coreprime_ccx import write_hpi

# Units of the made-up missions on each difficulty: (name, x, y, player).
MISSION_UNITS = {
    "Easy": [("armcom", 300, 1700, 1), ("armpw", 360, 1640, 1)],
    "Medium": [("armcom", 300, 1700, 1), ("armpw", 360, 1640, 1)]
    + [("armpw", 420, 1640, 1)],
    "Hard": [("armcom", 300, 1700, 1), ("armpw", 360, 1640, 1)]
    + [("armpw", 420, 1640, 1), ("armpw", 480, 1640, 1)],
}
ENEMY = ("corllt", 1800, 300, 2)


def mission_map(seed):
    """A 2048-pixel square map of one tile, with a minimap."""
    columns = 64
    grid = 64
    pixels = grid + columns * columns * 2
    minimap = pixels + 1024
    header = struct.pack(
        "<16I",
        0x2000,
        columns * 2,
        columns * 2,
        grid,
        0,
        pixels,
        1,
        0,
        0,
        0,
        minimap,
        1,
        0,
        0,
        0,
        0,
    )
    return (
        header
        + bytes(columns * columns * 2)
        + bytes([90 + seed]) * 1024
        + struct.pack("<2I", 16, 16)
        + bytes((seed + i) % 256 for i in range(256))
    )


def mission_archive(path):
    """Write two numbered missions with starting units and a beacon objective."""
    files = []
    for number in (1, 2):
        schemas = "".join(
            f"\t[Schema {n}]\n\t{{\n\t\tType={level};\n\t\t[units]\n\t\t{{\n"
            + "".join(
                f"\t\t\t[unit{j}]{{Unitname={u};XPos={x};ZPos={y};Player={who};}}\n"
                for j, (u, x, y, who) in enumerate(MISSION_UNITS[level] + [ENEMY])
            )
            + "\t\t}\n\t}\n"
            for n, level in enumerate(MISSION_UNITS)
        )
        description = (
            f"[GlobalHeader]\n{{\n\tmissionname=Fixture mission {number};\n"
            "\tplanet=Fixture;\n\tsize=4 x 4;\n"
            "\tmoveunittoradius=armpw,520,1520,150;\n" + schemas + "}\n"
        )
        files += [
            (f"maps/FX0{number}.ota", description.encode()),
            (f"maps/FX0{number}.tnt", mission_map(number)),
        ]
    path.write_bytes(write_hpi(files))


def check_maps(page, folder, native):
    """Hold the page's map list and drawn minimaps to the native reader's."""
    with tempfile.TemporaryDirectory() as out:
        subprocess.run([str(native), str(folder), out], check=True)
        out = Path(out)
        maps = [
            name[:-4]
            for name in (out / "maps.txt").read_text(encoding="utf8").splitlines()
        ]
        listed = page.locator("#map option").evaluate_all("opts=>opts.map(o=>o.value)")
        assert listed == maps, (listed, maps)
        drawn = failed = 0
        for i, name in enumerate(maps):
            picture = out / f"map-{i}.rgba"
            if picture.exists() and drawn == 3 or not picture.exists() and failed == 3:
                continue
            page.select_option("#map", name)
            told = (out / f"map-{i}.txt").read_text(encoding="utf8").splitlines()
            if not picture.exists():
                expect(page.locator("#mapinfo")).to_contain_text(
                    told[1][len("error: ") :], timeout=20000
                )
                expect(page.locator("#minimap")).to_be_hidden()
                failed += 1
                continue
            page.wait_for_function(
                "name => document.getElementById('minimap').dataset.map === name",
                arg=name,
                timeout=20000,
            )
            pixels = page.evaluate("""() => {
              const c = document.getElementById('minimap');
              return [c.width, c.height,
                Array.from(c.getContext('2d').getImageData(0, 0, c.width, c.height).data)];
            }""")
            assert told[-1] == f"minimap {pixels[0]}x{pixels[1]}", (told, pixels[:2])
            assert bytes(pixels[2]) == picture.read_bytes(), name
            if told[1]:
                expect(page.locator("#mapinfo")).to_contain_text(told[1])
            drawn += 1
        print(
            f"Maps: {len(maps)} listed as natively, {drawn} minimaps identical to "
            f"the native reader's, {failed} refused for the same reason"
        )


def check_room(host, guest, origin, synthetic, invites):
    """Check the shared map, independent zoom, both markers and stale requests."""
    maps = host.locator("#map option").evaluate_all("opts=>opts.map(o=>o.value)")
    if len(maps) < 2:
        return
    expect(guest.locator("#map")).to_be_disabled()
    if synthetic or "AC01" in maps:
        first = "Base" if synthetic else "AC01"
        other = "Second" if synthetic else "AC02"
        if other not in maps:
            return
        host.select_option("#map", first)
        for page in (host, guest):
            expect(page.locator("#field")).to_have_attribute(
                "data-map", first, timeout=20000
            )
            pixel = page.locator("#field").evaluate(
                """canvas=>Array.from(canvas.getContext('2d').getImageData(canvas.width/2,canvas.height/2,1,1).data)"""
            )
            assert pixel[3] == 255, pixel
            if synthetic:
                assert pixel == [42, 213, 38, 255], pixel
        state = host.request.get(
            origin + "/state", headers={"X-Room-Invite": invites[0]}
        ).json()
        version = host.request.get(
            origin + "/manifest", headers={"X-Room-Invite": invites[0]}
        ).json()["version"]
        headers = {"Origin": origin, "X-Room-Invite": invites[1]}
        common = {"version": version, "revision": state["revision"]}
        expect(guest.locator("#map")).to_have_attribute(
            "data-revision", str(state["revision"]), timeout=10000
        )
        assert (
            guest.request.post(
                origin + "/select", headers=headers, data=dict(common, map=other)
            ).status
            == 409
        )
        assert (
            guest.request.post(
                origin + "/mark", headers=headers, data=dict(common, point=[1, -2])
            ).status
            == 409
        )
        old = guest.inner_text("#coords")
        frame = host.locator("#field").get_attribute("data-frame")
        host.click("#plus")
        expect(host.locator("#field")).not_to_have_attribute("data-frame", frame)
        assert guest.inner_text("#coords") == old
        host.click("#field")
        expect(host.locator("#unmark")).to_be_enabled()
        guest.click("#field")
        expect(guest.locator("#unmark")).to_be_enabled()
        assert set(
            guest.request.get(
                origin + "/state", headers={"X-Room-Invite": invites[1]}
            ).json()["pins"]
        ) == {
            "host",
            "guest",
        }
        guest.click("#unmark")
        expect(guest.locator("#unmark")).to_be_disabled()
        assert set(
            host.request.get(
                origin + "/state", headers={"X-Room-Invite": invites[0]}
            ).json()["pins"]
        ) == {"host"}
        host.select_option("#map", other)
        expect(guest.locator("#minimap")).to_have_attribute(
            "data-map", other, timeout=15000
        )
        assert not guest.request.get(
            origin + "/state", headers={"X-Room-Invite": invites[1]}
        ).json()["pins"]
        assert (
            guest.request.post(
                origin + "/mark", headers=headers, data=dict(common, point=[1, 2])
            ).status
            == 409
        )
        print(
            "Room: local terrain, independent zoom, two pins, shared selection and stale pin rejection passed"
        )


def reach_beacon(page):
    """Send the army to the mission's beacon, as a left click there would.

    The click lands 48 pixels below the beacon's middle, inside its radius:
    a click on a unit of the player's own standing there selects it.
    """
    page.click("#army")
    page.evaluate(
        """()=>{const [_,x,y]=mapData.scenario.header.moveunittoradius.split(",");
    game.click([Math.round(x*65535/mapData.world.width),Math.round((+y+48)*65535/mapData.world.height)],{button:0},1)}"""
    )


# The page position of a unit, and of a map pixel, for the mouse.
SCREEN = """([x, y]) => {
  const v = atlas.view(), r = document.getElementById("field").getBoundingClientRect();
  return [r.left + r.width / 2 + ((x - v.x) * v.scale * r.width) / v.width,
          r.top + r.height / 2 + ((y - v.y) * v.scale * r.height) / v.height];
}"""


def simplified_if_refused(page):
    """Wait for the battle's simulation; on a made-up map the engine refuses.

    The page names the refusal (app.js engineRefused) instead of switching
    to the script rules unasked; the check then chooses the simplified
    rules, as a player may, and the page says that the battle plays them.
    Without the engine module the script plays at once, also said.
    """
    page.wait_for_function(
        """() => document.getElementById("engineRefused").open ||
          /^Simplified/.test(document.getElementById("simulation").textContent) ||
          (game && game.sim && game.sim.kind === "engine" && game.sim.tick > 0)""",
        timeout=60000,
    )
    if page.evaluate('document.getElementById("engineRefused").open'):
        expect(page.locator("#engineRefusedText")).to_contain_text("did not start")
        page.click("#scriptRules")
        expect(page.locator("#engineRefused")).to_be_hidden()
        expect(page.locator("#simulation")).to_contain_text("Simplified rules")


def place_first_structure(page):
    """Place the commander's first build menu entry beside it; return its name."""
    page.keyboard.press("Home")
    product = page.locator("#choices [data-product]").first
    expect(product).to_be_visible(timeout=10000)
    name = product.get_attribute("data-product")
    product.click()
    com = page.evaluate(
        "game.sim.units.find((u) => u.i === game.sim.owner(seat) && u.t.commander)"
    )
    x, y = page.evaluate(SCREEN, [com["x"] + 90, com["y"] + 40])
    page.mouse.move(x, y)
    page.mouse.click(x, y)
    page.wait_for_function(
        "name => game.sim.units.some((u) => u.name === name)", arg=name, timeout=10000
    )
    return name


# Orders pressed in one quick run, more than the room takes at once.
ORDER_RUN = 40
# How many orders the room's battle holds, read as the page reads them.
ORDERS_GIVEN = """async () => {
  let cursor = 0;
  for (;;) {
    const r = await fetch("/turn", {
      method: "POST",
      headers: { ...inviteHeaders, "Content-Type": "application/json" },
      body: JSON.stringify({ cursor, revision, version }),
    });
    const t = await r.json();
    cursor += t.orders.length;
    if (!t.more) return cursor;
  }
}"""


def check_controls(page):
    """Hold the battle's mouse and keys to the game's default controls."""
    own = "game.sim.units.filter((u) => u.i === game.sim.owner(seat))"
    picked = lambda: page.inner_text("#picked")
    wait = lambda js, arg=None: page.wait_for_function(js, arg=arg, timeout=10000)
    page.keyboard.press("Home")
    com = page.evaluate(f"{own}.find((u) => u.t.commander)")
    title = com["title"]
    at = lambda u: page.evaluate(SCREEN, [u["x"], u["y"]])
    # Right click drops the selection; a left click on a unit selects it.
    field = page.locator("#field").bounding_box()
    blank = (field["x"] + 30, field["y"] + field["height"] - 30)
    page.mouse.click(*blank, button="right")
    expect(page.locator("#picked")).to_have_text("Select a unit")
    page.mouse.click(*at(com))
    expect(page.locator("#picked")).to_contain_text(title)
    page.mouse.click(*blank, button="right")
    # A drag selects what it holds.
    x, y = at(com)
    page.mouse.move(x - 40, y - 40)
    page.mouse.down()
    page.mouse.move(x + 10, y + 10)
    page.mouse.move(x + 40, y + 40)
    page.mouse.up()
    expect(page.locator("#picked")).to_contain_text(title)
    # Groups: Ctrl+1 makes one, Alt+1 selects it, twice centres the view.
    page.keyboard.press("Control+1")
    page.keyboard.press("Escape")
    expect(page.locator("#picked")).to_have_text("Select a unit")
    page.evaluate("atlas.pan(400, 300)")
    before = page.evaluate("atlas.view()")
    page.keyboard.press("Alt+1")
    expect(page.locator("#picked")).to_contain_text(title)
    page.keyboard.press("Alt+1")
    after = page.evaluate("atlas.view()")
    assert (after["x"], after["y"]) != (before["x"], before["y"]), (before, after)
    # M arms Move, the right button cancels it; a left click on the ground
    # moves, and Shift queues a second point.
    page.keyboard.press("m")
    expect(page.locator("#hint")).to_contain_text("MOVE")
    page.mouse.click(*blank, button="right")
    expect(page.locator("#hint")).not_to_contain_text("MOVE")
    expect(page.locator("#picked")).to_contain_text(title)
    page.mouse.click(*page.evaluate(SCREEN, [com["x"] + 200, com["y"]]))
    wait(f"() => {own}.find((u) => u.t.commander).queue.length === 1")
    page.keyboard.down("Shift")
    page.mouse.click(*page.evaluate(SCREEN, [com["x"] + 200, com["y"] - 120]))
    page.keyboard.up("Shift")
    wait(f"() => {own}.find((u) => u.t.commander).queue.length === 2")
    # S stops at once; F steps the fire state from fire at will to hold.
    page.keyboard.press("s")
    wait(f"() => {own}.find((u) => u.t.commander).queue.length === 0")
    page.keyboard.press("f")
    expect(page.locator("#picked")).to_contain_text("Hold fire")
    page.keyboard.press("f")
    expect(page.locator("#picked")).to_contain_text("Return fire")
    # Ctrl+A selects every unit; Ctrl+C the commander alone.
    page.keyboard.press("Control+a")
    count = page.evaluate(f"{own}.filter((u) => u.done).length")
    if count > 1:
        expect(page.locator("#picked")).to_have_text(f"{count} units selected")
    page.keyboard.press("Control+c")
    expect(page.locator("#picked")).to_contain_text(title)
    # Shift-click takes a selected unit out; a double-click selects its type
    # on screen.
    x, y = at(page.evaluate(f"{own}.find((u) => u.t.commander)"))
    page.keyboard.down("Shift")
    page.mouse.click(x, y)
    page.keyboard.up("Shift")
    expect(page.locator("#picked")).to_have_text("Select a unit")
    page.mouse.dblclick(x, y)
    expect(page.locator("#picked")).to_contain_text(title)
    # The pointer shows the game's own cursors over a unit and the ground.
    x, y = at(page.evaluate(f"{own}.find((u) => u.t.commander)"))
    page.mouse.move(x + 3, y + 3)
    page.mouse.move(x, y)
    shown = page.eval_on_selector("#field", "f => f.style.cursor")
    assert "url(" in shown and shown.endswith("pointer"), shown[-80:]
    # Orders in a quick run all reach the room, with no error: the page
    # sends them one at a time and waits out the room's limit.
    page.keyboard.press("Control+c")
    given = page.evaluate(ORDERS_GIVEN)
    for _ in range(ORDER_RUN):
        page.keyboard.press("s")
    page.wait_for_function(
        f"async (n) => (await ({ORDERS_GIVEN})()) >= n",
        arg=given + ORDER_RUN,
        timeout=20000,
    )
    assert "limit" not in page.inner_text("#error"), page.inner_text("#error")
    print(
        "Controls: right-click deselect, click and box select, groups and recall, "
        "armed Move and cancel, move and Shift queue, stop, fire states, Ctrl+A, "
        "Ctrl+C, Shift-click, double-click and the game's cursors passed",
        flush=True,
    )


def check_models(page):
    """Fail unless the battle draws units with their models."""
    page.keyboard.press("Home")
    page.wait_for_function("() => game.models > 0", timeout=20000)
    shown = page.evaluate("[game.models, game.sim.units.length]")
    print(f"Models: {shown[0]} of {shown[1]} units drawn with their models", flush=True)


def check_battles(host, guest, first="AC01", following="AC02", units=20):
    def accept_dialog(dialog):
        dialog.accept()

    host.select_option("#map", first)
    for page in [host, guest]:
        expect(page.locator("#field")).to_have_attribute(
            "data-map", first, timeout=15000
        )
        page.on("dialog", accept_dialog)
    for mode in ["duel", "skirmish", "campaign"]:
        host.select_option("#mode", mode)
        host.select_option("#speed", "2")
        host.click("#start")
        for page in (host, guest):
            expect(page.locator("#live")).to_be_visible(timeout=8000)
            simplified_if_refused(page)
            expect(page.locator("#result")).to_contain_text("×")
        if mode == "campaign":
            expect(guest.locator("#objective")).to_contain_text("beacon")
            assert host.evaluate("mapData.scenario.schemas[0].units.length") > units
        else:
            place_first_structure(host)

        guest.click("#army")
        guest.click("#attack")
        guest.click("#field")
        guest.click("#pause")
        for page in [host, guest]:
            expect(page.locator("#result")).to_have_text("Paused")
        host.click("#pause")
        expect(guest.locator("#result")).to_contain_text("×")
        if mode == "campaign":
            reach_beacon(guest)
            for page in [host, guest]:
                expect(page.locator("#result")).to_have_text("Victory", timeout=35000)
            host.click("#nextMission")
            expect(guest.locator("#field")).to_have_attribute(
                "data-map", following, timeout=10000
            )
        else:
            guest.click("#surrender")
            expect(guest.locator("#result")).to_have_text("Defeat")
            expect(host.locator("#result")).to_have_text(
                "Victory" if mode == "duel" else "Defeat"
            )
            host.click("#end")
        for page in [host, guest]:
            expect(page.locator("#live")).to_be_hidden()
        print("Two browsers finished", mode, flush=True)

    for h in (host, guest):
        h.remove_listener("dialog", accept_dialog)


def check(folder, wasm, chromium, native, synthetic=False):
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
        # Test the invitation protocol without requiring a public tunnel in CI.
        http.service.origin = origin
        http.service.cookie = "fixture_session"
        threading.Thread(target=http.serve_forever, daemon=True).start()
        try:
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=chromium, headless=True)
                hosts = []
                for i, code in enumerate(codes):
                    page = browser.new_page()
                    hosts.append(page)
                    page.on("pageerror", lambda e: print(e))
                    page.goto(origin + "/#" + invites[i])
                    assert page.request.get(origin + "/manifest").status == 401
                    assert (
                        page.request.get(
                            origin + "/chunk/" + next(iter(http.service.locations))
                        ).status
                        == 401
                    )
                    page.fill("#playerName", ["Will", "Ben"][i])
                    page.fill("#code", code)
                    page.click("#login button")
                    page.wait_for_selector("#room", timeout=8000)
                    if i == 0:
                        # The host meets the main menu first; Escape leaves it.
                        expect(page.locator("#taMenu")).to_be_visible()
                        page.keyboard.press("Escape")
                    expect(page.locator("#sync")).to_be_enabled(timeout=120000)
                    print(
                        page.inner_text("#report"),
                        page.inner_text("#error"),
                        flush=True,
                    )
                    assert "entries read locally" in page.inner_text("#report")
                    assert not page.inner_text("#error")
                    expect(page.locator("#order")).to_contain_text("Mounted in")
                if native.exists():
                    check_maps(hosts[0], folder, native)
                else:
                    print("Maps: not compared,", native, "is not built")
                expect(hosts[0].locator("#guest")).to_contain_text(
                    "verified", timeout=12000
                )
                expect(hosts[0].locator("#guestName")).to_have_text("Ben")
                expect(hosts[1].locator("#hostName")).to_have_text("Will")
                extra = browser.new_page()
                extra.goto(origin + "/#" + invites[1])
                extra.fill("#playerName", "Other")
                extra.fill("#code", codes[1])
                extra.click("#login button")
                expect(extra.locator("#error")).to_contain_text("already in use")
                assert (
                    extra.request.get(
                        origin + "/manifest", headers={"X-Room-Invite": invites[1]}
                    ).status
                    == 401
                )
                extra.close()
                check_room(*hosts, origin, synthetic, invites)
                listed = (
                    hosts[0]
                    .locator("#map option")
                    .evaluate_all("opts=>opts.map(o=>o.value)")
                )
                if "AC01" in listed:
                    check_battles(*hosts)
                elif "FX01" in listed:
                    check_battles(*hosts, "FX01", "FX02", 2)

                page.reload()
                page.click("#sync")
                expect(page.locator("#report")).to_contain_text(
                    "0.0 MiB downloaded", timeout=120000
                )
                print(page.inner_text("#report"))
                # Damage exactly one byte in the first cached archive. The
                # worker holds the cached files open, so reload to end it.
                page.reload()
                page.wait_for_selector("#room", timeout=8000)
                key = sha256(
                    http.service.manifest["files"][0]["name"].encode()
                ).hexdigest()
                page.evaluate(
                    """async key => {
                  const root=await navigator.storage.getDirectory();
                  const dir=await root.getDirectoryHandle('ta-cache');
                  const file=await dir.getFileHandle(key);
                  const writer=await file.createWritable({keepExistingData:true});
                  await writer.write(new Uint8Array([0]));
                  await writer.close();
                }""",
                    key,
                )
                requested = []
                page.on(
                    "request",
                    lambda req: (
                        requested.append(req.url) if "/chunk/" in req.url else None
                    ),
                )
                page.click("#sync")
                expect(page.locator("#sync")).to_be_enabled(timeout=120000)
                print("Repair:", page.inner_text("#report"))
                assert len(requested) == 1 and not page.inner_text("#error")
                page.on("dialog", lambda d: d.accept())
                page.click("#storage details summary")
                page.click("#clear")
                expect(page.locator("#report")).to_contain_text("cleared")
                page.click("#exit")
                page.wait_for_selector("#login")
                assert page.request.get(origin + "/manifest").status == 401
                browser.close()
        finally:
            http.shutdown()


def check_solo(folder, wasm, chromium):
    """Play single player in one browser, opened the way the launcher opens it."""
    said = []
    host = room.Room(wasm)
    profile = tempfile.TemporaryDirectory()
    try:
        shown = host.start(str(folder), "solo", said.append)
        link = shown["open"]()
        origin = link.split("/#")[0]
        assert re.fullmatch(r"http://127[.]0[.]0[.]1:[0-9]+/#launch=[\w-]{43}", link)
        assert host.http.server_address[0] == "127.0.0.1"
        with sync_playwright() as pw:
            # A profile on disk, as a player's browser has: its storage may
            # hold a whole game's archives, which a private window's may not.
            browser = pw.chromium.launch_persistent_context(
                profile.name, executable_path=chromium, headless=True
            )
            page = browser.new_page()
            page.on("pageerror", lambda e: print(e))
            page.on("dialog", lambda d: d.accept())
            page.goto(link)
            # Signed in at once: no password, no name, no guest.
            page.wait_for_selector("#room", timeout=8000)
            assert page.locator("#login").is_hidden()
            assert "launch" not in page.url, page.url
            expect(page.locator("#badge")).to_have_text("SINGLE PLAYER")
            for hidden in ("#guestSeat", "#exit", "#sideB"):
                expect(page.locator(hidden)).to_be_hidden()
            assert shown["seats"]()["host"][1] == "online"
            # The same link in another browser profile is refused.
            stranger = pw.chromium.launch(executable_path=chromium, headless=True)
            other = stranger.new_page()
            other.goto(link)
            expect(other.locator("#error")).to_contain_text("used or has expired")
            assert other.locator("#login").is_hidden()
            assert other.request.get(origin + "/manifest").status == 401
            stranger.close()
            # The main menu comes first. Multi needs Host online, Options >
            # Audio opens the music options, and Single > Skirmish sets up
            # a skirmish once the files are prepared.
            entry = lambda caption: page.locator(
                f'#taMenu .ta-menu-entry[data-caption="{caption}"]'
            )
            expect(page.locator("#taMenu")).to_be_visible()
            entry("MULTI").click()
            expect(page.locator("#taMenu [role=status]")).to_contain_text("Host online")
            entry("OPTIONS").click()
            entry("AUDIO").click()
            expect(page.locator("#taMenu")).to_be_hidden()
            expect(page.locator("#musicPanel")).to_be_visible()
            page.click("#musicButton")
            expect(page.locator("#musicPanel")).to_be_hidden()
            page.click("#menuOpen")
            entry("SINGLE").click()
            entry("SKIRMISH").click()
            expect(page.locator("#taMenu")).to_be_hidden()
            expect(page.locator("#mode")).to_have_value("skirmish")
            # Selecting a solo mode prepares its archives automatically.
            expect(page.locator("#sync")).to_be_enabled(timeout=600000)
            expect(page.locator("#start")).to_be_focused(timeout=10000)
            picked = page.locator("#map").input_value()
            assert not re.fullmatch(r"[A-Za-z]+[0-9]{2}", picked), picked
            print("Single player:", page.inner_text("#report"), flush=True)
            assert "entries read locally" in page.inner_text("#report")
            assert not page.inner_text("#error")
            assert shown["seats"]()["host"][1] == "ready"
            listed = page.locator("#map option").evaluate_all(
                "opts=>opts.map(o=>o.value)"
            )
            mission = "AC01" if "AC01" in listed else "FX01"
            following = "AC02" if mission == "AC01" else "FX02"
            skirmish = next(
                (m for m in ("Base", "Painted Desert") if m in listed),
                next(m for m in listed if not re.fullmatch(r"[A-Z]{2}[0-9]+", m)),
            )
            assert (
                page.evaluate("""() => [...document.getElementById("mode").options]
                .filter((o) => !o.disabled).map((o) => o.value)""")
                == ["skirmish", "campaign"]
            )

            def choose(name):
                page.select_option("#map", name)
                expect(page.locator("#field")).to_have_attribute(
                    "data-map", name, timeout=30000
                )
                expect(page.locator("#battlePanel")).to_be_visible(timeout=10000)

            def start(mode, difficulty):
                page.select_option("#mode", mode)
                page.select_option("#difficulty", difficulty)
                page.select_option("#speed", "2")
                page.click("#start")
                expect(page.locator("#live")).to_be_visible(timeout=8000)
                simplified_if_refused(page)
                # FX01's beacon can be reached by a starting unit at once
                # under the simplified rules; the battle has started either way.
                expect(page.locator("#result")).to_contain_text(
                    re.compile("×|Victory") if mode == "campaign" else "×",
                    timeout=8000,
                )
                for hidden in ("#unmark", "#guestSeat", "#exit"):
                    expect(page.locator(hidden)).to_be_hidden()
                expect(page.locator("#restart")).to_be_visible()
                return page.evaluate(
                    """() => battleSimulation(mapData, {...lastState.battle.settings, solo: true})
                    .units.map((u) => [u.i, u.t.commander ? "commander" : u.name])"""
                )

            def end():
                page.click("#end")
                expect(page.locator("#live")).to_be_hidden()

            choose(skirmish)
            page.select_option("#mode", "skirmish")
            expect(page.locator("#sideA")).to_be_visible()
            expect(page.locator("#sideB")).to_be_hidden()
            units = start("skirmish", "Hard")
            assert {i for i, _ in units} == {0, 2}, units
            assert [k for i, k in units if i == 2].count("commander") == 1
            page.click("#pause")
            expect(page.locator("#result")).to_have_text("Paused")
            tick = page.evaluate("lastState.battle.tick")
            page.wait_for_timeout(1500)
            assert page.evaluate("lastState.battle.tick") == tick
            page.click("#pause")
            expect(page.locator("#result")).to_contain_text("×")
            page.wait_for_function(
                "tick => lastState.battle.tick > tick + 10", arg=tick, timeout=8000
            )
            revision = page.evaluate("revision")
            page.click("#restart")
            page.wait_for_function(
                "r => revision > r && lastState.battle.tick < 15",
                arg=revision,
                timeout=8000,
            )
            place_first_structure(page)
            check_models(page)
            check_controls(page)
            page.click("#surrender")
            expect(page.locator("#result")).to_have_text("Defeat")
            end()
            print("Single player skirmish on", skirmish, "passed", flush=True)

            if mission not in listed:
                print("Single player campaign: not run, the folder has no AC01 or FX01")
                browser.close()
                return
            # Single > Campaign chooses the first mission.
            page.click("#menuOpen")
            entry("SINGLE").click()
            entry("CAMPAIGN").click()
            expect(page.locator("#mode")).to_have_value("campaign")
            expect(page.locator("#field")).to_have_attribute(
                "data-map", mission, timeout=30000
            )
            expect(page.locator("#battlePanel")).to_be_visible(timeout=10000)
            counts = {}
            for level in ("Easy", "Hard"):
                counts[level] = sum(1 for i, _ in start("campaign", level) if i == 0)
                expect(page.locator("#objective")).to_contain_text("beacon")
                end()
            if mission == "FX01":
                assert counts == {"Easy": 2, "Hard": 4}, counts
            start("campaign", "Medium")
            reach_beacon(page)
            expect(page.locator("#result")).to_have_text("Victory", timeout=60000)
            expect(page.locator("#nextMission")).to_be_visible()
            page.click("#nextMission")
            expect(page.locator("#field")).to_have_attribute(
                "data-map", following, timeout=30000
            )
            expect(page.locator("#live")).to_be_hidden()
            start("campaign", "Easy")
            page.click("#surrender")
            expect(page.locator("#result")).to_have_text("Defeat")
            end()
            print(
                f"Single player campaign: {mission} on Easy and Hard "
                f"({counts['Easy']} and {counts['Hard']} units), victory, "
                f"next mission {following}, defeat passed",
                flush=True,
            )
            browser.close()
    finally:
        host.stop()
        profile.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path, nargs="?")
    parser.add_argument("--wasm", type=Path, default=Path("build-web/reader.wasm"))
    parser.add_argument("--chromium")
    parser.add_argument(
        "--native",
        type=Path,
        default=Path("build-web/reader-native"),
        help="the reader built for this machine by build.sh --native, to compare maps with",
    )
    parser.add_argument(
        "--solo-only",
        action="store_true",
        help="run only the single-player check, which downloads the folder once",
    )
    opts = parser.parse_args()
    if opts.folder:
        if not opts.solo_only:
            check(opts.folder, opts.wasm, opts.chromium, opts.native)
        check_solo(opts.folder, opts.wasm, opts.chromium)
    else:
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp) / "archives"
            subprocess.run(
                [
                    str(opts.native.with_name("reader-fixture")),
                    str(folder),
                    "--browser",
                ],
                check=True,
            )
            mission_archive(folder / "Missions.ufo")
            # The made-up units, their menus, pictures and models.
            subprocess.run(
                [str(opts.native.with_name("reader-units-fixture")), str(folder)],
                check=True,
            )
            if not opts.solo_only:
                check(folder, opts.wasm, opts.chromium, opts.native, True)
            check_solo(folder, opts.wasm, opts.chromium)
