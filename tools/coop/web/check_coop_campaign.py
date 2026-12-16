# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Play two missions in separate browser contexts over a private invitation."""

import argparse
from hashlib import sha256
from pathlib import Path
import secrets
import subprocess
import tempfile
import threading

from playwright.sync_api import expect, sync_playwright

import server
from check_campaign_page import FIXTURE, move_to, open_briefing
from check_lockstep import matching


def play(folder, chromium):
    code = secrets.token_urlsafe(16)
    invites = {secrets.token_urlsafe(24): seat for seat in server.SEATS}
    keys = {seat: sha256(code.encode()).hexdigest() for seat in server.SEATS}
    with server.RoomServer(("127.0.0.1", 0), server.Handler) as http:
        origin = f"http://127.0.0.1:{http.server_port}"
        service = http.service = server.Service(
            folder,
            keys,
            "https://fixture.example.ts.net:10000",
            server.ENGINE.parent / "reader.wasm",
            invites=invites,
            engine=server.ENGINE,
        )
        service.origin = origin
        service.cookie = "campaign_test"
        threading.Thread(target=http.serve_forever, daemon=True).start()
        try:
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=chromium, headless=True)
                pages = {}
                errors = []
                for invite, seat in invites.items():
                    page = pages[seat] = browser.new_page(
                        viewport={"width": 1366, "height": 768}
                    )
                    page.on("pageerror", lambda e: errors.append(str(e)))
                    page.on("dialog", lambda d: d.accept())
                    page.goto(origin + "/#" + invite)
                    page.fill("#playerName", seat)
                    page.fill("#code", code)
                    page.click("#login button")
                    expect(page.locator("#report")).to_contain_text(
                        "entries read locally", timeout=30000
                    )
                host, guest = pages["host"], pages["guest"]
                host.keyboard.press("m")
                host.keyboard.press("c")
                expect(host.locator("#taMenu")).to_be_hidden()
                expect(host.locator("#guest")).to_contain_text(
                    "verified", timeout=10000
                )
                host.select_option("#speed", "2")
                open_briefing(host, "Fixture Campaign", 0)
                for mission in (0, 1):
                    host.click("#briefingStart")
                    for page in pages.values():
                        page.wait_for_function(
                            "m=>game && game.sim.kind==='engine' && game.sim.conditions && game.sim.settled>3 && lastState.battle.settings.mission===m",
                            arg=mission,
                            timeout=60000,
                        )
                        assert page.evaluate("game.sim.owner(seat)") == 0
                    host.click("#guideOpen")
                    host.fill("#guideQuery", "armlab")
                    expect(host.locator('#guideList [data-unit="armlab"]')).to_contain_text(
                        "Unavailable in this match"
                    )
                    host.keyboard.press("Escape")
                    expect(host.locator("#guide")).to_be_hidden()
                    if mission == 1:
                        break
                    # The guest gives the winning order for their shared army.
                    move_to(guest, 800, 800, "armpw")
                    for page in pages.values():
                        page.wait_for_function(
                            "()=>game.sim.winner===0", timeout=180000
                        )
                    print(
                        "Shared victory with",
                        len(matching(host, guest, 1)),
                        "matching checkpoints",
                    )
                    assert service.battle.drift is None
                    expect(guest.locator("#nextMission")).to_be_hidden()
                    host.click("#nextMission", timeout=15000)
                    expect(host.locator("#briefing h2")).to_contain_text(
                        "Fixture Power", timeout=15000
                    )
                assert not errors, errors
                print("Both seats reached mission two on the engine")
                browser.close()
        finally:
            http.shutdown()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--chromium")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        subprocess.run([str(FIXTURE), folder], check=True)
        play(Path(folder), args.chromium)
