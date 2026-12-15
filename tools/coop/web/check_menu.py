# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Check the classic main menu in headless Chromium, with and without menu art.

With no folder it writes two folders of made-up archives, one with a main
menu's art drawn by reader-fixture and one without, and checks on each: the
host meets the menu and the guest does not, the page's own art before this
browser holds any archives, the archives' art after the room's check and
again on the next visit before any check, every pixel of the background
against the native reader's, the buttons at their layout's places, arrow
keys, letters, Escape and Back, the entries that choose the room's mode and
those whose parts are not there yet, signing out, and the screen kept 4:3 in
wide and tall windows. With a folder of real archives it checks that folder's
art the same way. Needs `build.sh --native` and `pip install playwright`.

--shots DIR saves screenshots there; keep them out of the repository when
the folder holds real game data.
"""

import argparse
import secrets
import subprocess
import tempfile
import threading
from hashlib import sha256
from pathlib import Path

from playwright.sync_api import expect, sync_playwright

import server

WEB = Path(__file__).resolve().parent
BUILD = WEB.parents[2] / "build-web"
PLACES = ["SINGLE", "MULTI", "INTRO", "EXIT"]


def native_art(folder):
    """The menu art the native reader reads from a folder: lines and pixels."""
    with tempfile.TemporaryDirectory() as out:
        subprocess.run([str(BUILD / "reader-native"), str(folder), out], check=True)
        out = Path(out)
        return (
            (out / "menu.txt").read_text(encoding="utf8").splitlines(),
            (out / "menu.rgba").read_bytes(),
        )


def usable(lines):
    """Whether the lines hold a background and every place's button."""
    names = {line.split("\t")[1] for line in lines if line.startswith("button\t")}
    return (
        any(line.startswith("background\t") for line in lines) and set(PLACES) <= names
    )


def focused(page):
    return page.evaluate("document.activeElement.dataset.place || ''")


def check_keys(page):
    """Arrow keys, Enter, Escape, Back and letters on the host's menu."""
    menu = page.locator("#taMenu")
    expect(menu).to_have_attribute("data-page", "main")
    assert focused(page) == "SINGLE", focused(page)
    page.keyboard.press("ArrowDown")
    assert focused(page) == "MULTI"
    page.keyboard.press("ArrowRight")
    assert focused(page) == "EXIT"
    page.keyboard.press("ArrowUp")
    assert focused(page) == "INTRO"
    page.keyboard.press("ArrowLeft")
    assert focused(page) == "SINGLE"
    page.keyboard.press("ArrowDown")
    page.keyboard.press("Enter")
    expect(menu).to_have_attribute("data-page", "multi")
    captions = page.eval_on_selector_all(
        "#taMenu .ta-menu-entry:not([hidden])", "bs => bs.map(b => b.dataset.caption)"
    )
    assert captions == ["CO-OP", "ALLIED", "DEATHMATCH", "BACK"], captions
    page.keyboard.press("Escape")
    expect(menu).to_have_attribute("data-page", "main")
    assert focused(page) == "MULTI"
    # A two-seat room says where single player starts.
    page.keyboard.press("s")
    expect(menu).to_have_attribute("data-page", "single")
    page.keyboard.press("c")
    expect(menu.locator("[role=status]")).to_contain_text("TA-COOP window")
    page.click("#taMenu [data-action=back]")
    expect(menu).to_have_attribute("data-page", "main")
    # Options > Audio opens the music options over the room.
    page.keyboard.press("o")
    expect(menu).to_have_attribute("data-page", "options")
    page.keyboard.press("a")
    expect(menu).to_be_hidden()
    expect(page.locator("#musicPanel")).to_be_visible()
    page.click("#musicButton")
    expect(page.locator("#musicPanel")).to_be_hidden()
    page.click("#menuOpen")
    # An entry whose part is absent says so.
    page.evaluate("TaMenu.provide('audio', null)")
    page.keyboard.press("o")
    page.keyboard.press("a")
    expect(menu.locator("[role=status]")).to_contain_text("not available")
    page.evaluate("TaMenu.provide('audio', () => { window.audioOpened = true; })")
    page.keyboard.press("a")
    assert page.evaluate("window.audioOpened === true")
    page.keyboard.press("Escape")
    # A multiplayer entry chooses the room's mode and leaves the menu.
    page.keyboard.press("m")
    page.keyboard.press("d")
    expect(menu).to_be_hidden()
    assert page.input_value("#mode") == "duel"
    page.click("#menuOpen")
    page.keyboard.press("m")
    page.keyboard.press("a")
    assert page.input_value("#mode") == "skirmish"
    page.click("#menuOpen")
    page.keyboard.press("Escape")
    expect(menu).to_be_hidden()


def check_screen(page, lines, pixels, shots, name):
    """The art shown, its places and pixels, and the screen kept 4:3."""
    menu = page.locator("#taMenu")
    art = "archive" if lines and usable(lines) else "fallback"
    expect(menu).to_have_attribute("data-art", art, timeout=20000)
    buttons = {
        line.split("\t")[1]: list(map(int, line.split("\t")[2:6]))
        for line in lines
        if line.startswith("button\t")
    }
    for width, height in ((1600, 900), (900, 1200), (1280, 960)):
        page.set_viewport_size({"width": width, "height": height})
        box = page.locator(".ta-menu-screen").bounding_box()
        scale = min(width / 640, height / 480)
        assert abs(box["width"] - 640 * scale) < 1.5, (box, width, height)
        assert abs(box["height"] - 480 * scale) < 1.5, (box, width, height)
        assert abs(box["x"] - (width - box["width"]) / 2) < 1.5, box
        assert abs(box["y"] - (height - box["height"]) / 2) < 1.5, box
        for place in PLACES:
            b = page.locator(f'.ta-menu-entry[data-place="{place}"]').bounding_box()
            if art == "archive":
                x, y, w, h = buttons[place]
                assert abs(b["x"] - box["x"] - x * scale) < 1.5, (place, b)
                assert abs(b["y"] - box["y"] - y * scale) < 1.5, (place, b)
                assert abs(b["width"] - w * scale) < 1.5, (place, b)
            assert box["x"] <= b["x"] and b["x"] + b["width"] <= box["x"] + box["width"]
        if shots and (width, height) == (1600, 900):
            page.screenshot(path=str(shots / f"menu-{name}-1600x900.png"))
        if shots and (width, height) == (1280, 960):
            page.keyboard.press("m")
            page.screenshot(path=str(shots / f"menu-{name}-multiplayer.png"))
            page.keyboard.press("Escape")
        if shots and (width, height) == (900, 1200):
            page.screenshot(path=str(shots / f"menu-{name}-900x1200.png"))
    if art == "archive":
        named = " ".join(
            line.split("\t")[1] for line in lines if line.startswith("sound\t")
        )
        expect(menu).to_have_attribute("data-sounds", named)
        line = next(line for line in lines if line.startswith("background\t"))
        offset = int(line.split("\t")[-1])
        shown = page.evaluate("""() => {
          const c = document.querySelector('.ta-menu-backdrop');
          return Array.from(c.getContext('2d').getImageData(0, 0, 640, 480).data);
        }""")
        assert bytes(shown) == pixels[offset : offset + 640 * 480 * 4], name
    return art


def run(folder, wasm, chromium, shots, name):
    lines, pixels = native_art(folder)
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
            with sync_playwright() as pw, tempfile.TemporaryDirectory() as profile:
                # A profile on disk: a temporary one's storage would not hold
                # a whole installation.
                context = pw.chromium.launch_persistent_context(
                    profile,
                    executable_path=chromium,
                    headless=True,
                    viewport={"width": 1600, "height": 900},
                )
                page = context.pages[0] if context.pages else context.new_page()
                errors = []
                page.on("pageerror", lambda e: errors.append(str(e)))
                page.on("dialog", lambda d: d.accept())

                def sign_in(page, seat):
                    page.goto(origin + "/#" + invites[seat])
                    page.fill("#playerName", ["Will", "Ben"][seat])
                    page.fill("#code", codes[seat])
                    page.click("#login button")
                    page.wait_for_selector("#room", timeout=8000)

                sign_in(page, 0)
                menu = page.locator("#taMenu")
                expect(menu).to_be_visible()
                # Nothing is cached yet: the room's own art.
                expect(menu).to_have_attribute("data-art", "fallback")
                if shots:
                    page.screenshot(path=str(shots / f"menu-{name}-first-visit.png"))
                check_keys(page)
                page.click("#sync")
                expect(page.locator("#sync")).to_be_enabled(timeout=900000)
                assert not page.inner_text("#error"), page.inner_text("#error")
                page.click("#menuOpen")
                shown = check_screen(page, lines, pixels, shots, name)
                page.keyboard.press("Escape")
                # The next visit reads the cached archives before any check.
                page.reload()
                page.wait_for_selector("#room", timeout=8000)
                expect(menu).to_be_visible()
                expect(menu).to_have_attribute("data-art", shown, timeout=60000)
                if shown == "archive":
                    expect(page.locator(".ta-menu-decoration")).to_have_count(
                        sum(
                            1
                            for line in lines
                            if line.startswith("resting\t")
                            and line.split("\t")[1] not in PLACES
                        )
                    )
                page.keyboard.press("Escape")
                # The page's check still opens the files the menu looked at.
                page.click("#sync")
                expect(page.locator("#sync")).to_be_enabled(timeout=900000)
                assert "entries read locally" in page.inner_text("#report")
                print(f"Room check ({name}):", page.inner_text("#report"))
                assert not page.inner_text("#error"), page.inner_text("#error")
                # A guest goes straight to the room and opens the menu itself.
                browser = pw.chromium.launch(executable_path=chromium, headless=True)
                guest = browser.new_page(viewport={"width": 1280, "height": 800})
                guest.on("pageerror", lambda e: errors.append(str(e)))
                sign_in(guest, 1)
                expect(guest.locator("#taMenu")).to_be_hidden()
                guest.click("#menuOpen")
                expect(guest.locator("#taMenu")).to_have_attribute("data-page", "guest")
                guest.keyboard.press("j")
                expect(guest.locator("#taMenu")).to_be_hidden()
                # Quit signs out, and the menu leaves with the room.
                page.click("#menuOpen")
                page.keyboard.press("q")
                page.wait_for_selector("#login")
                expect(menu).to_be_hidden()
                assert not errors, errors
                browser.close()
                context.close()
        finally:
            http.shutdown()
    problems = [line for line in lines if line.startswith("problem\t")]
    print(
        f"Menu ({name}): {shown} art, {len(problems)} menu files absent or undecodable"
    )
    return shown


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("folder", type=Path, nargs="?", help="real archives")
    parser.add_argument("--wasm", type=Path, default=BUILD / "reader.wasm")
    parser.add_argument("--chromium")
    parser.add_argument("--shots", type=Path, help="save screenshots here")
    opts = parser.parse_args()
    if opts.shots:
        opts.shots.mkdir(parents=True, exist_ok=True)
    if opts.folder:
        assert (
            run(opts.folder, opts.wasm, opts.chromium, opts.shots, "real") == "archive"
        )
    else:
        with tempfile.TemporaryDirectory() as tmp:
            for name, options, art in (
                ("synthetic", [], "archive"),
                ("missing", ["--no-menu-art"], "fallback"),
            ):
                folder = Path(tmp) / name
                subprocess.run(
                    [str(BUILD / "reader-fixture"), str(folder), "--browser", *options],
                    check=True,
                )
                assert run(folder, opts.wasm, opts.chromium, opts.shots, name) == art
