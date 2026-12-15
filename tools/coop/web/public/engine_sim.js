// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The battle's simulation: the engine's own, compiled to WebAssembly and run
// in the page's reader worker (engine_host.js), or the alpha's JavaScript
// rules (battle.js) when the engine module is missing, fails to load or the
// archives hold no units. makeSimulation(p, c) picks one; both have the
// interface below, which play.js, units.js and app.js read.
//
// The simulation interface
// ------------------------
// Positions are map pixels, x across and y down the map. A battle tick is a
// tenth of a second, the room's clock (battle.py); the engine plays three
// game ticks in each.
//
//   kind            "engine" or "script".
//   ready           Promise of true once the simulation can step; false when
//                   the engine could not start, and the caller then makes a
//                   script simulation instead (makeSimulation(p, {...c,
//                   engine: false})).
//   tick            Battle ticks stepped so far.
//   step()          Plays one battle tick. The script plays it at once; the
//                   engine plays it in the worker and the state below
//                   catches up a moment later (settled).
//   apply(order)    The room's order [tick, seat, op, ids, point, kind,
//                   queue, target] (battle.py): applied before the next
//                   step, as the room orders it by tick. The engine reads
//                   it against the match as it stands at that tick, so
//                   machines that apply the same orders before the same
//                   steps play the same match. Ops: move, stop, patrol,
//                   attack, guard, build, unbuild (a factory's queue),
//                   firestate, movestate, selfd, surrender, and with the
//                   engine reclaim, repair, capture and dgun (see orders).
//   checksum(tick)  The match's digest after that battle tick, as 16 hex
//                   digits, or undefined while it is not known yet (the
//                   engine's lags until its state settles). The engine's is
//                   the state digest a saved game carries; the script's a
//                   hash of its units and stocks.
//   settled         The battle tick the state below shows.
//   whenSettled(t)  Promise resolved once the state shows tick t.
//   units           Live units: { id, i (army 0 host, 1 guest, 2
//                   computer), name, t (the type: typeOf), title, x, y, hp,
//                   max, speed (0 for a structure), sight, done (finished),
//                   progress, queue (route points {x, y}), builds (a
//                   factory's queued names), making ({ kind, progress }),
//                   fire, move (standing orders), selfd, dx, dy (the way it
//                   faces) }; the engine's also carry `engine`, the
//                   snapshot record (engine_host.js: heading, pieces...).
//   shots           [from {x, y, i}, to {x, y}] pairs drawn this tick.
//   features        The engine's map features { x, y, type, name }, or [].
//   banks           Per army { m, e, mCap, eCap }; the engine's also mIncome,
//                   eIncome per second.
//   winner          null, or the winning team (0 the host's).
//   orders          The ops apply() takes beyond the script's.
//   owner(seat), team(army), point([x, y] 0..65535), visible(u, army),
//   dist(a, b), live(id), typeOf(name), site(type, at), blocked(site),
//   side(army), objective, goal, fallback: as battle.js gives them.
//   close()         Ends the simulation; the engine releases its match.

// The engine's state after each battle tick goes to the page in one answer
// per batch; a batch holds the ticks the page stepped since the last.
const ENGINE_GAME_TICKS_PER_BATTLE_TICK = 3;
// The random seed every machine starts a battle's engine match with.
const ENGINE_SEED = 73517;
// The orders only the engine takes.
const ENGINE_EXTRA_ORDERS = ["reclaim", "repair", "capture", "dgun"];

// Answers from the worker go to the simulation that asked; app.js passes
// every { engine } message here.
const engineSim = (() => {
  const waiting = new Map();
  let serial = 0;
  return {
    // Set once the engine module failed to load: later battles use the
    // script at once.
    disabled: false,
    ask(post, request, answer) {
      const id = ++serial;
      waiting.set(id, answer);
      post({ ...request, id });
    },
    receive(reply) {
      const answer = waiting.get(reply.id);
      waiting.delete(reply.id);
      answer?.(reply);
    },
  };
})();

// A hash of the script simulation's state, for checksum().
function scriptChecksum(sim) {
  let a = 0x811c9dc5,
    b = 0x01000193;
  const add = (v) => {
    v = Math.round(v * 16) | 0;
    a = Math.imul(a ^ v, 16777619) >>> 0;
    b = Math.imul(b ^ (v >>> 3) ^ a, 2246822519) >>> 0;
  };
  add(sim.tick);
  for (const u of sim.units) {
    add(u.id);
    add(u.i);
    add(u.x);
    add(u.y);
    add(u.hp);
    add(u.progress);
  }
  for (const bank of sim.banks) {
    add(bank.m);
    add(bank.e);
  }
  return b.toString(16).padStart(8, "0") + a.toString(16).padStart(8, "0");
}

// The script simulation with the interface's additions.
function scriptSimulation(p, c) {
  const sim = battleSimulation(p, c);
  const sums = new Map();
  const step = sim.step;
  return Object.assign(sim, {
    kind: "script",
    ready: Promise.resolve(true),
    orders: [],
    features: [],
    step() {
      step();
      sums.set(sim.tick, scriptChecksum(sim));
    },
    checksum: (tick) => sums.get(tick),
    get settled() {
      return sim.tick;
    },
    whenSettled: () => Promise.resolve(),
    close() {},
  });
}

function makeSimulation(p, c) {
  const catalog = p.scenario?.catalog;
  const usable =
    c.engine !== false &&
    !engineSim.disabled &&
    typeof worker !== "undefined" &&
    worker &&
    catalog?.sides?.length &&
    Object.keys(catalog.units || {}).length;
  return usable
    ? engineSimulation(p, c, (m) => worker.postMessage({ engine: m }))
    : scriptSimulation(p, c);
}

function engineSimulation(p, c, post) {
  // A campaign's mission chosen by campaign and index (campaign.js) starts
  // as the game's campaign start does, and its own conditions decide it;
  // the script's helpers then come from a skirmish on the same map, as the
  // script cannot play every mission.
  const chosen = c.mode === "campaign" && typeof c.campaign === "string";
  // The script simulation's helpers: types, map points, sites, the
  // objective and the settings' checks (a campaign map needs its units).
  const rules = battleSimulation(
    p,
    chosen ? { ...c, mode: "skirmish", solo: true, host: c.side } : c,
  );
  const { typeOf, point, dist, site } = rules;
  const campaign = c.mode === "campaign",
    duel = c.mode === "duel";
  const owner = chosen ? () => 0 : rules.owner,
    team = chosen ? (army) => (army === 2 ? 1 : 0) : rules.team;
  // The armies the battle has, as battle.js numbers them, and the engine's
  // player of each: the mission's player and computer, or one player an
  // army in a skirmish.
  const armies = duel ? [0, 1] : campaign || c.solo ? [0, 2] : [0, 1, 2];
  const armyOf = (player) => armies[player] ?? player;
  const sides = chosen
    ? [c.side, c.side, c.side === "CORE" ? "ARM" : "CORE"]
    : [c.host, c.guest, c.host === "CORE" ? "ARM" : "CORE"];
  const sideIndex = (army) => {
    const at = p.scenario.catalog.sides.findIndex(
      (s) => s.name.toUpperCase() === sides[army],
    );
    return at < 0 ? (sides[army] === "CORE" ? 1 : 0) : at;
  };
  const difficulty = { Easy: 0, Medium: 1, Hard: 2 }[c.difficulty] ?? 1;
  const flags = ENGINE_START_COMPUTER | ENGINE_START_AS_GAME;
  // A saved game (campaign.js keeps it) starts the match it holds.
  const setup = c.save
    ? { kind: "load", save: c.save, seed: ENGINE_SEED, flags }
    : chosen
      ? {
          kind: "campaign",
          campaign: c.campaign,
          mission: c.mission,
          side: sideIndex(0),
          difficulty,
          seed: ENGINE_SEED,
          flags,
        }
      : campaign
        ? {
            kind: "mission",
            campaign: "",
            mission: p.map,
            difficulty,
            seed: ENGINE_SEED,
            flags,
          }
        : {
            kind: "skirmish",
            map: p.map,
            // A person's army, or the computer's; allies share an alliance.
            seats: armies.map((army) => ({
              status: army === 2 ? 2 : 1,
              side: sideIndex(army),
              // Single player: the computer takes the second start.
              start: c.solo && army === 2 ? 1 : army,
              alliance: team(army),
            })),
            metal: c.resources,
            energy: c.resources,
            limit: c.limit,
            difficulty,
            seed: ENGINE_SEED,
            flags,
          };
  const seatPlayer = { host: 0, guest: campaign ? 0 : armies.indexOf(1) };
  const plan = {
    seatPlayer,
    team: armies.map((army) => team(army)),
    width: p.world.width,
    height: p.world.height,
  };

  let names = [],
    allowed = null,
    conditions = null,
    note = "",
    featureTypes = {},
    tick = 0,
    settled = 0,
    winner = null,
    surrendered = null,
    sending = false,
    closed = false,
    fault = "";
  const units = [],
    shots = [],
    features = [],
    byId = new Map(),
    sums = new Map(),
    settledWaits = [],
    batches = [];
  let pending = [];
  const banks = [0, 1, 2].map(() => ({
    m: 0,
    e: 0,
    mCap: 0,
    eCap: 0,
    mIncome: 0,
    eIncome: 0,
  }));

  // Reads a snapshot into the page's units, shots, stocks and features.
  function take(words) {
    const state = decodeEngineSnapshot(words);
    const seen = new Set();
    units.length = 0;
    for (const e of state.units) {
      const name = String(names[e.type] || "").toLowerCase();
      let u = byId.get(e.id);
      if (!u || u.name !== name) {
        const t = typeOf(name);
        u = { id: e.id, name, t, title: t.title, queue: [], builds: [] };
        byId.set(e.id, u);
      }
      seen.add(e.id);
      // The model faces down the map at the page's heading 0 and turns
      // clockwise; the engine's 0 faces up the map and turns the other way.
      const turn = 2 * Math.PI * (0.5 - e.heading);
      Object.assign(u, {
        i: armyOf(e.owner),
        x: e.x,
        y: e.y,
        hp: e.health,
        max: Math.max(1, e.maxHealth),
        speed: e.mobile ? Math.max(0.2, u.t.speed) : 0,
        sight: u.t.sight,
        done: !e.frame,
        progress: Math.max(0, Math.min(1, 1 - e.buildRemaining)),
        queue: e.route.map((r) => ({ op: "move", x: r.x, y: r.y })),
        builds: e.factory.flatMap((q) =>
          Array(Math.max(0, Math.min(99, q.count))).fill(
            String(names[q.type] || "").toLowerCase(),
          ),
        ),
        making: null,
        fire: e.fireState,
        move: e.moveState,
        // The script counts it in battle ticks.
        selfd: e.selfDestruct * 10,
        dx: -Math.sin(turn),
        dy: Math.cos(turn),
        engine: e,
      });
      units.push(u);
    }
    for (const id of byId.keys()) if (!seen.has(id)) byId.delete(id);
    for (const u of units)
      if (u.engine.builtBy) {
        const factory = byId.get(u.engine.builtBy);
        if (factory) factory.making = { kind: u.name, progress: u.progress };
      }
    shots.length = 0;
    for (const s of state.shots)
      shots.push([
        { x: s.x - s.vx * 3, y: s.y - s.vy * 3, i: armyOf(s.owner) },
        { x: s.x, y: s.y },
      ]);
    if (state.features) {
      features.length = 0;
      for (const f of state.features)
        features.push({ ...f, name: featureTypes[f.type] || "" });
    }
    for (const [player, army] of armies.entries()) {
      const r = state.players[player];
      Object.assign(banks[army], {
        m: r.metal,
        e: r.energy,
        mCap: r.metalStorage,
        eCap: r.energyStorage,
        mIncome: r.metalProduced,
        eIncome: r.energyProduced,
      });
    }
    // A mission's own conditions decide it; a skirmish is decided as the
    // script decides it, by commanders or by every unit.
    if (winner === null) {
      if (surrendered !== null) winner = 1 - surrendered;
      else if (campaign) {
        if (state.outcome === 1) winner = 0;
        else if (state.outcome === 2) winner = 1;
      } else
        for (const t of [0, 1])
          if (
            !units.some(
              (u) =>
                team(u.i) === t &&
                (c.victory === "annihilation" || u.t.commander),
            )
          )
            winner = 1 - t;
    }
  }
  function settle(to) {
    settled = to;
    for (let k = settledWaits.length - 1; k >= 0; k--)
      if (settledWaits[k][0] <= settled) settledWaits.splice(k, 1)[0][1]();
  }
  function failed(message) {
    fault = message;
    console.error("engine:", message);
    if (typeof el === "function" && el("error"))
      el("error").textContent = "Engine stopped: " + message;
  }
  // Sends the batches stepped since the last answer; one request at a time.
  function flush() {
    if (sending || closed || !batches.length || fault) return;
    sending = true;
    const sent = batches.splice(0);
    engineSim.ask(
      post,
      { op: "run", batches: sent, pieces: !!sim.wantPieces },
      (reply) => {
        sending = false;
        if (closed) return;
        if (reply.error) return failed(reply.error);
        for (const [t, digest] of reply.digests) sums.set(t, digest);
        if (chosen && reply.conditions) conditions = reply.conditions;
        take(reply.words);
        settle(sent.at(-1).tick);
        if (winner === null) flush();
      },
    );
  }

  const ready = new Promise(async (resolve) => {
    // A saved game's bytes, which this browser keeps (campaign.js).
    if (setup.kind === "load") {
      try {
        setup.bytes = await campaignSaves.bytes(setup.save);
      } catch (e) {
        failed("the saved game is not in this browser");
        return resolve(true);
      }
    }
    engineSim.ask(post, { op: "start", setup, plan }, (reply) => {
      if (reply.error) {
        console.warn("engine: " + reply.error + "; the script plays instead.");
        // A module that is not there stays away for this page.
        if (
          /engine\.(js|wasm)|importScripts|NetworkError|compile/i.test(
            reply.error,
          )
        )
          engineSim.disabled = true;
        return resolve(false);
      }
      names = reply.started.names;
      // A campaign's catalogue holds only the types its mission allows.
      if (chosen) allowed = new Set(names.slice(1).map((n) => n.toLowerCase()));
      conditions = reply.started.conditions;
      note = reply.started.note || "";
      featureTypes = reply.started.featureTypes;
      take(reply.words);
      sums.set(0, decodeEngineSnapshot(reply.words).digest);
      resolve(true);
    });
  });

  const sim = {
    kind: "engine",
    ready,
    units,
    shots,
    features,
    banks,
    orders: ENGINE_EXTRA_ORDERS,
    owner,
    team,
    point,
    dist,
    typeOf,
    site,
    side: rules.side,
    get objective() {
      return chosen && typeof campaignObjective === "function"
        ? campaignObjective(conditions)
        : rules.objective;
    },
    // The beacon a MoveUnitToRadius condition marks: [type, x, y, radius].
    get goal() {
      if (!chosen) return rules.goal;
      const move = conditions?.victory.find(
        (v) => v.key === "MoveUnitToRadius",
      );
      return move ? [move.type, move.x, move.z, move.radius] : null;
    },
    get conditions() {
      return conditions;
    },
    get note() {
      return note;
    },
    // Whether the match's catalogue has a unit type: a campaign mission's
    // holds only those its use-only file lists.
    buildable: (name) => !allowed || allowed.has(String(name).toLowerCase()),
    // Saves the match as it stands once the state settles, in the game's
    // save format: resolves { save (bytes), summary }.
    save(description = "", gameId = 0) {
      return new Promise((resolve, reject) => {
        const asked = () =>
          engineSim.ask(post, { op: "save", description, gameId }, (reply) =>
            reply.error ? reject(Error(reply.error)) : resolve(reply),
          );
        if (sending || batches.length)
          sim.whenSettled(tick).then(() => queueMicrotask(asked));
        else asked();
      });
    },
    fallback: false,
    wantPieces: false,
    visible: (u, i) =>
      !c.fog ||
      (u.i !== undefined && team(i) === team(u.i)) ||
      units.some((v) => team(v.i) === team(i) && dist(u, v) <= v.sight ** 2),
    live(id) {
      const u = byId.get(id);
      return u && u.hp > 0 ? u : null;
    },
    // The structures standing on a site, as the script tests it; the
    // engine tests the site again when the builder gets there.
    blocked: (s, except) =>
      units.some((v) => {
        if (v.speed || v === except) return false;
        const r = site(v.t, v);
        return (
          r.left < s.right &&
          s.left < r.right &&
          r.top < s.bottom &&
          s.top < r.bottom
        );
      }),
    apply(order) {
      if (winner !== null || fault) return;
      if (order[2] === "surrender") {
        surrendered = team(owner(order[1]));
        winner = 1 - surrendered;
        return;
      }
      pending.push(order);
    },
    step() {
      if (winner !== null || fault) return;
      tick++;
      batches.push({
        tick,
        orders: pending,
        ticks: ENGINE_GAME_TICKS_PER_BATTLE_TICK,
      });
      pending = [];
      queueMicrotask(flush);
    },
    checksum: (t) => sums.get(t),
    whenSettled: (t) =>
      t <= settled
        ? Promise.resolve()
        : new Promise((r) => settledWaits.push([t, r])),
    close() {
      closed = true;
      post({ op: "close", id: 0 });
    },
    get tick() {
      return tick;
    },
    get settled() {
      return settled;
    },
    get winner() {
      return winner;
    },
    get fault() {
      return fault;
    },
  };
  return sim;
}

if (typeof module !== "undefined")
  module.exports = {
    makeSimulation,
    engineSimulation,
    scriptSimulation,
    engineSim,
  };
