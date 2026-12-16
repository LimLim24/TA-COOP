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
//                   the engine could not start. The caller then tells the
//                   player why (failure) and, if they choose, makes a
//                   script simulation instead (makeSimulation(p, {...c,
//                   engine: false})).
//   failure         With the engine, once ready is false: { reason, missing },
//                   missing when the engine module is not there at all.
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
//   features        The engine's map features { x, y, type, name }, one
//                   a plot they cover (x, y the plot's centre), or [].
//   observe(fn)     The engine's only: fn(events) runs each time new state
//                   arrives, with what happened since the last: shots
//                   fired, shots gone (they burst where they were last),
//                   units gone (died) and the names of the shots' weapons.
//                   public/fx.js draws and sounds the battle from it.
//   banks           Per army { m, e, mCap, eCap }; the engine's also mIncome,
//                   eIncome, mUse and eUse per second.
//   winner          null, or the winning team (0 the host's); -1 a draw.
//   orders          The ops apply() takes beyond the script's.
//   owner(seat), team(army), point([x, y] 0..65535), visible(u, army),
//   dist(a, b), live(id), typeOf(name), site(type, at), blocked(site),
//   placeable(type, site) (the engine's own site test: true, false, or
//   undefined while the worker has not answered; the script has none),
//   side(army), objective, goal, fallback: as battle.js gives them.
//   close()         Ends the simulation; the engine releases its match.
//
// The engine's also give the in-game interface (hud.js): radar(u, army),
// whether a unit out of sight is a radar or sonar contact of the army;
// sight, the page's player's sight grid ({ width, height, rules, cells },
// engine_host.js) once a step gave it; colorOf(army), the colour frame the
// setup screen chose; and armies, the army of each engine player.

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
  Object.assign(sim, {
    kind: "script",
    ready: Promise.resolve(true),
    orders: [],
    features: [],
    step() {
      step();
      // lockstep.js's digest of the whole state when the page has it.
      sums.set(
        sim.tick,
        typeof stateChecksum === "function"
          ? stateChecksum(sim)
          : scriptChecksum(sim),
      );
    },
    checksum: (tick) => sums.get(tick),
    whenSettled: () => Promise.resolve(),
    close() {},
  });
  // A getter (Object.assign would copy its value once): the script's
  // state is always at its tick.
  Object.defineProperty(sim, "settled", { get: () => sim.tick });
  return sim;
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

// The players of a skirmish the setup screen (setup.js) set up, from its
// settings' skirmish block (battle.py checks it): the people first (the
// host, then the guest of a two-seat room), then the computer players, as
// armies 0, 1 and 2 on, each with its side, colour and team, and the rules
// the engine starts the match under (bridge.cpp oa_web_skirmish_rules).
function skirmishLineup(c) {
  const k = c.skirmish;
  const people = c.solo ? k.players.slice(0, 1) : k.players.slice(0, 2);
  const armies = [],
    sides = [],
    color = [],
    team = [];
  const seat = (army, [side, colour, alliance]) => {
    armies.push(army);
    sides[army] = side;
    color[army] = colour;
    team[army] = alliance;
  };
  people.forEach((player, at) => seat(at, player));
  k.ai.forEach((player, at) => seat(2 + at, player));
  return {
    armies,
    sides,
    color,
    team,
    metal: k.metal,
    energy: k.energy,
    rules: {
      commanderDeath: c.victory === "commander" ? 1 : 0,
      mapping: k.mapping,
      lineOfSight: k.los > 0 ? 1 : 0,
      losType: k.los === 2 ? 1 : 0,
    },
  };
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
  const owner = chosen ? () => 0 : rules.owner;
  // The armies the battle has, as battle.js numbers them, and the engine's
  // player of each: the mission's player and computer, or one player an
  // army in a skirmish. A skirmish from the setup screen (setup.js) seats
  // its computer players as armies 2 and on, on the teams it gives.
  const lineup = !campaign && c.skirmish ? skirmishLineup(c) : null;
  const armies = lineup
    ? lineup.armies
    : duel
      ? [0, 1]
      : campaign || c.solo
        ? [0, 2]
        : [0, 1, 2];
  const team = lineup
    ? (army) => lineup.team[army] ?? -1
    : chosen
      ? (army) => (army === 2 ? 1 : 0)
      : rules.team;
  const armyOf = (player) => armies[player] ?? player;
  const sides = lineup
    ? lineup.sides
    : chosen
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
            seats: armies.map((army, player) => ({
              status: army >= 2 ? 2 : 1,
              side: sideIndex(army),
              // Single player: the computer takes the second start; from
              // the setup screen each player takes the start of its place.
              start: lineup ? player : c.solo && army === 2 ? 1 : army,
              alliance: team(army),
            })),
            metal: lineup ? lineup.metal : c.resources,
            energy: lineup ? lineup.energy : c.resources,
            limit: c.limit,
            difficulty,
            seed: ENGINE_SEED,
            // Two people each see their own radar picture.
            flags:
              flags |
              (armies.filter((a) => a < 2).length > 1
                ? ENGINE_START_KEEP_CONTACTS
                : 0),
            rules: lineup?.rules,
          };
  const seatPlayer = { host: 0, guest: campaign ? 0 : armies.indexOf(1) };
  // The engine player whose view this page shows.
  const viewer =
    typeof seat === "string" ? (seatPlayer[seat] ?? -1) : armies.indexOf(0);
  const plan = {
    seatPlayer,
    // Send the same definitions once to each worker, never per frame.
    opponent:
      setup.kind === "skirmish" && c.mode === "skirmish" && c.skirmish?.adaptive
        ? {
            players: setup.seats.flatMap((s, i) => (s.status === 2 ? [i] : [])),
            styles: c.skirmish.styles,
            difficulty: c.difficulty,
            limit: c.limit,
            fog: c.fog,
            types: Object.fromEntries(
              Object.keys(p.scenario.catalog.units).map((name) => [
                name.toLowerCase(),
                typeOf(name),
              ]),
            ),
          }
        : null,
    team: armies.map((army) => team(army)),
    width: p.world.width,
    height: p.world.height,
  };

  let names = [],
    allowed = null,
    conditions = null,
    note = "",
    featureTypes = {},
    // The section name of each weapon reference a shot carried.
    weaponKeys = {},
    // Counts the features' changes.
    featureRevision = 0,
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
    batches = [],
    // Shots in flight by their identity (shotKey), and who watches.
    flying = new Map(),
    observers = [];
  // A shot's identity across snapshots: its weapon, where and when it was
  // fired.
  const shotKey = (s) => s.weapon + ":" + s.ox + ":" + s.oy + ":" + s.fired;
  let pending = [];
  const banks = Array.from({ length: Math.max(3, ...armies) + 1 }, () => ({
    m: 0,
    e: 0,
    mCap: 0,
    eCap: 0,
    mIncome: 0,
    eIncome: 0,
  }));

  // The engine's own answer for a build site (bridge.cpp
  // oa_web_site_clear: the yard map against the plots under it, and the
  // units and claimed plots the viewer sees), asked of the worker as the
  // ghost moves. Answers are kept until the state moves on a second.
  const siteAnswers = new Map(),
    siteAsked = new Map();
  let siteTick = 0;
  function placeable(t, s, onAnswer) {
    if (viewer < 0 || fault || closed || !t?.name) return false;
    if (settled - siteTick >= 10) {
      siteAnswers.clear();
      siteTick = settled;
    }
    const key = t.name + ":" + s.x + ":" + s.y;
    if (siteAnswers.has(key)) return siteAnswers.get(key);
    // Attach a click to the pending hover probe for this exact plot.
    if (siteAsked.has(key)) {
      if (onAnswer) siteAsked.get(key).push(onAnswer);
      return undefined;
    }
    const type = names.findIndex((n) => String(n).toLowerCase() === t.name);
    if (type <= 0) return false;
    if (!onAnswer && siteAsked.size >= 64) return undefined;
    const callbacks = onAnswer ? [onAnswer] : [];
    siteAsked.set(key, callbacks);
    engineSim.ask(
      post,
      { op: "site", player: viewer, type, x: s.x, z: s.y },
      (reply) => {
        siteAsked.delete(key);
        if (closed) return;
        const clear = !reply.error && !!reply.clear;
        siteAnswers.set(key, clear);
        for (const answer of callbacks) answer(clear);
        sim.siteChanged?.();
      },
    );
    return undefined;
  }

  // Reads a snapshot into the page's units, shots, stocks and features.
  function take(words) {
    const state = decodeEngineSnapshot(words);
    const seen = new Set();
    const events = { fired: [], gone: [], died: [], weapons: weaponKeys };
    units.length = 0;
    for (const e of state.units) {
      const name = String(names[e.type] || "").toLowerCase();
      let u = byId.get(e.id);
      // A slot that holds another unit now: the one before died.
      if (u && u.name !== name) events.died.push(u);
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
    for (const [id, u] of byId)
      if (!seen.has(id)) {
        byId.delete(id);
        events.died.push(u);
      }
    for (const u of units) {
      if (u.engine.builtBy) {
        const factory = byId.get(u.engine.builtBy);
        if (factory) factory.making = { kind: u.name, progress: u.progress };
      }
      // A mobile builder's frame: the unfinished unit its order names.
      const aim =
        u.speed && u.t.builder ? byId.get(u.engine.orderTarget) : null;
      u.building = aim && aim !== u && !aim.done ? aim.id : 0;
      // An extractor's metal, as the panel shows it.
      u.metalMake =
        u.t.metalMake + (u.done ? rules.extraction(u.t, u.x, u.y) : 0);
    }
    shots.length = 0;
    const flown = new Set();
    for (const s of state.shots) {
      shots.push([
        { x: s.x - s.vx * 3, y: s.y - s.vy * 3, i: armyOf(s.owner) },
        { x: s.x, y: s.y },
      ]);
      const key = shotKey(s);
      flown.add(key);
      const known = flying.get(key);
      // The same object while it flies, so what draws it follows it.
      const shot = known || {
        key,
        weapon: weaponKeys[s.weapon] || "",
        i: armyOf(s.owner),
        from: { x: s.ox, y: s.oy },
        to: { x: s.tx, y: s.ty },
      };
      Object.assign(shot, {
        x: s.x,
        y: s.y,
        height: s.height,
        vx: s.vx,
        vy: s.vy,
        seen: performance.now(),
      });
      flying.set(key, shot);
      if (!known) events.fired.push(shot);
    }
    for (const [key, shot] of flying)
      if (!flown.has(key)) {
        flying.delete(key);
        events.gone.push(shot);
      }
    if (state.features) {
      featureRevision++;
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
        mUse: r.metalUsed,
        eUse: r.energyUsed,
      });
    }
    // A mission's own conditions decide it; a skirmish is decided as the
    // script decides it, by commanders or by every unit.
    if (winner === null) {
      if (!campaign) winner = skirmishWinner();
      else if (surrendered !== null) winner = 1 - surrendered;
      else if (state.outcome === 1) winner = 0;
      else if (state.outcome === 2) winner = 1;
    }
    for (const fn of observers) fn(events);
  }
  // A skirmish or duel ends when one team alone is left: the
  // teams that still have a commander, or any unit when commanders do not
  // end the game.
  function skirmishWinner() {
    const alive = new Set();
    for (const u of units)
      if (c.victory === "annihilation" || u.t.commander) alive.add(team(u.i));
    // A concession ends the battle for every team, as the room's does.
    if (surrendered !== null)
      return [...alive].find((t) => t !== surrendered) ?? -1;
    // No team left (the last commanders died together, one's blast taking
    // the other): a draw, -1, rather than a battle that never ends.
    if (!alive.size) return -1;
    return alive.size === 1 ? [...alive][0] : null;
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
      {
        op: "run",
        batches: sent,
        pieces: !!sim.wantPieces,
        sight: viewer >= 0 ? viewer : undefined,
      },
      (reply) => {
        sending = false;
        if (closed) return;
        if (reply.error) return failed(reply.error);
        if (reply.sight) sim.sight = reply.sight;
        for (const [t, digest] of reply.digests) sums.set(t, digest);
        Object.assign(weaponKeys, reply.weapons);
        if (chosen && reply.conditions) conditions = reply.conditions;
        take(reply.words);
        settle(sent.at(-1).tick);
        if (winner === null) flush();
      },
    );
  }

  // Why the engine did not start: { reason, missing }, missing when the
  // module itself is not there rather than the match refused.
  let failure = null;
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
        console.warn("engine: " + reply.error);
        // A module that is not there stays away for this page.
        const missing =
          /engine\.(js|wasm)|importScripts|NetworkError|compile/i.test(
            reply.error,
          );
        if (missing) engineSim.disabled = true;
        // The caller tells the player why (app.js engineRefused).
        failure = { reason: reply.error, missing };
        return resolve(false);
      }
      names = reply.started.names;
      // A campaign's catalogue holds only the types its mission allows.
      allowed = new Set(
        names
          .slice(1)
          .filter(Boolean)
          .map((n) => n.toLowerCase()),
      );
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
    get failure() {
      return failure;
    },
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
    // Whether the engine takes a building of type t on site s (site()):
    // true or false once the worker answered, undefined until then. The
    // ghost and the placing click use it with blocked().
    placeable,
    // Called when an answer of placeable() arrives.
    siteChanged: null,
    side: rules.side,
    extraction: rules.extraction,
    observe: (fn) => observers.push(fn),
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
    // The engine's own answer where it gives one: the players shown the
    // unit (Match::unit_shown); else the sight distances, as the script.
    visible: (u, i) =>
      !c.fog ||
      (u.i !== undefined && team(i) === team(u.i)) ||
      (u.engine?.shownTo !== undefined
        ? !!(u.engine.shownTo & (1 << armies.indexOf(i)))
        : units.some(
            (v) => team(v.i) === team(i) && dist(u, v) <= v.sight ** 2,
          )),
    // A unit out of sight that the army's radar or sonar holds.
    radar: (u, i) => !!(u.engine?.contactOf & (1 << armies.indexOf(i))),
    // The viewer's sight grid (engine_host.js sight), once a step gave it.
    sight: null,
    // The colour frame an army's units are drawn in, when the setup
    // screen chose one.
    colorOf: (army) => lineup?.color[army],
    armies,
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
        winner = lineup ? skirmishWinner() : 1 - surrendered;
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
    get featureRevision() {
      return featureRevision;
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
    skirmishLineup,
  };
