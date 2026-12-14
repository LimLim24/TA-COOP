# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Walk both first missions through the game and the guest's HTTP interface."""

import argparse
import http.client
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
from urllib.parse import urlsplit

from host import Game, Mission, command, serve


def check(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def visit(link, path, data, expected=200, token=None):
    url = urlsplit(link)
    conn = http.client.HTTPConnection(url.hostname, url.port, timeout=15)
    try:
        key = url.fragment if token is None else token
        conn.request("POST", path, json.dumps(data), {"Authorization": "Bearer " + key})
        response = conn.getresponse()
        body = json.loads(response.read())
        check(response.status == expected, f"{path}: {response.status} {str(body)[:100]}")
        return body
    finally:
        conn.close()


def exercise(process, side):
    game = Game(process)
    mission = Mission(game)
    server, invite = serve(mission, ("127.0.0.1", 0))
    try:
        visit(invite, "/state", {}, 403, "wrong")
        visit(invite, "/tools/call", {}, 404)
        check(visit(invite, "/state", {}).get("waiting"), "Expected the menu")
        for screen, name in [
            ("main_menu", "SINGLE"),
            ("single_player", "NewCamp"),
            ("new_campaign", side),
            ("new_campaign", "Start"),
            ("briefing", "Start"),
        ]:
            game.call("ui.wait", screen=screen, timeout_ms=15000)
            game.call("ui.click", name=name, expect_screen=screen)
        game.call("ui.wait", screen="match", timeout_ms=20000)
        time.sleep(0.5)
        state = visit(invite, "/state", {})
        terrain = state["terrain"]
        check(len(terrain["heights"]) == terrain["cells_x"] * terrain["cells_z"], "Terrain grid")
        check(
            sum(n for n, _ in state["visibility"]["runs"])
            == state["visibility"]["w"] * state["visibility"]["h"],
            "Sight grid",
        )
        owned = [u for u in state["units"] if u["owner"] == state["me"]]
        unit = next(u for u in owned if state["catalog"][u["type"]]["speed"] > 0)
        check(unit["side"].lower() == ("arm" if side == "Side0" else "core"), "Wrong side")
        x, _, z = unit["position"]
        order = dict(epoch=state["epoch"], kind="move", units=[unit["id"]], point=[x + 90, z - 80])
        for change in [
            dict(kind="game.quit"),
            dict(units=[65535]),
            dict(point=[-1, 0]),
            dict(epoch=-1),
            dict(kind="attack", target=65535),
            dict(units=[True]),
        ]:
            visit(invite, "/order", dict(order, **change), 400)
        applied = visit(invite, "/order", order)
        check(applied["applied"] >= state["tick"], "Missing order acknowledgement")
        deadline = time.monotonic() + 10
        while True:
            time.sleep(0.3)
            current = visit(invite, "/state", {"epoch": state["epoch"]})
            check("terrain" not in current, "Unexpected mission reset")
            moved = next(u for u in current["units"] if u["id"] == unit["id"])
            if moved["position"] != unit["position"]:
                break
            check(time.monotonic() < deadline, "Unit did not move")
        check(moved["flags"]["selected"] == unit["flags"]["selected"], "Host selection changed")
        visit(invite, "/order", dict(order, kind="stop"))
        print(terrain["name"], unit["type"], unit["position"], "->", moved["position"], flush=True)
    finally:
        server.shutdown()
        server.server_close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path)
    parser.add_argument("archives", type=Path)
    args = parser.parse_args()
    for side in ("Side0", "Side1"):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            empty = root / "mount"
            empty.mkdir()
            cmd = command(args.game, None, args.archives, empty)
            cmd.extend(
                [
                    "--skip-intro",
                    "--mute",
                    "--preferences-file",
                    str(root / "prefs.conf"),
                    "--log-dir",
                    str(root / "logs"),
                ]
            )
            env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
            with subprocess.Popen(
                cmd,
                cwd=root,
                env=env,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                text=True,
                encoding="utf-8",
            ) as process:
                try:
                    exercise(process, side)
                finally:
                    process.stdin.close()
                    try:
                        process.wait(timeout=8)
                    except subprocess.TimeoutExpired:
                        process.kill()


if __name__ == "__main__":
    main()
