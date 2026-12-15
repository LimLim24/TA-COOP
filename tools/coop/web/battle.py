# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Shared battle clock and bounded command history. Clients run the simulation."""

import re

# The orders public/battle.js applies; the engine's simulation
# (public/engine_sim.js) also takes reclaim, repair, capture and dgun.
OPS = (
    "move",
    "stop",
    "build",
    "unbuild",
    "surrender",
    "patrol",
    "attack",
    "guard",
    "firestate",
    "movestate",
    "selfd",
    "reclaim",
    "repair",
    "capture",
    "dgun",
)
# Most units one order names: the largest unit cap.
ORDER_UNITS = 200
# A unit's name, as its unit file gives it, or a standing order's value.
KIND = re.compile(r"[A-Za-z0-9_-]{0,32}")
# A campaign's name as its file in camps/ gives it ("Arm Campaign - Core
# Contingency "), or the name a browser keeps a saved game under.
NAME = re.compile(r"[A-Za-z0-9 _.,'()&!-]{1,64}")
# The optional settings of a campaign mission (public/campaign.js): the
# campaign, the mission's index in it and the side the player plays; and,
# in single player, the saved game a mission or skirmish resumes from.
CAMPAIGN = dict(
    campaign=lambda v: type(v) is str and NAME.fullmatch(v),
    mission=lambda v: type(v) is int and 0 <= v < 256,
    side=lambda v: v in ("ARM", "CORE"),
    save=lambda v: type(v) is str and NAME.fullmatch(v),
)


class Battle:
    def __init__(self, settings, now):
        allowed = dict(
            mode=("campaign", "skirmish", "duel"),
            difficulty=("Easy", "Medium", "Hard"),
            host=("ARM", "CORE"),
            guest=("ARM", "CORE"),
            fog=(True, False),
            resources=(500, 1000, 5000),
            limit=(50, 100, 200),
            victory=("commander", "annihilation"),
            speed=(1, 2),
        )
        extra = set(settings) - set(allowed) if isinstance(settings, dict) else set()
        if (
            not isinstance(settings, dict)
            or not set(allowed) <= set(settings)
            or any(
                type(settings[k]) is not type(choices[0]) or settings[k] not in choices
                for k, choices in allowed.items()
            )
            or not extra <= set(CAMPAIGN)
            or any(not CAMPAIGN[k](settings[k]) for k in extra)
            or not self.campaign_keys_fit(settings["mode"], extra)
        ):
            raise ValueError("Invalid battle settings.")
        self.settings = settings
        self.clock = 0.0
        self.last = now
        self.paused = False
        self.waiting = True
        self.orders = []
        self.recent = {}

    @staticmethod
    def campaign_keys_fit(mode, extra):
        """A campaign's keys come together, in a campaign; a saved game
        resumes a campaign mission or a skirmish."""
        chosen = extra & {"campaign", "mission", "side"}
        if chosen and (mode != "campaign" or len(chosen) != 3):
            return False
        return "save" not in extra or bool(chosen) or mode == "skirmish"

    def update(self, now, online):
        elapsed = max(0, now - self.last)
        self.last = now
        if not self.paused and not self.waiting and online and elapsed < 5:
            self.clock += elapsed * 10 * self.settings["speed"]
        self.waiting = not online

    def command(self, seat, data, now):
        if self.paused or self.waiting:
            raise ValueError("Wait for both players to resume.")
        if len(self.orders) >= 30000 or now - self.recent.get(seat, -10) < 0.05:
            raise ValueError("Order limit reached.")
        op = data.get("op")
        ids = data.get("ids")
        point = data.get("point")
        kind = data.get("kind")
        queue = data.get("queue", False)
        target = data.get("target", 0)
        if (
            op not in OPS
            or not isinstance(ids, list)
            or len(ids) > ORDER_UNITS
            or any(type(i) is not int or not 1 <= i <= 1000000 for i in ids)
            or not isinstance(point, list)
            or len(point) != 2
            or any(type(v) is not int or not 0 <= v <= 65535 for v in point)
            or not isinstance(kind, str)
            or not KIND.fullmatch(kind)
            or type(queue) is not bool
            or type(target) is not int
            or not 0 <= target <= 1000000
        ):
            raise ValueError("Invalid order.")
        self.recent[seat] = now
        self.orders.append(
            [
                int(self.clock) + 1,
                seat,
                op,
                sorted(set(ids)),
                point,
                kind.lower(),
                queue,
                target,
            ]
        )

    def snapshot(self, cursor=None):
        result = dict(
            settings=self.settings,
            tick=int(self.clock),
            paused=self.paused,
            waiting=self.waiting,
        )
        if cursor is not None:
            if type(cursor) is not int or not 0 <= cursor <= len(self.orders):
                raise ValueError("Invalid order cursor.")
            result.update(
                cursor=cursor,
                orders=self.orders[cursor : cursor + 256],
                more=cursor + 256 < len(self.orders),
            )
        return result
