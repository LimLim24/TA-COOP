# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise two real clients against the demo installer using dummy video and audio."""

import argparse
from contextlib import ExitStack
import os
from pathlib import Path
import subprocess
import tempfile
import time

import host
import native
from check_missions import check, visit


def client(stack, engine, data, folder):
    folder.mkdir()
    prefs = folder / "prefs"
    prefs.write_text(
        'open-annihilation-preferences 1\n"open-annihilation.update-check" "never"\n'
        '"open-annihilation.content-updates" "never"\n'
    )
    args = [
        str(engine),
        "--game-dir",
        str(data),
        "--data-dir",
        str(folder / "data"),
        "--skip-intro",
        "--mute",
        "--preferences-file",
        str(prefs),
        "--log-dir",
        str(folder / "log"),
        "--seed",
        "73517",
        "--mcp",
        "--mcp-clock",
        "realtime",
    ]
    process = stack.enter_context(
        subprocess.Popen(
            args,
            cwd=folder,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
            env=dict(
                os.environ,
                TA_COOP_SESSION=str(folder),
                SDL_VIDEO_DRIVER="dummy",
                SDL_AUDIO_DRIVER="dummy",
                SDL_RENDER_DRIVER="software",
            ),
        )
    )
    stack.callback(process.kill)
    game = host.Game(process)
    for screen, name in [
        ("main_menu", "SINGLE"),
        ("single_player", "NewCamp"),
        ("new_campaign", "Side0"),
        ("new_campaign", "Start"),
        ("briefing", "Start"),
    ]:
        game.call("ui.wait", screen=screen, timeout_ms=20000)
        game.call("ui.click", name=name, expect_screen=screen)
    game.call("ui.wait", screen="match", timeout_ms=20000)
    return game


def owned(game):
    me = game.call("game.status")["local_player"]
    return [
        u
        for u in game.call("units.list", owner="all", awareness="player")["units"]
        if u["owner"] == me
    ]


def run(engine, data):
    with ExitStack() as stack:
        root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        a, b = root / "host", root / "guest"
        first, second = client(stack, engine, data, a), client(stack, engine, data, b)
        unit, other = owned(first)[:2]
        first.call("units.select", units=[other["id"]])
        second.call("units.select", units=[unit["id"]])
        check(
            not owned(first)[0]["flags"]["selected"]
            and owned(second)[0]["flags"]["selected"],
            "Selection leaked",
        )
        server, url = host.serve(native.Turns(a, "demo", print), ("127.0.0.1", 0))
        stack.callback(server.server_close)
        stack.callback(server.shutdown)
        stops = set()
        for turn in range(91):
            deadline = time.monotonic() + 12
            while not ((a / "out").exists() and (b / "out").exists()):
                check(time.monotonic() < deadline, "Missing engine turn")
                time.sleep(0.005)
            for folder in (a, b):
                if any(
                    row.startswith("13 ")
                    for row in (folder / "out").read_text().splitlines()[1:]
                ):
                    stops.add(folder)
            if turn == 14:
                second.call("ui.key", chord="S")
            if turn == 44:
                first.call("ui.key", chord="S")
            batch = (b / "out").read_text()
            if turn == 1:
                x, y, z = unit["position"]
                batch += f"0 {unit['id']} 0 0 0 0 0 0 0 1 {(x+120)<<16} {y<<16} {(z-90)<<16}\n"
            if turn == 30:
                position = owned(first)[0]["position"]
                check(
                    position == owned(second)[0]["position"]
                    and position != unit["position"],
                    "Movement mismatch",
                )
            reply = visit(
                url, "/turn", dict(player="a" * 32, digest="demo", batch=batch)
            )
            native.deliver(b, batch, reply["batch"], True)
        check(stops == {a, b}, "Missing native stop input")
        print(
            "Both clients passed 360 ticks with separate selections and shared orders."
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("demo_directory", type=Path)
    opts = parser.parse_args()
    run(opts.engine.resolve(), opts.demo_directory.resolve())
