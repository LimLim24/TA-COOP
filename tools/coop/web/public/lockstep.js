// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Deterministic lockstep between the browsers of one battle.
//
// Every browser runs the same simulation from the same starting state and
// applies the same orders at the same ticks, so every browser holds the same
// battle without the server running it. The server (battle.py) is the
// authority for the seats and the order log: it stamps each order with the
// seat that sent it and the tick it takes effect, a few ticks after the
// highest tick it has let any browser reach, and it hands out the tick each
// browser may step to, never more than a short lead ahead of the slowest
// browser. Rendering and input stay in play.js; this file only moves the
// simulation along and talks to the server about it.
//
// The simulation interface. Any simulation with this shape plays in
// lockstep: battle.js's battleSimulation(p, c) has it, and so does any
// other simulation put behind the same object (the engine's, for one).
//
//   sim.tick          the number of steps taken; 0 at the start.
//   sim.winner        null while the battle goes on; then the winning team.
//   sim.step()        advances one tick. Deterministic: the same state and
//                     orders give the same next state in every browser.
//   sim.apply(order)  applies one order of the log. An order is
//                     [tick, seat, op, ids, point, kind, queue, target];
//                     lockstep applies it just before the step that makes
//                     sim.tick equal its tick, in the log's order. The
//                     simulation acts only on units the order's seat owns,
//                     so a seat can never order another's units: the server
//                     writes the seat from the signed-in session, and every
//                     browser makes the same decision from it.
//   sim.checksum(t)   optional: a hexadecimal digest of the whole state
//                     after tick t, or undefined while it is not known yet
//                     (the engine's simulation steps in a worker and its
//                     digests arrive later; they are sent when they do).
//                     Without it, stateChecksum below digests the units,
//                     banks, tick and winner that battle.js exposes.
//   sim.settled       optional: the tick the simulation's state has
//                     reached when it steps behind sim.tick (the engine's).
//                     The browser reports it as where it is, so the
//                     server's clock waits for a slow engine, and steps no
//                     more than UNSETTLED_STEPS past it.
//   sim.snapshot()    optional, and not used yet: a resync rebuilds the
//                     simulation from the starting state and replays the
//                     server's order log, which is deterministic and needs
//                     no snapshot from either browser.
//
// The starting state a seat reports (startState) is short hashes of the
// map, the battle settings, the archive version and the unit catalog, the
// seed as a number, the kind of simulation ("engine" or "script") and a
// hash of the simulation's code. The server refuses
// the battle, naming what differs, unless both seats report the same.

// Ticks between two state checksums.
const CHECKSUM_INTERVAL = 20;
// Most steps one sync takes: how fast a returning browser catches up.
const CATCH_UP_STEPS = 240;
// Most checksums one report carries (battle.py's REPORT_CHECKSUMS).
const REPORT_CHECKSUMS = 8;
// Checksums a browser keeps of its own, for the page's checks.
const KEPT_CHECKSUMS = 2000;
// Most ticks a simulation that settles later (sim.settled) is stepped
// ahead of its state.
const UNSETTLED_STEPS = 30;

// A 53-bit hash of a string (cyrb53), as hexadecimal. It tells states and
// files apart; it is not a cryptographic hash.
function stableHash(text) {
  let h1 = 0xdeadbeef,
    h2 = 0x41c6ce57;
  for (let i = 0; i < text.length; i++) {
    const ch = text.charCodeAt(i);
    h1 = Math.imul(h1 ^ ch, 2654435761);
    h2 = Math.imul(h2 ^ ch, 1597334677);
  }
  h1 = Math.imul(h1 ^ (h1 >>> 16), 2246822507);
  h1 ^= Math.imul(h2 ^ (h2 >>> 13), 3266489909);
  h2 = Math.imul(h2 ^ (h2 >>> 16), 2246822507);
  h2 ^= Math.imul(h1 ^ (h1 >>> 13), 3266489909);
  return (4294967296 * (2097151 & h2) + (h1 >>> 0)).toString(16);
}

// JSON with every object's keys sorted, so equal values give equal text.
function stableJSON(value) {
  if (Array.isArray(value)) return "[" + value.map(stableJSON).join(",") + "]";
  if (value && typeof value === "object")
    return (
      "{" +
      Object.keys(value)
        .sort()
        .map((k) => JSON.stringify(k) + ":" + stableJSON(value[k]))
        .join(",") +
      "}"
    );
  return JSON.stringify(value === undefined ? null : value);
}

// A digest of the state battle.js exposes: every unit in the simulation's
// order, with its exact numbers, the banks, the tick and the winner.
function stateChecksum(sim) {
  const bits = new Float64Array(1),
    words = new Uint32Array(bits.buffer);
  let h1 = 0x9e3779b9,
    h2 = 0x85ebca6b;
  const mix = (n) => {
    bits[0] = typeof n === "number" ? n : n ? 1 : 0;
    for (const w of words) {
      h1 = Math.imul(h1 ^ w, 2654435761);
      h2 = Math.imul(h2 ^ w, 1597334677);
      h1 = (h1 << 13) | (h1 >>> 19);
    }
  };
  mix(sim.tick);
  mix(sim.winner === null ? -1 : sim.winner);
  for (const u of sim.units) {
    for (const n of [u.id, u.i, u.x, u.y, u.hp, u.done, u.progress]) mix(n);
    for (const n of [u.fire, u.move, u.selfd, u.queue.length, u.builds.length])
      mix(n);
    mix(u.making ? u.making.progress : -1);
    const next = u.queue[0];
    if (next) for (const n of [next.x, next.y, next.target]) mix(n ?? -1);
    for (const n of u.cool) mix(n);
  }
  for (const b of sim.banks) for (const n of [b.m, b.e, b.mCap, b.eCap]) mix(n);
  h1 = Math.imul(h1 ^ (h1 >>> 16), 2246822507) ^ Math.imul(h2, 3266489909);
  h2 = Math.imul(h2 ^ (h2 >>> 13), 3266489909) ^ h1;
  return (4294967296 * (2097151 & h2) + (h1 >>> 0)).toString(16);
}

// The starting state a seat reports, as battle.py's START_FIELDS: short
// hashes, the seed as a number, each at most 64 characters.
//   map       the map's name;
//   settings  the battle settings the server gave;
//   seed      the server's random seed;
//   version   the archive manifest's version;
//   catalog   the unit catalog read from this browser's archives;
//   kind      the simulation's kind: "engine" or "script";
//   engine    the simulation's code (for battle.js, its source text).
function startState({ map, settings, seed, version, catalog, kind, engine }) {
  return {
    kind: String(kind || "script"),
    map: stableHash(String(map)),
    settings: stableHash(stableJSON(settings)),
    seed: String(seed),
    version: String(version).slice(0, 16),
    catalog: stableHash(stableJSON(catalog ?? null)),
    engine: stableHash(String(engine)),
  };
}

// The names of the starting-state fields that differ between two seats.
function startDifferences(a, b) {
  return Object.keys(a).filter((k) => a[k] !== b[k]);
}

// One simulation in lockstep: the orders it has not yet applied, the tick
// it may step to and the checksums it has made. `onStep(sim)`, if given,
// runs after every step (the page's music and shot trails).
function lockstep(sim, { interval = CHECKSUM_INTERVAL, onStep = null } = {}) {
  const pending = [],
    unsent = [],
    // Checksum ticks whose digest the simulation has not given yet.
    owed = [],
    made = new Map();
  let limit = 0,
    late = null;
  const sum = (tick) =>
    typeof sim.checksum === "function"
      ? sim.checksum(tick)
      : stateChecksum(sim);
  const keep = (tick, value) => {
    unsent.push([tick, value]);
    made.set(tick, value);
    if (made.size > KEPT_CHECKSUMS) made.delete(made.keys().next().value);
  };
  // Moves the digests that have arrived since, in tick order.
  const collect = () => {
    while (owed.length) {
      const value = sum(owed[0]);
      if (value === undefined) break;
      keep(owed.shift(), value);
    }
  };
  const behind = () =>
    typeof sim.settled === "number" &&
    sim.tick - sim.settled >= UNSETTLED_STEPS;
  return {
    sim,
    // Orders of the log, in its order. An order whose tick has passed
    // here is one this browser cannot apply in time: it stops stepping.
    receive(orders) {
      for (const order of orders) {
        if (!Number.isInteger(order[0]) || order[0] <= sim.tick)
          late ??= order[0];
        pending.push(order);
      }
    },
    // The highest tick the server lets this browser reach.
    grant(tick) {
      limit = Math.max(limit, tick);
    },
    // Steps toward the granted tick, at most `steps` of them, applying
    // each order before the step that reaches its tick. Returns the steps.
    advance(steps = CATCH_UP_STEPS) {
      let n = 0;
      while (late === null && n < steps && sim.tick < limit && !behind()) {
        while (pending.length && pending[0][0] <= sim.tick + 1)
          sim.apply(pending.shift());
        if (sim.winner !== null) break;
        sim.step();
        n++;
        if (onStep) onStep(sim);
        if (sim.tick % interval === 0) {
          owed.push(sim.tick);
          collect();
        }
      }
      return n;
    },
    // The checksums not yet sent, oldest first; sent() drops them.
    report(max = REPORT_CHECKSUMS) {
      collect();
      return unsent.slice(0, max);
    },
    sent(count) {
      unsent.splice(0, count);
    },
    checksums: made,
    get late() {
      return late;
    },
    get limit() {
      return limit;
    },
  };
}

// A lockstep simulation talking to the room's server. `post(path, data)`
// sends a same-origin JSON request and returns the reply (app.js's api);
// `start` is this seat's startState. Each sync reports the seat's
// starting state once, then its tick and checksums, takes the new orders
// and the granted tick, and steps. It returns the server's battle state.
function lockstepLink(sim, { post, start, revision, version, onStep }) {
  const lock = lockstep(sim, { onStep });
  let cursor = 0,
    agreed = false;
  return {
    lock,
    sim,
    async sync() {
      if (!agreed) {
        const s = await post("/agree", { start, revision, version });
        if (!s) return null;
        agreed = true;
      }
      const sums = lock.report();
      const r = await post("/turn", {
        cursor,
        // Where this browser's state is: the server's clock waits for it.
        tick: Math.min(sim.tick, sim.settled ?? sim.tick),
        sums,
        revision,
        version,
      });
      if (!r) return null;
      lock.sent(sums.length);
      lock.receive(r.orders);
      cursor += r.orders.length;
      // With more orders to come, the granted tick may need some of them.
      if (!r.more) lock.grant(r.tick);
      if (r.drift === null && r.refused === null && r.agreed) lock.advance();
      return r;
    },
  };
}

if (typeof module !== "undefined")
  module.exports = {
    CHECKSUM_INTERVAL,
    UNSETTLED_STEPS,
    stableHash,
    stableJSON,
    stateChecksum,
    startState,
    startDifferences,
    lockstep,
    lockstepLink,
  };
