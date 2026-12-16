# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""The room's side of the in-game interface: the skirmish setup screen's
settings, the game speed both players share and the chat between them.

battle.Battle checks the setup screen's block with skirmish_block, and the
server passes /speed and /chat here. Every change goes through the room, so
both browsers see the same speed and the same lines in the same order.
"""

import unicodedata

# The game's speeds: 1 to 20, normal 10, each step a tenth of normal speed
# (src/sim/speed and the game loop's rate in src/base/game-loop).
SLOWEST = 1
NORMAL = 10
FASTEST = 20
# A chat line holds at most 128 characters, as the game's chat draft
# (kChatDraftBytes in src/ui/hud/include/oa/ui/hud/chat_panel.hpp, less
# its end byte).
CHAT_CHARACTERS = 128
# The lines the room keeps and sends; older ones drop off.
CHAT_KEPT = 40
# One line per seat in this many seconds, and at most CHAT_BURST lines in
# CHAT_WINDOW seconds.
CHAT_INTERVAL = 0.5
CHAT_BURST = 5
CHAT_WINDOW = 10.0

SIDES = ("ARM", "CORE")
# Most players a skirmish seats: the game's ten.
PLAYERS = 10
# The setup screen's teams, alliances 0 to 4, and its starting resources:
# 200 to 10000, in steps of 500 above 500 (skirmish_ui's resource step).
TEAMS = 5
RESOURCES = (200, 500, *range(1000, 10001, 500))
COLORS = 10
# Line of sight: 0 permanent, 1 circular, 2 elevations affect the view.
LINE_OF_SIGHT = (0, 1, 2)


def _player(entry):
    return (
        isinstance(entry, list)
        and len(entry) == 3
        and entry[0] in SIDES
        and all(type(v) is int for v in entry[1:])
        and 0 <= entry[1] < COLORS
        and 0 <= entry[2] < TEAMS
    )


def skirmish_block(block, settings):
    """Whether the setup screen's block is well formed for these settings."""
    keys = {"players", "ai", "metal", "energy", "los", "mapping"}
    if not isinstance(block, dict) or set(block) - {"adaptive", "styles"} != keys:
        return False
    if type(block.get("adaptive", False)) is not bool or (
        "adaptive" in block and settings.get("mode") != "skirmish"
    ):
        return False
    players, ai = block["players"], block["ai"]
    if (
        settings.get("mode") == "campaign"
        or not isinstance(players, list)
        or not 1 <= len(players) <= 2
        or not all(_player(p) for p in players)
        or not isinstance(ai, list)
        or len(players) + len(ai) > PLAYERS
        or len(players) + len(ai) < 2
        or not all(_player(p) for p in ai)
    ):
        return False
    if "styles" in block:
        styles = block["styles"]
        if (
            not block.get("adaptive")
            or settings.get("difficulty") != "Hard"
            or not isinstance(styles, list)
            or len(styles) != len(ai)
            or any(s not in ("Adaptive", "Blitz", "Fortress", "Industrialist", "Admiral")
                   for s in styles)
        ):
            return False
    if any(
        type(block[k]) is not int or block[k] not in RESOURCES
        for k in ("metal", "energy")
    ):
        return False
    if type(block["los"]) is not int or block["los"] not in LINE_OF_SIGHT:
        return False
    if type(block["mapping"]) is not int or block["mapping"] not in (0, 1):
        return False
    # Every player's colour differs, and more than one team takes part.
    colours = [p[1] for p in players + ai]
    teams = {p[2] for p in players + ai}
    return len(set(colours)) == len(colours) and len(teams) > 1


def start(battle):
    """Sets a new battle's speed and chat: its settings' speed, no lines."""
    battle.rate = NORMAL * battle.settings["speed"]
    battle.chat = []
    battle.said = {}


def change_speed(battle, data):
    """One speed step up or down, as the game's speed keys step it."""
    step = data.get("step")
    if type(step) is not int or step not in (-1, 1):
        raise ValueError("Invalid speed step.")
    battle.rate = max(SLOWEST, min(FASTEST, battle.rate + step))


def clean(text):
    """A chat line as the room keeps it: printable characters only."""
    if not isinstance(text, str):
        raise ValueError("Invalid chat line.")
    text = "".join(
        c if unicodedata.category(c)[0] != "C" else " " for c in text
    ).strip()
    if not text:
        raise ValueError("Type a line first.")
    if len(text) > CHAT_CHARACTERS:
        raise ValueError(f"Chat lines hold {CHAT_CHARACTERS} characters at most.")
    return text


def say(battle, seat, data, now):
    """Adds a seat's chat line, within the rate the room allows."""
    text = clean(data.get("text"))
    recent = [t for t in battle.said.get(seat, []) if now - t < CHAT_WINDOW]
    if recent and now - recent[-1] < CHAT_INTERVAL or len(recent) >= CHAT_BURST:
        raise ValueError("Chat limit reached. Wait a moment.")
    recent.append(now)
    battle.said[seat] = recent
    serial = battle.chat[-1][0] + 1 if battle.chat else 1
    battle.chat.append([serial, seat, text])
    del battle.chat[:-CHAT_KEPT]


def snapshot(battle, result):
    """Adds the speed and the chat lines to a battle's snapshot."""
    result.update(rate=battle.rate, chat=battle.chat[-CHAT_KEPT:])
    return result
