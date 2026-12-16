// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
const assert = require("node:assert/strict");
const { battleSimulation } = require("./public/battle.js");
// A made-up catalog with the shape reader/units.hpp's unit_catalog gives.
const unit = (side, fields) => ({ side, ...fields });
const catalog = {
  sides: [
    { name: "ARM", prefix: "ARM", commander: "armcom" },
    { name: "CORE", prefix: "COR", commander: "corcom" },
  ],
  units: {},
  weapons: {
    gun: { range: "200", reloadtime: "0.5", damage: "20", areaofeffect: "48" },
    laser: { range: "250", reloadtime: "1", damage: "100" },
  },
  menus: {},
};
for (const [p, side] of [
  ["arm", "ARM"],
  ["cor", "CORE"],
]) {
  Object.assign(catalog.units, {
    [p + "com"]: unit(side, {
      name: "Commander",
      commander: "1",
      builder: "1",
      canmove: "1",
      maxdamage: "3000",
      maxvelocity: "1",
      workertime: "300",
      builddistance: "60",
      weapon1: "LASER",
      energymake: "25",
      metalmake: "1",
      sightdistance: "300",
      standingmoveorder: "0",
      objectname: "FXBOT",
      category: "COMMANDER CTRL_C",
    }),
    [p + "solar"]: unit(side, {
      energymake: "20",
      buildcostmetal: "100",
      buildcostenergy: "0",
      buildtime: "1500",
      footprintx: "3",
      footprintz: "3",
    }),
    [p + "lab"]: unit(side, {
      builder: "1",
      workertime: "100",
      buildcostmetal: "500",
      buildtime: "3000",
      footprintx: "4",
      footprintz: "4",
      category: "PLANT CTRL_F",
    }),
    [p + "pw"]: unit(side, {
      canmove: "1",
      maxdamage: "300",
      maxvelocity: "2",
      weapon1: "GUN",
      buildcostmetal: "50",
      buildcostenergy: "500",
      buildtime: "500",
      category: "CTRL_W",
    }),
    [p + "llt"]: unit(side, {
      maxdamage: "800",
      weapon1: "LASER",
      buildcostmetal: "90",
      buildtime: "1000",
    }),
  });
  catalog.menus[p + "com"] = [[p + "solar", p + "lab"], [p + "llt"]];
  catalog.menus[p + "lab"] = [[p + "pw"]];
}
const scenario = (c) => ({
  world: { width: 2000, height: 2000 },
  scenario: { schemas: [], header: {}, catalog: c },
});
const rules = {
  mode: "duel",
  host: "ARM",
  guest: "CORE",
  resources: 1000,
  limit: 50,
  difficulty: "Medium",
  fog: true,
  victory: "commander",
};
const at = (g, x, y) => [
  Math.round((x * 65535) / 2000),
  Math.round((y * 65535) / 2000),
];

// A partial archive can supply a commander only via its side record.
{
  const partial = structuredClone(catalog);
  delete partial.units.corcom;
  delete partial.units.armcom.commander;
  const game = battleSimulation(scenario(partial), rules);
  game.step();
  assert.equal(game.winner, null);
  assert(game.units.every((u) => u.name === "armcom" && u.t.commander));
}

// Prefer the matching network layout and preserve a start at coordinate zero.
{
  const map = scenario(catalog);
  const start = (n, x) => ({ specialwhat: "StartPos" + n, xpos: x, zpos: 50 });
  map.scenario.schemas = [
    {
      type: "Network 1",
      starts: [start(1, 100), start(2, 100), start(3, 100)],
    },
    { type: "Network 2", starts: [start(2, 900), start(1, 0)] },
  ];
  assert.deepEqual(
    battleSimulation(map, rules).units.map((u) => u.x),
    [0, 900],
  );
}
// The fallback roster: the made-up units the battle plays without unit files.
function fallback() {
  const g = battleSimulation(scenario(null), rules);
  assert(g.fallback);
  const commander = g.units.find((u) => u.i === 0);
  assert(commander.t.commander && commander.name === "armcom");
  assert(
    !g.visible(
      g.units.find((u) => u.i === 1),
      0,
    ),
  );
  g.apply([1, "host", "build", [commander.id], at(g, 400, 1600), "armvp"]);
  for (
    let j = 0;
    j < 400 && !g.units.some((u) => u.name === "armvp" && u.done);
    j++
  )
    g.step();
  const factory = g.units.find((u) => u.name === "armvp" && u.done);
  assert(factory, "the commander built a factory");
  g.apply([g.tick, "host", "build", [factory.id], [0, 0], "armstump", true]);
  assert.equal(factory.builds.length, 5);
  g.apply([g.tick, "host", "unbuild", [factory.id], [0, 0], "armstump"]);
  assert.equal(factory.builds.length, 4);
  for (let j = 0; j < 800 && !g.units.some((u) => u.name === "armstump"); j++)
    g.step();
  const tank = g.units.find((u) => u.name === "armstump");
  assert(tank, "the factory built a tank");
  const enemy = g.units.find((u) => u.i === 1 && u.t.commander);
  g.apply([
    g.tick,
    "host",
    "attack",
    [commander.id, tank.id],
    [0, 0],
    "",
    false,
    enemy.id,
  ]);
  for (let j = 0; j < 4000 && g.winner === null; j++) g.step();
  assert.equal(g.winner, 0);
  return [g.tick, g.units.map((u) => [u.id, u.x, u.y, u.hp]), g.banks];
}
assert.deepEqual(fallback(), fallback());

// The archives' units: real menus, a builder that walks to its site and
// pays as it builds, a factory, standing orders, groups and patrols.
{
  const g = battleSimulation(scenario(catalog), rules);
  assert(!g.fallback);
  const com = g.units.find((u) => u.i === 0);
  assert.equal(com.name, "armcom");
  assert.equal(com.move, 0, "StandingMoveOrder=0 holds position");
  // A structure not in the builder's menu is refused.
  g.apply([1, "host", "build", [com.id], at(g, 300, 1500), "corsolar"]);
  assert.equal(com.queue.length, 0);
  // Two solars queued with Shift: the builder walks to each.
  g.apply([1, "host", "build", [com.id], at(g, 600, 1500), "armsolar"]);
  g.apply([1, "host", "build", [com.id], at(g, 700, 1500), "armsolar", true]);
  assert.equal(com.queue.length, 2);
  const before = g.banks[0].m;
  let frame = null;
  for (
    let j = 0;
    j < 600 &&
    g.units.filter((u) => u.name === "armsolar" && u.done).length < 2;
    j++
  ) {
    g.step();
    frame ??= g.units.find((u) => u.name === "armsolar" && !u.done);
  }
  assert(frame, "a structure appears unfinished first");
  const solars = g.units.filter((u) => u.name === "armsolar");
  assert.equal(solars.length, 2);
  assert(solars.every((u) => u.done && u.x % 8 === 0 && u.y % 8 === 0));
  // 1500 / 300 seconds each: five seconds, fifty ticks, at the least.
  assert(g.tick >= 100);
  assert(g.banks[0].m < before + g.tick * 0.1 + 1, "the solars were paid for");
  g.banks[0].e = 0;
  g.step();
  assert(g.banks[0].e > (25 + 40) / 10 - 0.01, "solars make energy");
  // A factory queues one, five with Shift, and builds a unit.
  g.apply([g.tick, "host", "build", [com.id], at(g, 500, 1700), "armlab"]);
  for (
    let j = 0;
    j < 2000 && !g.units.some((u) => u.name === "armlab" && u.done);
    j++
  )
    g.step();
  const lab = g.units.find((u) => u.name === "armlab");
  g.apply([g.tick, "host", "build", [lab.id], [0, 0], "armpw", true]);
  g.apply([g.tick, "host", "build", [lab.id], [0, 0], "armpw"]);
  assert.equal(lab.builds.length, 6);
  for (
    let j = 0;
    j < 3000 && g.units.filter((u) => u.name === "armpw").length < 3;
    j++
  )
    g.step();
  const bots = g.units.filter((u) => u.name === "armpw");
  assert.equal(bots.length, 3);
  for (let j = 0; j < 40; j++) g.step();
  // A group keeps its shape on a move (group_order_point).
  const ids = bots.map((u) => u.id);
  const offsets = bots.map((u) => [u.x - bots[0].x, u.y - bots[0].y]);
  g.apply([g.tick, "host", "move", ids, at(g, 1000, 1000), ""]);
  for (let j = 0; j < 400 && bots.some((u) => u.queue.length); j++) g.step();
  assert.deepEqual(
    bots.map((u) => [Math.round(u.x - bots[0].x), Math.round(u.y - bots[0].y)]),
    offsets.map(([x, y]) => [Math.round(x), Math.round(y)]),
  );
  // Hold fire: no shot at an enemy in range; fire at will: shots.
  g.apply([g.tick, "host", "firestate", ids, [0, 0], "0"]);
  assert(bots.every((u) => u.fire === 0));
  const enemy = g.units.find((u) => u.i === 1);
  enemy.x = bots[0].x + 50;
  enemy.y = bots[0].y;
  const hp = enemy.hp;
  for (let j = 0; j < 10; j++) g.step();
  assert.equal(enemy.hp, hp);
  g.apply([g.tick, "host", "firestate", ids, [0, 0], "2"]);
  for (let j = 0; j < 10; j++) g.step();
  assert(enemy.hp < hp, "fire at will shoots");
  enemy.x = 1900;
  enemy.y = 100;
  // A patrol goes back and forth between the start and its point.
  const walker = bots[0];
  const start = { x: walker.x, y: walker.y };
  g.apply([
    g.tick,
    "host",
    "patrol",
    [walker.id],
    at(g, start.x + 200, start.y),
    "",
  ]);
  assert.equal(walker.queue.length, 2);
  for (let j = 0; j < 400; j++) g.step();
  assert.equal(walker.queue.length, 2, "a patrol goes round");
  // Guard follows the guarded unit.
  g.apply([g.tick, "host", "guard", [bots[1].id], [0, 0], "", false, com.id]);
  for (let j = 0; j < 300; j++) g.step();
  assert(g.dist(bots[1], com) < 100 ** 2);
  // Stop clears the queue; self-destruct counts down five seconds.
  g.apply([g.tick, "host", "stop", [walker.id], [0, 0], ""]);
  assert.equal(walker.queue.length, 0);
  g.apply([g.tick, "host", "selfd", [bots[2].id], [0, 0], ""]);
  for (let j = 0; j < 49; j++) g.step();
  assert(g.live(bots[2].id));
  g.step();
  assert(!g.live(bots[2].id));
}

// Allied skirmish: the computer's base is the side's own opening: its
// commander, the factory of the commander's menu and its armed units.
const g = battleSimulation(scenario(catalog), { ...rules, mode: "skirmish" });
assert.equal(g.team(0), g.team(1));
assert.notEqual(g.team(0), g.team(2));
assert.notEqual(g.owner("host"), g.owner("guest"));
assert.deepEqual(
  g.units
    .filter((u) => u.i === 2)
    .map((u) => u.name)
    .sort(),
  ["corcom", "corlab", "corllt", "corpw", "corpw", "corpw"],
);
for (let j = 0; j < 200; j++) g.step();
assert(
  !g.units.some((u) => u.i === 2 && u.queue.length),
  "opening build window",
);
for (let j = 200; j < 600; j++) g.step();
assert(g.units.some((u) => u.i === 2 && u.queue.length));
assert(g.units.filter((u) => u.i === 2).length > 6);
// Single player: the player and the computer only, each on its own start.
const solo = battleSimulation(scenario(catalog), {
  ...rules,
  mode: "skirmish",
  solo: true,
});
assert.deepEqual([...new Set(solo.units.map((u) => u.i))], [0, 2]);
assert.equal(solo.owner("host"), 0);
assert.notEqual(solo.team(0), solo.team(2));
const [mine, theirs] = [0, 2].map((i) =>
  solo.units.find((u) => u.i === i && u.t.commander),
);
assert(solo.dist(mine, theirs) > 1000 ** 2);
solo.apply([1, "host", "surrender", [], [0, 0], ""]);
assert.equal(solo.winner, 1);
// The computer builds faster on Hard and attacks the player's base.
const pace = (difficulty) => {
  const g = battleSimulation(scenario(null), {
    ...rules,
    mode: "skirmish",
    solo: true,
    difficulty,
  });
  for (let j = 0; j < 190; j++) g.step();
  const beforeContact = g.units.filter((u) => u.i === 2).length;
  for (let j = 190; j < 600; j++) g.step();
  assert(g.units.some((u) => u.i === 2 && u.queue.length));
  return beforeContact;
};
assert(pace("Hard") > pace("Easy"));
// A computer army left without its commander loses.
const win = battleSimulation(scenario(catalog), {
  ...rules,
  mode: "skirmish",
  solo: true,
});
win.units.find((u) => u.i === 2 && u.t.commander).hp = 0;
win.step();
assert.equal(win.winner, 0);
// Neither side wins a mutual elimination, regardless of player order.
for (const mode of ["duel", "skirmish"]) {
  for (const victory of ["commander", "annihilation"]) {
    const draw = battleSimulation(scenario(catalog), {
      ...rules,
      mode,
      victory,
    });
    for (const u of draw.units) u.hp = 0;
    draw.step();
    assert.equal(draw.winner, -1);
  }
}
console.log(
  "Battle fallback roster, real-unit menus, building, factories, groups, standing orders, patrol, guard, self-destruct, replay, AI and single player passed",
);

const { battleClock, showRoute } = require("./public/play.js");
const clock = battleClock();
assert.equal(clock(0, 20, true, 0), "0:00 · 2×");
assert.equal(clock(48, 20, true, 3000), "0:04 · 1.6× (set 2×)");
clock(48, 20, false, 3100);
assert.equal(clock(48, 20, true, 20000), "0:04 · 2×");
assert.equal(clock(108, 20, true, 23000), "0:10 · 2×");
assert.equal(clock(620, 10, true, 24000), "1:02 · 1×");
assert.equal(showRoute(3, 2, 1), true);
assert.deepEqual(
  Array.from({ length: 75 }, (_, i) => i).filter((id) => showRoute(75, id, 37)),
  [37],
);
const { stateChecksum } = require("./public/lockstep.js");
assert.notEqual(
  stateChecksum({ ...win, winner: null }),
  stateChecksum({ ...win, winner: -1 }),
);
