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
