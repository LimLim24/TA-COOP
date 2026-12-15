// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Compact browser battle rules. Positions use the terrain reader's pixel grid.
const roster = {
  commander: ["com", "com", 3000, 48, 220, 65, 0, 0],
  solar: ["solar", "solar", 550, 0, 0, 0, 80, 0],
  mine: ["mex", "mex", 450, 0, 0, 0, 70, 120],
  factory: ["vp", "vp", 1600, 0, 0, 0, 260, 420],
  turret: ["llt", "llt", 750, 0, 310, 40, 140, 240],
  radar: ["rad", "rad", 450, 0, 0, 0, 90, 120],
  airfield: ["ap", "ap", 1350, 0, 0, 0, 320, 550],
  scout: ["fav", "fav", 95, 140, 145, 13, 35, 60],
  tank: ["stump", "raid", 770, 58, 185, 44, 100, 140],
  bot: ["pw", "ak", 260, 78, 175, 24, 50, 80],
  artillery: ["rock", "storm", 310, 49, 340, 55, 110, 180],
  fighter: ["fig", "veng", 400, 170, 205, 38, 150, 280],
};
const products = {
  commander: ["mine", "solar", "factory", "turret", "radar", "airfield"],
  factory: ["bot", "scout", "tank", "artillery"],
  airfield: ["fighter"],
};
function battleSimulation(p, c) {
  const { width: w, height: h } = p.world,
    { schemas, header, stats } = p.scenario;
  const campaign = c.mode === "campaign",
    duel = c.mode === "duel",
    ai = duel ? -1 : 2;
  const schema = schemas.find((s) => s.type === c.difficulty) || schemas[0];
  const sides = [c.host, c.guest, c.host === "CORE" ? "ARM" : "CORE"];
  const units = [],
    shots = [],
    banks = sides.map(() => ({ m: c.resources, e: c.resources }));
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
  const code = (kind, i) =>
    (sides[i] === "CORE" ? "cor" : "arm") +
    roster[kind][+(sides[i] === "CORE")];
  function spawn(i, kind, x, y, name = code(kind, i), health = 100) {
    const d = stats[name] || {},
      [, , hp, speed, range, power] = roster[kind];
    const max = Math.max(1, Math.min(50000, +d.maxdamage || hp));
    const u = {
      id: ++id,
      i,
      kind,
      name,
      title: d.name || kind,
      x: clamp(Math.round(x), w),
      y: clamp(Math.round(y), h),
      max,
      hp: Math.ceil((max * Math.max(1, Math.min(100, health))) / 100),
      speed: speed
        ? Math.max(1, Math.round((+d.maxvelocity * 36 || speed) / 10))
        : 0,
      range,
      power,
      sight:
        kind === "radar" ? 690 : Math.max(250, range, +d.sightdistance || 330),
      orders: [],
      cool: 0,
    };
    units.push(u);
    return u;
  }
  const goal = header.moveunittoradius?.split(",").map(Number);
  const target = header.killunittype?.split(",")[0].trim().toLowerCase();
  const base = campaign ? schema?.units : [];
  if (campaign) {
    if (!base?.length) throw Error("Choose a campaign map with mission units.");
    for (const d of base) {
      const name = d.unitname?.toLowerCase(),
        s = stats[name] || {};
      if (!name || !Number.isFinite(+d.xpos + +d.zpos)) continue;
      const kind =
        Object.keys(roster).find(
          (k) => name === "arm" + roster[k][0] || name === "cor" + roster[k][1],
        ) ||
        (/lab$/.test(name)
          ? "factory"
          : +s.maxvelocity
            ? "bot"
            : s.weapon1
              ? "turret"
              : "solar");
      const i = +d.player === 1 ? 0 : 2;
      if (i === 0) sides[0] = name.startsWith("cor") ? "CORE" : "ARM";
      spawn(i, kind, +d.xpos, +d.zpos, name, +d.healthpercentage || 100);
    }
    if (!units.some((u) => !u.i) || !units.some((u) => u.i))
      throw Error("This mission needs scripted reinforcements.");
  } else {
    // Single player (c.solo) has no guest army: the computer takes the
    // second start, opposite the player, as the guest would in a duel.
    const pair = duel || c.solo;
    const starts = schemas.find(
      (s) => s.starts.length >= (pair ? 2 : 3),
    )?.starts;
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
      const X = +a?.xpos || x * w,
        Y = +a?.zpos || y * h;
      spawn(i, "commander", X, Y);
      for (let j = 0; j < 3; j++)
        spawn(i, "bot", X + 55 * (j - 1), Y + (i === ai ? 75 : -75));
      if (i === ai) {
        spawn(i, "factory", X + 100, Y);
        spawn(i, "turret", X - 100, Y);
      }
    }
  }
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
  function apply([, seat, op, ids, xy, kind]) {
    const i = owner(seat),
      pos = point(xy);
    if (winner !== null) return;
    if (op === "surrender") {
      winner = 1 - team(i);
      return;
    }
    const group = units.filter((u) => u.i === i && ids.includes(u.id));
    for (const [j, u] of group.entries()) {
      if (op === "stop") {
        u.dest = u.patrol = null;
        u.hold = false;
        continue;
      }
      if (op === "build") {
        const b = banks[i],
          r = roster[kind];
        if (
          !products[u.kind]?.includes(kind) ||
          b.m < r[6] ||
          b.e < r[7] ||
          u.orders.length >= 8 ||
          units.filter((v) => v.i === i).length >= c.limit
        )
          continue;
        if (u.kind === "commander" && dist(u, pos) > 300 ** 2) continue;
        b.m -= r[6];
        b.e -= r[7];
        u.orders.push({
          kind,
          remaining: Math.round(15 + r[6] / 4),
          pos:
            u.kind === "commander"
              ? pos
              : { x: u.x + ((tick % 5) - 2) * 30, y: u.y + 80 },
        });
        break;
      }
      if (!u.speed) continue;
      const n = Math.ceil(Math.sqrt(group.length));
      u.dest = {
        x: clamp(pos.x + ((j % n) - (n - 1) / 2) * 35, w),
        y: clamp(pos.y + Math.floor(j / n) * 35, h),
      };
      u.patrol = op === "patrol" ? { x: u.x, y: u.y } : null;
      u.hold = op !== "move";
    }
  }
  const nearest = (u, list) =>
    list.reduce((a, b) => (!a || dist(u, b) < dist(u, a) ? b : a), null);
  const hasCommander = units.some((u) => !u.i && u.kind === "commander");
  const interval = { Easy: 180, Medium: 120, Hard: 80 }[c.difficulty];
  function step() {
    if (winner !== null) return;
    tick++;
    shots.length = 0;
    const alive = units.slice();
    const forces = [
      alive.filter((u) => !team(u.i)),
      alive.filter((u) => team(u.i)),
    ];
    if (ai !== -1 && tick % interval === 0) {
      const factory = units.find((u) => u.i === ai && u.kind === "factory");
      if (factory && forces[1].length < c.limit)
        spawn(
          ai,
          tick % (interval * 3) ? "bot" : "tank",
          factory.x,
          factory.y + 50,
        );
    }
    for (const u of alive) {
      const b = banks[u.i];
      if (tick % 10 === 0) {
        b.m += u.kind === "mine" ? 10 : u.kind === "commander" ? 3 : 0;
        b.e += u.kind === "solar" ? 28 : u.kind === "commander" ? 6 : 0;
      }
      const job = u.orders[0];
      if (
        job &&
        --job.remaining <= 0 &&
        units.filter((v) => v.i === u.i).length < c.limit
      ) {
        spawn(u.i, job.kind, job.pos.x, job.pos.y);
        u.orders.shift();
      }
      if (u.hp <= 0) continue;
      const enemy = u.power ? nearest(u, forces[1 - team(u.i)]) : null;
      const firing = enemy && dist(u, enemy) <= u.range ** 2;
      if (u.i === ai && enemy && u.speed && tick % 10 === 1) {
        if (!campaign || dist(u, enemy) < 500 ** 2 || tick > interval * 4) {
          u.dest = { x: enemy.x, y: enemy.y };
          u.hold = true;
        }
      }
      if (--u.cool <= 0 && firing) {
        enemy.hp -= u.power;
        u.cool = 6;
        shots.push([u, enemy]);
      }
      if (u.dest && u.speed && !(firing && u.hold)) {
        const d = Math.sqrt(dist(u, u.dest));
        if (d <= u.speed) {
          const home = u.dest;
          u.x = home.x;
          u.y = home.y;
          u.dest = u.patrol;
          u.patrol = u.dest ? home : null;
        } else {
          u.x += Math.round(((u.dest.x - u.x) * u.speed) / d);
          u.y += Math.round(((u.dest.y - u.y) * u.speed) / d);
        }
      }
    }
    for (let j = units.length - 1; j >= 0; j--)
      if (units[j].hp <= 0) units.splice(j, 1);
    if (campaign) {
      if (
        !units.some((u) => !u.i && u.speed) ||
        (hasCommander && !units.some((u) => !u.i && u.kind === "commander")) ||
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
    } else
      for (const t of [0, 1])
        if (
          !units.some(
            (u) =>
              team(u.i) === t &&
              (c.victory === "annihilation" || u.kind === "commander"),
          )
        )
          winner = 1 - t;
  }
  return {
    units,
    shots,
    banks,
    owner,
    team,
    point,
    visible,
    code,
    objective,
    goal,
    dist,
    apply,
    step,
    get tick() {
      return tick;
    },
    get winner() {
      return winner;
    },
  };
}
if (typeof module !== "undefined") module.exports = { battleSimulation };
