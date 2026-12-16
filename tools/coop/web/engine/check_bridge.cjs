// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Holds the browser's engine module (bridge.cpp built for WebAssembly) to
// the engine built for this machine. Under Node, through the same
// JavaScript interface the page's worker uses (public/engine_host.js), it
// plays:
//
// - match.cpp's scene, with oa-web-match's orders on oa-web-match's ticks:
//   every tick's match-state digest must be the one native oa-web-match
//   prints. No game data; CI runs this.
// - with --game-dir, campaign mission 2 of the ARM campaign with
//   oa-web-mission's orders, against native oa-web-mission; and a skirmish
//   with the built-in computer player, against the native oa-web-bridge
//   playing the same script. The folder is read in place.
//
// Build first: bash tools/coop/web/engine/build.sh
//
//   node tools/coop/web/engine/check_bridge.cjs [--game-dir FOLDER] [--ticks N]

const assert = require("node:assert/strict");
const { execFileSync } = require("node:child_process");
const path = require("node:path");
const fs = require("node:fs");

const ROOT = path.resolve(__dirname, "../../../..");
const NATIVE = path.join(ROOT, "build-web/engine-native");
const WASM = path.join(ROOT, "build-web/engine-wasm");
const host = require(path.join(ROOT, "tools/coop/web/public/engine_host.js"));
const { ENGINE_ORDERS: O } = host;

const args = process.argv.slice(2);
const option = (name, fallback) => {
  const at = args.indexOf(name);
  return at >= 0 ? args[at + 1] : fallback;
};
const gameDir = option("--game-dir", "");
const skirmishTicks = +option("--ticks", "5400");

function native(program, ...rest) {
  return execFileSync(path.join(NATIVE, program), rest, {
    encoding: "utf8",
    maxBuffer: 1 << 28,
    stdio: ["ignore", "pipe", "ignore"],
  })
    .split("\n")
    .filter((line) => line.startsWith("tick "))
    .map((line) => line.split(" ")[2]);
}

function same(name, expected, actual) {
  assert.equal(actual.length, expected.length, name + ": tick count");
  for (let t = 0; t < expected.length; t++)
    if (expected[t] !== actual[t])
      assert.fail(
        `${name}: tick ${t} differs: native ${expected[t]}, Wasm ${actual[t]}`,
      );
  console.log(
    `${name}: ${expected.length} ticks, ${new Set(expected).size} distinct digests, identical`,
  );
}

async function engine() {
  const factory = require(path.join(WASM, "oa-web-bridge.js"));
  return host.engineInterface(
    await factory({ print: () => {}, printErr: () => {} }),
  );
}

// Plays ticks, giving each tick's orders first; returns the digests.
function play(e, ticks, ordersAt) {
  const digests = [];
  for (let t = 0; t < ticks; t++) {
    for (const give of ordersAt[t] || [])
      assert.equal(give(), 1, `order at tick ${t}`);
    e.step(1);
    digests.push(e.digest());
  }
  return digests;
}

const firstMover = (e, player) =>
  e.snapshot().units.find((u) => u.owner === player && u.mobile);

async function scene() {
  const e = await engine();
  e.startScene();
  const builder = e.sceneSpawn(0, 1, 100, 100);
  const tank = e.sceneSpawn(0, 3, 200, 200);
  const digests = play(e, 360, {
    4: [() => e.order(0, O.move, tank, 0, 400, 300, 0, false)],
    8: [() => e.order(0, O.build, builder, 0, 150, 101, 2, false)],
    60: [() => e.order(0, O.stop, tank, 0, 0, 0, 0, false)],
    120: [() => e.order(0, O.move, tank, 0, 100, 400, 0, false)],
  });
  same("scene against oa-web-match", native("oa-web-match", "360"), digests);
  // The snapshot reads back what the scene did.
  const state = e.snapshot();
  assert.equal(state.digest, digests.at(-1));
  const names = e.typeNames();
  const kinds = state.units.map((u) => names[u.type]).sort();
  assert.deepEqual(kinds, ["BUILDER", "FACTORY", "TANK"]);
  const moved = state.units.find((u) => u.id === tank);
  assert.ok(
    Math.hypot(moved.x - 100, moved.y - 400) < 40,
    "the tank reached its point",
  );
  const factory = state.units.find((u) => names[u.type] === "FACTORY");
  assert.ok(factory.buildRemaining < 1, "the factory frame was built on");
  console.log(
    `scene snapshot: tank at ${moved.x.toFixed(0)},${moved.y.toFixed(0)}; factory ${(100 * (1 - factory.buildRemaining)).toFixed(0)}% built`,
  );
}

// The page's worker (engine_host.js engineWorker) answers the build
// ghost's question with the engine's own site test, its "site" request:
// the scene's open ground takes the factory, a site over the map's edge
// does not, though no structure stands there for the page's own test.
async function ghostSites() {
  globalThis.OaWebEngine = require(path.join(WASM, "oa-web-bridge.js"));
  const bytes = fs.readFileSync(path.join(WASM, "oa-web-bridge.wasm"));
  const replies = [];
  const handle = host.engineWorker(
    () => [],
    () =>
      new Response(bytes, { headers: { "content-type": "application/wasm" } }),
    (reply) => replies.push(reply),
  );
  const ask = async (request) => {
    await handle(request);
    const reply = replies.find((r) => r.id === request.id);
    assert.ok(reply && !reply.error, JSON.stringify(reply?.error));
    return reply;
  };
  const started = await ask({
    id: 1,
    op: "start",
    setup: { kind: "scene" },
    plan: { seatPlayer: { host: 0 }, team: [0, 1], width: 512, height: 512 },
  });
  const factory = started.started.names.indexOf("FACTORY");
  assert.ok(factory > 0, "the scene has its factory type");
  // The scene keeps no sight for its players, so the simulation's own test
  // (player -1) answers: a player's refuses plots the player has not seen.
  const site = async (id, x, z) =>
    (await ask({ id, op: "site", player: -1, type: factory, x, z })).clear;
  assert.equal(await site(2, 200, 200), true, "open ground takes the factory");
  assert.equal(await site(3, 512, 200), false, "the map's edge does not");
  console.log(
    "worker site test: open ground clear, the map's edge refused, as the engine places",
  );
  await handle({ id: 4, op: "close" });
}

// The page's engine simulation (engine_sim.js) over the worker: a
// skirmish where no team has a commander left, as when the last two die
// together, ends in a draw (-1) instead of running on with no winner. The
// scene stands in for the skirmish's match: it has no commanders.
async function drawWithoutCommanders(duel = false) {
  const host = require(path.join(ROOT, "tools/coop/web/public/engine_host.js"));
  const battle = require(path.join(ROOT, "tools/coop/web/public/battle.js"));
  Object.assign(globalThis, host, {
    battleSimulation: battle.battleSimulation,
  });
  const { engineSimulation, engineSim } = require(
    path.join(ROOT, "tools/coop/web/public/engine_sim.js"),
  );
  globalThis.OaWebEngine = require(path.join(WASM, "oa-web-bridge.js"));
  const bytes = fs.readFileSync(path.join(WASM, "oa-web-bridge.wasm"));
  const handle = host.engineWorker(
    () => [],
    () =>
      new Response(bytes, { headers: { "content-type": "application/wasm" } }),
    (reply) => queueMicrotask(() => engineSim.receive(reply)),
  );
  const post = (request) =>
    handle(
      request.op === "start"
        ? { ...request, setup: { kind: "scene" } }
        : request,
    );
  const p = {
    map: "Scene",
    world: { width: 512, height: 512 },
    scenario: { schemas: [], header: {}, catalog: battle.FALLBACK },
  };
  const c = {
    mode: "skirmish",
    solo: true,
    host: "ARM",
    guest: "CORE",
    victory: "commander",
    fog: false,
    skirmish: {
      players: [["ARM", 0, 0]],
      ai: [["CORE", 1, 1]],
      metal: 1000,
      energy: 1000,
      mapping: 0,
      los: 0,
    },
  };
  if (duel) {
    delete c.skirmish;
    c.mode = "duel";
    c.solo = false;
  }
  const sim = engineSimulation(p, c, post);
  assert.equal(await sim.ready, true, "the engine simulation starts");
  // Click while the ghost's probe is still in flight. The reply should
  // reach both the pending placement and the cache for the next frame.
  const factoryType = { name: "factory" };
  const edge = { x: 512, y: 200 };
  assert.equal(sim.placeable(factoryType, edge), undefined);
  const answer = new Promise((resolve) => {
    assert.equal(sim.placeable(factoryType, edge, resolve), undefined);
  });
  assert.equal(await answer, false);
  assert.equal(sim.placeable(factoryType, edge), false);
  for (let t = 0; t < 3 && sim.winner === null; t++) {
    sim.step();
    await sim.whenSettled(sim.tick);
  }
  assert.equal(sim.winner, -1, "no commander left: a draw");
  sim.close();
  console.log(
    "engine simulation: no commander left on any team ends in a draw",
  );
}

async function mission() {
  const e = await engine();
  e.module.FS.mkdir("/game");
  e.module.FS.mount(e.module.NODEFS, { root: path.resolve(gameDir) }, "/game");
  e.open("/game");
  const started = Date.now();
  e.startMission({
    campaign: "Arm Campaign",
    mission: "2",
    difficulty: 1,
    seed: 73517,
    flags: 0,
  });
  const loaded = Date.now();
  const names = e.typeNames();
  const mover = firstMover(e, 0);
  const builder = e
    .snapshot()
    .units.find((u) => u.owner === 0 && names[u.type] === "ARMCOM");
  const solar = names.indexOf("ARMSOLAR");
  const digests = play(e, 360, {
    4: [
      () =>
        e.order(0, O.move, mover.id, 0, mover.x + 120, mover.y - 90, 0, false),
    ],
    60: [() => e.order(0, O.stop, mover.id, 0, 0, 0, 0, false)],
    90: [
      () =>
        e.order(
          0,
          O.build,
          builder.id,
          0,
          builder.x + 160,
          builder.y,
          solar,
          false,
        ),
    ],
  });
  console.log(
    `AC02: load ${(loaded - started) / 1000} s, 360 ticks ${(Date.now() - loaded) / 1000} s`,
  );
  same(
    "AC02 against oa-web-mission",
    native(
      "oa-web-mission",
      gameDir,
      "",
      "2: CORE KBot Base, Destroy It!",
      "360",
    ),
    digests,
  );
}

async function skirmish() {
  const map = "Metal Heck";
  const flags = host.ENGINE_START_COMPUTER | host.ENGINE_START_AS_GAME;
  const e = await engine();
  e.module.FS.mkdir("/game");
  e.module.FS.mount(e.module.NODEFS, { root: path.resolve(gameDir) }, "/game");
  e.open("/game");
  e.startSkirmish({
    map,
    seats: [
      { status: 1, side: 0, start: 0, alliance: 0 },
      { status: 2, side: 1, start: 1, alliance: 1 },
    ],
    metal: 1000,
    energy: 1000,
    limit: 200,
    difficulty: 1,
    seed: 73517,
    flags,
  });
  const names = e.typeNames();
  const commander = firstMover(e, 0);
  const started = Date.now();
  const digests = play(e, skirmishTicks, {
    5: [
      () =>
        e.order(
          0,
          O.build,
          commander.id,
          0,
          commander.x - 150,
          commander.y + 100,
          names.indexOf("ARMSOLAR"),
          false,
        ),
    ],
  });
  const seconds = (Date.now() - started) / 1000;
  const state = e.snapshot();
  const computer = state.units
    .filter((u) => u.owner === 1)
    .map((u) => names[u.type]);
  console.log(
    `skirmish on ${map}: ${skirmishTicks} ticks in ${seconds} s; the computer has ${computer.length} units: ${[...new Set(computer)].join(" ")}`,
  );
  const script = [
    `skirmish ${map.replace(/ /g, "_")} 1000 1000 200 1 73517 ${flags} 1 0 0 0 2 1 1 1`,
    `order 5 0 7 @0+ 0 +-150 +100 $ARMSOLAR 0`,
    `run ${skirmishTicks}`,
  ].join(";");
  same(
    "skirmish with the computer player against native",
    native("oa-web-bridge", gameDir, script),
    digests,
  );
  assert.ok(computer.length > 3, "the computer player builds");
}

(async () => {
  for (const file of [
    path.join(NATIVE, "oa-web-match"),
    path.join(WASM, "oa-web-bridge.js"),
  ])
    if (!fs.existsSync(file))
      throw Error(file + " is missing: run tools/coop/web/engine/build.sh");
  await scene();
  await ghostSites();
  await drawWithoutCommanders();
  await drawWithoutCommanders(true);
  if (gameDir) {
    await mission();
    await skirmish();
  } else console.log("no --game-dir: the missions with game data did not run");
})().catch((e) => {
  console.error(e.message);
  process.exit(1);
});
