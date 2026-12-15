// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Lockstep on its own, under Node: two simulations fed the same order log
// in different batches stay identical tick by tick, a changed state changes
// the checksum, a seat cannot order the other's units, late orders stop the
// simulation, and the starting state names what differs.
const assert = require("node:assert/strict");
const { battleSimulation, unitType, FALLBACK } = require("./public/battle.js");
const {
  CHECKSUM_INTERVAL,
  UNSETTLED_STEPS,
  stableHash,
  stableJSON,
  stateChecksum,
  startState,
  startDifferences,
  lockstep,
  lockstepLink,
} = require("./public/lockstep.js");

const map = (mode) => ({
  map: "Fixture",
  world: { width: 2000, height: 2000 },
  scenario: { schemas: [], header: {}, catalog: null },
});
const rules = (mode) => ({
  mode,
  host: "ARM",
  guest: "CORE",
  resources: 1000,
  limit: 50,
  difficulty: "Medium",
  fog: true,
  victory: "commander",
  speed: 1,
});
const at = (x, y) => [
  Math.round((x * 65535) / 2000),
  Math.round((y * 65535) / 2000),
];

// A seeded generator for the test's own choices.
function random(seed) {
  return () => {
    seed = (Math.imul(seed, 1103515245) + 12345) >>> 0;
    return seed / 4294967296;
  };
}

// The server's side, as battle.py does it: orders stamped a few ticks past
// the highest granted tick.
function server(rand) {
  const log = [];
  let granted = 0;
  return {
    log,
    order(seat, op, ids, point, kind = "", queue = false, target = 0) {
      log.push([granted + 3, seat, op, ids, point, kind, queue, target]);
    },
    advance(n) {
      granted += n;
      return granted;
    },
    get granted() {
      return granted;
    },
  };
}

// Two browsers in lockstep with one server; each takes the log in its own
// batches and steps in its own bursts. Returns both locks.
function play(mode, ticks, seed) {
  const rand = random(seed);
  const srv = server(rand);
  const a = lockstep(battleSimulation(map(), rules(mode)));
  const b = lockstep(battleSimulation(map(), rules(mode)));
  const cursors = [0, 0];
  const seats = mode === "campaign" ? ["host", "guest"] : ["host", "guest"];
  while (a.sim.tick < ticks && a.sim.winner === null) {
    // A seat gives an order now and then, naming its own units, the other
    // seat's units, or both.
    if (rand() < 0.3) {
      const seat = seats[rand() < 0.5 ? 0 : 1];
      const units = a.sim.units;
      const ids = units
        .filter(() => rand() < 0.5)
        .map((u) => u.id)
        .slice(0, 6);
      const ops = ["move", "patrol", "stop", "attack", "firestate"];
      const op = ops[Math.floor(rand() * ops.length)];
      srv.order(
        seat,
        op,
        ids,
        at(200 + rand() * 1600, 200 + rand() * 1600),
        op === "firestate" ? String(Math.floor(rand() * 3)) : "",
        rand() < 0.3,
      );
    }
    // The clock never runs more than the lead past the slower browser.
    const slowest = Math.min(a.sim.tick, b.sim.tick);
    srv.advance(
      Math.min(1 + Math.floor(rand() * 3), slowest + 15 - srv.granted),
    );
    for (const [k, lock] of [a, b].entries()) {
      if (rand() < 0.4) continue; // this browser's request is late
      lock.receive(srv.log.slice(cursors[k]));
      cursors[k] = srv.log.length;
      lock.grant(srv.granted);
      lock.advance(1 + Math.floor(rand() * 5));
    }
  }
  for (const [k, lock] of [a, b].entries()) {
    lock.receive(srv.log.slice(cursors[k]));
    lock.grant(srv.granted);
    lock.advance(1e6);
  }
  return [a, b, srv];
}

function same(a, b) {
  assert.equal(a.sim.tick, b.sim.tick);
  assert.equal(stateChecksum(a.sim), stateChecksum(b.sim));
  let compared = 0;
  for (const [tick, value] of a.checksums) {
    assert.equal(b.checksums.get(tick), value, "checksum at tick " + tick);
    compared++;
  }
  return compared;
}

for (const [mode, seed] of [
  ["skirmish", 7],
  ["duel", 11],
]) {
  const [a, b, srv] = play(mode, 600, seed);
  const compared = same(a, b);
  assert(a.sim.tick >= 300, a.sim.tick);
  assert.equal(compared, Math.floor(a.sim.tick / CHECKSUM_INTERVAL));
  assert(srv.log.length > 20);
  // Every checkpoint a fresh replay of the log reaches matches too.
  const replay = lockstep(battleSimulation(map(), rules(mode)));
  replay.receive(srv.log);
  replay.grant(srv.granted);
  replay.advance(1e6);
  same(a, replay);
  console.log(
    `Lockstep ${mode}: ${a.sim.tick} ticks, ${srv.log.length} orders, ` +
      `${compared} matching checksums, replay identical`,
  );
}

// A changed state changes the checksum, a step later too.
{
  const a = lockstep(battleSimulation(map(), rules("duel")));
  const b = lockstep(battleSimulation(map(), rules("duel")));
  for (const lock of [a, b]) {
    lock.grant(30);
    lock.advance(10);
  }
  assert.equal(stateChecksum(a.sim), stateChecksum(b.sim));
  b.sim.banks[1].m += 0.5;
  assert.notEqual(stateChecksum(a.sim), stateChecksum(b.sim));
  b.sim.banks[1].m -= 0.5;
  b.sim.units[0].x += 1e-9;
  assert.notEqual(stateChecksum(a.sim), stateChecksum(b.sim));
  for (const lock of [a, b]) lock.advance(30);
  assert.notEqual(a.checksums.get(20), b.checksums.get(20));
  // A simulation's own checksum is used when it has one.
  const own = lockstep(
    Object.assign(battleSimulation(map(), rules("duel")), {
      checksum: () => "abc",
    }),
  );
  own.grant(CHECKSUM_INTERVAL);
  own.advance();
  assert.deepEqual(own.report(), [[CHECKSUM_INTERVAL, "abc"]]);
  own.sent(1);
  assert.deepEqual(own.report(), []);
}

// A seat cannot order the other seat's units: the order changes nothing.
{
  const a = lockstep(battleSimulation(map(), rules("duel")));
  const b = lockstep(battleSimulation(map(), rules("duel")));
  const theirs = a.sim.units.filter((u) => u.i === 1).map((u) => u.id);
  a.receive([[5, "host", "move", theirs, at(100, 100), "", false, 0]]);
  for (const lock of [a, b]) {
    lock.grant(40);
    lock.advance();
  }
  assert.equal(stateChecksum(a.sim), stateChecksum(b.sim));
}

// An order for a tick already passed stops the simulation.
{
  const a = lockstep(battleSimulation(map(), rules("duel")));
  a.grant(10);
  a.advance();
  a.receive([[10, "host", "stop", [1], [0, 0], "", false, 0]]);
  assert.equal(a.late, 10);
  a.grant(20);
  assert.equal(a.advance(), 0);
  assert.equal(a.sim.tick, 10);
}

// Orders apply just before the step that reaches their tick.
{
  const applied = [];
  const sim = {
    tick: 0,
    winner: null,
    units: [],
    banks: [],
    step() {
      this.tick++;
    },
    apply(order) {
      applied.push([order[0], this.tick]);
    },
  };
  const lock = lockstep(sim);
  lock.receive([
    [3, "host", "stop"],
    [3, "guest", "stop"],
    [7, "host", "stop"],
  ]);
  lock.grant(5);
  assert.equal(lock.advance(), 5);
  lock.grant(9);
  lock.advance();
  assert.deepEqual(applied, [
    [3, 2],
    [3, 2],
    [7, 6],
  ]);
}

// The starting state: equal for equal inputs, and each difference named.
{
  const base = {
    map: "AC01",
    settings: rules("duel"),
    seed: 12345,
    version: "f".repeat(64),
    catalog: FALLBACK,
    engine: String(battleSimulation) + String(unitType),
  };
  const one = startState(base);
  assert.deepEqual(
    one,
    startState({ ...base, settings: { ...rules("duel") } }),
  );
  for (const value of Object.values(one))
    assert.match(value, /^[0-9A-Za-z._-]{1,64}$/);
  assert.equal(one.seed, "12345");
  const changed = {
    map: "AC02",
    settings: { ...rules("duel"), fog: false },
    seed: 54321,
    version: "e".repeat(64),
    catalog: { ...FALLBACK, units: { ...FALLBACK.units, armcom: {} } },
    engine: "another simulation",
    kind: "engine",
  };
  for (const [field, value] of Object.entries(changed))
    assert.deepEqual(
      startDifferences(one, startState({ ...base, [field]: value })),
      [field],
    );
  // Key order does not matter, values do.
  assert.equal(
    stableJSON({ b: 1, a: [2, { d: 3, c: 4 }] }),
    stableJSON({ a: [2, { c: 4, d: 3 }], b: 1 }),
  );
  assert.notEqual(stableHash("a"), stableHash("b"));
}

// The link: agrees once, reports its tick and checksums, steps only to the
// granted tick and not while out of sync.
(async () => {
  const sent = [];
  let granted = 0,
    drift = null;
  const post = async (path, data) => {
    sent.push([path, JSON.parse(JSON.stringify(data))]);
    assert(JSON.stringify(data).length <= 512, "request within the limit");
    if (path === "/agree") return { ok: true };
    granted += 25;
    return {
      orders: [],
      more: false,
      tick: granted,
      drift,
      refused: null,
      agreed: true,
      paused: false,
      waiting: false,
    };
  };
  const sim = battleSimulation(map(), rules("duel"));
  const link = lockstepLink(sim, {
    post,
    revision: 1,
    version: "f".repeat(64),
    start: startState({
      map: "Fixture",
      settings: rules("duel"),
      seed: 1,
      version: "f".repeat(64),
      catalog: null,
      engine: "x",
    }),
  });
  await link.sync();
  assert.equal(sim.tick, 25);
  await link.sync();
  assert.equal(sim.tick, 50);
  drift = 40;
  await link.sync();
  assert.equal(sim.tick, 50);
  assert.deepEqual(
    sent.map(([path]) => path),
    ["/agree", "/turn", "/turn", "/turn"],
  );
  assert.deepEqual(sent[2][1].sums, [[20, link.lock.checksums.get(20)]]);
  assert.deepEqual(sent[3][1].sums, [[40, link.lock.checksums.get(40)]]);
  assert.equal(sent[3][1].tick, 50);
  // makeSimulation's script rules: its state is always at its tick, and its
  // checksum is lockstep's digest of the whole state.
  {
    globalThis.battleSimulation = battleSimulation;
    globalThis.stateChecksum = stateChecksum;
    const { scriptSimulation } = require("./public/engine_sim.js");
    const script = scriptSimulation(map("duel"), rules("duel"));
    script.step();
    script.step();
    assert.equal(script.settled, 2);
    assert.equal(script.checksum(2), stateChecksum(script));
    const lock = lockstep(script);
    lock.grant(100);
    assert.equal(lock.advance(), 98);
    assert.equal(lock.report().length, 5);
  }
  // A simulation whose state and digests arrive later (the engine's in its
  // worker): lockstep steps at most UNSETTLED_STEPS past its state, sends
  // each digest once it has arrived, in tick order, and reports the tick
  // its state has reached.
  {
    const inner = battleSimulation(map("duel"), rules("duel"));
    const digests = new Map();
    let settled = 0;
    const later = {
      get tick() {
        return inner.tick;
      },
      get winner() {
        return inner.winner;
      },
      get settled() {
        return settled;
      },
      step: () => inner.step(),
      apply: (order) => inner.apply(order),
      checksum: (tick) => digests.get(tick),
    };
    const settle = (to) => {
      for (let t = settled + 1; t <= to; t++)
        digests.set(t, t.toString(16).padStart(4, "0"));
      settled = to;
    };
    const lock = lockstep(later);
    lock.grant(200);
    assert.equal(lock.advance(), UNSETTLED_STEPS);
    assert.deepEqual(lock.report(), []);
    settle(25);
    assert.equal(lock.advance(), 25);
    assert.deepEqual(lock.report(), [[20, "0014"]]);
    lock.sent(1);
    settle(55);
    assert.deepEqual(lock.report(), [[40, "0028"]]);
    const sent = [];
    const link = lockstepLink(later, {
      post: async (path, data) => {
        sent.push([path, data]);
        return path === "/agree"
          ? {}
          : {
              orders: [],
              more: false,
              tick: 0,
              drift: null,
              refused: null,
              agreed: true,
            };
      },
      start: {},
      revision: 1,
      version: "v",
    });
    await link.sync();
    assert.equal(sent[1][1].tick, 55);
  }
  console.log(
    "Lockstep: checksums, ownership, late orders, order ticks, starting state, digests that arrive later and link passed",
  );
})().catch((e) => {
  console.error(e);
  process.exit(1);
});
