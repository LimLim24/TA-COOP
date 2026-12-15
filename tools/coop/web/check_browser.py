# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Run a two-client smoke test over a private directory without publishing any data."""

import argparse
import secrets
import threading
from pathlib import Path
from hashlib import sha256
from playwright.sync_api import sync_playwright, expect

import server


def check(folder, wasm, chromium):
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
                expect(hosts[0].locator("#guest")).to_contain_text(
                    "verified", timeout=12000
                )
                page.reload()
                page.click("#sync")
                expect(page.locator("#report")).to_contain_text(
                    "0.0 MiB downloaded", timeout=120000
                )
                print(page.inner_text("#report"))
                # Damage exactly one byte in the first cached archive.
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
    opts = parser.parse_args()
    check(opts.folder, opts.wasm, opts.chromium)
