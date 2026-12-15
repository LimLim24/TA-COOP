# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Run a two-client smoke test over a private directory without publishing any data."""

import argparse
import secrets
import subprocess
import tempfile
import threading
from pathlib import Path
from hashlib import sha256
from playwright.sync_api import sync_playwright, expect

import server


def check_maps(page, folder, native):
    """Hold the page's map list and drawn minimaps to the native reader's."""
    with tempfile.TemporaryDirectory() as out:
        subprocess.run([str(native), str(folder), out], check=True)
        out = Path(out)
        maps = [
            name[:-4]
            for name in (out / "maps.txt").read_text(encoding="utf8").splitlines()
        ]
        listed = page.locator("#map option").all_text_contents()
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
    maps = host.locator("#map option").all_text_contents()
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


def check_battles(host, guest):
    def accept_dialog(dialog):
        dialog.accept()

    host.select_option("#map", "AC01")
    for page in [host, guest]:
        expect(page.locator("#field")).to_have_attribute(
            "data-map", "AC01", timeout=15000
        )
        page.on("dialog", accept_dialog)
    for mode in ["duel", "skirmish", "campaign"]:
        host.select_option("#mode", mode)
        host.select_option("#speed", "2")
        host.click("#start")
        for page in (host, guest):
            expect(page.locator("#live")).to_be_visible(timeout=8000)
            expect(page.locator("#result")).to_contain_text("×")
        if mode == "campaign":
            expect(guest.locator("#objective")).to_contain_text("beacon")
            assert host.evaluate("mapData.scenario.schemas[0].units.length") > 20
        else:
            host.click('[data-product="mine"]')
            host.click(
                "#field",
                position={
                    "x": host.locator("#field").bounding_box()["width"] / 2 + 40,
                    "y": host.locator("#field").bounding_box()["height"] / 2,
                },
            )
            expect(host.locator("#picked")).to_contain_text("mine")

        guest.click("#army")
        guest.click("#attack")
        guest.click("#field")
        guest.click("#pause")
        for page in [host, guest]:
            expect(page.locator("#result")).to_have_text("Paused")
        host.click("#pause")
        expect(guest.locator("#result")).to_contain_text("×")
        if mode == "campaign":
            guest.click("#army")
            guest.evaluate(
                """()=>{const [_,x,y]=mapData.scenario.header.moveunittoradius.split(",");
            game.click([Math.round(x*65535/mapData.world.width),Math.round(y*65535/mapData.world.height)],{button:2},1)}"""
            )
            for page in [host, guest]:
                expect(page.locator("#result")).to_have_text("Victory", timeout=35000)
            host.click("#nextMission")
            expect(guest.locator("#field")).to_have_attribute(
                "data-map", "AC02", timeout=10000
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
                    page.click("#sync")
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
                if "AC01" in hosts[0].locator("#map option").all_text_contents():
                    check_battles(*hosts)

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
                page.click("details summary")
                page.click("#clear")
                expect(page.locator("#report")).to_contain_text("cleared")
                page.click("#exit")
                page.wait_for_selector("#login")
                assert page.request.get(origin + "/manifest").status == 401
                browser.close()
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
        help="the reader built for this machine by build.sh --native, to compare maps with",
    )
    opts = parser.parse_args()
    if opts.folder:
        check(opts.folder, opts.wasm, opts.chromium, opts.native)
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
            check(folder, opts.wasm, opts.chromium, opts.native, True)
