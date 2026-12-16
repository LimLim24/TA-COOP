# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Play two browsers in lockstep through an invitation room on loopback.

Each browser has its own profile on disk and every request it makes waits a
simulated network delay with jitter. An allied skirmish and a deathmatch are
played: orders from both seats, the two simulations' checksums compared over
some hundreds of ticks, a stalled guest the host waits for, pause and resume
from either seat, a change made to one browser's simulation that pauses both
out of sync, the host's resync, a guest that reloads and replays the battle,
a third browser refused, and the end. With no folder, the made-up archives
of check_browser.py are used; with one, its archives.
"""

import argparse
from pathlib import Path
import re
import secrets
import subprocess
import tempfile
import threading
import time
from hashlib import sha256

from playwright.sync_api import sync_playwright, expect

import server
from battle import LEAD
from check_browser import mission_archive, place_first_structure

# Each way, a request waits this many milliseconds and up to JITTER more.
LATENCY = 40
JITTER = 120
NETWORK = f"""(() => {{
  const send = window.fetch.bind(window);
  const pause = (ms) => new Promise((done) => setTimeout(done, ms));
  window.extraLag = 0;
  window.fetch = async (...args) => {{
    await pause({LATENCY} + Math.random() * {JITTER} + window.extraLag);
    const reply = await send(...args);
    await pause({LATENCY} + Math.random() * {JITTER});
    return reply;
  }};
}})();"""
# Ticks the browsers must play with matching checksums in each battle.
TICKS = 300


def tick(page):
    return page.evaluate("game ? game.sim.tick : -1")


def sums(page):
    return dict(page.evaluate("[...game.link.lock.checksums]"))


def matching(host, guest, at_least):
    """The checkpoints both browsers made, which must all be equal."""
    a, b = sums(host), sums(guest)
    both = sorted(set(a) & set(b))
    differ = [t for t in both if a[t] != b[t]]
    assert not differ, ("checksums differ at", differ[:5])
    assert len(both) >= at_least, (len(both), at_least)
    return both


def wait_ticks(page, target, timeout=90000):
    page.wait_for_function(
        "t => game && game.sim.tick >= t", arg=target, timeout=timeout
    )


def running(page):
    expect(page.locator("#result")).to_contain_text("×", timeout=30000)


def close_menu(page):
    """Leaves the main menu (public/menu.js) the room opens with."""
    menu = page.locator("#taMenu")
    try:
        menu.wait_for(state="visible", timeout=5000)
    except Exception:
        return
    page.keyboard.press("Escape")
    expect(menu).to_be_hidden()


def prepare(page):
    close_menu(page)
    page.click("#sync")
    expect(page.locator("#sync")).to_be_enabled(timeout=1200000)
    assert "entries read locally" in page.inner_text("#report"), page.inner_text(
        "#report"
    )


def wander(page, count):
    """Queue moves for the seat's commander, a few ticks apart, after its build."""
    page.keyboard.press("Control+c")
    for n in range(count):
        page.evaluate(
            """n => {
              const w = mapData.world, x = (0.2 + 0.1 * n) * w.width, y = (0.3 + 0.07 * n) * w.height;
              game.click([Math.round(x * 65535 / w.width), Math.round(y * 65535 / w.height)],
                {button: 0, shiftKey: true}, 1);
            }""",
            n,
        )
        page.wait_for_timeout(120)


def battle(host, guest, svc, mode, map_name, shots):
    """One battle in lockstep; returns a line for the report."""
    host.select_option("#map", map_name)
    for page in (host, guest):
        expect(page.locator("#field")).to_have_attribute(
            "data-map", map_name, timeout=60000
        )
        expect(page.locator("#battlePanel")).to_be_visible(timeout=20000)
    host.select_option("#mode", mode)
    host.select_option("#speed", "2")
    host.click("#start")
    for page in (host, guest):
        expect(page.locator("#live")).to_be_visible(timeout=15000)
        running(page)
    # Both browsers report their starting state once their simulation is
    # ready, which a slow machine reaches after the battle screen shows.
    started = svc.battle
    for _ in range(150):
        if started.agreed or started.refused is not None:
            break
        time.sleep(0.1)
    assert started.agreed and started.refused is None, started.refused
    # Orders from both seats: each places its commander's first building,
    # and the host's army goes on the attack.
    place_first_structure(host)
    place_first_structure(guest)
    for page in (host, guest):
        wander(page, 6)
    wait_ticks(host, TICKS)
    wait_ticks(guest, TICKS)
    played = len(matching(host, guest, TICKS // 20 - 2))
    assert started.drift is None
    orders = len(started.orders)
    assert {o[1] for o in started.orders} == {"host", "guest"}, started.orders

    # A stalled guest: the host stops within the lead and says whom it
    # waits for, then both go on.
    guest.evaluate("window.extraLag = 2500")
    host.wait_for_function(
        "() => document.getElementById('result').textContent.includes('Waiting for Ben')",
        timeout=15000,
    )
    stalled = tick(host)
    host.wait_for_timeout(1000)
    assert tick(host) == stalled, (stalled, tick(host))
    assert stalled - min(started.reached.values()) <= LEAD + 1, (
        stalled,
        started.reached,
    )
    guest.evaluate("window.extraLag = 0")
    wait_ticks(host, stalled + 40)
    running(guest)

    # Pause from the guest, resume from the host.
    guest.click("#pause")
    for page in (host, guest):
        expect(page.locator("#result")).to_have_text("Paused")
    paused = tick(host)
    host.wait_for_timeout(800)
    assert tick(host) == paused
    host.click("#pause")
    for page in (host, guest):
        running(page)
    wait_ticks(guest, paused + 40)
    matching(host, guest, played)

    # A change to the guest's simulation alone: the next checkpoint differs
    # and both browsers stop, naming the tick.
    guest.evaluate("game.sim.banks[game.sim.owner(seat)].m += 1")
    told = []
    for page in (host, guest):
        expect(page.locator("#result")).to_contain_text(
            "Out of sync at tick", timeout=20000
        )
        told.append(int(re.search(r"tick (\d+)", page.inner_text("#result"))[1]))
        expect(page.locator("#lockNote")).to_contain_text("Out of sync at tick")
    assert told[0] == told[1] == started.drift, (told, started.drift)
    expect(host.locator("#resync")).to_be_visible()
    expect(guest.locator("#resync")).to_be_hidden()
    expect(guest.locator("#lockNote")).to_contain_text("Waiting for the host")
    stopped = [tick(host), tick(guest)]
    host.wait_for_timeout(1000)
    assert [tick(host), tick(guest)] == stopped
    if shots:
        host.screenshot(path=str(shots / f"{mode}-host-out-of-sync.png"))
        guest.screenshot(path=str(shots / f"{mode}-guest-out-of-sync.png"))

    # The host resyncs: both rebuild from the start and the order log.
    revision = svc.revision
    host.click("#resync")
    for page in (host, guest):
        page.wait_for_function(
            "r => game && game.revision > r", arg=revision, timeout=20000
        )
        running(page)
    assert svc.battle is started and started.drift is None
    resumed = max(stopped)
    wait_ticks(host, resumed + 60)
    wait_ticks(guest, resumed + 60)
    replayed = len(matching(host, guest, resumed // 20))

    # The guest reloads its page, prepares again and replays the battle.
    guest.reload()
    guest.wait_for_selector("#room", timeout=15000)
    prepare(guest)
    expect(guest.locator("#live")).to_be_visible(timeout=60000)
    running(guest)
    back = tick(host)
    wait_ticks(guest, back + 40, timeout=180000)
    wait_ticks(host, back + 40)
    rejoined = len(matching(host, guest, back // 20))
    assert started.drift is None
    if shots:
        host.screenshot(path=str(shots / f"{mode}-host-after-rejoin.png"))
        guest.screenshot(path=str(shots / f"{mode}-guest-after-rejoin.png"))

    # The host ends the battle for both.
    host.click("#end")
    for page in (host, guest):
        expect(page.locator("#live")).to_be_hidden(timeout=15000)
    return (
        f"{mode} on {map_name}: {played} matching checkpoints in the first "
        f"{TICKS} ticks, {orders} orders from both seats, the host held at tick "
        f"{stalled} for a stalled guest, pause and resume, drift caught at tick "
        f"{told[0]} on both, resync with {replayed} matching checkpoints, a "
        f"reloaded guest replayed {rejoined} matching checkpoints, end"
    )


def check(folder, wasm, chromium, profiles, shots):
    password = secrets.token_urlsafe(16)
    invites = [secrets.token_urlsafe(24) for _ in server.SEATS]
    keys = {s: sha256(password.encode()).hexdigest() for s in server.SEATS}
    with server.RoomServer(("127.0.0.1", 0), server.Handler) as http:
        origin = f"http://127.0.0.1:{http.server_port}"
        svc = http.service = server.Service(
            folder,
            keys,
            "https://fixture.example.ts.net:10000",
            wasm,
            invites=dict(zip(invites, server.SEATS)),
        )
        # The invitation room without a public tunnel, as check_browser.py.
        svc.origin = origin
        svc.cookie = "fixture_session"
        threading.Thread(target=http.serve_forever, daemon=True).start()
        try:
            with sync_playwright() as pw:
                pages = []
                for invite, name in zip(invites, ("Will", "Ben")):
                    context = pw.chromium.launch_persistent_context(
                        str(profiles / name),
                        executable_path=chromium,
                        headless=True,
                        viewport={"width": 1400, "height": 900},
                    )
                    context.add_init_script(NETWORK)
                    page = context.new_page()
                    page.on("pageerror", lambda e: print("page error:", e))
                    page.on("dialog", lambda d: d.accept())
                    page.goto(origin + "/#" + invite)
                    page.fill("#playerName", name)
                    page.fill("#code", password)
                    page.click("#login button")
                    page.wait_for_selector("#room", timeout=15000)
                    prepare(page)
                    print(name, page.inner_text("#report"), flush=True)
                    pages.append(page)
                host, guest = pages
                expect(host.locator("#guestName")).to_have_text("Ben", timeout=15000)
                expect(guest.locator("#hostName")).to_have_text("Will")
                # A third browser cannot take a seat in use.
                third = pw.chromium.launch(executable_path=chromium, headless=True)
                other = third.new_page()
                other.goto(origin + "/#" + invites[1])
                other.fill("#playerName", "Other")
                other.fill("#code", password)
                other.click("#login button")
                expect(other.locator("#error")).to_contain_text("already in use")
                third.close()
                maps = host.locator("#map option").evaluate_all(
                    "opts=>opts.map(o=>o.value)"
                )
                skirmish = next(
                    (m for m in ("Base", "Painted Desert") if m in maps),
                    next(m for m in maps if not re.fullmatch(r"[A-Z]{2}[0-9]+", m)),
                )
                for mode in ("skirmish", "duel"):
                    print(battle(host, guest, svc, mode, skirmish, shots), flush=True)
                for page in pages:
                    page.context.close()
        finally:
            http.shutdown()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path, nargs="?")
    parser.add_argument("--wasm", type=Path, default=Path("build-web/reader.wasm"))
    parser.add_argument("--chromium")
    parser.add_argument(
        "--native",
        type=Path,
        default=Path("build-web/reader-native"),
        help="the folder of build.sh --native's programs, which make the made-up archives",
    )
    parser.add_argument(
        "--profiles",
        type=Path,
        help="where the two browser profiles are kept (default: a temporary folder)",
    )
    parser.add_argument("--shots", type=Path, help="a folder for screenshots")
    opts = parser.parse_args()
    if opts.shots:
        opts.shots.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        profiles = opts.profiles or Path(tmp) / "profiles"
        folder = opts.folder
        if not folder:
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
            subprocess.run(
                [str(opts.native.with_name("reader-units-fixture")), str(folder)],
                check=True,
            )
        check(folder, opts.wasm, opts.chromium, profiles, opts.shots)
