// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
const assert = require("node:assert/strict");
const { battleSimulation } = require("./public/battle.js");
const map = {
  world: { width: 2000, height: 2000 },
  scenario: { schemas: [], stats: {}, header: {} },
};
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
function play() {
  const g = battleSimulation(map, rules);
  const army = g.units.filter((u) => u.i === 0).map((u) => u.id);
  const commander = g.units[0];
  const aim = [55050, 13762];
  assert(!g.visible(g.units[4], 0));
  g.apply([1, "guest", "attack", army, aim, ""]);
  assert(!commander.dest);
  g.apply([1, "host", "build", [1], [10486, 51773], "factory"]);
  for (let j = 0; j < 100; j++) g.step();
  const factory = g.units.find((u) => u.kind === "factory");
  assert(factory);
  g.apply([100, "host", "build", [factory.id], [0, 0], "tank"]);
  for (let j = 0; j < 60; j++) g.step();
  const tank = g.units.find((u) => u.kind === "tank");
  assert(tank);
  assert.equal(g.banks[0].m, 1000 - 260 - 100 + 16 * 3);
  g.apply([161, "host", "attack", [...army, tank.id], aim, ""]);
  for (let j = 0; j < 1200 && g.winner === null; j++) g.step();
  assert.equal(g.winner, 0);
  return [g.tick, g.units, g.banks];
}
assert.deepEqual(play(), play());
const g = battleSimulation(map, { ...rules, mode: "skirmish" });
assert.equal(g.team(0), g.team(1));
assert.notEqual(g.team(0), g.team(2));
assert.notEqual(g.owner("host"), g.owner("guest"));
for (let j = 0; j < 200; j++) g.step();
assert(g.units.some((u) => u.i === 2 && u.dest));
assert(g.units.filter((u) => u.i === 2).length > 6);
// Single player: the player and the computer only, each on its own start.
const solo = battleSimulation(map, { ...rules, mode: "skirmish", solo: true });
assert.deepEqual([...new Set(solo.units.map((u) => u.i))], [0, 2]);
assert.equal(solo.owner("host"), 0);
assert.notEqual(solo.team(0), solo.team(2));
const [mine, theirs] = [0, 2].map((i) =>
  solo.units.find((u) => u.i === i && u.kind === "commander"),
);
assert(solo.dist(mine, theirs) > 1000 ** 2);
solo.apply([1, "host", "surrender", [], [0, 0], ""]);
assert.equal(solo.winner, 1);
// The computer builds faster on Hard and attacks the player's base.
const pace = (difficulty) => {
  const g = battleSimulation(map, {
    ...rules,
    mode: "skirmish",
    solo: true,
    difficulty,
  });
  for (let j = 0; j < 360; j++) g.step();
  assert(g.units.some((u) => u.i === 2 && u.dest));
  return g.units.filter((u) => u.i === 2).length;
};
assert(pace("Hard") > pace("Easy"));
// A computer army left without its commander loses.
const win = battleSimulation(map, { ...rules, mode: "skirmish", solo: true });
win.units.find((u) => u.i === 2 && u.kind === "commander").hp = 0;
win.step();
assert.equal(win.winner, 0);
console.log(
  "Battle ownership, fog, production, combat victory, replay, AI and single player passed",
);
