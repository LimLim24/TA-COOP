# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Play the short through the browser room without installed archives."""
import os
import threading
from types import SimpleNamespace
from playwright.sync_api import sync_playwright
from server import Handler, RoomServer


def check():
    with RoomServer(("127.0.0.1", 0), Handler) as room, sync_playwright() as pw:
        origin = f"http://127.0.0.1:{room.server_port}"
        room.service = SimpleNamespace(origin=origin, solo=True, invites={}, accounts={}, music={}, cookie="local", state=lambda *_: None)
        threading.Thread(target=room.serve_forever, daemon=True).start()
        browser = pw.chromium.launch(executable_path=os.getenv("CHROMIUM"))
        page = browser.new_page()
        errors = []
        page.on("pageerror", lambda e: errors.append(e.stack))
        page.add_init_script("""const NativeAudio = window.Audio;
        window.Audio = class extends NativeAudio {
          constructor(src){super(src); if(src==='/signal.mp3')window.score=this;}
        };""")
        page.route("**/state*", lambda route: route.fulfill(status=401, json={}))
        page.goto(origin)
        page.evaluate("TaMenu.open('options')")
        watch = page.locator('[data-action="cinema"]')
        watch.click(timeout=3000)
        page.wait_for_timeout(1200)
        assert page.evaluate("window.score?.currentTime > 0.4"), errors
        page.keyboard.press("Escape")
        page.wait_for_selector("#cinema", state="detached", timeout=6000)
        assert page.evaluate("score.paused")
        watch.click()
        page.click("#cinema button")
        assert not page.query_selector("#cinema")
        watch.click()
        page.wait_for_timeout(1200)
        assert page.evaluate("window.score?.currentTime > 0.4"), errors
        for seconds in [3, 10, 19, 28, 34]:
            page.wait_for_timeout(max(0, int(1000 * (seconds - page.evaluate("score.currentTime")))))
            assert page.evaluate("""()=>{
            const c=document.querySelector('#cinema canvas');
            return c.getContext('2d').getImageData(0,0,c.width,c.height).data.some((v,i)=>i%4===0&&v>100)
            }""")
        page.wait_for_selector("#cinema", state="detached", timeout=6000)
        assert watch.is_visible()
        with page.expect_file_chooser() as chooser:
            page.locator('[data-action="movie"]').click()
        chooser.value.set_files({"name": "bad.mp4", "mimeType": "video/mp4", "buffer": b"invalid"})
        page.wait_for_selector("#cinema output:not(:empty)", timeout=3000)
        assert page.evaluate("document.querySelector('#cinema video').src.startsWith('blob:')")
        page.click("#cinema button")
        page.wait_for_selector("#cinema", state="detached")
        assert not errors, errors
        browser.close()
        room.shutdown()


if __name__ == "__main__":
    check()
