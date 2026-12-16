// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The engine's simulation module (tools/coop/web/engine/bridge.cpp, built
// as engine.js and engine.wasm) seen from JavaScript: its C interface
// wrapped, and the snapshot it writes each frame read into plain objects.
// The page's reader worker runs the module over the archives it already
// keeps in the origin-private file system (engineWorker below); the page
// reads the snapshots (engine_sim.js); Node runs it over a game folder for
// the checks (engine/check_bridge.cjs). Nothing here touches the page.

// The orders bridge.cpp's oa_web_order takes, by name.
const ENGINE_ORDERS = {
  move: 1,
  stop: 2,
  patrol: 3,
  attack: 4,
  attackground: 5,
  guard: 6,
  build: 7,
  factoryadd: 8,
  factoryremove: 9,
  firestate: 10,
  movestate: 11,
  selfd: 12,
  reclaim: 13,
  reclaimfeature: 14,
  repair: 15,
  dgun: 16,
  capture: 17,
  activate: 18,
  repairpatrol: 19,
};
// Bits of the start flags: seat the built-in computer player; start as
// the game does (sight grids rebuilt once the units stand, the players'
// pass before the first tick).
const ENGINE_START_COMPUTER = 1;
const ENGINE_START_AS_GAME = 2;
// Keep each other person's radar picture too, for the unit records'
// contact word (bridge.cpp start_keep_contacts).
const ENGINE_START_KEEP_CONTACTS = 4;
// Bits of what a snapshot carries beyond units, shots and players.
const ENGINE_WANT_FEATURES = 1;
const ENGINE_WANT_PIECES = 2;
// Game ticks a second.
const ENGINE_TICKS_PER_SECOND = 30;

// Reads a snapshot's words (oa_web_snapshot in bridge.cpp) into objects.
// Positions are map pixels; a heading is a fraction of a turn, 0 facing
// down the map.
function decodeEngineSnapshot(words) {
  const floats = new Float32Array(words.buffer, words.byteOffset, words.length);
  const HEADER = 12,
    PLAYER = 10,
    SHOT = 12,
    FEATURE = 3;
  const UNIT = words[10],
    PIECE = words[11];
  const state = {
    tick: words[1],
    outcome: words[2],
    digest:
      (words[8] >>> 0).toString(16).padStart(8, "0") +
      (words[9] >>> 0).toString(16).padStart(8, "0"),
    players: [],
    units: [],
    shots: [],
    features: null,
  };
  let at = HEADER;
  for (let p = 0; p < words[6]; p++, at += PLAYER)
    state.players.push({
      present: !!words[at],
      status: words[at + 1],
      metal: floats[at + 2],
      energy: floats[at + 3],
      metalStorage: floats[at + 4],
      energyStorage: floats[at + 5],
      metalProduced: floats[at + 6],
      energyProduced: floats[at + 7],
      metalUsed: floats[at + 8],
      energyUsed: floats[at + 9],
    });
  const piecesAt =
    at +
    words[3] * UNIT +
    words[4] * SHOT +
    (words[5] ? words[5] * FEATURE : 0);
  for (let n = 0; n < words[3]; n++, at += UNIT) {
    const route = [];
    for (let k = 0; k < words[at + 17]; k++)
      route.push({ x: words[at + 18 + k * 2], y: words[at + 19 + k * 2] });
    const factory = [];
    for (let k = 0; k < words[at + 25]; k++)
      factory.push({
        type: words[at + 26 + k * 2],
        count: words[at + 27 + k * 2],
      });
    const pieces = [];
    for (let k = 0; k < words[at + 35]; k++) {
      const q = piecesAt + (words[at + 34] + k) * PIECE;
      pieces.push({
        translation: [
          words[q] / 65536,
          words[q + 1] / 65536,
          words[q + 2] / 65536,
        ],
        // Rotations about the model's axes, as fractions of a turn.
        rotation: [
          words[q + 3] / 65536,
          words[q + 4] / 65536,
          words[q + 5] / 65536,
        ],
        flags: words[q + 6],
        object: words[q + 7],
      });
    }
    state.units.push({
      id: words[at],
      type: words[at + 1],
      owner: words[at + 2],
      x: words[at + 3] / 65536,
      height: words[at + 4] / 65536,
      y: words[at + 5] / 65536,
      heading: (words[at + 6] & 0xffff) / 65536,
      health: words[at + 7],
      maxHealth: words[at + 8],
      buildRemaining: floats[at + 9],
      frame: !!(words[at + 10] & 1),
      mobile: !!(words[at + 10] & 2),
      fireState: words[at + 11],
      moveState: words[at + 12],
      builtBy: words[at + 13],
      selfDestruct: words[at + 14],
      order: words[at + 15],
      orderTarget: words[at + 16],
      orderParameter: words[at + 36],
      // A bit for each player shown the unit, and for each whose radar or
      // sonar holds it (bridge.cpp unit_shown_word, unit_contact_word).
      shownTo: words[at + 38],
      contactOf: words[at + 39],
      // The model's root turn, 65536 a turn: bank, heading and pitch
      // (bridge.cpp unit_bank_word, unit_pitch_word).
      root: [words[at + 40], words[at + 6], words[at + 41]],
      // The pieces' words as the snapshot holds them, for units.js.
      poseWords: words.subarray(
        piecesAt + words[at + 34] * PIECE,
        piecesAt + (words[at + 34] + words[at + 35]) * PIECE,
      ),
      route,
      factory,
      pieces,
    });
  }
  for (let n = 0; n < words[4]; n++, at += SHOT)
    state.shots.push({
      x: words[at],
      height: words[at + 1],
      y: words[at + 2],
      vx: words[at + 3] / 65536,
      vy: words[at + 4] / 65536,
      owner: words[at + 5],
      tx: words[at + 6],
      ty: words[at + 7],
      // The shot's weapon (a reference the worker names, see weaponKey),
      // where it was fired and when: together they tell one shot from
      // another across snapshots.
      weapon: words[at + 8],
      ox: words[at + 9],
      oy: words[at + 10],
      fired: words[at + 11],
    });
  if (words[5]) {
    state.features = [];
    for (let n = 0; n < words[5]; n++, at += FEATURE)
      state.features.push({
        x: words[at] * 16 + 8,
        y: words[at + 1] * 16 + 8,
        type: words[at + 2],
      });
  }
  return state;
}

// The module's interface. `module` is a resolved module from the factory.
function engineInterface(module) {
  const call = (name, ret, args) => module.cwrap(name, ret, args);
  const api = {
    open: call("oa_web_open", "number", ["string"]),
    startScene: call("oa_web_start_scene", "number", []),
    startAnimationScene: call("oa_web_start_animation_scene", "number", [
      "number",
    ]),
    sceneSpawn: call("oa_web_scene_spawn", "number", [
      "number",
      "number",
      "number",
      "number",
    ]),
    startMission: call("oa_web_start_mission", "number", [
      "string",
      "string",
      "number",
      "number",
      "number",
    ]),
    startSkirmish: call("oa_web_start_skirmish", "number", [
      "string",
      "number",
      "number",
      "number",
      "number",
      "number",
      "number",
      "number",
      "number",
    ]),
    startCampaign: call("oa_web_start_campaign", "number", [
      "string",
      "number",
      "number",
      "number",
      "number",
      "number",
    ]),
    campaigns: call("oa_web_campaigns", "string", []),
    missionInfo: call("oa_web_mission_info", "string", [
      "string",
      "number",
      "number",
    ]),
    conditions: call("oa_web_conditions", "string", []),
    read: call("oa_web_read", "number", ["string"]),
    readData: call("oa_web_read_data", "number", []),
    save: call("oa_web_save", "number", ["string", "number"]),
    saveData: call("oa_web_save_data", "number", []),
    stateImage: call("oa_web_state_image", "number", []),
    stateImageData: call("oa_web_state_image_data", "number", []),
    saveSummary: call("oa_web_save_summary", "string", ["number", "number"]),
    load: call("oa_web_load", "number", [
      "number",
      "number",
      "number",
      "number",
    ]),
    error: call("oa_web_error", "string", []),
    order: call("oa_web_order", "number", [
      "number",
      "number",
      "number",
      "number",
      "number",
      "number",
      "number",
      "number",
    ]),
    step: call("oa_web_step", "number", ["number"]),
    high: call("oa_web_digest_high", "number", []),
    low: call("oa_web_digest_low", "number", []),
    typeCount: call("oa_web_type_count", "number", []),
    typeName: call("oa_web_type_name", "string", ["number"]),
    featureName: call("oa_web_feature_name", "string", ["number"]),
    weaponKey: call("oa_web_weapon_key", "string", ["number"]),
    siteClear: call("oa_web_site_clear", "number", [
      "number",
      "number",
      "number",
      "number",
    ]),
    mapWidth: call("oa_web_map_width", "number", []),
    mapHeight: call("oa_web_map_height", "number", []),
    snapshot: call("oa_web_snapshot", "number", ["number"]),
    snapshotWords: call("oa_web_snapshot_words", "number", []),
    close: call("oa_web_close", null, []),
    skirmishRules: call("oa_web_skirmish_rules", null, [
      "number",
      "number",
      "number",
      "number",
    ]),
    visibility: call("oa_web_visibility", "number", []),
    sight: call("oa_web_sight", "number", ["number"]),
    sightWidth: call("oa_web_sight_width", "number", []),
    sightHeight: call("oa_web_sight_height", "number", []),
  };
  const check = (status) => {
    if (status !== 0) throw Error(api.error() || "The engine refused.");
  };
  return {
    module,
    // The last failure's sentence, or a note a load left.
    lastError: () => api.error(),
    // The folder the archives are in, as the module's file system sees it.
    open: (folder) => api.open(folder),
    startScene: () => check(api.startScene()),
    // The scene with walkers whose script animates them (bridge.cpp).
    startAnimationScene: (walkers = 2) =>
      check(api.startAnimationScene(walkers)),
    sceneSpawn: (player, type, x, z) => api.sceneSpawn(player, type, x, z),
    startMission: ({ campaign, mission = "", difficulty = 1, seed, flags }) =>
      check(api.startMission(campaign, mission, difficulty, seed >>> 0, flags)),
    // A campaign's mission by its index, started as the game's campaign
    // start does (engine/campaign.cpp); side 0 ARM, 1 CORE.
    startCampaign: ({ campaign, mission, side, difficulty = 1, seed, flags }) =>
      check(
        api.startCampaign(
          campaign,
          mission,
          side,
          difficulty,
          seed >>> 0,
          flags,
        ),
      ),
    // The campaigns and their missions (oa_web_campaigns).
    campaigns: () => JSON.parse(api.campaigns() || "[]"),
    // A mission's briefing and start, or null when it does not load.
    missionInfo(campaign, mission, difficulty = 1) {
      const text = api.missionInfo(campaign, mission, difficulty);
      return text ? JSON.parse(text) : null;
    },
    // The running mission's victory and defeat conditions.
    conditions: () => JSON.parse(api.conditions()),
    // A file of the archives by its path inside them, or null.
    read(path) {
      const size = api.read(path);
      if (size < 0) return null;
      const at = api.readData();
      return module.HEAPU8.slice(at, at + size);
    },
    // The running match saved in the game's save format, as bytes.
    save(description = "", gameId = 0) {
      const size = api.save(description, gameId | 0);
      if (size < 0) throw Error(api.error() || "The game could not be saved.");
      const at = api.saveData();
      return module.HEAPU8.slice(at, at + size);
    },
    // The running match's state image (engine/state_image.cjs compares two),
    // as bytes; for checks, never for the page.
    stateImage() {
      const size = api.stateImage();
      if (size < 0) throw Error(api.error() || "The match has no state image.");
      const at = api.stateImageData();
      return module.HEAPU8.slice(at, at + size);
    },
    // Runs `use` with bytes copied into the module's memory.
    withBytes(bytes, use) {
      const at = module._malloc(Math.max(1, bytes.length));
      try {
        module.HEAPU8.set(bytes, at);
        return use(at, bytes.length);
      } finally {
        module._free(at);
      }
    },
    // A save's Summary, or null when the bytes are not a save.
    saveSummary(bytes) {
      const text = this.withBytes(bytes, (at, size) =>
        api.saveSummary(at, size),
      );
      return text ? JSON.parse(text) : null;
    },
    // Starts the match a save holds (engine/saves.cpp).
    load({ bytes, seed, flags }) {
      this.withBytes(bytes, (at, size) =>
        check(api.load(at, size, seed >>> 0, flags)),
      );
    },
    // seats: per player from 0, { status, side, start, alliance }; status
    // 0 leaves the player out, 1 a person, 2 the computer.
    startSkirmish({
      map,
      seats,
      metal,
      energy,
      limit,
      difficulty,
      seed,
      flags,
    }) {
      const words = seats.flatMap((s) => [
        s.status | 0,
        s.side | 0,
        s.start | 0,
        s.alliance | 0,
      ]);
      const at = module._malloc(words.length * 4);
      try {
        module.HEAP32.set(words, at >> 2);
        check(
          api.startSkirmish(
            map,
            at,
            seats.length,
            metal,
            energy,
            limit,
            difficulty,
            seed >>> 0,
            flags,
          ),
        );
      } finally {
        module._free(at);
      }
    },
    // One unit's order (ENGINE_ORDERS); 1 when it was given.
    order: (player, op, unit, target, x, z, parameter, queue) =>
      api.order(
        player,
        op,
        unit,
        target,
        Math.round(x),
        Math.round(z),
        parameter,
        queue ? 1 : 0,
      ),
    step(ticks) {
      if (api.step(ticks) !== 0) throw Error(api.error());
    },
    digest: () =>
      (api.high() >>> 0).toString(16).padStart(8, "0") +
      (api.low() >>> 0).toString(16).padStart(8, "0"),
    typeNames() {
      const names = [];
      for (let t = 0, n = api.typeCount(); t < n; t++)
        names.push(api.typeName(t));
      return names;
    },
    featureName: (feature) => api.featureName(feature),
    // A shot's weapon, as its weapon file's section names it.
    weaponKey: (weapon) => api.weaponKey(weapon),
    siteClear: (player, type, x, z) => !!api.siteClear(player, type, x, z),
    mapSize: () => ({ width: api.mapWidth(), height: api.mapHeight() }),
    // The snapshot's words, copied out of the module's memory.
    snapshotWords(flags = 0) {
      const at = api.snapshot(flags);
      if (!at) return null;
      return module.HEAP32.slice(at >> 2, (at >> 2) + api.snapshotWords());
    },
    snapshot(flags = 0) {
      const words = this.snapshotWords(flags);
      return words && decodeEngineSnapshot(words);
    },
    close: () => api.close(),
    // The rules the next skirmish plays under: { commanderDeath, mapping,
    // lineOfSight, losType }, each 0 or 1 (bridge.cpp oa_web_skirmish_rules).
    skirmishRules: (r) =>
      api.skirmishRules(
        r.commanderDeath | 0,
        r.mapping | 0,
        r.lineOfSight | 0,
        r.losType | 0,
      ),
    // One player's sight grid, a byte a cell (1 in sight, 2 mapped), with
    // the match's visibility rules; null without a match.
    sight(player) {
      const at = api.sight(player);
      const width = api.sightWidth(),
        height = api.sightHeight();
      if (!at || !width || !height) return null;
      return {
        width,
        height,
        rules: api.visibility(),
        cells: module.HEAPU8.slice(at, at + width * height),
      };
    },
  };
}

// Puts the archives in the module's file system under /game, each read on
// demand through `read(bytes, at)`, which fills a Uint8Array from that
// offset; the page's reader worker passes its open origin-private files.
// The archives keep their own names, so the engine mounts them in its own
// order.
function mountEngineArchives(module, archives) {
  const { FS, WORKERFS } = module;
  // WORKERFS reads a slice of each file's contents through its reader;
  // these contents slice the open files themselves.
  WORKERFS.reader = { readAsArrayBuffer: (chunk) => chunk.buffer };
  const blobs = archives.map(({ name, size, read }) => ({
    name,
    data: {
      size,
      slice(start, end) {
        const bytes = new Uint8Array(
          Math.max(0, Math.min(size, end) - Math.max(0, start)),
        );
        if (bytes.length) read(bytes, start);
        return { size: bytes.length, buffer: bytes.buffer };
      },
    },
  }));
  try {
    FS.unmount("/game");
  } catch {}
  try {
    FS.mkdir("/game");
  } catch {}
  FS.mount(WORKERFS, { blobs }, "/game");
  return "/game";
}

// Squared map pixels of group spread a unit, within which a move or patrol
// keeps a unit's place in its group (group_spread_per_unit of
// src/sim/gameplay-input), as public/battle.js keeps it.
const ENGINE_GROUP_SPREAD = 3000;
// Most units one order names.
const ENGINE_ORDER_UNITS = 200;

// Turns one of the page's orders into the engine's, against the match as it
// stands at the order's tick, so that every machine playing the same orders
// gives the same ones. `order` is the room's [tick, seat, op, ids, point,
// kind, queue, target] (battle.py); `state` a decoded snapshot; `plan`
// holds what the page decided at the start: seats' players (`seatPlayer`),
// players' teams (`team`), the map's size in pixels (`width`, `height`)
// and the type index of each lower-case unit name (`types`).
function engineOrdersFor(order, state, plan) {
  const [, seat, op, ids, xy, kind, queue = false, aimed = 0] = order;
  const player = plan.seatPlayer[seat];
  if (player === undefined) return [];
  const O = ENGINE_ORDERS;
  const x = Math.round((xy[0] * plan.width) / 65535),
    y = Math.round((xy[1] * plan.height) / 65535);
  const wanted = new Set(ids);
  const group = state.units
    .filter((u) => u.owner === player && wanted.has(u.id) && !u.frame)
    .slice(0, ENGINE_ORDER_UNITS);
  const target = aimed ? state.units.find((u) => u.id === aimed) : null;
  const enemy = target && plan.team[target.owner] !== plan.team[player];
  const type = plan.types[String(kind || "").toLowerCase()] || 0;
  const movers = group.filter((u) => u.mobile);
  const cx = movers.length
      ? Math.trunc(movers.reduce((s, u) => s + u.x, 0) / movers.length)
      : 0,
    cy = movers.length
      ? Math.trunc(movers.reduce((s, u) => s + u.y, 0) / movers.length)
      : 0;
  // A move or patrol keeps a unit's place in its group when the unit is
  // near the group's centre (group_order_point of src/sim/gameplay-input).
  const place = (u) =>
    !u.mobile ||
    (u.x - cx) ** 2 + (u.y - cy) ** 2 > movers.length * ENGINE_GROUP_SPREAD
      ? [x, y]
      : [
          Math.max(0, Math.min(plan.width, x + u.x - cx)),
          Math.max(0, Math.min(plan.height, y + u.y - cy)),
        ];
  const out = [];
  const give = (u, code, aim, at, parameter = 0) =>
    out.push([player, code, u.id, aim, at[0], at[1], parameter, queue]);
  for (const u of group) {
    switch (op) {
      case "stop":
        give(u, O.stop, 0, [0, 0]);
        break;
      case "firestate":
      case "movestate":
        give(
          u,
          op === "firestate" ? O.firestate : O.movestate,
          0,
          [0, 0],
          Math.max(0, Math.min(2, Math.trunc(+kind) || 0)),
        );
        break;
      case "selfd":
        give(u, O.selfd, 0, [0, 0]);
        break;
      case "build":
      case "unbuild":
        if (!type) break;
        // A factory's button: one, five with the queue key. One mobile
        // builder takes a placed structure, as the menu is one unit's.
        if (!u.mobile)
          give(
            u,
            op === "build" ? O.factoryadd : O.factoryremove,
            0,
            [0, 0],
            type,
          );
        else if (op === "build" && !out.length)
          give(u, O.build, 0, [x, y], type);
        break;
      case "attack":
        if (target && enemy) give(u, O.attack, target.id, [x, y]);
        else give(u, O.attackground, 0, [x, y]);
        break;
      case "guard":
        if (target && !enemy && target.id !== u.id)
          give(u, O.guard, target.id, [x, y]);
        break;
      case "move":
        give(u, O.move, 0, place(u));
        break;
      case "patrol":
        give(u, O.patrol, 0, place(u));
        break;
      case "reclaim":
        if (target && target.id !== u.id) give(u, O.reclaim, target.id, [x, y]);
        else give(u, O.reclaimfeature, 0, [x, y]);
        break;
      case "repair":
        if (target && !enemy && target.id !== u.id)
          give(u, O.repair, target.id, [x, y]);
        break;
      case "capture":
        if (target && enemy) give(u, O.capture, target.id, [x, y]);
        break;
      case "dgun":
        give(u, O.dgun, target && enemy ? target.id : 0, [x, y]);
        break;
    }
  }
  return out;
}

// Use the same order API as the players. The native AI still manages
// expansion, construction, repairs and its normal production queues.
function engineOpponent(plan, names, host) {
  const { players, difficulty, limit, fog, types } = plan.opponent;
  const controller = adaptiveOpponent(
    plan.width,
    plan.height,
    difficulty,
    limit,
  );
  const typeOf = (name) => types[String(name).toLowerCase()];
  const defs = names.map(typeOf);
  const wreckTypes = new Map();
  function isWreck(f) {
    if (!wreckTypes.has(f.type))
      wreckTypes.set(
        f.type,
        /(_dead\d*|_heap|_wreck)$/i.test(host.featureName(f.type)),
      );
    return wreckTypes.get(f.type);
  }
  return (tick, current) => {
    if (!controller.due(tick) || !players.length) return;
    const hard = difficulty === "Hard";
    const state = current || host.snapshot(0);
    let wrecks;
    const units = [];
    for (const u of state.units) {
      const t = defs[u.type];
      if (!t?.known || u.health <= 0) continue;
      units.push({
        id: u.id,
        owner: u.owner,
        x: u.x,
        y: u.y,
        t,
        hp: u.health,
        max: u.maxHealth,
        done: !u.frame,
        busy: !!u.factory.length,
        idle: !u.order && !u.factory.length,
        shown: u.shownTo,
      });
    }
    for (const [index, player] of players.entries()) {
      const own = units.filter((u) => u.owner === player);
      if (!own.length) continue;
      const allies = hard
        ? players.filter((p) => plan.team[p] === plan.team[player])
        : [player];
      const mask = allies.reduce((bits, p) => bits | (1 << p), 0);
      const seen = units.filter(
        (u) =>
          plan.team[u.owner] !== undefined &&
          plan.team[u.owner] !== plan.team[player] &&
          (!fog || u.shown & mask),
      );
      // Read features only on salvage ticks with available construction units.
      // Never use the page's camera or another player's mapped terrain.
      let salvage = [];
      if (
        hard &&
        tick % 50 === 1 &&
        own.some(
          (u) => u.done && u.idle && u.t.builder && u.t.speed && !u.t.commander,
        )
      ) {
        const grid = fog ? host.sight(player) : null;
        wrecks ??= (
          state.features ||
          host.snapshot(ENGINE_WANT_FEATURES).features ||
          []
        ).filter(isWreck);
        salvage = wrecks.filter(
          (f) =>
            !fog ||
            (grid &&
              grid.cells[
                Math.floor(f.y / 32) * grid.width + Math.floor(f.x / 32)
              ] & 1),
        );
      }
      controller.decide(
        tick,
        player,
        own,
        seen,
        state.players[player],
        typeOf,
        (u, op, to) => {
          const type = op === "factoryadd" ? plan.types[to.name] : 0;
          if (op === "factoryadd" && !type) return;
          host.order(
            player,
            ENGINE_ORDERS[op],
            u.id,
            op === "attack" ? to.id : 0,
            to.x ?? 0,
            to.y ?? 0,
            type,
            false,
          );
        },
        {
          style: plan.opponent.styles?.[index],
          joint: allies.length > 1,
          salvage,
        },
      );
    }
  };
}

// The worker's side of the page's engine: makes a module for each match
// over the reader's archives, plays the batches the page sends and answers
// with the state after each. `archives()` gives the open archives;
// `get(path)` fetches a file of the room with its headers; `reply` posts.
function engineWorker(archives, get, reply) {
  let compiled = null,
    host = null,
    think = null,
    library = null,
    plan = null,
    lastFeatures = "",
    named = new Set();
  // A module of its own for the campaign screens: it lists the campaigns,
  // reads briefings and narration and the summaries of saves while no match
  // runs, and stays open between them.
  async function catalogue() {
    if (!library) {
      library = await load();
      library.open(mountEngineArchives(library.module, archives()));
    }
    return library;
  }
  async function load() {
    if (typeof OaWebEngine === "undefined") importScripts("/engine.js");
    compiled ??= await WebAssembly.compileStreaming(get("/engine.wasm"));
    const module = await OaWebEngine({
      // The module awaits what this returns: its exports, which `done`
      // gives once it has taken the instance.
      instantiateWasm: (imports, done) =>
        WebAssembly.instantiate(compiled, imports).then((instance) =>
          done(instance, compiled),
        ),
      print: () => {},
      printErr: (line) => console.debug("engine:", line),
    });
    return engineInterface(module);
  }
  const state = (flags) => host.snapshotWords(flags);
  return async function handle(request) {
    const { id } = request;
    try {
      if (request.op === "start") {
        host?.close();
        host = null;
        const engine = await load();
        const setup = request.setup;
        if (setup.kind !== "scene" && setup.kind !== "animation")
          engine.open(mountEngineArchives(engine.module, archives()));
        if (setup.kind === "mission") engine.startMission(setup);
        else if (setup.kind === "campaign") engine.startCampaign(setup);
        else if (setup.kind === "load") engine.load(setup);
        else if (setup.kind === "skirmish") {
          if (setup.rules) engine.skirmishRules(setup.rules);
          engine.startSkirmish(setup);
        } else if (setup.kind === "animation")
          engine.startAnimationScene(setup.walkers);
        else engine.startScene();
        host = engine;
        const names = engine.typeNames();
        plan = {
          ...request.plan,
          types: {},
          // A campaign's mission reports its conditions after each batch.
          conditions: setup.kind === "campaign" || setup.kind === "load",
        };
        names.forEach((name, type) => {
          if (type) plan.types[name.toLowerCase()] ??= type;
        });
        think = plan.opponent ? engineOpponent(plan, names, host) : null;
        const words = state(ENGINE_WANT_FEATURES);
        const features = decodeEngineSnapshot(words).features || [];
        const featureTypes = {};
        for (const f of features)
          featureTypes[f.type] ??= engine.featureName(f.type);
        lastFeatures = "";
        named = new Set();
        reply(
          {
            id,
            started: {
              names,
              featureTypes,
              map: engine.mapSize(),
              conditions: engine.conditions(),
              // What a load could not restore, or nothing.
              note: setup.kind === "load" ? engine.lastError() : "",
            },
            words,
          },
          [words.buffer],
        );
      } else if (request.op === "run") {
        if (!host) throw Error("No engine match is running.");
        const digests = [];
        for (const batch of request.batches) {
          // The page's orders, read against the match as it stands now.
          const now = batch.orders.length ? host.snapshot(0) : null;
          if (now) {
            for (const order of batch.orders)
              for (const o of engineOrdersFor(order, now, plan))
                host.order(...o);
          }
          think?.(batch.tick, now);
          host.step(batch.ticks);
          digests.push([batch.tick, host.digest()]);
        }
        // The features only when they changed: wrecks come and go, trees
        // burn. Their records end the words when no pieces are asked for.
        const pieces = request.pieces ? ENGINE_WANT_PIECES : 0;
        let words = state(ENGINE_WANT_FEATURES);
        let key = words[5] >>> 0;
        for (let k = words.length - words[5] * 3; k < words.length; k++)
          key = Math.imul(key ^ words[k], 16777619) >>> 0;
        const changed = key !== lastFeatures;
        lastFeatures = key;
        if (!changed || pieces)
          words = state((changed ? ENGINE_WANT_FEATURES : 0) | pieces);
        // The names of weapons whose shots appear for the first time.
        const weapons = {};
        for (const s of decodeEngineSnapshot(words).shots)
          if (!named.has(s.weapon)) {
            named.add(s.weapon);
            weapons[s.weapon] = host.weaponKey(s.weapon).toLowerCase();
          }
        // The page's player's view of the sight grid, when it asks.
        const sight =
          request.sight !== undefined ? host.sight(request.sight) : null;
        reply(
          {
            id,
            words,
            digests,
            weapons,
            sight,
            conditions: plan.conditions ? host.conditions() : undefined,
          },
          [words.buffer, ...(sight ? [sight.cells.buffer] : [])],
        );
      } else if (request.op === "save") {
        if (!host) throw Error("No engine match is running.");
        const bytes = host.save(request.description, request.gameId);
        const summary = host.saveSummary(bytes);
        // The digest of the match saved, which the loaded match starts at.
        reply({ id, save: bytes, summary, digest: host.digest() }, [
          bytes.buffer,
        ]);
      } else if (request.op === "site") {
        // The build ghost: whether the engine takes the site now.
        reply({
          id,
          clear: host
            ? host.siteClear(request.player, request.type, request.x, request.z)
            : false,
        });
      } else if (request.op === "conditions") {
        reply({ id, conditions: host ? host.conditions() : null });
      } else if (request.op === "campaigns") {
        reply({ id, campaigns: (await catalogue()).campaigns() });
      } else if (request.op === "mission") {
        // A mission's briefing, and its narration's sound when the archives
        // hold it.
        const engine = await catalogue();
        const info = engine.missionInfo(
          request.campaign,
          request.mission,
          request.difficulty,
        );
        if (!info)
          throw Error(engine.lastError() || "The mission does not load.");
        const narration = info.narration ? engine.read(info.narration) : null;
        reply({ id, info, narration }, narration ? [narration.buffer] : []);
      } else if (request.op === "summary") {
        const engine = await catalogue();
        reply({ id, summary: engine.saveSummary(request.bytes) });
      } else if (request.op === "close") {
        host?.close();
        host = null;
        plan = null;
      }
    } catch (e) {
      // A module that stopped cannot be called again; the next start makes
      // a new one.
      if (e instanceof WebAssembly.RuntimeError) host = null;
      reply({ id, error: e.message || String(e) });
    }
  };
}

if (typeof module !== "undefined")
  module.exports = {
    ENGINE_ORDERS,
    ENGINE_START_COMPUTER,
    ENGINE_START_AS_GAME,
    ENGINE_START_KEEP_CONTACTS,
    ENGINE_WANT_FEATURES,
    ENGINE_WANT_PIECES,
    ENGINE_TICKS_PER_SECOND,
    decodeEngineSnapshot,
    engineInterface,
    engineOrdersFor,
    engineOpponent,
    engineWorker,
    mountEngineArchives,
  };
