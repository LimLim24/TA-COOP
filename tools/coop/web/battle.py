# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Shared battle clock and bounded command history. Clients run the simulation."""

import re

# The orders public/battle.js applies.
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
)
# Most units one order names: the largest unit cap.
ORDER_UNITS = 200
# A unit's name, as its unit file gives it, or a standing order's value.
KIND = re.compile(r"[A-Za-z0-9_-]{0,32}")
# Orders a seat may give: a run of up to ORDER_BURST at once, refilled at
# ORDER_RATE a second. A player's quickest clicks and key presses stay well
# inside it; a client sending orders in a loop does not.
ORDER_BURST = 20
ORDER_RATE = 20
# Most orders one battle keeps.
ORDER_HISTORY = 30000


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
        if (
            not isinstance(settings, dict)
            or set(settings) != set(allowed)
            or any(
                type(settings[k]) is not type(choices[0]) or settings[k] not in choices
                for k, choices in allowed.items()
            )
        ):
            raise ValueError("Invalid battle settings.")
        self.settings = settings
        self.clock = 0.0
        self.last = now
        self.paused = False
        self.waiting = True
        self.orders = []
        # Each seat's unspent orders and when they were counted.
        self.allowance = {}

    def update(self, now, online):
        elapsed = max(0, now - self.last)
        self.last = now
        if not self.paused and not self.waiting and online and elapsed < 5:
            self.clock += elapsed * 10 * self.settings["speed"]
        self.waiting = not online

    def command(self, seat, data, now):
        if self.paused or self.waiting:
            raise ValueError("Wait for both players to resume.")
        spare, since = self.allowance.get(seat, (ORDER_BURST, now))
        spare = min(ORDER_BURST, spare + max(0, now - since) * ORDER_RATE)
        if len(self.orders) >= ORDER_HISTORY or spare < 1:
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
        self.allowance[seat] = (spare - 1, now)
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
