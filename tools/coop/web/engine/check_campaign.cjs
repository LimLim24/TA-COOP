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
// cannot be built. Every tick's match-state digest must be the one native
// oa-web-bridge prints for the same script.
//
// Saved games: mission 1 saved before its order and as its unit walks,
// mission 2 as the Commander walks to its site and as it builds; each save's
// Summary read, the save loaded twice and played on for 600 ticks. The
// loaded match's digest must be the saved match's, both loads must play the
// same ticks natively and in Wasm, and those ticks must be the ticks of the
// match that was never saved: a save holds the engine's resume image beside
// the 3.1c sections (engine/README.md). When they part, the check names the
// first field that differs (state_image.cjs). A save written before the
// resume image (testdata/) must still load to the digest its build saved.
//
// With --game-dir it does the same on the player's own campaigns: ARM
// missions 1 to 3 with their briefings and narration, CORE's first
// mission, each mission's unit types against its use-only file, ARM
// mission 2 saved and played on from three ticks (the Commander walking,
// the Core building, a path search half done), and a skirmish on Metal Heck
// saved while its Commanders fight.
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
const stateImage = require(path.join(__dirname, "state_image.cjs"));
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

// Ticks a loaded match is played on, and held to the match never saved.
const PLAY_ON = 600;

// Names where two native runs first differ, by their state images
// (state_image.cjs): `ticks` after the load, against the same tick of the
// run never saved.
function firstDifference(folder, startScript, orders, at, ticks) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "camp-image-"));
  const loaded = path.join(dir, "loaded.img");
  const unbroken = path.join(dir, "unbroken.img");
  native(
    folder,
    `${startScript}; ${orders}; run ${at}; save; load ${SEED} ${COMPUTER}; run ${ticks}; image ${loaded}`,
  );
  native(
    folder,
    `${startScript}; ${orders}; run ${at + ticks}; image ${unbroken}`,
  );
  const differences = stateImage.compare(
    fs.readFileSync(unbroken),
    fs.readFileSync(loaded),
  );
  fs.rmSync(dir, { recursive: true, force: true });
  return differences.join("; ");
}

// Saves at each tick of `ats`, loads the save twice and plays it on for
// PLAY_ON ticks; holds each tick to native, and the loaded match to the one
// never saved, tick for tick. Returns the first save.
async function saveAndLoad(name, folder, start, startScript, orders, ats) {
  const flags = COMPUTER;
  const last = Math.max(...ats);
  // The match never saved, natively, as far as the last save plays on.
  const unbroken = digestsOf(
    native(
      folder,
      `${startScript}; ${orders.script || ""}; run ${last + PLAY_ON}`,
    ),
  );
  let first = null;
  for (const at of ats) {
    const e = await engine(folder);
    start(e);
    const before = play(e, 0, at, orders(e));
    const saved = e.digest();
    const bytes = e.save("Generic Game Description", 0x29a);
    const summary = e.saveSummary(bytes);
    assert.equal(Buffer.from(bytes.slice(0, 8)).toString("latin1"), "HAPIBANK");
    e.load({ bytes, seed: SEED, flags });
    assert.equal(
      e.digest(),
      saved,
      `${name}: the loaded match is the saved one`,
    );
    // Orders the script gives after the save are given again after each
    // load, as the native script and the match never saved give them.
    const loaded = play(e, at, PLAY_ON, orders(e));
    e.load({ bytes, seed: SEED, flags });
    assert.equal(e.digest(), saved);
    const again = play(e, at, PLAY_ON, orders(e));
    assert.deepEqual(
      again,
      loaded,
      `${name}: a second load plays the same ticks`,
    );
    e.close();

    const nativeLines = native(
      folder,
      `${startScript}; ${orders.script || ""}; run ${at}; save; load ${SEED} ${flags}; run ${PLAY_ON}`,
    );
    const savedLine = nativeLines.find((l) => l.startsWith("saved "));
    const loadedLine = nativeLines.find((l) => l.startsWith("loaded "));
    assert.equal(
      savedLine.split(" ")[5],
      saved,
      `${name}: native saved digest`,
    );
    assert.equal(
      loadedLine.split(" ")[3],
      saved,
      `${name}: native loaded digest`,
    );
    same(
      `${name} saved at ${at}, loaded and played on`,
      digestsOf(nativeLines),
      [...before, ...loaded],
    );
    // The loaded match plays on as the match never saved.
    const parted = loaded.findIndex((d, k) => d !== unbroken[at + k]);
    if (parted >= 0)
      assert.fail(
        `${name} saved at ${at}: the loaded match parts from the one never saved ` +
          `at tick ${at + parted}; first difference: ` +
          firstDifference(
            folder,
            startScript,
            orders.script || "",
            at,
            parted + 1,
          ),
      );
    console.log(
      `${name}: saved at ${at} in ${bytes.length} bytes (${summary.type}, "${summary.mission}", ` +
        `game time ${summary.tick}); loaded digest ${saved} = saved digest; played on ` +
        `the same as the match never saved for ${PLAY_ON} ticks, natively and in Wasm`,
    );
    first ||= { bytes, summary, saved };
  }
  return first;
}

// A save the engine wrote before the Resume account (testdata/), on the
// made-up campaign: it loads to the digest that build printed, and plays on
// the same natively and in Wasm, from its 3.1c sections alone.
async function earlierSave(folder) {
  const file = path.join(__dirname, "testdata/fixture-mission1-200.sav");
  const bytes = new Uint8Array(fs.readFileSync(file));
  const e = await engine(folder);
  e.load({ bytes, seed: SEED, flags: COMPUTER });
  const digest = e.digest();
  assert.equal(
    digest,
    "1d404411e9fd23bf",
    "the earlier save loads to the digest its build saved",
  );
  const summary = e.saveSummary(bytes);
  const digests = play(e, summary.tick + 1, PLAY_ON);
  e.close();
  const lines = native(
    folder,
    `load ${SEED} ${COMPUTER} ${file}; run ${PLAY_ON}`,
  );
  same("earlier save loaded and played on", digestsOf(lines), digests);
  console.log(
    `earlier save: ${bytes.length} bytes without a Resume account; loaded digest ${digest}, ` +
      `the one its build saved; played on for ${PLAY_ON} ticks from its 3.1c sections`,
  );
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

  // Mission 1 saved before its order and as the ARMPW walks; mission 2 as
  // the Commander walks to the site and as the Solar Collector is built.
  await saveAndLoad(
    "fixture mission 1",
    folder,
    startOne,
    startScript,
    moveOrders,
    [3, 200],
  );
  const startTwo = (x) =>
    x.startCampaign({
      campaign,
      mission: 1,
      side: 0,
      difficulty: 1,
      seed: SEED,
      flags: COMPUTER,
    });
  const buildOrders = (x) => ({
    2: [
      () => {
        const c = unitOf(x, 0, "ARMCOM");
        assert.equal(
          x.order(
            0,
            O.build,
            c.id,
            0,
            Math.floor(c.x) + 80,
            Math.floor(c.y),
            x.typeNames().indexOf("ARMSOLAR"),
            false,
          ),
          1,
        );
      },
    ],
  });
  buildOrders.script = "order 2 0 7 @0:ARMCOM 0 +80 +0 $ARMSOLAR 0";
  await saveAndLoad(
    "fixture mission 2",
    folder,
    startTwo,
    `campaign Fixture_Campaign 1 0 1 ${SEED} ${COMPUTER}`,
    buildOrders,
    [30, 60, 150],
  );
  await earlierSave(folder);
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
  // As the Commander walks, as the Core builds and sends its units, and
  // with a path search half done at the save.
  await saveAndLoad(
    "AC02",
    gameDir,
    startAc02,
    `campaign Arm_Campaign 1 0 1 ${SEED} ${COMPUTER}`,
    walk,
    [150, 1739, 3848],
  );
  // A skirmish on Metal Heck whose Commanders fight: saved as they close
  // and as they fire.
  const seats = [
    { status: 1, side: 0, start: 0, alliance: 0 },
    { status: 2, side: 1, start: 1, alliance: 1 },
  ];
  const fightFlags = host.ENGINE_START_COMPUTER | host.ENGINE_START_AS_GAME;
  const startFight = (x) =>
    x.startSkirmish({
      map: "Metal Heck",
      seats,
      metal: 1000,
      energy: 1000,
      limit: 200,
      difficulty: 1,
      seed: SEED,
      flags: fightFlags,
    });
  const fight = (x) => ({
    5: [
      () =>
        assert.equal(
          x.order(
            0,
            O.attack,
            unitOf(x, 0, "ARMCOM").id,
            unitOf(x, 1, "CORCOM").id,
            0,
            0,
            0,
            false,
          ),
          1,
        ),
    ],
  });
  fight.script = "order 5 0 4 @0:ARMCOM @1:CORCOM 0 0 0 0";
  await saveAndLoad(
    "Metal Heck skirmish",
    gameDir,
    startFight,
    `skirmish Metal_Heck 1000 1000 200 1 ${SEED} ${fightFlags} 1 0 0 0 2 1 1 1`,
    fight,
    [3800, 4200],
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
