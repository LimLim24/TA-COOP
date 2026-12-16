// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Holds the campaigns, briefings and saved games of the browser's engine
// module (engine/campaign.cpp, engine/saves.cpp) to the engine built for
// this machine, under Node through the page's own interface
// (public/engine_host.js).
//
// With no game data it plays the made-up campaign oa-web-campaign-fixture
// writes: the campaign list and both missions' briefings, narration and
// use-only units; mission 1 won by moving a unit to its point and mission 2
// by building a Solar Collector, while a type its use-only file leaves out
// cannot be built; and mission 1 saved at a tick, its save's Summary read,
// loaded, and played on. Every tick's match-state digest must be the one
// native oa-web-bridge prints for the same script, the loaded match's
// digest the saved match's, and a second load of the same save must play
// the same ticks again. The run that was never saved is printed beside the
// loaded one: the engine plays a loaded game as the game does, from what
// the save holds, so the two may part (see engine/README.md).
//
// With --game-dir it does the same on the player's own campaigns: ARM
// missions 1 to 3 with their briefings and narration, CORE's first
// mission, each mission's unit types against its use-only file, and ARM
// mission 2 saved and loaded mid-mission.
//
// Build first: bash tools/coop/web/engine/build.sh
//
//   node tools/coop/web/engine/check_campaign.cjs [--game-dir FOLDER]

const assert = require("node:assert/strict");
const { execFileSync } = require("node:child_process");
const path = require("node:path");
const fs = require("node:fs");
const os = require("node:os");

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
const SEED = 73517;
const COMPUTER = 1;

// Runs a native oa-web-bridge script; returns its lines.
function native(folder, script) {
  return execFileSync(path.join(NATIVE, "oa-web-bridge"), [folder, script], {
    encoding: "utf8",
    maxBuffer: 1 << 28,
    stdio: ["ignore", "pipe", "ignore"],
  }).split("\n");
}
const digestsOf = (lines) =>
  lines.filter((l) => l.startsWith("tick ")).map((l) => l.split(" ")[2]);

function same(name, expected, actual) {
  assert.equal(actual.length, expected.length, name + ": tick count");
  for (let t = 0; t < expected.length; t++)
    if (expected[t] !== actual[t])
      assert.fail(
        `${name}: tick ${t} differs: native ${expected[t]}, Wasm ${actual[t]}`,
      );
  console.log(
    `${name}: ${expected.length} ticks, ${new Set(expected).size} distinct digests, the same natively and in Wasm`,
  );
}

async function engine(folder) {
  const factory = require(path.join(WASM, "oa-web-bridge.js"));
  const e = host.engineInterface(
    await factory({ print: () => {}, printErr: () => {} }),
  );
  e.module.FS.mkdir("/game");
  e.module.FS.mount(e.module.NODEFS, { root: path.resolve(folder) }, "/game");
  e.open("/game");
  return e;
}

// The first unit of a player of a type, as bridge_main's @PLAYER:NAME.
function unitOf(e, player, name) {
  const names = e.typeNames();
  return e
    .snapshot()
    .units.find((u) => u.owner === player && names[u.type] === name);
}

// Plays ticks from `first`, giving each tick's orders first; returns the
// digests.
function play(e, first, ticks, ordersAt = {}) {
  const digests = [];
  for (let t = first; t < first + ticks; t++) {
    for (const give of ordersAt[t] || []) give();
    e.step(1);
    digests.push(e.digest());
  }
  return digests;
}

// Reads one use-only file's unit names (camps/useonly/*.TDF).
function useOnly(bytes) {
  return [
    ...Buffer.from(bytes)
      .toString("latin1")
      .matchAll(/\[([^\]]+)\]/g),
  ]
    .map((m) => m[1].trim().toUpperCase())
    .sort();
}

function briefing(e, campaign, mission) {
  const info = e.missionInfo(campaign, mission, 1);
  assert.ok(info, `${campaign} mission ${mission + 1} has its information`);
  assert.ok(info.briefing.length > 10, `${info.title}: briefing text`);
  const sound = info.narration ? e.read(info.narration) : null;
  assert.ok(sound, `${info.title}: narration ${info.narration}`);
  const head = Buffer.from(sound.slice(0, 36));
  assert.equal(head.toString("latin1", 0, 4), "RIFF");
  assert.equal(head.toString("latin1", 8, 12), "WAVE");
  assert.equal(head.readUInt16LE(20), 1, "PCM narration, which browsers play");
  console.log(
    `${info.title}: briefing ${info.briefing.length} characters, ` +
      `${(info.briefing.match(/&[GYR]/g) || []).length} highlights; narration ` +
      `${info.narration} ${sound.length} bytes at ${head.readUInt32LE(24)} Hz`,
  );
  return info;
}

// The unit types a mission's match has, against its use-only file.
function restricted(e, info) {
  const types = e
    .typeNames()
    .slice(1)
    .map((n) => n.toUpperCase())
    .sort();
  const listed = info.useOnly ? useOnly(e.read(info.useOnly)) : null;
  if (listed) {
    // Every type the match has is listed; a listed name with no unit file
    // is not a type.
    for (const t of types)
      assert.ok(listed.includes(t), `${t} is not in ${info.useOnly}`);
  }
  console.log(
    `${info.title}: ${types.length} unit types, ` +
      (listed
        ? `all ${listed.length === types.length ? "" : "but missing files of "}listed in ${info.useOnly} (${listed.length} names)`
        : "no use-only file"),
  );
  return types;
}

// Saves at `at`, loads it twice and plays on; holds each to native.
async function saveAndLoad(name, folder, start, startScript, orders, at, more) {
  const flags = COMPUTER;
  const e = await engine(folder);
  start(e);
  const before = play(e, 0, at, orders(e));
  const saved = e.digest();
  const bytes = e.save("Generic Game Description", 0x29a);
  const summary = e.saveSummary(bytes);
  assert.equal(Buffer.from(bytes.slice(0, 8)).toString("latin1"), "HAPIBANK");
  e.load({ bytes, seed: SEED, flags });
  assert.equal(e.digest(), saved, `${name}: the loaded match is the saved one`);
  const loaded = play(e, at, more);
  e.load({ bytes, seed: SEED, flags });
  assert.equal(e.digest(), saved);
  const again = play(e, at, more);
  assert.deepEqual(
    again,
    loaded,
    `${name}: a second load plays the same ticks`,
  );
  e.close();

  const nativeLines = native(
    folder,
    `${startScript}; ${orders.script || ""}; run ${at}; save; load ${SEED} ${flags}; run ${more}`,
  );
  const savedLine = nativeLines.find((l) => l.startsWith("saved "));
  const loadedLine = nativeLines.find((l) => l.startsWith("loaded "));
  assert.equal(savedLine.split(" ")[5], saved, `${name}: native saved digest`);
  assert.equal(
    loadedLine.split(" ")[3],
    saved,
    `${name}: native loaded digest`,
  );
  same(`${name} saved at ${at}, loaded and played on`, digestsOf(nativeLines), [
    ...before,
    ...loaded,
  ]);
  // The same match never saved.
  const unbroken = digestsOf(
    native(folder, `${startScript}; ${orders.script || ""}; run ${at + more}`),
  ).slice(at);
  const parted = unbroken.findIndex((d, k) => d !== loaded[k]);
  console.log(
    `${name}: save of ${bytes.length} bytes (${summary.type}, "${summary.mission}", ` +
      `game time ${summary.tick}); loaded digest ${saved} = saved digest; ` +
      (parted < 0
        ? `played on, the same as the run never saved for ${more} ticks`
        : `played on, it parts from the run never saved at tick ${at + parted} ` +
          `(${unbroken.filter((d, k) => d !== loaded[k]).length} of ${more} ticks differ)`),
  );
  return { bytes, summary, saved, parted };
}

async function fixture() {
  const folder = fs.mkdtempSync(path.join(os.tmpdir(), "camp-fixture-"));
  execFileSync(path.join(NATIVE, "oa-web-campaign-fixture"), [folder]);
  const campaign = "Fixture Campaign";
  const e = await engine(folder);
  const list = e.campaigns();
  assert.deepEqual(
    list.map((c) => [c.name, c.sides, c.missions.map((m) => m.file)]),
    [[campaign, ["ARM"], ["FX01.ota", "FX02.ota"]]],
  );
  for (const mission of [0, 1]) {
    const info = briefing(e, campaign, mission);
    e.startCampaign({
      campaign,
      mission,
      side: 0,
      difficulty: 1,
      seed: SEED,
      flags: COMPUTER,
    });
    assert.deepEqual(restricted(e, info), [
      "ARMCOM",
      "ARMPW",
      "ARMSOLAR",
      "CORAK",
      "CORLLT",
    ]);
  }
  e.close();

  // Mission 1: an ARMPW brought to the point wins.
  const one = await engine(folder);
  const startOne = (x) =>
    x.startCampaign({
      campaign,
      mission: 0,
      side: 0,
      difficulty: 1,
      seed: SEED,
      flags: COMPUTER,
    });
  startOne(one);
  const conditions = one.conditions();
  assert.equal(conditions.victory[0].key, "MoveUnitToRadius");
  const moveOrders = (x) => ({
    5: [
      () =>
        assert.equal(
          x.order(0, O.move, unitOf(x, 0, "ARMPW").id, 0, 800, 800, 0, false),
          1,
        ),
    ],
  });
  moveOrders.script = "order 5 0 1 @0:ARMPW 0 800 800 0 0";
  const digests = play(one, 0, 900, moveOrders(one));
  const won = one.snapshot().outcome;
  assert.equal(won, 1, "mission 1 is won");
  assert.equal(one.conditions().victory[0].satisfied, 1);
  const startScript = `campaign Fixture_Campaign 0 0 1 ${SEED} ${COMPUTER}`;
  same(
    "fixture mission 1",
    digestsOf(native(folder, `${startScript}; ${moveOrders.script}; run 900`)),
    digests,
  );
  console.log("fixture mission 1: won by MoveUnitToRadius");
  one.close();

  // Mission 2: building a Solar Collector wins; ARMLAB is not a type.
  const two = await engine(folder);
  two.startCampaign({
    campaign,
    mission: 1,
    side: 0,
    difficulty: 1,
    seed: SEED,
    flags: COMPUTER,
  });
  assert.equal(
    two.typeNames().indexOf("ARMLAB"),
    -1,
    "ARMLAB is not buildable",
  );
  const commander = unitOf(two, 0, "ARMCOM");
  const solar = two.typeNames().indexOf("ARMSOLAR");
  const buildDigests = play(two, 0, 1500, {
    2: [
      () =>
        assert.equal(
          two.order(
            0,
            O.build,
            commander.id,
            0,
            Math.floor(commander.x) + 80,
            Math.floor(commander.y),
            solar,
            false,
          ),
          1,
        ),
    ],
  });
  assert.equal(two.snapshot().outcome, 1, "mission 2 is won");
  same(
    "fixture mission 2",
    digestsOf(
      native(
        folder,
        `campaign Fixture_Campaign 1 0 1 ${SEED} ${COMPUTER}; order 2 0 7 @0:ARMCOM 0 +80 +0 $ARMSOLAR 0; run 1500`,
      ),
    ),
    buildDigests,
  );
  console.log(
    "fixture mission 2: won by BuildUnitType; ARMLAB, not in its use-only file, has no type",
  );
  two.close();

  // Mission 1 saved at tick 200, as the ARMPW walks.
  await saveAndLoad(
    "fixture mission 1",
    folder,
    startOne,
    startScript,
    moveOrders,
    200,
    400,
  );
  fs.rmSync(folder, { recursive: true, force: true });
}

async function retail() {
  const e = await engine(gameDir);
  const list = e.campaigns();
  console.log(
    "campaigns: " +
      list
        .map(
          (c) =>
            `${c.name.trim()} (${c.sides.join("/")}, ${c.missions.length})`,
        )
        .join("; "),
  );
  for (const wanted of ["Arm Campaign", "Core Campaign", "Krogoth Encounter"])
    assert.ok(
      list.some((c) => c.name.trim() === wanted),
      wanted,
    );
  assert.ok(
    list.some((c) => /Core Contingency/.test(c.name)),
    "Core Contingency",
  );
  assert.ok(
    list.some((c) => /^Battle Tactics/.test(c.name)),
    "Battle Tactics",
  );
  e.close();
  const missions = [
    ["Arm Campaign", 0, 0],
    ["Arm Campaign", 1, 0],
    ["Arm Campaign", 2, 0],
    ["Core Campaign", 0, 1],
  ];
  for (const [campaign, mission, side] of missions) {
    const x = await engine(gameDir);
    const info = briefing(x, campaign, mission);
    x.startCampaign({
      campaign,
      mission,
      side,
      difficulty: 1,
      seed: SEED,
      flags: COMPUTER,
    });
    restricted(x, info);
    const digests = play(x, 0, 300);
    const script = `campaign ${campaign.replace(/ /g, "_")} ${mission} ${side} 1 ${SEED} ${COMPUTER}; run 300`;
    same(
      `${info.title} (${campaign})`,
      digestsOf(native(gameDir, script)),
      digests,
    );
    const goals = x.conditions();
    console.log(
      `${info.title}: victory ${goals.victory.map((v) => v.key + (v.type ? " " + v.type : "")).join(", ")}; ` +
        `defeat ${goals.defeat.map((v) => v.key + (v.type ? " " + v.type : "")).join(", ")}`,
    );
    x.close();
  }
  // ARM mission 2 saved mid-mission as its Commander walks.
  const startAc02 = (x) =>
    x.startCampaign({
      campaign: "Arm Campaign",
      mission: 1,
      side: 0,
      difficulty: 1,
      seed: SEED,
      flags: COMPUTER,
    });
  const walk = (x) => ({
    4: [
      () => {
        const c = unitOf(x, 0, "ARMCOM");
        assert.equal(
          x.order(
            0,
            O.move,
            c.id,
            0,
            Math.floor(c.x) + 120,
            Math.floor(c.y) + 90,
            0,
            false,
          ),
          1,
        );
      },
    ],
  });
  walk.script = "order 4 0 1 @0:ARMCOM 0 +120 +90 0 0";
  await saveAndLoad(
    "AC02",
    gameDir,
    startAc02,
    `campaign Arm_Campaign 1 0 1 ${SEED} ${COMPUTER}`,
    walk,
    150,
    150,
  );
}

(async () => {
  await fixture();
  if (gameDir) await retail();
  console.log("campaign check: passed");
})().catch((e) => {
  console.error(e);
  process.exit(1);
});
