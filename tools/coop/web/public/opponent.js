// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";

// One controller per match. Work in battle ticks, with stable unit IDs for
// ties. Both peers must make the same decisions regardless of frame rate,
// worker batch boundaries, camera position and the human seat they play.
function adaptiveOpponent(width, height, difficulty, limit) {
  const hard = difficulty === "Hard";
  const easy = difficulty === "Easy";
  const cadence = hard ? 10 : easy ? 30 : 20;
  const memory = new Map();
  const dist = (a, b) => (a.x - b.x) ** 2 + (a.y - b.y) ** 2;
  const point = (x, y) => ({
    x: Math.round(Math.max(0, Math.min(width - 1, x))),
    y: Math.round(Math.max(0, Math.min(height - 1, y))),
  });
  const best = (items, score) => {
    let result,
      high = -Infinity;
    for (const item of items) {
      const n = score(item);
      if (n > high) {
        result = item;
        high = n;
      }
    }
    return result;
  };
  const fighter = (t) => t?.speed && t.canAttack && !t.builder && !t.commander;
  const hits = (t, air) => t.weapons.some((w) => w.air === air);
  const value = (t) =>
    t.commander
      ? 110
      : t.builder
        ? 80
        : t.extracts || t.makesMetal || t.energyMake > 0
          ? 70
          : t.canAttack
            ? 45
            : 18;

  // Only the caller knows the simulation's visibility and ownership rules.
  // No enemy roster or live references survive the decision.
  function decide(tick, player, own, seen, bank, typeOf, issue) {
    const ready = own.filter((u) => u.done);
    if (!ready.length) return;
    let m = memory.get(player);
    if (!m) {
      const start = ready.find((u) => u.t.commander) || ready[0];
      m = {
        home: point(start.x, start.y),
        intel: new Map(),
        orders: new Map(),
        airUntil: 0,
        heavyUntil: 0,
      };
      memory.set(player, m);
    }
    const factories = ready.filter(
      (u) => !u.t.speed && u.t.builder && u.t.menu.length,
    );
    const base = factories[0] || ready.find((u) => u.t.commander) || m.home;
    const troops = ready.filter((u) => fighter(u.t));
    const ids = new Set(ready.map((u) => u.id));
    for (const id of m.orders.keys()) if (!ids.has(id)) m.orders.delete(id);
    for (const [id, spot] of m.intel)
      if (tick >= spot.expires || troops.some((u) => dist(u, spot) < 120 ** 2))
        m.intel.delete(id);
    for (const e of seen) {
      if (e.t.flies && e.t.canAttack) m.airUntil = tick + 450;
      if (!e.t.speed && e.t.canAttack) m.heavyUntil = tick + 600;
      if (!e.t.speed || e.t.commander)
        m.intel.set(e.id, {
          ...point(e.x, e.y),
          priority: value(e.t),
          expires: tick + (e.t.speed ? 1800 : 2400),
        });
    }
    const bases = [
      base,
      ...factories.slice(1),
      ...ready.filter((u) => u.t.commander),
    ];
    const threatened = seen.filter(
      (e) => e.t.canAttack && bases.some((b) => dist(e, b) < 720 ** 2),
    );
    const alarm = threatened.length > 0;
    const protectedTargets = new Set(threatened);
    const counts = new Map();
    for (const u of troops)
      counts.set(u.t.name, (counts.get(u.t.name) || 0) + 1);
    const antiAir = troops.filter((u) => hits(u.t, true)).length;
    const needsAir = tick < m.airUntil && antiAir * 4 <= troops.length;
    const low = bank.metal < 100 || bank.energy < 160;
    let room = limit - own.length;
    for (const factory of factories) {
      if (room <= 0 || factory.busy) continue;
      const options = factory.t.menu
        .flat()
        .filter(Boolean)
        .map(typeOf)
        .filter(fighter);
      const pick = best(options, (t) => {
        const ground = hits(t, false);
        if (!ground && !needsAir) return -Infinity;
        const weapon = best(t.weapons, (w) => w.range);
        const efficiency = Math.min(80, (weapon.damage * 10) / weapon.reload);
        const cost = t.metal + t.energy / 60;
        const same = counts.get(t.name) || 0;
        return (
          (needsAir && hits(t, true) ? 300 : 0) +
          (tick < m.heavyUntil
            ? Math.min(weapon.range, 900) / 4
            : Math.min(weapon.range, 600) / 16) +
          (troops.length < 3
            ? Math.min(t.speed, 18) * 6
            : Math.min(t.hp, 2000) / 25) +
          efficiency -
          cost * (low || alarm ? 0.42 : 0.09) -
          (48 * same) / (1 + troops.length)
        );
      });
      // Leave the native builder and economy queues intact. Fill only
      // spare production capacity and respect normal resource spending.
      if (
        pick &&
        (alarm ||
          !low ||
          troops.length < 3 ||
          bank.metalProduced > bank.metalUsed)
      ) {
        issue(factory, "factoryadd", pick);
        room--;
      }
    }
    if (!troops.length) return;
    const scout = best(
      troops.filter((u) => hits(u.t, false)),
      (u) => u.t.speed * 10 + u.t.sight / 32 - u.t.metal / 80,
    );
    const focus = best(
      seen,
      (e) =>
        value(e.t) +
        (protectedTargets.has(e) ? 200 : 0) +
        (1 - e.hp / Math.max(1, e.max)) * 35 -
        Math.min(70, dist(base, e) / 1000000),
    );
    const known = best(
      m.intel.values(),
      (s) => s.priority - dist(base, s) / 3000000,
    );
    const wave = hard ? 2 : easy ? 5 : 3;
    // Search the opposite starting areas first, then sweep a staggered grid.
    // No start coordinates belonging to other players are read.
    const cycle = Math.floor(
      tick /
        Math.max(
          250,
          Math.ceil(
            (1.5 * Math.max(width, height)) / Math.max(1, scout?.t.speed || 1),
          ),
        ),
    );
    const x = m.home.x < width / 2 ? 0.84 : 0.16;
    const y = m.home.y < height / 2 ? 0.84 : 0.16;
    const sweep = (k) => {
      const n = (cycle + k) % 19;
      if (n === 0) return point(x * width, y * height);
      if (n === 1) return point(x * width, (1 - y) * height);
      if (n === 2) return point((1 - x) * width, y * height);
      const cell = ((n - 3) * 7 + player) % 16;
      return point(
        (((cell % 4) + 0.5) * width) / 4,
        ((Math.floor(cell / 4) + 0.5) * height) / 4,
      );
    };
    // When the main force has drawn the defenders, detach a few fast
    // units to pressure exposed infrastructure instead of piling on.
    const defenses = seen.filter((e) => e.t.canAttack && !e.t.speed);
    const raids =
      !alarm && !easy && troops.length >= 6
        ? seen.filter(
            (e) =>
              !e.t.speed &&
              (e.t.extracts || e.t.energyMake > 0 || e.t.builder) &&
              !defenses.some((d) => dist(d, e) < 420 ** 2),
          )
        : [];
    const raiders = new Set(
      raids.length
        ? troops
            .filter((u) => hits(u.t, false))
            .sort((a, b) => b.t.speed - a.t.speed || a.id - b.id)
            .slice(0, Math.min(4, Math.floor(troops.length / 3)))
        : [],
    );
    const weak = new Set(),
      damage = new Map();
    let index = 0;
    for (const u of troops) {
      const last = m.orders.get(u.id);
      const hurt = u.hp < u.max * (last?.retreat ? 0.55 : 0.24);
      const retreat = hurt && !alarm && dist(u, base) > 240 ** 2;
      const canTarget = (e) => hits(u.t, !!e.t.flies);
      let target;
      if (!retreat) {
        // Concentrate fire locally. Stop committing units to a target
        // once the group has enough damage assigned for its remaining HP.
        const raid =
          raiders.has(u) && best(raids, (e) => value(e.t) - dist(u, e) / 50000);
        const nearby = seen.filter(
          (e) => canTarget(e) && dist(u, e) < Math.max(520, u.t.sight) ** 2,
        );
        target =
          raid ||
          best(
            nearby,
            (e) =>
              value(e.t) +
              (e === focus ? 30 : 0) +
              40 * (1 - e.hp / Math.max(1, e.max)) -
              dist(u, e) / 8000 -
              (weak.has(e.id) ? 140 : 0),
          );
        if (
          !target &&
          focus &&
          canTarget(focus) &&
          (alarm || troops.length >= wave)
        )
          target = focus;
      }
      let dest = target;
      if (!dest) {
        if (retreat) dest = base;
        else if (alarm) dest = base;
        else if (!hits(u.t, false)) dest = base;
        else if (troops.length >= wave && known) dest = known;
        else if (u === scout || troops.length >= wave)
          dest = sweep(u === scout ? 1 : 0);
        else continue;
      }
      if (!target && dist(u, dest) < 90 ** 2) continue;
      if (target) {
        const assigned =
          (damage.get(target.id) || 0) +
          u.t.weapons
            .filter((w) => w.air === !!target.t.flies)
            .reduce((n, w) => n + w.damage, 0);
        damage.set(target.id, assigned);
        if (assigned >= target.hp) weak.add(target.id);
      }
      let goal =
        target ||
        point(
          dest.x + ((index % 5) - 2) * 24,
          dest.y + ((Math.floor(index / 5) % 5) - 2) * 24,
        );
      index++;
      // A scout making no progress may have run into water or a ridge.
      // Try an intermediate point off the line of travel, alternating sides.
      if (
        !target &&
        !retreat &&
        !alarm &&
        last?.origin &&
        tick - last.tick >= 60 &&
        dist(u, last.origin) < 32 ** 2 &&
        dist(u, dest) > 480 ** 2
      ) {
        const sign = (Math.floor(tick / 60) + u.id) % 2 ? 1 : -1;
        const scale =
          360 / Math.max(1, Math.abs(dest.x - u.x), Math.abs(dest.y - u.y));
        goal = point(
          u.x + sign * (dest.y - u.y) * scale,
          u.y - sign * (dest.x - u.x) * scale,
        );
        m.orders.set(u.id, { key: "detour", tick, retreat: false });
        issue(u, "move", goal);
        continue;
      }
      if (
        !target &&
        last?.key === "detour" &&
        tick - last.tick < 40 &&
        !alarm &&
        !retreat
      )
        continue;
      const key = target ? "attack" + target.id : goal.x + "," + goal.y;
      if (last?.key === key && tick - last.tick < 60) continue;
      issue(u, target ? "attack" : "move", goal);
      m.orders.set(u.id, {
        key,
        tick,
        retreat,
        origin: target ? null : point(u.x, u.y),
      });
    }
  }
  return { due: (tick) => tick % cadence === 1, decide };
}
if (typeof module !== "undefined") module.exports = { adaptiveOpponent };
