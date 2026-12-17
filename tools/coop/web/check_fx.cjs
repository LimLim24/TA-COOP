// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Checks public/fx.js under Node with made-up effects: with the engine's
// simulation (engine_sim.js observe) its shots fly where the engine has
// them and burst where they end, the units it removes burst without a
// made-up wreck, its features are drawn once each from the plots they
// cover, and a mobile builder's frame gets its spray; with the script
// rules, shots, the dead and their wrecks come from battle.js as before.
const assert = require("node:assert/strict");

const played = [];
globalThis.taSounds = {
  play: (name) => played.push(String(name).toLowerCase()),
  control: () => null,
};
const sheet = {
  canvas: { width: 4, height: 4 },
  cell: 4,
  originX: 0,
  originY: 0,
  duration: [1],
  frames: 1,
};
globalThis.unitArt = {
  HEADINGS: 16,
  SAMPLES: 2,
  sheet: () => sheet,
  model: () => null,
  picture: () => null,
};
const { battlefieldView } = require("./public/fx.js");

// A canvas context that draws nothing.
const ctx = new Proxy(
  { canvas: { width: 640, height: 480 } },
  {
    get: (target, key) => (key in target ? target[key] : () => {}),
    set: (target, key, value) => ((target[key] = value), true),
  },
);
const view = { x: 64, y: 64, scale: 1, width: 640, height: 480 };

const weapon = {
  rendertype: "0",
  beamweapon: "0",
  weaponvelocity: "300",
  soundstart: "ZAP",
  soundhit: "BOOM",
  explosiongaf: "fx",
  explosionart: "explode3",
};
const page = {
  battlefield: {
    width: 8,
    height: 8,
    metal: new Int16Array(64).fill(-1),
    kinds: [
      {
        name: "Tree1",
        footprintx: "1",
        footprintz: "1",
        filename: "t",
        seqname: "a",
      },
      {
        name: "Rock2",
        footprintx: "2",
        footprintz: "2",
        filename: "t",
        seqname: "b",
      },
    ],
    features: [
      [0, 1, 1, 4],
      [1, 3, 3, 0],
    ],
    effects: {
      weapons: { laser: weapon },
      units: { armcom: { explodeas: "laser", corpse: "armcom_dead" } },
      features: {
        armcom_dead: {
          footprintx: "2",
          footprintz: "2",
          filename: "w",
          seqname: "c",
        },
      },
      colours: [[255, 0, 0]],
      sounds: {},
      palette: [],
    },
  },
  scenario: { schemas: [{}] },
};
const site = (t, u) => ({
  left: u.x - 8,
  right: u.x + 8,
  top: u.y - 8,
  bottom: u.y + 8,
});

// The engine's simulation, as engine_sim.js gives it to fx.js.
{
  const observers = [];
  let revision = 0;
  const frame = { id: 7, x: 40, y: 40, done: false, t: {}, queue: [] };
  const builder = {
    id: 3,
    i: 0,
    x: 20,
    y: 20,
    done: true,
    speed: 1,
    building: 7,
    t: { builder: true },
    queue: [],
  };
  const sim = {
    kind: "engine",
    units: [builder, frame],
    features: [],
    shots: [],
    dead: [],
    observe: (fn) => observers.push(fn),
    get featureRevision() {
      return revision;
    },
    visible: () => true,
    live: (id) => sim.units.find((u) => u.id === id) || null,
    site,
  };
  const field = battlefieldView(page, sim, 0, null, 0);
  assert.equal(observers.length, 1);
  const send = (events) =>
    observers[0]({ fired: [], gone: [], died: [], weapons: {}, ...events });
  const shot = {
    key: "1:10:10:5",
    weapon: "laser",
    i: 0,
    from: { x: 10, y: 10 },
    to: { x: 110, y: 10 },
    x: 30,
    y: 10,
    vx: 4,
    vy: 0,
    seen: performance.now(),
  };
  send({ fired: [shot] });
  assert.equal(field.status().shotsLive, 1);
  assert.deepEqual(played, ["zap"]);
  assert.equal(field.status().builders, 1, "the builder's frame");
  // Script steps do nothing with the engine; drawing keeps the shot.
  field.step();
  field.over(ctx, view);
  assert.equal(field.status().shotsLive, 1);
  shot.x = 70;
  field.over(ctx, view);
  assert.equal(field.status().shotsLive, 1);
  // Where the engine ends it, it bursts with its weapon's sound.
  send({ gone: [shot] });
  let status = field.status();
  assert.equal(status.shotsLive, 0);
  assert.equal(status.bursts, 0, "counted when drawn");
  field.over(ctx, view);
  assert.equal(field.status().bursts, 1);
  assert.deepEqual(played, ["zap", "boom"]);
  // A unit the engine removed bursts; its wreck is the engine's feature.
  send({
    died: [
      {
        name: "armcom",
        x: 80,
        y: 80,
        done: true,
        speed: 1,
        dx: 0,
        dy: 1,
        i: 1,
      },
    ],
  });
  field.over(ctx, view);
  assert.equal(field.status().bursts, 2);
  assert.equal(field.status().wrecks, 0);
  // The engine reports a feature on every plot it covers; each is drawn
  // once, a map feature where the map lifts it.
  sim.features.push(
    { x: 1 * 16 + 8, y: 1 * 16 + 8, name: "Tree1" },
    ...[
      [3, 3],
      [4, 3],
      [3, 4],
      [4, 4],
    ].map(([x, z]) => ({ x: x * 16 + 8, y: z * 16 + 8, name: "Rock2" })),
    ...[
      [5, 5],
      [6, 5],
      [5, 6],
      [6, 6],
    ].map(([x, z]) => ({ x: x * 16 + 8, y: z * 16 + 8, name: "ARMCOM_DEAD" })),
  );
  revision++;
  field.under(ctx, view);
  status = field.status();
  assert.equal(status.featuresPlaced, 3);
  assert.equal(status.features, 3);
  // A reclaimed tree is gone from the next report.
  sim.features.splice(0, 1);
  revision++;
  field.under(ctx, view);
  assert.equal(field.status().featuresPlaced, 2);
  assert.equal(field.status().engine, true);
}

// The script rules: battle.js's shots, dead and wrecks.
{
  played.length = 0;
  const gun = { id: 1, i: 0, x: 10, y: 10, t: { weapons: [{ id: "laser" }] } };
  const foe = { id: 2, i: 1, x: 60, y: 10 };
  const sim = {
    kind: "script",
    units: [],
    shots: [[gun, foe, 0, 0]],
    dead: [
      { name: "armcom", x: 60, y: 10, done: true, speed: 1, dx: 0, dy: 1 },
    ],
    visible: () => true,
    live: () => null,
    site,
  };
  const field = battlefieldView(page, sim, 0, null, 0);
  field.step();
  const status = field.status();
  assert.equal(status.shotsLive, 1);
  assert.equal(status.wrecks, 1);
  assert.equal(status.featuresPlaced, 2);
  assert.deepEqual(played, ["zap", "boom"]);
}
console.log(
  "Battlefield effects: engine shots, bursts, removed units, reported features and spray; script shots and wrecks passed",
);

// Verify the worker on both TNT attribute layouts, without retail data.
{
  const vm = require("node:vm"),
    fs = require("node:fs");
  const source = ["./public/atlas.js", "./public/worker.js"]
    .map((f) => fs.readFileSync(require.resolve(f), "utf8"))
    .join("\n");
  for (const [version, stride] of [
    [0x2000, 4],
    [0x1020, 8],
  ]) {
    const file = new Uint8Array(2048);
    new Uint32Array(file.buffer).set([version, 2, 2, 64, 80, 1024, 1]);
    [2, 12, 10, 3].forEach((h, k) => (file[80 + k * stride] = h));
    const mock = {
      find: () => file.length,
      range: (path, start, len) =>
        path.startsWith("palettes/")
          ? new Uint8Array(1024)
          : file.slice(start, start + len),
    };
    let result;
    const terrain = vm.runInNewContext(
      source + '\nreader=mock;openTerrain("Test")',
      {
        mock,
        postMessage: ({ frame }) => (result = frame),
        importScripts() {},
        engineWorker() {},
        onmessage: null,
      },
    );
    const frame = { w: 32, h: 32, x: 16, y: 16, scale: 1, id: 1 };
    terrain.render(frame);
    assert.equal(result.bytes.byteLength, 32 * 32 * 4);
    assert.equal(result.x, 16);
    assert.equal(result.scale, 1);
    assert.deepEqual([...terrain.water({ width: 2, height: 2, sea: 10 })], [9]);
    assert.equal(terrain.water({ width: 3, height: 2, sea: 10 }), null);
  }
}
{
  let waves = 0,
    glows = 0;
  const remastered = { ...view, remastered: true };
  ctx.quadraticCurveTo = () => waves++;
  ctx.createRadialGradient = () => {
    glows++;
    return { addColorStop() {} };
  };
  const water = new Uint8Array(8);
  const sim = {
    kind: "script",
    tick: 1,
    units: [],
    shots: [],
    dead: [],
    visible: () => true,
  };
  const field = battlefieldView(
    { ...page, battlefield: { ...page.battlefield, sea: 10, water } },
    sim,
    0,
    null,
    0,
  );
  field.under(ctx, remastered);
  assert.equal(waves, 0);
  water.fill(255);
  field.under(ctx, view);
  assert.equal(waves, 0);
  for (sim.tick = 1; sim.tick < 40; sim.tick++) field.under(ctx, remastered);
  assert(waves > 0);
  sim.dead = Array.from({ length: 60 }, () => ({ x: 60, y: 60, name: "test" }));
  field.step();
  field.over(ctx, view);
  assert.equal(glows, 0);
  sim.visible = () => false;
  field.over(ctx, remastered);
  assert.equal(glows, 0);
  sim.visible = () => true;
  field.over(ctx, remastered);
  assert.equal(glows, 32);
}
console.log("Terrain water masks, lighting budget and visibility passed");

// The same repeated tile gets different shading at different world positions,
// but overlapping views agree at both normal and fractional zoom.
{
  const fs = require("node:fs"),
    vm = require("node:vm");
  const { terrainDetail, surfaceDetail } = vm.runInNewContext(
    fs.readFileSync(require.resolve("./public/atlas.js"), "utf8") +
      "\n({terrainDetail,surfaceDetail})",
  );
  const w = 320,
    h = 100;
  const src = new Uint8ClampedArray(w * h * 4).fill(124);
  for (let i = 3; i < src.length; i += 4) src[i] = 255;
  for (const scale of [1, 1.25, 0.5]) {
    const draw = (x) =>
      terrainDetail(src, w, h, { x, y: 1200, scale, map: "Tiled" });
    const first = draw(600),
      second = draw(632);
    const shift = 32 * scale;
    let varied = 0;
    for (let y = 2; y < h - 2; y++)
      for (let x = 2; x < w - shift - 2; x++) {
        const i = (y * w + x) * 4;
        assert.equal(first[i + 4 * shift], second[i]);
        if (first[i] !== second[i]) varied++;
      }
    assert(varied > (w * h) / 2);
    assert.deepEqual(draw(600), first);
  }
  const colours = new Set();
  for (let finish = 1; finish <= 4; finish++) {
    const sprite = new Uint8ClampedArray(9 * 9 * 4).fill(120);
    sprite.set([255, 20, 10, 255], 40);
    sprite.set([0, 0, 0, 0], 44);
    surfaceDetail(sprite, 9, 9, finish);
    colours.add(sprite.slice(160, 163).join(","));
    assert.deepEqual([...sprite.slice(40, 48)], [255, 20, 10, 255, 0, 0, 0, 0]);
  }
  assert.equal(colours.size, 4);
}
console.log(
  "Map variation, fractional pan stability and model finishes passed",
);
