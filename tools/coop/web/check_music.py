# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Play synthetic music through the page in headless Chromium: no soundtrack is needed or read.

Makes short tones (MP3, OGG and FLAC through ffmpeg when it is installed, WAV
always), a damaged track and a deleted one, serves them from a loopback room
and checks that nothing plays before a click, that menus are silent, the
calm and battle scenes and the combat mood, that a damaged or missing track is
skipped with a note, that volume and mute survive a reload, and that files
picked in a second browser play from that browser alone.
"""

import argparse
from hashlib import sha256
from pathlib import Path
import secrets
import shutil
import struct
import subprocess
import tempfile
import threading

from playwright.sync_api import expect, sync_playwright

import music
import server

STATUS = "() => window.TaMusic.status()"


def wav(path, seconds=1.5, rate=22050, frequency=330):
    """A 16-bit mono sine tone."""
    import math

    frames = int(seconds * rate)
    data = b"".join(
        struct.pack("<h", int(8000 * math.sin(2 * math.pi * frequency * n / rate)))
        for n in range(frames)
    )
    header = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt "
    header += struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16)
    path.write_bytes(header + b"data" + struct.pack("<I", len(data)) + data)


def encode(path, codec):
    """A tone in a compressed format, or False when ffmpeg cannot make it."""
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        return False
    result = subprocess.run(
        [ffmpeg, "-loglevel", "error", "-y", "-f", "lavfi"]
        + ["-i", "sine=frequency=440:duration=1.5", "-c:a", codec, str(path)],
        capture_output=True,
    )
    return result.returncode == 0


def make_disc(folder):
    """Tracks 2-10: 2-4 compressed when possible, 6 damaged, 7 deleted later.

    Files 2-8 are battle tracks and 9-10 calm, as on the game's disc.
    """
    made = {}
    for track, ext, codec in (
        (2, "mp3", "libmp3lame"),
        (3, "ogg", "libvorbis"),
        (4, "flac", "flac"),
    ):
        if encode(folder / f"{track}.{ext}", codec):
            made[track] = ext
        else:
            wav(folder / f"{track}.wav")
            made[track] = "wav"
    for track in (5, 7, 8, 9, 10):
        wav(folder / f"{track}.wav", frequency=200 + 40 * track)
        made[track] = "wav"
    (folder / "6.wav").write_bytes(b"RIFF\x10\x00\x00\x00WAVEnot audio")
    made[6] = "wav"
    return made


def wait(page, expression, arg=None, timeout=15000):
    page.wait_for_function(expression, arg=arg, timeout=timeout)


def leave_menu(page):
    """The host meets the main menu on entering; Escape leaves it for the room."""
    page.wait_for_selector("#taMenu", state="attached")
    if page.locator("#taMenu").is_visible():
        page.keyboard.press("Escape")
        expect(page.locator("#taMenu")).to_be_hidden()


def check_room(page, origin, code, made):
    page.goto(origin)
    page.wait_for_function("() => window.TaMusic")
    # Without a click nothing plays, even when a scene asks for music.
    page.evaluate("() => TaMusic.setScene('calm')")
    page.wait_for_timeout(500)
    s = page.evaluate(STATUS)
    assert not s["unlocked"] and not s["playing"] and s["paused"], s
    page.evaluate("() => TaMusic.setScene('menu')")
    page.fill("#code", code)
    page.click("#login button")
    page.wait_for_selector("#room:not([hidden])")
    leave_menu(page)
    s = page.evaluate(STATUS)
    assert s["unlocked"] and not s["playing"], s
    print("Before a click: silent. After it, the menu stays silent as in the game.")

    # Calm, then battle after the fade; the room's folder is the source.
    page.evaluate("() => { Math.random = () => 0; TaMusic.setScene('calm'); }")
    wait(page, "() => TaMusic.status().playing && !TaMusic.status().paused")
    s = page.evaluate(STATUS)
    assert s["source"] == "room" and s["kind"] == "calm" and s["track"] in (9, 10), s
    assert [t["track"] for t in s["tracks"]] == list(range(2, 11)), s["tracks"]
    calm = s["track"]
    page.evaluate("() => TaMusic.setScene('battle')")
    wait(page, "() => TaMusic.status().playing && TaMusic.status().track <= 8")
    s = page.evaluate(STATUS)
    assert s["kind"] == "battle", s
    print(f"Calm track {calm}, then after the fade battle track {s['track']}.")

    # Step through the battle tracks: each format plays or is skipped, the
    # damaged and the missing track are skipped with a note.
    played = set()
    for _ in range(12):
        s = page.evaluate(STATUS)
        if s["playing"]:
            wait(page, "() => !TaMusic.status().paused")
            played.add(s["track"])
        if {6, 7} <= set(s["skipped"]) and played >= {2, 5}:
            break
        page.click("#musicButton")
        page.click("#musicNext")
        page.click("#musicButton")
        page.wait_for_timeout(400)
    s = page.evaluate(STATUS)
    assert {6, 7} <= set(s["skipped"]), s
    assert any("could not be decoded" in n for n in s["notes"]), s["notes"]
    assert any("missing" in n for n in s["notes"]), s["notes"]
    assert page.is_visible("#musicNote")
    formats = sorted({made[t] for t in played})
    print(
        f"Played tracks {sorted(played)} ({', '.join(formats)}); skipped {sorted(s['skipped'])} with notes."
    )

    # The combat mood of a battle: heavy fighting turns battle, the end of
    # the match stops the music, the menu silences it.
    page.evaluate("() => TaMusic.setScene('menu')")
    s = page.evaluate("""() => {
      const unit = (i) => ({ i, hp: 10 });
      const units = Array.from({ length: 31 }, () => unit(0));
      const sim = { tick: 0, shots: [], units, winner: null };
      TaMusic.battleStep(sim, 0);
      const kinds = [TaMusic.status().kind];
      for (let n = 1; n <= 14; n++) {
        sim.tick = n * 11;
        sim.shots = Array.from({ length: 8 }, () => [units[0], unit(1)]);
        TaMusic.battleStep(sim, 0);
        kinds.push(TaMusic.status().kind);
      }
      window.moodSim = sim;
      return kinds;
    }""")
    assert s[0] == "calm" and s[-1] == "battle", s
    print(f"Mood: calm, battle after {s.index('battle')} game seconds of fighting.")
    s = page.evaluate(
        "() => { moodSim.winner = 0; TaMusic.battleStep(moodSim, 0); return TaMusic.status(); }"
    )
    page.wait_for_timeout(300)
    assert page.evaluate("() => TaMusic.status().paused"), s
    page.evaluate("() => TaMusic.setScene('menu')")
    s = page.evaluate(STATUS)
    assert s["kind"] == "menu" and not s["playing"], s

    # Volume and mute persist in this browser.
    page.click("#musicButton")
    page.fill("#musicVolume", "30")
    page.check("#musicMute")
    page.reload()
    page.wait_for_function("() => window.TaMusic")
    s = page.evaluate(STATUS)
    assert abs(s["volume"] - 0.3) < 1e-6 and s["muted"], s
    print("Volume 30% and mute kept after a reload.")


def check_local(page, origin, folder):
    """Files a player picks play in that browser, in name order."""
    page.goto(origin)
    page.wait_for_function("() => window.TaMusic")
    picks = folder / "picked"
    picks.mkdir()
    wav(picks / "b side.wav", frequency=500)
    wav(picks / "A side.wav", frequency=600)
    (picks / "c.flac").write_bytes(b"fLaC broken")
    page.click("#musicButton")
    page.set_input_files("#musicFiles", [str(p) for p in sorted(picks.iterdir())])
    s = page.evaluate(STATUS)
    assert s["source"] == "local" and [t["track"] for t in s["tracks"]] == [2, 3, 4], s
    page.click("#musicPlay")
    wait(page, "() => TaMusic.status().playing && !TaMusic.status().paused")
    s = page.evaluate(STATUS)
    assert s["track"] == 2, s
    names = page.locator("#musicTracks li").all_text_contents()
    assert names[0].startswith("2 · A side.wav"), names
    page.click("#musicNext")
    page.click("#musicNext")
    wait(page, "() => TaMusic.status().skipped.includes(4)")
    print("Picked files: played in name order; a damaged FLAC skipped.")


def install(browser, game, folder, wasm, keys, code):
    """A second loopback room whose music is the installation's own folder."""
    found = music.music_folder(game)
    if found is None:
        raise SystemExit(f"No music folder in {game}")
    disc = music.scan_disc(found)
    print(f"Installation music folder: {found.name}/, tracks {sorted(disc)}")
    with server.RoomServer(("127.0.0.1", 0), server.Handler) as http:
        origin = f"http://127.0.0.1:{http.server_port}"
        http.service = server.Service(folder, keys, origin, wasm, music=found)
        threading.Thread(target=http.serve_forever, daemon=True).start()
        try:
            check_install(browser.new_context().new_page(), origin, code, disc)
        finally:
            http.shutdown()


def check_install(page, origin, code, disc):
    """Play every track of an installed game's music folder, then the scenes.

    Nothing of the installation is copied: the room reads its music folder
    in place, for this loopback browser only.
    """
    page.goto(origin)
    page.wait_for_function("() => window.TaMusic")
    page.fill("#code", code)
    page.click("#login button")
    page.wait_for_selector("#room:not([hidden])")
    leave_menu(page)
    page.evaluate("() => { Math.random = () => 0; }")
    page.click("#musicButton")
    page.click("#musicPlay")
    wait(page, "() => TaMusic.status().tracks.length > 0")
    listed = page.evaluate(STATUS)["tracks"]
    assert [t["track"] for t in listed] == sorted(disc), listed
    order = []
    for _ in disc:
        wait(
            page,
            "() => { const s = TaMusic.status(); return s.playing && !s.paused && s.time > 0.5 }",
            timeout=30000,
        )
        s = page.evaluate(STATUS)
        order.append((s["track"], round(s["duration"], 1)))
        page.click("#musicNext")
    print(
        "Played in order:",
        ", ".join(
            f"{t} ({next(x['kind'] for x in listed if x['track'] == t)}, {d} s)"
            for t, d in order
        ),
    )
    assert [t for t, _ in order] == sorted(disc), order
    page.click("#musicStop")
    page.evaluate("() => TaMusic.setScene('menu')")
    scenes = []
    for scene, timeout in (("calm", 30000), ("battle", 30000), ("calm", 40000)):
        page.evaluate("s => TaMusic.setScene(s)", scene)
        wait(
            page,
            """k => { const s = TaMusic.status();
              const t = s.tracks.find((x) => x.track === s.track);
              return s.kind === k && s.playing && t && t.kind === k && s.time > 0.3 }""",
            arg=scene,
            timeout=timeout,
        )
        s = page.evaluate(STATUS)
        kind = next(x["kind"] for x in listed if x["track"] == s["track"])
        assert kind == scene, (scene, s["track"], kind)
        scenes.append(f"{scene} -> track {s['track']}")
    page.evaluate("() => TaMusic.setScene('menu')")
    s = page.evaluate(STATUS)
    assert not s["playing"], s
    print("Scenes:", "; ".join(scenes), "; menu -> silent")
    skipped = page.evaluate(STATUS)["skipped"]
    assert not skipped, skipped


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--chromium", help="path of a Chromium or Chrome to use")
    parser.add_argument(
        "--install",
        type=Path,
        help="also play the music folder of this game installation (read in place)",
    )
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        (folder / "data.hpi").write_bytes(b"HAPI\x00\x00\x01\x00fixture")
        wasm = folder / "reader.wasm"
        wasm.write_bytes(b"fixture")
        (folder / "music").mkdir()
        made = make_disc(folder / "music")
        print("Synthetic disc:", ", ".join(f"{t}.{e}" for t, e in sorted(made.items())))
        code = secrets.token_urlsafe(16)
        keys = {
            "host": sha256(code.encode()).hexdigest(),
            "guest": sha256(secrets.token_bytes(8)).hexdigest(),
        }
        with server.RoomServer(("127.0.0.1", 0), server.Handler) as http:
            origin = f"http://127.0.0.1:{http.server_port}"
            http.service = server.Service(
                folder, keys, origin, wasm, music=folder / "music"
            )
            (folder / "music" / "7.wav").unlink()
            threading.Thread(target=http.serve_forever, daemon=True).start()
            try:
                with sync_playwright() as p:
                    browser = p.chromium.launch(executable_path=args.chromium)
                    try:
                        check_room(browser.new_context().new_page(), origin, code, made)
                        check_local(browser.new_context().new_page(), origin, folder)
                        if args.install:
                            install(browser, args.install, folder, wasm, keys, code)
                    finally:
                        browser.close()
            finally:
                http.shutdown()
    print("Music check passed.")


if __name__ == "__main__":
    main()
