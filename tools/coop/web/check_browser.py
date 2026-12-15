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


def check(folder, wasm, chromium, native):
    codes = [secrets.token_urlsafe(24) for _ in server.SEATS]
    keys = {
        seat: sha256(code.encode()).hexdigest()
        for seat, code in zip(server.SEATS, codes)
    }
    with server.ThreadingHTTPServer(("127.0.0.1", 0), server.Handler) as http:
        origin = f"http://127.0.0.1:{http.server_port}"
        http.service = server.Service(folder, keys, origin, wasm)
        threading.Thread(target=http.serve_forever, daemon=True).start()
        try:
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=chromium, headless=True)
                hosts = []
                for i, code in enumerate(codes):
                    page = browser.new_page()
                    hosts.append(page)
                    page.on("pageerror", lambda e: print(e))
                    page.goto(origin)
                    assert page.request.get(origin + "/manifest").status == 401
                    assert (
                        page.request.get(
                            origin + "/chunk/" + next(iter(http.service.locations))
                        ).status
                        == 401
                    )
                    page.fill("#code", code)
                    page.click("#login button")
                    page.wait_for_selector("#room", timeout=8000)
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
    parser.add_argument("folder", type=Path)
    parser.add_argument("--wasm", type=Path, default=Path("build-web/reader.wasm"))
    parser.add_argument("--chromium")
    parser.add_argument(
        "--native",
        type=Path,
        default=Path("build-web/reader-native"),
        help="the reader built for this machine by build.sh --native, to compare maps with",
    )
    opts = parser.parse_args()
    check(opts.folder, opts.wasm, opts.chromium, opts.native)
