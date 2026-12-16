# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""The room's side of the in-game interface: the setup screen's settings,
the shared game speed and the chat line's limits."""

import unittest

import hud_room
from battle import Battle
from test_lockstep import start

BASE = dict(
    mode="skirmish",
    difficulty="Medium",
    host="ARM",
    guest="CORE",
    fog=True,
    resources=1000,
    limit=100,
    victory="commander",
    speed=1,
)


def block(**changes):
    out = dict(
        players=[["ARM", 0, 0]],
        ai=[["CORE", 1, 1], ["CORE", 2, 1], ["ARM", 3, 2]],
        metal=1500,
        energy=3000,
        los=2,
        mapping=1,
    )
    out.update(changes)
    return out


class SetupSettings(unittest.TestCase):
    def test_three_computers_start(self):
        battle = Battle(dict(BASE, skirmish=block()), 0)
        self.assertEqual(len(battle.settings["skirmish"]["ai"]), 3)
        self.assertEqual(battle.rate, hud_room.NORMAL)

    def test_settings_without_the_block_still_start(self):
        Battle(dict(BASE), 0)

    def test_opponent_style(self):
        for enabled in (True, False):
            battle = Battle(dict(BASE, skirmish=block(adaptive=enabled)), 0)
            self.assertIs(battle.settings["skirmish"]["adaptive"], enabled)
        with self.assertRaises(ValueError):
            Battle(dict(BASE, mode="duel", skirmish=block(adaptive=True)), 0)

    def test_hard_styles(self):
        styles = ["Blitz", "Fortress", "Admiral"]
        settings = dict(BASE, difficulty="Hard", skirmish=block(adaptive=True, styles=styles))
        self.assertEqual(Battle(settings, 0).settings["skirmish"]["styles"], styles)
        for invalid in [None, "Blitz", [], styles + ["Adaptive"], ["Blitz", {}, "Bad"]]:
            with self.assertRaises(ValueError):
                Battle(dict(settings, skirmish=block(adaptive=True, styles=invalid)), 0)
        with self.assertRaises(ValueError):
            Battle(dict(settings, difficulty="Easy"), 0)
        with self.assertRaises(ValueError):
            Battle(dict(settings, skirmish=block(adaptive=False, styles=styles)), 0)

    def test_refused_blocks(self):
        for bad in (
            block(players=[]),
            block(ai=[]),
            block(ai=[["CORE", 1, 1]] * 10),
            block(ai=[["CORE", 0, 1]]),  # colour taken
            block(ai=[["ARM", 1, 0]]),  # one team
            block(ai=[["ZZZ", 1, 1]]),
            block(metal=1234),
            block(los=3),
            block(mapping=True),
            block(adaptive="false"),
            block(adaptive=1),
            block(ai=[["CORE", 1, 9]]),
            dict(block(), extra=1),
            "skirmish",
        ):
            with self.assertRaises(ValueError, msg=repr(bad)):
                Battle(dict(BASE, skirmish=bad), 0)
        with self.assertRaises(ValueError):
            Battle(dict(BASE, mode="campaign", skirmish=block()), 0)


class SpeedAndChat(unittest.TestCase):
    def setUp(self):
        self.battle = Battle(dict(BASE), 0)
        self.battle.waiting = False
        # Both seats agree on the start and their simulations keep up, so
        # only the speed sets the clock (lockstep's lead never holds it).
        for seat in self.battle.seats:
            self.battle.agree(seat, start(self.battle))
        self.battle.reached = {seat: 1000 for seat in self.battle.seats}

    def test_speed_steps_within_the_game_range(self):
        for _ in range(30):
            hud_room.change_speed(self.battle, {"step": 1})
        self.assertEqual(self.battle.rate, hud_room.FASTEST)
        for _ in range(30):
            hud_room.change_speed(self.battle, {"step": -1})
        self.assertEqual(self.battle.rate, hud_room.SLOWEST)
        with self.assertRaises(ValueError):
            hud_room.change_speed(self.battle, {"step": 5})

    def test_the_clock_follows_the_speed(self):
        self.battle.rate = 20
        self.battle.update(1.0, True)
        self.assertAlmostEqual(self.battle.clock, 20.0)
        self.battle.rate = 5
        self.battle.update(2.0, True)
        self.assertAlmostEqual(self.battle.clock, 25.0)
        self.assertEqual(self.battle.snapshot()["rate"], 5)

    def test_chat_keeps_text_and_limits(self):
        line = "<b onmouseover=alert(1)>hi</b>\x07"
        hud_room.say(self.battle, "host", {"text": line}, 10.0)
        serial, seat, text = self.battle.snapshot()["chat"][-1]
        self.assertEqual((serial, seat), (1, "host"))
        self.assertEqual(text, "<b onmouseover=alert(1)>hi</b>")
        with self.assertRaises(ValueError):
            hud_room.say(self.battle, "host", {"text": "again"}, 10.1)
        with self.assertRaises(ValueError):
            hud_room.say(self.battle, "guest", {"text": "x" * 129}, 10.0)
        with self.assertRaises(ValueError):
            hud_room.say(self.battle, "guest", {"text": "   "}, 10.0)
        with self.assertRaises(ValueError):
            hud_room.say(self.battle, "guest", {"text": 5}, 10.0)
        for k in range(4):
            hud_room.say(self.battle, "guest", {"text": str(k)}, 11.0 + k)
        hud_room.say(self.battle, "guest", {"text": "fifth"}, 15.0)
        with self.assertRaises(ValueError):
            hud_room.say(self.battle, "guest", {"text": "sixth"}, 16.0)
        hud_room.say(self.battle, "guest", {"text": "later"}, 25.0)
        for k in range(60):
            self.battle.said = {}
            hud_room.say(self.battle, "host", {"text": str(k)}, 100.0 + k)
        self.assertEqual(len(self.battle.snapshot()["chat"]), hud_room.CHAT_KEPT)


if __name__ == "__main__":
    unittest.main()
