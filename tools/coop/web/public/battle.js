// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Compact browser battle rules over the real unit definitions. Positions use
// the terrain reader's pixel grid (one map pixel a unit). The clock runs ten
// ticks a second; the game's own numbers are per second (costs, build time,
// income) or per game frame, thirty a second (speeds), and are scaled here.
// Movement is a straight line, every shot hits, and the economy, building
// and targeting are simplified; see README.md.

// Game frames a battle tick.
const FRAMES_PER_TICK = 3;
// Battle ticks a second.
const TICKS_PER_SECOND = 10;
// Metal a metal extractor's extractsmetal of 1 gives a second where the
// map's metal is not read: every site is then an average one.
const METAL_PER_EXTRACTION = 2000;
// Energy a wind or tidal generator gives a second, the map's wind and tide
// not being read.
const WIND_ENERGY = 10;
const TIDAL_ENERGY = 15;
// Storage every player has before its buildings add theirs.
const BASE_STORAGE = 1000;
// Self-destruct countdown, in ticks.
const SELF_DESTRUCT_TICKS = 5 * TICKS_PER_SECOND;
// Squared map pixels of group spread a unit, within which a move or patrol
// keeps a unit's place in its group (group_spread_per_unit of
// src/sim/gameplay-input).
const GROUP_SPREAD_PER_UNIT = 3000;
// Most units an order names, and most builds a factory holds.
const ORDER_UNIT_LIMIT = 200;
const FACTORY_QUEUE_LIMIT = 99;

// The units the battle falls back on when the archives hold no unit
// definitions: a small made-up roster with the fields of a unit file.
// Their pictures and models are the tactical symbols.
const FALLBACK = (() => {
  const units = {},
    menus = {};
  // name: [side, kind, hp, maxvelocity, weapon range, damage, metal, energy, build time]
  const rows = {
    com: ["commander", 3000, 1.3, 220, 65, 2500, 25000, 60000],
    solar: ["solar", 550, 0, 0, 0, 80, 0, 1600],
    mex: ["mine", 450, 0, 0, 0, 70, 120, 1400],
    vp: ["factory", 1600, 0, 0, 0, 260, 420, 4000],
    llt: ["turret", 750, 0, 310, 40, 140, 240, 1800],
    rad: ["radar", 450, 0, 0, 0, 90, 120, 1200],
    ap: ["airfield", 1350, 0, 0, 0, 320, 550, 4500],
    fav: ["scout", 95, 4.7, 145, 13, 35, 60, 600],
    stump: ["tank", 770, 1.9, 185, 44, 100, 140, 1400],
    pw: ["bot", 260, 2.6, 175, 24, 50, 80, 800],
    rock: ["artillery", 310, 1.6, 340, 55, 110, 180, 1600],
    fig: ["fighter", 400, 5.7, 205, 38, 150, 280, 2000],
  };
  const core = { stump: "raid", pw: "ak", rock: "storm", fig: "veng" };
  const name = (side, key) =>
    (side === "ARM" ? "arm" : "cor") +
    (side === "ARM" ? key : core[key] || key);
  for (const side of ["ARM", "CORE"]) {
    for (const [
      key,
      [kind, hp, speed, range, damage, m, e, time],
    ] of Object.entries(rows)) {
      const unit = {
        unitname: name(side, key).toUpperCase(),
        name: kind[0].toUpperCase() + kind.slice(1),
        description: "Fallback " + kind,
        side,
        maxdamage: String(hp),
        maxvelocity: String(speed),
        buildcostmetal: String(m),
        buildcostenergy: String(e),
        buildtime: String(time),
        sightdistance: String(Math.max(330, range)),
        footprintx: speed ? "2" : "3",
        footprintz: speed ? "2" : "3",
        fallback: kind,
      };
      if (speed) unit.canmove = "1";
      if (kind === "fighter") unit.canfly = "1";
      if (kind === "commander")
        Object.assign(unit, {
          commander: "1",
          builder: "1",
          workertime: "300",
          builddistance: "120",
          energymake: "6",
          metalmake: "0.3",
        });
      if (kind === "factory" || kind === "airfield")
        Object.assign(unit, { builder: "1", workertime: "200" });
      if (kind === "solar") unit.energymake = "28";
      if (kind === "mine") unit.extractsmetal = "0.0005";
      if (kind === "radar") unit.sightdistance = "690";
      if (range) {
        unit.weapon1 = "fallback_" + key;
        unit.canattack = "1";
      }
      units[name(side, key)] = unit;
    }
    menus[name(side, "com")] = [
      ["mex", "solar", "vp", "llt", "rad", "ap"].map((k) => name(side, k)),
    ];
    menus[name(side, "vp")] = [
      ["pw", "fav", "stump", "rock"].map((k) => name(side, k)),
    ];
    menus[name(side, "ap")] = [[name(side, "fig")]];
  }
  const weapons = {};
  for (const [key, row] of Object.entries(rows))
    if (row[3])
      weapons["fallback_" + key] = {
        range: String(row[3]),
        reloadtime: "0.6",
        damage: String(row[4]),
      };
  return {
    sides: [
      { name: "ARM", prefix: "ARM", commander: "armcom" },
      { name: "CORE", prefix: "COR", commander: "corcom" },
    ],
    units,
    weapons,
    menus,
    fallback: true,
  };
})();

// The battle's view of one unit type, from its unit file's fields
// (src/data/defs/src/unit_def_loader.cpp names them).
function unitType(catalog, name) {
  const key = String(name || "").toLowerCase();
  const d = catalog.units[key];
  const n = (field, fallback = 0) => {
    const v = parseFloat(d?.[field]);
    return Number.isFinite(v) ? v : fallback;
  };
  const flag = (field) => n(field) !== 0;
  const hp = Math.max(1, Math.min(200000, Math.round(n("maxdamage", 100))));
  // A unit moves when its BMcode is 1, as the engine makes a movement
  // object only then (a factory's canmove only takes a rally order); a
  // unit file without one moves when it can.
  const mobile =
    d?.bmcode !== undefined
      ? n("bmcode") === 1
      : flag("canmove") || n("maxvelocity") > 0;
  const weapons = [];
  for (const slot of ["weapon1", "weapon2"]) {
    const w = catalog.weapons[String(d?.[slot] || "").toLowerCase()];
    if (!w) continue;
    const num = (f, fb = 0) => {
      const v = parseFloat(w[f]);
      return Number.isFinite(v) ? v : fb;
    };
    // A weapon fired only on command (a D-gun) waits for that command.
    if (num("commandfire")) continue;
    weapons.push({
      id: String(d[slot]).toLowerCase(),
      range: Math.max(16, Math.min(4000, num("range", 100))),
      damage: Math.max(0, num("damage", 10)) * Math.max(1, num("burst", 1)),
      reload: Math.max(1, Math.round(num("reloadtime", 1) * TICKS_PER_SECOND)),
      area: Math.max(0, num("areaofeffect")) / 2,
      air: num("toairweapon") !== 0,
      colour: num("color", -1),
    });
  }
  return {
    name: key,
    known: !!d,
    fallback: d?.fallback || "",
    title: d?.name || key.toUpperCase(),
    description: d?.description || "",
    side: d?.side || "",
    object: String(d?.objectname || key),
    hp,
    // maxvelocity is map pixels a game frame.
    speed: mobile ? Math.max(0.2, n("maxvelocity", 1) * FRAMES_PER_TICK) : 0,
    flies: flag("canfly"),
    naval:
      flag("floater") ||
      flag("canhover") ||
      /\b(SHIP|SUB|UNDERWATER)\b/i.test(d?.category || ""),
    sight: Math.max(64, Math.min(3000, n("sightdistance", 300))),
    metal: Math.max(0, n("buildcostmetal")),
    energy: Math.max(0, n("buildcostenergy")),
    buildTime: Math.max(1, n("buildtime", 1000)),
    worker: Math.max(0, n("workertime")),
    reach: Math.max(32, n("builddistance", 60)),
    builder: flag("builder"),
    commander:
      flag("commander") ||
      catalog.sides.some(
        (side) => !!key && side.commander?.toLowerCase() === key,
      ),
    weapons,
    canAttack: weapons.length > 0,
    canGuard: mobile,
    // Per second; an extractor adds its extraction where it stands.
    metalMake: n("metalmake"),
    extracts: Math.max(0, n("extractsmetal")),
    energyMake:
      n("energymake") +
      (n("windgenerator") ? WIND_ENERGY : 0) +
      (n("tidalgenerator") ? TIDAL_ENERGY : 0),
    makesMetal: n("makesmetal"),
    // Energy a structure uses: a negative use is a generator's output; of
    // the rest only metal makers are charged, the others' upkeep being
    // left out with their on and off states.
    energyUse:
      mobile || (n("energyuse") > 0 && !n("makesmetal")) ? 0 : n("energyuse"),
    metalStorage: n("metalstorage"),
    energyStorage: n("energystorage"),
    footprint: [
      Math.max(1, Math.min(16, n("footprintx", 2))),
      Math.max(1, Math.min(16, n("footprintz", 2))),
    ],
    // StandingFireOrder: 0 hold fire, 1 return fire, 2 fire at will;
    // StandingMoveOrder: 0 hold position, 1 manoeuvre, 2 roam.
    fire: d && d.standingfireorder !== undefined ? n("standingfireorder") : 2,
    move: d && d.standingmoveorder !== undefined ? n("standingmoveorder") : 1,
    leash: Math.max(64, n("maneuverleashlength", 640)),
    categories: String(d?.category || "")
      .toUpperCase()
      .split(/\s+/),
    menu: catalog.menus[key] || [],
  };
}

function battleSimulation(p, c) {
  const { width: w, height: h } = p.world,
    { schemas, header } = p.scenario;
  // The archives' units, or the fallback roster when they hold none.
  const read = p.scenario.catalog;
  const catalog =
    read?.sides?.length && Object.keys(read.units || {}).length
      ? read
      : FALLBACK;
  const types = new Map();
  const typeOf = (name) => {
    const key = String(name || "").toLowerCase();
    if (!types.has(key)) types.set(key, unitType(catalog, key));
    return types.get(key);
  };
  const campaign = c.mode === "campaign",
    duel = c.mode === "duel",
    ai = duel ? -1 : 2;
  const schema = schemas.find((s) => s.type === c.difficulty) || schemas[0];
  const sides = [c.host, c.guest, c.host === "CORE" ? "ARM" : "CORE"];
  const units = [],
    shots = [],
    // The units that died in the last tick, for the page's effects.
    dead = [],
    byId = new Map(),
    banks = sides.map(() => ({
      m: c.resources,
      e: c.resources,
      mCap: 0,
      eCap: 0,
    }));
  const team = (i) => (duel ? i : i === 2 ? 1 : 0);
  const owner = (seat) => (seat === "host" || campaign ? 0 : 1);
  const dist = (a, b) => (a.x - b.x) ** 2 + (a.y - b.y) ** 2;
  const clamp = (x, max) => Math.max(0, Math.min(max, x));
  const point = ([x, y]) => ({
    x: Math.round((x * w) / 65535),
    y: Math.round((y * h) / 65535),
  });
  let id = 0,
    tick = 0,
    winner = null;
  // The map's metal a plot (reader/battlefield.hpp), -1 for the schema's
  // SurfaceMetal; absent, every site is an average one.
  const field = p.battlefield?.width ? p.battlefield : null;
  const surface = Math.max(0, parseInt(schema?.surfacemetal) || 0) & 255;
  // An extractor's metal a second: its rate times MapPlot.metal plus one
  // of each plot of its footprint, summed in 16 bits and read as signed
  // (initialize_terrain_speed of src/sim/visibility-state).
  function extraction(t, x, y) {
    if (!t.extracts) return 0;
    if (!field) return t.extracts * METAL_PER_EXTRACTION;
    const s = site(t, { x, y });
    let sum = 0;
    for (let z = s.top / 16; z < s.bottom / 16; z++)
      for (let c = s.left / 16; c < s.right / 16; c++)
        if (c >= 0 && z >= 0 && c < field.width && z < field.height) {
          const plot = field.metal[z * field.width + c];
          sum = (sum + (plot < 0 ? surface : plot) + 1) & 0xffff;
        }
    return t.extracts * ((sum << 16) >> 16);
  }
  const sideRecord = (i) =>
    catalog.sides.find((s) => s.name.toUpperCase() === sides[i]) ||
    catalog.sides[sides[i] === "CORE" ? 1 : 0] ||
    catalog.sides[0];
  function spawn(i, name, x, y, health = 100, done = true) {
    const t = typeOf(name);
    const u = {
      id: ++id,
      i,
      name: t.name,
      t,
      title: t.title,
      x: clamp(Math.round(x), w),
      y: clamp(Math.round(y), h),
      max: t.hp,
      hp: done
        ? Math.ceil((t.hp * Math.max(1, Math.min(100, health))) / 100)
        : 1,
      speed: t.speed,
      sight: t.sight,
      done,
      progress: done ? 1 : 0,
      queue: [],
      builds: [],
      making: null,
      cool: t.weapons.map(() => 0),
      fire: t.fire,
      move: t.move,
      anchor: null,
      hitBy: 0,
      hitTick: -1000,
      selfd: 0,
      dx: 0,
      dy: 1,
    };
    u.metalMake = t.metalMake + extraction(t, u.x, u.y);
    units.push(u);
    byId.set(u.id, u);
    return u;
  }
  // The structures a commander's menu builds first: a factory that makes
  // armed walkers or vehicles, its armed units, and an armed structure.
  const flatMenu = (name) => typeOf(name).menu.flat();
  const armedMobile = (n) => {
    const t = typeOf(n);
    return t.known && t.speed && t.canAttack && !t.flies && !t.builder;
  };
  function opening(i) {
    // A campaign-only archive may contain just one playable faction.
    // Use its commander for both sides instead of spawning an empty unit.
    const wanted = sideRecord(i).commander;
    const com = typeOf(wanted).known
      ? wanted
      : catalog.sides.find((side) => typeOf(side.commander).known)?.commander ||
        wanted;
    const factory = flatMenu(com).find((n) => flatMenu(n).some(armedMobile));
    const army = factory ? flatMenu(factory).filter(armedMobile) : [];
    const turret = flatMenu(com).find((n) => {
      const t = typeOf(n);
      return !t.speed && t.canAttack;
    });
    return { com, factory, army, turret };
  }
  const goal = header.moveunittoradius?.split(",").map(Number);
  const target = header.killunittype?.split(",")[0].trim().toLowerCase();
  const base = campaign ? schema?.units : [];
  if (campaign) {
    if (!base?.length) throw Error("Choose a campaign map with mission units.");
    for (const d of base) {
      const name = d.unitname?.toLowerCase();
      if (!name || !Number.isFinite(+d.xpos + +d.zpos)) continue;
      const i = +d.player === 1 ? 0 : 2;
      if (i === 0) sides[0] = name.startsWith("cor") ? "CORE" : "ARM";
      spawn(i, name, +d.xpos, +d.zpos, +d.healthpercentage || 100);
    }
    if (!units.some((u) => !u.i) || !units.some((u) => u.i))
      throw Error("This mission needs scripted reinforcements.");
  } else {
    // Single player (c.solo) has no guest army: the computer takes the
    // second start, opposite the player, as the guest would in a duel.
    const pair = duel || c.solo;
    // Prefer the network layout for this player count. Some archives
    // store the numbered markers out of order or repeat a marker.
    const seats = pair ? 2 : 3;
    const layouts = schemas
      .map(({ type, starts }) => {
        const points = new Map();
        const occupied = new Set();
        for (const a of starts || []) {
          const slot = /^startpos(\d+)$/i.exec(a.specialwhat)?.[1];
          const x = Number(a.xpos),
            y = Number(a.zpos);
          if (!Number.isFinite(x + y) || x < 0 || y < 0 || x >= w || y >= h)
            continue;
          const key = x + "," + y;
          if (occupied.has(key)) continue;
          const index = slot === undefined ? 100 + points.size : Number(slot);
          if (points.has(index)) continue;
          occupied.add(key);
          points.set(index, a);
        }
        return {
          network: /^network/i.test(type),
          starts: [...points].sort(([a], [b]) => a - b).map(([, a]) => a),
        };
      })
      .filter((s) => s.starts.length >= seats);
    const starts =
      layouts.find((s) => s.network && s.starts.length === seats)?.starts ||
      layouts.find((s) => s.network)?.starts ||
      layouts[0]?.starts;
    for (const i of duel ? [0, 1] : c.solo ? [0, 2] : [0, 1, 2]) {
      const slot = c.solo && i === 2 ? 1 : i;
      const [x, y] = (
        pair
          ? [
              [0.16, 0.79],
              [0.84, 0.21],
            ]
          : [
              [0.2, 0.82],
              [0.8, 0.82],
              [0.5, 0.15],
            ]
      )[slot];
      const a = starts?.[slot];
      const X = a ? +a.xpos : x * w,
        Y = a ? +a.zpos : y * h;
      const plan = opening(i);
      spawn(i, plan.com, X, Y);
      // A player starts with the commander alone, as in a skirmish; the
      // computer army also has a base and a few units.
      if (i === ai) {
        for (let j = 0; j < 3 && plan.army.length; j++)
          spawn(i, plan.army[0], X + 55 * (j - 1), Y + 75);
        if (plan.factory) spawn(i, plan.factory, X + 110, Y);
        if (plan.turret) spawn(i, plan.turret, X - 100, Y);
      }
    }
  }
  const plans = sides.map((_, i) => opening(i));
  const objective =
    campaign && goal
      ? "Reach the gold beacon"
      : campaign && target
        ? "Destroy " + target.toUpperCase()
        : campaign || c.victory === "annihilation"
          ? "Eliminate the opposition"
          : "Destroy the enemy commander";
  const visible = (u, i) =>
    !c.fog ||
    team(i) === team(u.i) ||
    units.some((v) => team(v.i) === team(i) && dist(u, v) <= v.sight ** 2);
  const live = (unitId) => {
    const u = byId.get(unitId);
    return u && u.hp > 0 ? u : null;
  };
  // A structure's square on the 16-pixel grid, centred on the point.
  function site(t, at) {
    const [fx, fz] = t.footprint;
    const left = Math.round(at.x / 16 - fx / 2),
      top = Math.round(at.y / 16 - fz / 2);
    return {
      x: clamp((left + fx / 2) * 16, w),
      y: clamp((top + fz / 2) * 16, h),
      left: left * 16,
      top: top * 16,
      right: (left + fx) * 16,
      bottom: (top + fz) * 16,
    };
  }
  const blocked = (s, except) =>
    units.some((v) => {
      if (v.speed || v === except) return false;
      const r = site(v.t, v);
      return (
        r.left < s.right &&
        s.left < r.right &&
        r.top < s.bottom &&
        s.top < r.bottom
      );
    });
  const count = (i) => units.filter((v) => v.i === i).length;
  // A move or patrol keeps a unit's place in its group when the unit is
  // near the group's centre (group_order_point of src/sim/gameplay-input).
  function groupPoint(group, u, pos) {
    const movers = group.filter((v) => v.speed);
    if (!movers.length) return pos;
    const cx = Math.trunc(movers.reduce((s, v) => s + v.x, 0) / movers.length),
      cy = Math.trunc(movers.reduce((s, v) => s + v.y, 0) / movers.length);
    if (
      (u.x - cx) ** 2 + (u.y - cy) ** 2 >
      movers.length * GROUP_SPREAD_PER_UNIT
    )
      return pos;
    return { x: clamp(pos.x + u.x - cx, w), y: clamp(pos.y + u.y - cy, h) };
  }
  function give(u, order, queue) {
    if (queue) u.queue.push(order);
    else {
      u.queue = [order];
      u.anchor = null;
    }
  }
  // order: [tick, seat, op, ids, point, kind, queue, target]
  function apply([, seat, op, ids, xy, kind, queue = false, aimed = 0]) {
    const i = owner(seat),
      pos = point(xy);
    if (winner !== null) return;
    if (op === "surrender") {
      winner = 1 - team(i);
      return;
    }
    const group = units
      .filter((u) => u.i === i && ids.includes(u.id) && u.done)
      .slice(0, ORDER_UNIT_LIMIT);
    const aim = aimed ? live(aimed) : null;
    for (const u of group) {
      const t = u.t;
      if (op === "stop") {
        u.queue = [];
        u.anchor = null;
      } else if (op === "firestate" || op === "movestate") {
        const value = Math.max(0, Math.min(2, Math.trunc(+kind) || 0));
        if (op === "firestate") u.fire = value;
        else u.move = value;
      } else if (op === "selfd") {
        u.selfd = u.selfd ? 0 : SELF_DESTRUCT_TICKS;
      } else if (op === "build" || op === "unbuild") {
        if (!t.menu.flat().includes(kind)) continue;
        if (!t.speed) {
          // A factory's button: one, or five with the queue key (Shift).
          for (let n = queue ? 5 : 1; n > 0; n--)
            if (op === "build" && u.builds.length < FACTORY_QUEUE_LIMIT)
              u.builds.push(kind);
            else if (op === "unbuild") {
              const at = u.builds.lastIndexOf(kind);
              if (at < 0) break;
              u.builds.splice(at, 1);
              if (at === 0) u.making = null;
            }
        } else if (op === "build") {
          give(u, { op: "build", kind, x: pos.x, y: pos.y }, queue);
        }
        // One builder takes a placed structure, as the menu is one unit's.
        if (t.speed) break;
      } else if (op === "attack") {
        if (!t.canAttack) continue;
        if (aim && team(aim.i) === team(u.i)) continue;
        if (aim) give(u, { op: "attack", target: aim.id }, queue);
        else give(u, { op: "attack", x: pos.x, y: pos.y }, queue);
      } else if (op === "guard") {
        if (!u.speed || !aim || aim === u || team(aim.i) !== team(u.i))
          continue;
        give(u, { op: "guard", target: aim.id }, queue);
      } else if (op === "move" || op === "patrol") {
        if (!u.speed) continue;
        const to = groupPoint(group, u, pos);
        if (op === "move") give(u, { op: "move", x: to.x, y: to.y }, queue);
        else if (queue) u.queue.push({ op: "patrol", x: to.x, y: to.y });
        else {
          // A patrol runs between where the unit stands and its points.
          u.queue = [
            { op: "patrol", x: to.x, y: to.y },
            { op: "patrol", x: u.x, y: u.y },
          ];
          u.anchor = null;
        }
      }
    }
  }
  const nearest = (u, list, reach) => {
    let best = null,
      d = reach ** 2;
    for (const v of list) {
      const e = dist(u, v);
      if (e <= d) {
        d = e;
        best = v;
      }
    }
    return best;
  };
  // Moves a unit a tick toward a point; true when it is there.
  function travel(u, to, stopAt = 0) {
    const d = Math.sqrt(dist(u, to));
    if (d <= Math.max(u.speed, stopAt)) {
      if (!stopAt) {
        u.x = to.x;
        u.y = to.y;
      }
      return true;
    }
    const dx = ((to.x - u.x) * u.speed) / d,
      dy = ((to.y - u.y) * u.speed) / d;
    u.x = clamp(u.x + dx, w);
    u.y = clamp(u.y + dy, h);
    u.dx = dx;
    u.dy = dy;
    return false;
  }
  const canHit = (weapon, v) => (weapon.air ? v.t.flies : !v.t.flies);
  function shoot(u, k, at, victim, enemies) {
    const weapon = u.t.weapons[k];
    u.cool[k] = weapon.reload;
    shots.push([u, victim || at, weapon.colour, k]);
    if (victim) {
      victim.hp -= weapon.damage;
      victim.hitBy = u.id;
      victim.hitTick = tick;
    }
    if (weapon.area > 0)
      for (const v of enemies)
        if (v !== victim && dist(v, at) <= weapon.area ** 2)
          v.hp -= weapon.damage;
  }
  const hasCommander = units.some((u) => !u.i && u.t.commander);
  const interval = { Easy: 180, Medium: 120, Hard: 80 }[c.difficulty];
  const opponent =
    c.mode === "skirmish" && c.skirmish?.adaptive
      ? adaptiveOpponent(w, h, c.difficulty, c.limit)
      : null;
  function directComputer(own, foes) {
    const bank = banks[ai];
    const style = c.difficulty === "Hard" ? c.skirmish.styles?.[0] : undefined;
    const industrial = style === "Industrialist";
    const commander = own.find((u) => u.t.commander);
    // On the simplified rules, pay for production instead of receiving
    // periodic free units. Add generation before the opening stock runs out.
    if (commander && !commander.queue.length && own.length < c.limit) {
      const menu = flatMenu(commander.name).map(typeOf);
      const needPower =
        bank.e < (industrial ? 1200 : 600) &&
        own.filter((u) => u.t.energyMake > 0).length < 5;
      const needMetal =
        bank.m < (industrial ? 1200 : 600) &&
        own.filter((u) => u.t.extracts > 0).length < 5;
      const build = !own.some((u) => u.name === plans[ai].factory)
        ? typeOf(plans[ai].factory)
        : (needPower && menu.find((t) => !t.speed && t.energyMake > 0)) ||
          (needMetal && menu.find((t) => !t.speed && t.extracts > 0));
      if (build?.known) {
        let best = null;
        for (const radius of [96, 176, 256, 352])
          for (const dx of [-1, 0, 1])
            for (const dy of [-1, 0, 1]) {
              if (!dx && !dy) continue;
              const s = site(build, {
                x: commander.x + dx * radius,
                y: commander.y + dy * radius,
              });
              if (
                s.left < 0 ||
                s.top < 0 ||
                s.right > w ||
                s.bottom > h ||
                blocked(s)
              )
                continue;
              const score = extraction(build, s.x, s.y) - radius / 10000;
              if (!best || score > best.score) best = { ...s, score };
            }
        if (best)
          commander.queue.push({
            op: "build",
            kind: build.name,
            x: best.x,
            y: best.y,
          });
      }
    }
    opponent.decide(
      tick,
      ai,
      own.map((u) => ({ ...u, busy: !!u.builds.length })),
      foes.filter((u) => visible(u, ai)),
      { metal: bank.m, energy: bank.e },
      typeOf,
      (u, op, to) => {
        const unit = live(u.id);
        if (op === "factoryadd") unit.builds.push(to.name);
        else
          unit.queue = [
            op === "move" ? { op, x: to.x, y: to.y } : { op, target: to.id },
          ];
      },
      { style },
    );
  }
  function produce(u, b) {
    // A factory works on its first build; the cost is paid as it goes.
    if (!u.making && u.builds.length)
      u.making = { kind: u.builds[0], progress: 0 };
    if (u.making) {
      const t = typeOf(u.making.kind);
      if (count(u.i) >= c.limit) return;
      u.making.progress += pay(b, t, u.t.worker);
      if (u.making.progress >= 1) {
        const made = spawn(
          u.i,
          t.name,
          u.x,
          u.y + (u.t.footprint[1] * 16) / 2 + 12,
        );
        made.queue.push({ op: "move", x: made.x, y: clamp(made.y + 40, h) });
        u.builds.shift();
        u.making = null;
      }
    }
  }
  // Spends a tick of a builder's work on a type and returns the part of it
  // built: less when the stock cannot pay the whole tick.
  function pay(b, t, worker) {
    const part = worker / (t.buildTime * TICKS_PER_SECOND);
    const m = t.metal * part,
      e = t.energy * part;
    const share = Math.min(1, m ? b.m / m : 1, e ? b.e / e : 1);
    if (share <= 0) return 0;
    b.m -= m * share;
    b.e -= e * share;
    return part * share;
  }
  function construct(u, order, b) {
    const t = typeOf(order.kind);
    if (!order.frame) {
      const s = site(t, order);
      if (!travel(u, s, u.t.reach + (t.footprint[0] * 16) / 2)) return false;
      if (blocked(s) || count(u.i) >= c.limit) return true;
      const frame = spawn(u.i, t.name, s.x, s.y, 100, false);
      order.frame = frame.id;
    }
    const frame = live(order.frame);
    if (!frame || frame.done) return true;
    const part = pay(b, t, u.t.worker);
    frame.progress = Math.min(1, frame.progress + part);
    frame.hp = Math.min(frame.max, frame.hp + part * frame.max);
    if (frame.progress >= 1) {
      frame.done = true;
      frame.hp = Math.max(1, Math.round(frame.hp));
      return true;
    }
    return false;
  }
  function step() {
    if (winner !== null) return;
    tick++;
    shots.length = 0;
    dead.length = 0;
    const alive = units.slice();
    const forces = [
      alive.filter((u) => !team(u.i)),
      alive.filter((u) => team(u.i)),
    ];
    if (opponent?.due(tick)) directComputer(forces[1], forces[0]);
    if (!opponent && ai !== -1 && tick % interval === 0) {
      const plan = plans[ai];
      const factory = units.find(
        (u) => u.i === ai && u.done && u.name === plan.factory,
      );
      if (factory && plan.army.length && forces[1].length < c.limit)
        spawn(
          ai,
          plan.army[Math.floor(tick / interval) % plan.army.length],
          factory.x,
          factory.y + 50,
        );
    }
    // Income and storage, a tenth of a second's.
    for (const [i, b] of banks.entries()) {
      let m = 0,
        e = 0,
        mCap = Math.max(BASE_STORAGE, c.resources),
        eCap = mCap;
      for (const u of alive) {
        if (u.i !== i || !u.done) continue;
        m += u.metalMake;
        e += u.t.energyMake - u.t.energyUse;
        if (u.t.makesMetal && b.e >= u.t.energyUse / TICKS_PER_SECOND)
          m += u.t.makesMetal;
        mCap += u.t.metalStorage;
        eCap += u.t.energyStorage;
      }
      b.m = Math.max(0, Math.min(mCap, b.m + m / TICKS_PER_SECOND));
      b.e = Math.max(0, Math.min(eCap, b.e + e / TICKS_PER_SECOND));
      b.mCap = mCap;
      b.eCap = eCap;
    }
    for (const u of alive) {
      if (u.hp <= 0 || !u.done) continue;
      const b = banks[u.i];
      if (u.selfd && --u.selfd <= 0) {
        u.hp = 0;
        continue;
      }
      if (u.t.builder && !u.speed) produce(u, b);
      for (let k = 0; k < u.cool.length; k++) if (u.cool[k] > 0) u.cool[k]--;
      const enemies = forces[1 - team(u.i)];
      // The computer's armed units go for the nearest enemy.
      if (
        !opponent &&
        u.i === ai &&
        u.speed &&
        u.t.canAttack &&
        tick % 10 === 1
      ) {
        const foe = nearest(u, enemies, 1e6);
        if (
          foe &&
          // Defend immediately. Allow a human opening build before raiding
          // across the entire map, especially on the smallest maps.
          (campaign
            ? dist(u, foe) < 500 ** 2 || tick > interval * 4
            : dist(u, foe) < 240 ** 2 || tick > interval * 3)
        )
          u.queue = [{ op: "attack", target: foe.id }];
      }
      let order = u.queue[0];
      while (
        order &&
        (order.op === "attack" || order.op === "guard") &&
        order.target &&
        !live(order.target)
      ) {
        u.queue.shift();
        order = u.queue[0];
      }
      // Weapons: the ordered target, else by the fire state.
      const ordered =
        order?.op === "attack"
          ? order.target
            ? live(order.target)
            : { x: order.x, y: order.y }
          : null;
      let chase = null;
      u.t.weapons.forEach((weapon, k) => {
        let victim = ordered?.id ? ordered : null,
          at = ordered;
        if (!ordered) {
          if (u.fire === 2)
            victim = nearest(
              u,
              enemies.filter((v) => canHit(weapon, v)),
              weapon.range,
            );
          else if (u.fire === 1 && tick - u.hitTick < 50) {
            const back = live(u.hitBy);
            victim = back && dist(u, back) <= weapon.range ** 2 ? back : null;
          }
          at = victim;
          if (!victim && !k && u.fire === 2 && u.speed && !order && u.move)
            chase = nearest(u, enemies, u.sight);
        } else if (victim && !canHit(weapon, victim)) return;
        if (!at) return;
        if (dist(u, at) <= weapon.range ** 2) {
          if (u.cool[k] <= 0) shoot(u, k, at, victim, enemies);
        } else if (!k && ordered) chase = at;
      });
      if (!u.speed) continue;
      // Orders: an attack closes in, a guard follows, a build walks to its
      // site, moves and patrols go to their points.
      if (order?.op === "attack") {
        // Fire at the ground goes on until another order, as in the game.
        if (chase) travel(u, chase, u.t.weapons[0].range * 0.9);
      } else if (order?.op === "guard") {
        const ward = live(order.target);
        const foe = nearest(ward, enemies, ward.sight);
        if (foe && u.t.canAttack) travel(u, foe, u.t.weapons[0].range * 0.9);
        else travel(u, ward, 64);
      } else if (order?.op === "build") {
        if (construct(u, order, b)) u.queue.shift();
      } else if (order) {
        if (travel(u, order)) {
          u.queue.shift();
          if (order.op === "patrol") u.queue.push(order);
        }
      } else if (chase && u.move) {
        // Idle: roam after an enemy in sight, or manoeuvre within the leash.
        u.anchor ??= { x: u.x, y: u.y };
        if (u.move === 2 || dist(chase, u.anchor) <= u.t.leash ** 2)
          travel(u, chase, u.t.weapons[0].range * 0.9);
      } else if (u.anchor && u.move === 1) {
        if (travel(u, u.anchor)) u.anchor = null;
      }
    }
    for (let j = units.length - 1; j >= 0; j--)
      if (units[j].hp <= 0) {
        dead.push(units[j]);
        byId.delete(units[j].id);
        units.splice(j, 1);
      }
    if (campaign) {
      if (
        !units.some((u) => !u.i && u.speed) ||
        (hasCommander && !units.some((u) => !u.i && u.t.commander)) ||
        (header.allunitskilledoftype &&
          !units.some(
            (u) => u.name === header.allunitskilledoftype.toLowerCase(),
          ))
      )
        winner = 1;
      else if (
        goal
          ? units.some(
              (u) =>
                !u.i &&
                u.speed &&
                dist(u, { x: goal[1], y: goal[2] }) <= goal[3] ** 2,
            )
          : !units.some((u) => u.i && (!target || u.name === target))
      )
        winner = 0;
    } else {
      const alive = new Set();
      for (const u of units)
        if (c.victory === "annihilation" || u.t.commander) alive.add(team(u.i));
      if (alive.size < 2) winner = alive.size ? [...alive][0] : -1;
    }
  }
  return {
    units,
    shots,
    dead,
    banks,
    owner,
    team,
    point,
    visible,
    objective,
    goal,
    dist,
    apply,
    step,
    typeOf,
    site,
    blocked,
    extraction,
    live,
    side: sideRecord,
    fallback: !!catalog.fallback,
    get tick() {
      return tick;
    },
    get winner() {
      return winner;
    },
  };
}
if (typeof module !== "undefined")
  module.exports = { battleSimulation, unitType, FALLBACK };
