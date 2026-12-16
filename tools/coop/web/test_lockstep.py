# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""The server's side of lockstep: order validation and ticks, the clock's lead,
starting-state agreement and checksums; and the browser's side under Node."""

from pathlib import Path
import shutil
import subprocess
import unittest

import battle
from battle import INPUT_DELAY, KEPT_CHECKSUMS, LEAD, Battle
from test_access import GUEST, HOST, AccessTests

SETTINGS = dict(
    mode="duel",
    difficulty="Medium",
    host="ARM",
    guest="CORE",
    fog=True,
    resources=500,
    limit=100,
    victory="commander",
    speed=1,
)
ORDER = dict(op="move", ids=[1, 2], point=[300, 900], kind="")


def start(battle, **changes):
    return dict(
        dict(
            kind="engine",
            map="1a2b",
            settings="3c4d",
            seed=str(battle.seed),
            version="ffffffffffffffff",
            catalog="5e6f",
            engine="7a8b",
        ),
        **changes,
    )


class BattleTests(unittest.TestCase):
    def setUp(self):
        self.now = 100.0
        self.battle = Battle(dict(SETTINGS), self.now)
        self.battle.update(self.now, True)

    def agree(self):
        for seat in ("host", "guest"):
            self.battle.agree(seat, start(self.battle))

    def run_for(self, seconds, reached=None):
        """Advance the room's time, the seats reporting their simulation's tick."""
        for _ in range(int(seconds * 10)):
            self.now += 0.1
            self.battle.update(self.now, True)
            for seat in ("host", "guest"):
                tick = self.battle.granted if reached is None else reached[seat]
                self.battle.report(seat, min(tick, self.battle.granted), [])

    def order(self, who="host", **changes):
        self.now += 0.06
        self.battle.command(who, dict(ORDER, **changes), self.now)
        return self.battle.orders[-1]

    def test_order_validation(self):
        for bad in (
            dict(op="fly"),
            dict(ids=[0]),
            dict(ids=[True]),
            dict(ids=list(range(1, 202))),
            dict(point=[0, 65536]),
            dict(point=[1]),
            dict(kind="<b>"),
            dict(queue=1),
            dict(target=-1),
        ):
            with self.assertRaises(ValueError, msg=bad):
                self.order(**bad)
        self.assertEqual(self.battle.orders, [])
        # The seat comes from the session, never from the order.
        stamped = self.order("guest", seat="host")
        self.assertEqual(stamped[1], "guest")
        self.assertEqual(stamped[3], [1, 2])
        # More than a run of orders at once is refused for that seat
        # (battle.ORDER_BURST); the other seat is not held up.
        for _ in range(battle.ORDER_BURST):
            self.battle.command("host", ORDER, self.now)
        with self.assertRaises(ValueError):
            self.battle.command("host", ORDER, self.now + 0.01)
        self.battle.command("guest", ORDER, self.now + 0.01)

    def test_orders_take_effect_after_every_granted_tick(self):
        self.agree()
        self.assertEqual(self.order()[0], INPUT_DELAY)
        last = 0
        for _ in range(30):
            self.run_for(0.3)
            stamped = self.order()[0]
            self.assertGreater(stamped, self.battle.granted)
            self.assertEqual(stamped, self.battle.granted + INPUT_DELAY)
            self.assertGreaterEqual(stamped, last)
            last = stamped
        self.assertGreater(self.battle.granted, 60)
        self.assertEqual(self.battle.snapshot()["tick"], self.battle.granted)

    def test_clock_waits_for_agreement_and_the_slowest_seat(self):
        self.run_for(2)
        self.assertLessEqual(self.battle.granted, 0)
        self.battle.agree("host", start(self.battle))
        self.run_for(2)
        self.assertEqual(self.battle.granted, 0)
        self.battle.agree("guest", start(self.battle))
        self.assertTrue(self.battle.agreed)
        self.run_for(2)
        self.assertGreaterEqual(self.battle.granted, 19)
        # The guest stops stepping: the clock goes no further than the lead.
        stuck = self.battle.granted
        self.run_for(5, reached={"host": 10**6, "guest": stuck})
        self.assertEqual(self.battle.granted, stuck + LEAD)
        self.assertEqual(self.battle.snapshot()["held"], "guest")
        # It catches up and the clock runs again.
        self.run_for(2)
        self.assertGreater(self.battle.granted, stuck + LEAD + 10)
        self.assertIsNone(self.battle.held)
        # A returning seat starts again from tick 0: the granted tick stays,
        # and the clock waits for it to come back within the lead.
        self.battle.report("guest", 0, [])
        granted = self.battle.granted
        self.run_for(2, reached={"host": granted, "guest": 0})
        self.assertEqual(self.battle.granted, granted)
        # Pause stops the clock; so does a missing seat.
        self.battle.paused = True
        self.run_for(1)
        self.assertEqual(self.battle.granted, granted)
        self.battle.paused = False
        self.now += 1
        self.battle.update(self.now, False)
        self.assertTrue(self.battle.waiting)
        self.assertEqual(self.battle.granted, granted)
        with self.assertRaises(ValueError):
            self.order()

    def test_starting_state_agreement(self):
        self.battle.agree("host", start(self.battle))
        self.assertFalse(self.battle.agreed)
        self.battle.agree("guest", start(self.battle, catalog="0000"))
        self.assertFalse(self.battle.agreed)
        self.assertIn("unit catalog differs", self.battle.refused)
        self.assertEqual(self.battle.snapshot()["refused"], self.battle.refused)
        with self.assertRaises(ValueError) as refused:
            self.order()
        self.assertIn("unit catalog", str(refused.exception))
        # Several differences are all named.
        battle = Battle(dict(SETTINGS), self.now)
        battle.agree("host", start(battle))
        battle.agree("guest", start(battle, map="9", version="1", engine="2"))
        for name in ("map", "archive version", "simulation code"):
            self.assertIn(name, battle.refused)
        self.assertIn("map, archive version and simulation code differ", battle.refused)
        # One computer on the engine's simulation and the other on the
        # script rules: refused with its own message.
        battle = Battle(dict(SETTINGS), self.now)
        battle.agree("host", start(battle))
        battle.agree("guest", start(battle, kind="script"))
        self.assertIn("engine's simulation", battle.refused)
        self.assertIn("script rules", battle.refused)
        self.assertFalse(battle.agreed)
        # A seed not the battle's is refused at once, alone too.
        battle = Battle(dict(SETTINGS), self.now, ("host",))
        battle.agree("host", start(battle, seed=str(battle.seed + 1)))
        self.assertIn("random seed differs", battle.refused)
        battle = Battle(dict(SETTINGS), self.now, ("host",))
        battle.agree("host", start(battle))
        self.assertTrue(battle.agreed)
        for bad in (
            None,
            {},
            dict(start(battle), extra="1"),
            dict(start(battle), map=""),
            dict(start(battle), map="a b"),
            dict(start(battle), map="x" * 65),
            dict(start(battle), seed=1),
        ):
            with self.assertRaises(ValueError, msg=bad):
                battle.agree("host", bad)

    def test_checksums(self):
        self.agree()
        self.run_for(5)
        granted = self.battle.granted
        self.battle.report("host", granted, [[20, "abc"], [40, "def"]])
        self.battle.report("guest", granted, [[20, "abc"]])
        self.assertIsNone(self.battle.drift)
        self.battle.report("guest", granted, [[40, "de0"]])
        self.assertEqual(self.battle.drift, 40)
        self.assertEqual(self.battle.snapshot()["drift"], 40)
        # An earlier difference found later is the one reported.
        self.battle.report("host", granted, [[30, "1"]])
        self.battle.report("guest", granted, [[30, "2"]])
        self.assertEqual(self.battle.drift, 30)
        # Out of sync: the clock and orders stop.
        self.run_for(2)
        self.assertEqual(self.battle.granted, granted)
        with self.assertRaises(ValueError) as stopped:
            self.order()
        self.assertIn("Out of sync", str(stopped.exception))
        # A resync forgets the checksums and waits for both replays.
        self.battle.resync()
        self.assertIsNone(self.battle.drift)
        self.assertEqual(self.battle.reached, {"host": 0, "guest": 0})
        self.assertEqual(self.battle.sums, {})
        self.run_for(2, reached={"host": 0, "guest": 0})
        self.assertEqual(self.battle.granted, granted)
        self.run_for(2)
        self.assertGreater(self.battle.granted, granted)
        for bad in (
            [[0, "a"]],
            [[self.battle.granted + 1, "a"]],
            [[20, "ABC"]],
            [[20, "a" * 17]],
            [[20]],
            [["20", "a"]],
            [[20, "a"]] * 9,
            "20",
        ):
            with self.assertRaises(ValueError, msg=bad):
                self.battle.report("host", 0, bad)
        for bad in (-1, 1.5, "3", True):
            with self.assertRaises(ValueError, msg=bad):
                self.battle.report("host", bad, [])
        # A seat cannot claim to be past the granted tick.
        self.battle.report("host", 10**9, [])
        self.assertEqual(self.battle.reached["host"], self.battle.granted)
        # Kept checksums are bounded.
        for tick in range(1, KEPT_CHECKSUMS + 50):
            self.battle.granted = tick
            self.battle.report("host", tick, [[tick, "a"]])
        self.assertEqual(len(self.battle.sums), KEPT_CHECKSUMS)


class RoomLockstepTests(unittest.TestCase):
    """The lockstep endpoints through the room's HTTP service."""

    # The room, its requests and sign-in, as the access tests make them.
    setUp = AccessTests.setUp
    request = AccessTests.request
    login = AccessTests.login

    def test_agree_turn_and_resync(self):
        svc = self.http.service
        host = self.login(HOST, "host")
        guest = self.login(GUEST, "guest")
        common = {"version": svc.manifest["version"], "revision": 0}

        def post(path, player=HOST, **data):
            return self.request(
                player, path, dict(common, **data), host if player == HOST else guest
            )[0]

        self.assertEqual(post("/ready"), 200)
        self.assertEqual(post("/ready", GUEST), 200)
        self.assertEqual(post("/select", map="Test"), 200)
        common["revision"] = svc.revision
        self.assertEqual(post("/agree", start={}), 409)
        self.assertEqual(post("/start", settings=SETTINGS), 200)
        common["revision"] = svc.revision
        battle = svc.battle
        self.assertEqual(post("/agree", start=dict(start(battle), seed="x")), 200)
        self.assertIn("random seed", battle.refused)
        battle.refused = None
        battle.starts.clear()
        self.assertEqual(post("/agree", start=start(battle)), 200)
        self.assertEqual(post("/agree", GUEST, start=start(battle)), 200)
        self.assertTrue(battle.agreed)
        self.assertEqual(post("/turn", cursor=0, tick=0, sums=[[1, "a"]]), 409)
        self.assertEqual(post("/turn", cursor=0, tick=-1), 409)
        self.assertEqual(post("/turn", cursor=0, tick=0, sums=[]), 200)
        battle.granted = 40
        self.assertEqual(post("/turn", cursor=0, tick=40, sums=[[20, "a"]]), 200)
        self.assertEqual(post("/turn", GUEST, cursor=0, tick=40, sums=[[20, "b"]]), 200)
        self.assertEqual(battle.drift, 20)
        self.assertEqual(post("/order", GUEST, **ORDER), 409)
        # Only the host resyncs; it moves the room to a new revision.
        self.assertEqual(post("/resync", GUEST), 409)
        revision = svc.revision
        self.assertEqual(post("/resync"), 200)
        self.assertEqual(svc.revision, revision + 1)
        self.assertIsNone(battle.drift)
        self.assertEqual(post("/turn", cursor=0, tick=0), 409)
        common["revision"] = svc.revision
        self.assertEqual(post("/turn", cursor=0, tick=0), 200)


class BrowserLockstepTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("node"), "Node is not installed")
    def test_adaptive_opponent(self):
        subprocess.run(
            ["node", str(Path(__file__).with_name("check_opponent.cjs"))],
            check=True,
            timeout=60,
        )

    @unittest.skipUnless(shutil.which("node"), "Node is not installed")
    def test_lockstep_js(self):
        subprocess.run(
            ["node", str(Path(__file__).with_name("check_lockstep.cjs"))],
            check=True,
            timeout=300,
        )


if __name__ == "__main__":
    unittest.main()
