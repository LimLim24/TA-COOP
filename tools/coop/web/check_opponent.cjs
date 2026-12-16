// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
const assert = require("node:assert/strict");
const { battleSimulation, FALLBACK, unitType } = require("./public/battle.js");
const {
  engineOpponent,
  ENGINE_ORDERS: op,
} = require("./public/engine_host.js");
const { stateChecksum } = require("./public/lockstep.js");
globalThis.adaptiveOpponent = require("./public/opponent.js").adaptiveOpponent;

// Exercise the actual worker order adapter with a deterministic snapshot.
const names = [
  "",
  "corcom",
  "corak",
  "corvp",
  "armcom",
  "armmex",
  "corveng",
  "armfig",
  "corstorm",
];
const types = Object.fromEntries(
  names.map((name) => [name, unitType(FALLBACK, name)]),
);
types.corveng.weapons[0].air = true;
types.corvp.menu = [["corak", "corveng", "corstorm"]];
const plan = {
  width: 4000,
  height: 4000,
  team: [0, 1, 1],
  types: Object.fromEntries(names.map((n, i) => [n, i])),
  opponent: { players: [1], limit: 100, difficulty: "Hard", fog: true, types },
};
const unit = (id, owner, type, x = 100, y = 100, shownTo = 0) => ({
  id,
  owner,
  type,
  x,
  y,
  shownTo,
  frame: false,
  health: 100,
  maxHealth: 100,
  factory: [],
});
const squad = [unit(1, 1, 1), unit(2, 1, 2), unit(3, 1, 2), unit(4, 1, 3)];
function run(units, tick = 1) {
  const orders = [];
  engineOpponent(plan, names, { order: (...args) => orders.push(args) })(tick, {
    units,
    players: [{}, { metal: 1000, energy: 1000 }],
  });
  return orders;
}
const hidden = unit(5, 0, 4, 180, 120, 1);
const ally = unit(6, 2, 4, 200, 120, 2);
const opening = run(squad);
assert.deepEqual(run([...squad, hidden, ally]), opening);
assert(opening.some((o) => o[1] === op.move && o[4] > 2500));
assert(opening.every((o) => o[0] === 1 && o[2] !== 1));
assert.deepEqual(run(squad, 2), []);
const raid = run([...squad, { ...hidden, shownTo: 2 }]);
assert.equal(raid.filter((o) => o[1] === op.attack && o[3] === 5).length, 2);
const air = run([...squad, unit(7, 0, 7, 150, 120, 2)]);
assert(air.some((o) => o[1] === op.factoryadd && o[6] === 6));
assert(!air.some((o) => o[1] === op.attack));
assert(
  !run(squad.map((u) => ({ ...u, factory: [{ type: 2, count: 1 }] }))).some(
    (o) => o[1] === op.factoryadd,
  ),
);
const damaged = run([...squad, { ...unit(10, 1, 2, 3000, 3000), health: 8 }]);
assert(
  damaged.some(
    (o) => o[2] === 10 && o[1] === op.move && o[4] < 200 && o[5] < 200,
  ),
);
const split = run([
  ...squad,
  ...[10, 11, 12, 13].map((id) => unit(id, 1, 2)),
  unit(14, 0, 4, 2000, 2000, 2),
  unit(15, 0, 5, 2100, 2200, 2),
]);
assert(split.some((o) => o[3] === 14) && split.some((o) => o[3] === 15));

// Same setup, same clock, no human orders. Compare first damage, not win rate.
function trial(size, adaptive, solo = true, style) {
  const game = battleSimulation(
    {
      world: { width: size, height: size },
      scenario: { schemas: [], header: {}, catalog: null },
    },
    {
      mode: "skirmish",
      solo,
      host: "ARM",
      guest: "CORE",
      difficulty: "Hard",
      limit: 100,
      fog: true,
      victory: "commander",
      resources: 1000,
      skirmish: { adaptive, styles: [style] },
    },
  );
  const marks = [];
  let first = 0;
  for (let tick = 1; tick <= 9000 && game.winner === null; tick++) {
    game.step();
    if (!first && game.units.some((u) => u.i !== 2 && u.hp < u.max))
      first = tick;
    if (tick % 30 === 0) marks.push(stateChecksum(game));
  }
  return { first, marks, winner: game.winner };
}
for (const size of [2000, 6000, 9000]) {
  const classic = trial(size, false),
    adaptive = trial(size, true);
  assert.deepEqual(trial(size, true), adaptive);
  assert(adaptive.first > 0 && adaptive.first < classic.first);
  assert.equal(adaptive.winner, 1);
  console.log(
    size,
    "first damage in seconds, classic / adaptive",
    classic.first / 10,
    adaptive.first / 10,
  );
}
const shared = trial(3000, true, false);
assert(shared.first > 0);
assert.deepEqual(trial(3000, true, false), shared);

// Under fog a last sighting is a location to investigate, never an order
// to track a live unit that is no longer visible.
const commands = [];
const follow = engineOpponent(plan, names, {
  order: (...o) => commands.push(o),
});
function observe(tick, shownTo, x) {
  commands.length = 0;
  follow(tick, {
    units: [...squad, unit(5, 0, 4, x, 1800, shownTo)],
    players: [{}, { metal: 250, energy: 600 }],
  });
  return commands.filter((o) => o[1] !== op.factoryadd);
}
assert(observe(1, 2, 2000).some((o) => o[1] === op.attack));
const investigate = observe(11, 1, 3600);
assert(
  investigate.length &&
    investigate.every((o) => o[1] === op.move && Math.abs(o[4] - 2000) < 100),
);
assert(observe(1901, 1, 3600).every((o) => o[1] !== op.attack));

// Compare decisions on identical snapshots, changing only the assigned style.
function scenario(
  style,
  players = [1],
  overrides = {},
  features = [],
  visible = true,
) {
  const orders = [];
  const opponent = {
    ...plan.opponent,
    players,
    styles: [style],
    types: { ...types, ...overrides },
  };
  const think = engineOpponent({ ...plan, opponent }, names, {
    order: (...o) => orders.push(o),
    featureName: () => "corak_dead",
    sight: () => ({
      width: 125,
      height: 125,
      cells: new Uint8Array(125 * 125).fill(visible ? 1 : 2),
    }),
  });
  return (units, tick = 1) => {
    orders.length = 0;
    think(tick, {
      units,
      features,
      players: plan.team.map(() => ({ metal: 1200, energy: 1500 })),
    });
    return orders.slice();
  };
}
const distant = unit(20, 0, 5, 2400, 2000, 2);
const single = [...squad.filter((u) => u.id !== 3), distant];
const attacks = (orders, id) =>
  orders.some((o) => o[1] === op.attack && o[3] === id);
assert(attacks(scenario("Blitz")(single), 20));
assert(!attacks(scenario("Adaptive")(single), 20));
assert(!attacks(scenario("Fortress")([...squad, distant]), 20));
const group = [...squad, ...[30, 31, 32, 33].map((id) => unit(id, 1, 2))];
const fort = scenario("Fortress")([...group, distant]);
assert(attacks(fort, 20) && fort.some((o) => o[1] === op.move && o[4] === 100));
const constructorType = { ...types.corstorm, builder: true, worker: 80 };
const builder = { corstorm: constructorType };
assert(
  scenario(
    "Industrialist",
    [1],
    builder,
  )(group).some((o) => o[1] === op.factoryadd && o[6] === 8),
);
const navy = {
  corstorm: {
    ...types.corak,
    name: "corstorm",
    naval: true,
    metal: types.corak.metal + 500,
  },
};
assert(
  scenario(
    "Admiral",
    [1],
    navy,
  )(squad).some((o) => o[1] === op.factoryadd && o[6] === 8),
);
assert(
  !scenario(
    "Adaptive",
    [1],
    navy,
  )(squad).some((o) => o[1] === op.factoryadd && o[6] === 8),
);
const sharedTarget = { ...distant, shownTo: 4 };
assert(attacks(scenario("Adaptive", [1, 2])([...squad, sharedTarget]), 20));
assert(!attacks(scenario("Adaptive")([...squad, sharedTarget]), 20));
const workers = [...squad, unit(35, 1, 8)];
const wreck = [{ x: 160, y: 100, type: 1 }];
const salvage = (visible, units) =>
  scenario(
    "Industrialist",
    [1],
    builder,
    wreck,
    visible,
  )(units).some((o) => o[1] === op.reclaimfeature && o[2] === 35);
assert(salvage(true, workers));
assert(!salvage(false, workers));
assert(
  !salvage(
    true,
    workers.map((u) => ({ ...u, order: 7 })),
  ),
);
const ranged = (speed, range) => ({
  ...types.corak,
  speed,
  weapons: [{ ...types.corak.weapons[0], range }],
});
const kite = scenario("Adaptive", [1], {
  corak: ranged(10, 400),
  corstorm: ranged(5, 150),
});
const close = [
  ...squad,
  unit(50, 1, 2, 1500, 800),
  unit(51, 0, 8, 1600, 800, 2),
];
assert(kite(close).some((o) => o[2] === 50 && o[1] === op.move && o[4] < 1500));
assert(kite(close, 11).some((o) => o[2] === 50 && o[1] === op.attack));
const defend = scenario("Adaptive");
const intrusion = [...group, unit(60, 0, 2, 560, 100, 2)];
defend(intrusion);
defend(group, 11);
defend(intrusion, 151);
assert(
  defend(group, 161).some(
    (o) => o[1] === op.move && o[4] === 420 && o[5] === 100,
  ),
);
console.log(
  "Hard tactics, allied vision, salvage, kiting and repeated incursions passed",
);
const fleet = {
  corak: { ...ranged(6, 200), naval: true },
  corstorm: {
    ...ranged(4, 850),
    naval: true,
    name: "corstorm",
    metal: types.corak.metal + 800,
  },
};
assert(
  scenario(
    "Admiral",
    [1],
    fleet,
  )(group).some((o) => o[1] === op.factoryadd && o[6] === 8),
);
assert(
  !scenario(
    "Adaptive",
    [1],
    fleet,
  )(group).some((o) => o[1] === op.factoryadd && o[6] === 8),
);
const decoy = scenario("Adaptive", [1], {
  corstorm: { ...types.corak, speed: 0 },
});
const siege = [
  ...group,
  unit(37, 1, 2),
  unit(38, 1, 2),
  unit(39, 0, 8, 2200, 2200, 2),
];
assert(decoy(siege).some((o) => o[1] === op.move && o[4] === 1720));
assert(decoy(siege, 71).some((o) => o[1] === op.move && o[4] === 100));
assert(attacks(decoy(siege, 121), 39));
const openings = [];
for (const style of ["Blitz", "Industrialist", "Fortress", "Admiral"]) {
  const result = trial(3000, true, true, style);
  assert.deepEqual(result, trial(3000, true, true, style));
  assert.equal(result.winner, 1);
  openings.push(result.first);
  console.log(
    style,
    "first damage on simplified land map (seconds)",
    result.first / 10,
  );
}
assert(openings[0] < openings[1] && openings[1] < openings[2]);
