# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Shared battle clock, bounded command history and lockstep bookkeeping.

Clients run the simulation (public/lockstep.js describes their side). The
server owns the seats, the order log and the clock: it stamps each order
with the tick it takes effect, lets no browser step further ahead of the
slowest one than a short lead, checks that every seat started from the
same state and compares the state checksums the seats report.
"""

import re
import secrets

import hud_room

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
# Orders a seat may give: a run of up to ORDER_BURST at once, refilled at
# ORDER_RATE a second. A player's quickest clicks and key presses stay well
# inside it; a client sending orders in a loop does not.
ORDER_BURST = 20
ORDER_RATE = 20
# Most orders one battle keeps.
ORDER_HISTORY = 30000
# Ticks between the last tick handed out and the tick an order takes
# effect: the time an order has to reach every browser before it applies.
INPUT_DELAY = 3
# Most ticks the clock runs ahead of the slowest seat's simulation: a
# faster browser waits there for the slower one.
LEAD = 15
# State checksums kept for comparison, by tick; a returning browser's
# replay is checked against those still kept.
KEPT_CHECKSUMS = 4096
# Most checksums one report carries.
REPORT_CHECKSUMS = 8
# A checksum as public/lockstep.js writes it: hexadecimal digits.
CHECKSUM = re.compile(r"[0-9a-f]{1,16}")
# What a seat's starting state names, each as a short hash or value, and
# how a refusal names it.
START_FIELDS = {
    "kind": "simulation",
    "map": "map",
    "settings": "battle settings",
    "seed": "random seed",
    "version": "archive version",
    "catalog": "unit catalog",
    "engine": "simulation code",
}
START_VALUE = re.compile(r"[0-9A-Za-z._-]{1,64}")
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
    def __init__(self, settings, now, seats=("host", "guest")):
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
        extra = set(settings) - set(allowed) if isinstance(settings, dict) else set()
        if (
            not isinstance(settings, dict)
            or not set(allowed) <= set(settings)
            or any(
                type(settings[k]) is not type(choices[0]) or settings[k] not in choices
                for k, choices in allowed.items()
            )
            or not extra - {"skirmish"} <= set(CAMPAIGN)
            or any(not CAMPAIGN[k](settings[k]) for k in extra - {"skirmish"})
            or not self.campaign_keys_fit(settings["mode"], extra - {"skirmish"})
            or (
                "skirmish" in settings
                and not hud_room.skirmish_block(settings["skirmish"], settings)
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
        self.seats = tuple(seats)
        # The one random seed both simulations start from.
        self.seed = secrets.randbelow(2**31)
        # The highest tick any browser has been allowed to step to. It never
        # goes back, so an order stamped after it is in every browser's future.
        self.granted = 0
        # The tick each seat last reported its simulation at.
        self.reached = {seat: 0 for seat in self.seats}
        # The seat whose simulation is holding the clock back, if any.
        self.held = None
        # Each seat's starting state, and why the seats cannot play together.
        self.starts = {}
        self.refused = None
        # The first tick whose checksums differ, and the checksums by tick.
        self.drift = None
        self.sums = {}
        hud_room.start(self)

    @property
    def agreed(self):
        """Whether every seat has reported the same starting state."""
        return self.refused is None and all(s in self.starts for s in self.seats)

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
        running = (
            not self.paused
            and not self.waiting
            and online
            and self.agreed
            and self.drift is None
        )
        if running and elapsed < 5:
            self.clock += elapsed * 10 * self.rate / hud_room.NORMAL
        slowest = min(self.seats, key=lambda seat: self.reached[seat])
        limit = self.reached[slowest] + LEAD
        self.held = slowest if running and self.clock >= limit else None
        self.clock = max(self.granted, min(self.clock, limit))
        self.granted = max(self.granted, int(self.clock))
        self.waiting = not online

    def agree(self, seat, start):
        """Record a seat's starting state and compare it with the others'.

        A seed other than the battle's, or any difference between the seats,
        refuses the battle with a message naming what differs.
        """
        if (
            not isinstance(start, dict)
            or set(start) != set(START_FIELDS)
            or any(
                not isinstance(v, str) or not START_VALUE.fullmatch(v)
                for v in start.values()
            )
        ):
            raise ValueError("Invalid starting state.")
        self.starts[seat] = dict(start)
        if self.refused is not None:
            return
        differ = []
        if start["seed"] != str(self.seed):
            differ.append(START_FIELDS["seed"])
        if all(s in self.starts for s in self.seats):
            differ += [
                name
                for field, name in START_FIELDS.items()
                if len({self.starts[s][field] for s in self.seats}) > 1
                and name not in differ
            ]
        kinds = {self.starts[s]["kind"] for s in self.starts}
        if len(kinds) > 1:
            self.refused = (
                "Cannot start: one computer plays on the engine's simulation"
                " and the other on the script rules, and the two cannot play"
                " one battle. Reload both pages and start a new battle; if it"
                " happens again, the engine did not start on one of them."
            )
            return
        if differ:
            listed = (
                differ[0]
                if len(differ) == 1
                else ", ".join(differ[:-1]) + " and " + differ[-1]
            )
            self.refused = (
                "Cannot start: the "
                + listed
                + (" differ" if len(differ) > 1 else " differs")
                + " between the two computers. Prepare both again with the same game files, reload, and start a new battle."
            )

    def report(self, seat, tick, sums):
        """Record where a seat's simulation is and the checksums it made.

        Two seats' checksums for one tick that differ stop the clock at the
        first such tick until the host resyncs.
        """
        if tick is not None:
            if type(tick) is not int or not 0 <= tick <= 10**9:
                raise ValueError("Invalid tick.")
            self.reached[seat] = min(tick, self.granted)
        if not isinstance(sums, list) or len(sums) > REPORT_CHECKSUMS:
            raise ValueError("Invalid checksums.")
        for entry in sums:
            if (
                not isinstance(entry, list)
                or len(entry) != 2
                or type(entry[0]) is not int
                or not 0 < entry[0] <= self.granted
                or not isinstance(entry[1], str)
                or not CHECKSUM.fullmatch(entry[1])
            ):
                raise ValueError("Invalid checksums.")
        for at, value in sums:
            kept = self.sums.setdefault(at, {})
            kept[seat] = value
            if len(set(kept.values())) > 1 and (self.drift is None or at < self.drift):
                self.drift = at
        while len(self.sums) > KEPT_CHECKSUMS:
            del self.sums[next(iter(self.sums))]

    def resync(self):
        """Let both seats rebuild their simulations from the start and the log.

        The starting state and the order log are the server's snapshot: a
        browser replaying them reaches the same state as any other.
        """
        self.drift = None
        self.sums.clear()
        self.reached = {seat: 0 for seat in self.seats}

    def command(self, seat, data, now):
        if self.refused is not None:
            raise ValueError(self.refused)
        if self.drift is not None:
            raise ValueError("Out of sync. Wait for the host to resync.")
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
                self.granted + INPUT_DELAY,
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
            tick=self.granted,
            paused=self.paused,
            waiting=self.waiting,
            seed=self.seed,
            agreed=self.agreed,
            refused=self.refused,
            drift=self.drift,
            held=self.held,
            reached=dict(self.reached),
        )
        if cursor is not None:
            if type(cursor) is not int or not 0 <= cursor <= len(self.orders):
                raise ValueError("Invalid order cursor.")
            result.update(
                cursor=cursor,
                orders=self.orders[cursor : cursor + 256],
                more=cursor + 256 < len(self.orders),
            )
        return hud_room.snapshot(self, result)
