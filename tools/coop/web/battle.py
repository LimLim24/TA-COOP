# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Shared battle clock and bounded command history. Clients run the simulation."""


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
        self.recent = {}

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
        if (
            op not in ("move", "stop", "build", "surrender", "patrol", "attack")
            or not isinstance(ids, list)
            or len(ids) > 40
            or any(type(i) is not int or not 1 <= i <= 1000000 for i in ids)
            or not isinstance(point, list)
            or len(point) != 2
            or any(type(v) is not int or not 0 <= v <= 65535 for v in point)
            or kind
            not in (
                "",
                "solar",
                "mine",
                "factory",
                "turret",
                "scout",
                "tank",
                "bot",
                "artillery",
                "airfield",
                "fighter",
                "radar",
            )
        ):
            raise ValueError("Invalid order.")
        self.recent[seat] = now
        self.orders.append(
            [int(self.clock) + 1, seat, op, sorted(set(ids)), point, kind]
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
