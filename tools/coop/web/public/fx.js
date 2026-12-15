// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The battlefield around the units, as the engine's renderer draws it from
// the player's own archives: the map's features and its metal, the shots,
// beams and explosions of the weapons' own effects, the wrecks the dead
// leave, the builders' nano-lathe spray, the units' sounds and the unit
// information panel. It only draws and plays: the battle's rules
// (battle.js) never read it. Shots there strike at once; here a shot flies
// to its target at its weapon's speed and bursts there, so the picture
// trails the rules by the flight.

// Game ticks a second, the unit GAF frame durations and particle steps
// are counted in.
const FX_TICKS_PER_SECOND = 30;
// FX.GAF plasma sprites a render type 4 weapon's color picks (kPlasmaSprites
// of src/app/runtime_world_draw.cpp).
const PLASMA_SPRITES = [
  "cannonshell",
  "plasmasm",
  "plasmamd",
  "ultrashell",
  "plasmasm",
];
// The renderer's projectile kinds (ProjectileRender of
// src/app/runtime_world_draw.cpp).
const RENDER = { laser: 0, lens: 2, plasma: 4, flame: 5, lightning: 7 };
// Lightning: segments of five map pixels, each end jittered by up to five,
// drawn twice (kLightningSegment and its neighbours).
const LIGHTNING_SEGMENT = 5,
  LIGHTNING_JITTER = 5,
  LIGHTNING_PASSES = 2;
// Nano-lathe spray (spawn_nano_outward and its constants in
// src/sim/effect-particles): five particles a tick, each stepping four map
// pixels a tick to a random point in the middle 3/11 of the target box, of
// palette colours 0xa1 on, two pixels square.
const NANO_STREAMS = 5,
  NANO_STEP = 4,
  NANO_PALETTE = 0xa1,
  NANO_SIDE = 2;
// Most shots, explosions, particles and wrecks kept for drawing; past
// them the oldest go first.
const SHOT_LIMIT = 800,
  BURST_LIMIT = 400,
  PARTICLE_LIMIT = 4000,
  WRECK_LIMIT = 600;
// Seconds a shot may fly at most, and a beam shows when its weapon gives
// no duration.
const FLIGHT_LIMIT = 1.5,
  BEAM_SECONDS = 0.12;

function battlefieldView(p, sim, me, catalog, difficulty) {
  const field = p.battlefield?.width ? p.battlefield : null;
  const effects = p.battlefield?.effects || null;
  const kinds = field?.kinds || [];
  const palette = effects?.palette || [];
  const rgb = (c) => (c ? `rgb(${c[0]},${c[1]},${c[2]})` : "#ffd27a");
  const num = (v, fallback = 0) => {
    const n = parseFloat(v);
    return Number.isFinite(n) ? n : fallback;
  };
  const shots = [],
    bursts = [],
    particles = [],
    wrecks = [],
    builders = new Map(),
    finished = new Map();
  let showMetal = false,
    metalCanvas = null,
    lastFrame = performance.now(),
    counts = { features: 0, shots: 0, bursts: 0, wrecks: 0, particles: 0 };
  const now = () => performance.now() / 1000;

  // The frame of a sheet showing `ticks` game ticks after it started, each
  // frame for its duration (advance of src/sim/sprite-animation); null
  // past the end of one that does not repeat.
  function frameAt(sheet, ticks, repeat) {
    const durations = sheet.duration.map((d) => Math.max(1, d));
    const total = durations.reduce((a, b) => a + b, 0) || 1;
    if (!repeat && ticks >= total) return null;
    let t = ((ticks % total) + total) % total;
    for (let f = 0; f < durations.length; f++) {
      if (t < durations[f]) return f;
      t -= durations[f];
    }
    return durations.length - 1;
  }
  function drawSheet(ctx, sheet, frame, sx, sy, scale, alpha = 1) {
    if (frame === null || !sheet?.canvas) return;
    const w = sheet.canvas.width,
      h = sheet.cell;
    if (alpha !== 1) ctx.globalAlpha = alpha;
    ctx.drawImage(
      sheet.canvas,
      0,
      frame * h,
      w,
      h,
      sx - sheet.originX * scale,
      sy - sheet.originY * scale,
      w * scale,
      h * scale,
    );
    if (alpha !== 1) ctx.globalAlpha = 1;
  }
  function drawModel(ctx, object, heading, sx, sy, scale, alpha = 1) {
    const art = unitArt.model(object, 0);
    if (!art) return false;
    const fw = art.canvas.width,
      fh = art.canvas.height / unitArt.HEADINGS,
      k = scale / unitArt.SAMPLES;
    if (alpha !== 1) ctx.globalAlpha = alpha;
    ctx.drawImage(
      art.canvas,
      0,
      heading * fh,
      fw,
      fh,
      sx - art.originX * k,
      sy - art.originY * k,
      fw * k,
      fh * k,
    );
    if (alpha !== 1) ctx.globalAlpha = 1;
    return true;
  }
  const headingOf = (dx, dy) =>
    (((Math.round((Math.atan2(-dx, dy) / (2 * Math.PI)) * unitArt.HEADINGS) %
      unitArt.HEADINGS) +
      unitArt.HEADINGS) %
      unitArt.HEADINGS) |
    0;

  // A feature kind drawn at a map point: its shadow then its picture
  // (plan_feature_draw of src/present/model/src/sprite_placement.cpp), or
  // its model.
  function drawFeature(ctx, def, sx, sy, scale, heading = 0, ticks = 0) {
    if (def.object) return drawModel(ctx, def.object, heading, sx, sy, scale);
    if (!def.filename || !def.seqname) return false;
    const animating = num(def.animating) !== 0;
    if (def.seqnameshad) {
      const shadow = unitArt.sheet(def.filename, def.seqnameshad);
      if (shadow)
        drawSheet(
          ctx,
          shadow,
          animating ? frameAt(shadow, ticks, true) : 0,
          sx,
          sy,
          scale,
          num(def.shadtrans) ? 0.5 : 1,
        );
    }
    const sheet = unitArt.sheet(def.filename, def.seqname);
    if (!sheet) return false;
    drawSheet(
      ctx,
      sheet,
      animating ? frameAt(sheet, ticks, true) : 0,
      sx,
      sy,
      scale,
      num(def.animtrans) ? 0.6 : 1,
    );
    return true;
  }
  // The metal map in one pixel a plot, brighter for more metal: the
  // schema's SurfaceMetal. The plots a metal feature paints are drawn with
  // the feature, lifted as its picture is.
  function metalPicture() {
    if (metalCanvas || !field) return metalCanvas;
    const surface =
      Math.max(
        0,
        parseInt(
          (
            p.scenario.schemas.find((s) => s.type === difficulty) ||
            p.scenario.schemas[0]
          )?.surfacemetal,
        ) || 0,
      ) & 255;
    metalCanvas = document.createElement("canvas");
    metalCanvas.width = field.width;
    metalCanvas.height = field.height;
    const image = new ImageData(field.width, field.height);
    for (let at = 0; at < field.metal.length; at++) {
      if (field.metal[at] >= 0) continue;
      const value = surface;
      if (!value) continue;
      image.data[at * 4] = 90 + (value >> 1);
      image.data[at * 4 + 1] = 200;
      image.data[at * 4 + 2] = 255;
      image.data[at * 4 + 3] = 40 + Math.round((value / 255) * 170);
    }
    metalCanvas.getContext("2d").putImageData(image, 0, 0);
    return metalCanvas;
  }

  const soundsOf = (u) => {
    const category = effects?.units?.[u.name]?.soundcategory;
    return category ? effects.sounds?.[category.toLowerCase()] : null;
  };
  // Whether a map point is in the view, for the near or far volume.
  let view = null;
  const inView = (pt) =>
    !view ||
    (Math.abs(pt.x - view.x) <= view.width / view.scale / 2 &&
      Math.abs(pt.y - view.y) <= view.height / view.scale / 2);
  function unitSound(u, event) {
    const choices = soundsOf(u)?.[event];
    if (choices?.length) taSounds.play(choices[0], inView(u));
  }
  function explode(weapon, at) {
    if (!weapon) return;
    if (weapon.explosiongaf && weapon.explosionart) {
      bursts.push({
        x: at.x,
        y: at.y,
        archive: weapon.explosiongaf,
        sequence: weapon.explosionart,
        start: now(),
      });
      if (bursts.length > BURST_LIMIT) bursts.shift();
    }
    if (weapon.soundhit) taSounds.play(weapon.soundhit, inView(at));
  }

  // One battle tick's events: the shots fired, the dead, the builders at
  // work and what they finished.
  function step() {
    const t = now();
    for (const [u, target, , k] of sim.shots) {
      const id = u.t.weapons[k ?? 0]?.id;
      const weapon = effects?.weapons?.[id] || null;
      if (!sim.visible(u, me) && !sim.visible(target, me)) continue;
      const from = { x: u.x, y: u.y },
        to = { x: target.x, y: target.y };
      const distance = Math.hypot(to.x - from.x, to.y - from.y);
      const type = weapon ? num(weapon.rendertype) : RENDER.laser;
      const beam = weapon ? num(weapon.beamweapon) !== 0 : true;
      const speed = Math.max(60, num(weapon?.weaponvelocity, 400));
      const flight = beam
        ? Math.max(0.05, num(weapon?.duration, BEAM_SECONDS))
        : Math.min(FLIGHT_LIMIT, Math.max(0.05, distance / speed));
      shots.push({
        from,
        to,
        weapon,
        type,
        beam,
        start: t,
        flight,
        speed,
        ballistic: num(weapon?.ballistic) !== 0,
        heading: headingOf(to.x - from.x, to.y - from.y),
        colour: weapon ? effects.colours?.[num(weapon.color)] : null,
        colour2:
          weapon && num(weapon.color2)
            ? effects.colours?.[num(weapon.color2)]
            : null,
      });
      if (shots.length > SHOT_LIMIT) shots.shift();
      if (weapon?.soundstart) taSounds.play(weapon.soundstart, inView(from));
    }
    for (const u of sim.dead) {
      const info = effects?.units?.[u.name];
      // The rules keep no cause of death, so every unit bursts as its
      // ExplodeAs weapon, a self-destruct too.
      const weapon =
        effects?.weapons?.[String(info?.explodeas || "").toLowerCase()];
      if (weapon) explode(weapon, u);
      else bursts.push({ x: u.x, y: u.y, start: now() });
      // A finished unit leaves its wreck (Corpse); a frame leaves none.
      const corpse = info?.corpse?.toLowerCase();
      const def = corpse && effects.features?.[corpse];
      if (u.done && def) {
        wrecks.push({
          x: u.x,
          y: u.y,
          def,
          heading: u.speed ? headingOf(u.dx, u.dy) : 0,
          name: corpse,
        });
        if (wrecks.length > WRECK_LIMIT) wrecks.shift();
      }
    }
    // Builders at work: a mobile builder at its frame, a factory at its
    // build; and the builds they finish.
    builders.clear();
    for (const u of sim.units) {
      if (!u.t.builder || !u.done) continue;
      let target = null,
        work = null;
      const order = u.queue[0];
      if (u.speed && order?.op === "build" && order.frame) {
        const frame = sim.live(order.frame);
        if (frame && !frame.done) {
          const s = sim.site(frame.t, frame);
          target = s;
          work = frame.id;
        }
      } else if (!u.speed && u.making) {
        const half = 8;
        target = {
          left: u.x - half,
          right: u.x + half,
          top: u.y - half,
          bottom: u.y + half,
        };
        work = u.making;
      }
      const before = finished.get(u.id);
      if (u.i === me && before !== undefined && before !== work) {
        // A frame finished, or a factory's build left the line.
        const done =
          typeof before === "number" ? !!sim.live(before)?.done : true;
        if (done) unitSound(u, "unitcomplete");
      }
      if (work) finished.set(u.id, work);
      else finished.delete(u.id);
      if (target && sim.visible(u, me)) builders.set(u.id, { u, target });
    }
  }

  // Features, wrecks and the metal map, under the units.
  // Screen points of map points or numbers, for the view.
  function screen(ctx, v) {
    const at = (a) => (typeof a === "number" ? a : a.x);
    const down = (a) => (typeof a === "number" ? a : a.y);
    return [
      (a) => (at(a) - v.x) * v.scale + ctx.canvas.width / 2,
      (a) => (down(a) - v.y) * v.scale + ctx.canvas.height / 2,
    ];
  }
  function under(ctx, v, extractor = false) {
    const [X, Y] = screen(ctx, v);
    view = v;
    const scale = v.scale,
      w = ctx.canvas.width,
      h = ctx.canvas.height;
    const ticks = Math.floor(now() * FX_TICKS_PER_SECOND);
    const left = v.x - w / scale / 2 - 64,
      right = v.x + w / scale / 2 + 64,
      top = v.y - h / scale / 2 - 64,
      bottom = v.y + h / scale / 2 + 96;
    let drawn = 0;
    if (field)
      for (const [kind, cx, cz, lift] of field.features) {
        const def = kinds[kind];
        if (!def) continue;
        const mx = cx * 16 + num(def.footprintx) * 8,
          my = cz * 16 + num(def.footprintz) * 8 - lift;
        if (mx < left || mx > right || my < top || my > bottom) continue;
        if (drawFeature(ctx, def, X(mx), Y(my), scale, 0, ticks)) drawn++;
      }
    let wrecksDrawn = 0;
    for (const wreck of wrecks) {
      if (
        wreck.x < left ||
        wreck.x > right ||
        wreck.y < top ||
        wreck.y > bottom
      )
        continue;
      if (
        drawFeature(
          ctx,
          wreck.def,
          X(wreck.x),
          Y(wreck.y),
          scale,
          wreck.heading,
          ticks,
        )
      )
        wrecksDrawn++;
    }
    if ((showMetal || extractor) && metalPicture()) {
      ctx.save();
      ctx.imageSmoothingEnabled = false;
      ctx.drawImage(
        metalCanvas,
        X(0),
        Y(0),
        field.width * 16 * scale,
        field.height * 16 * scale,
      );
      for (const [kind, cx, cz, lift] of field.features) {
        const def = kinds[kind];
        if (!num(def?.indestructible) || !num(def?.metal)) continue;
        const fx = num(def.footprintx),
          fz = num(def.footprintz);
        for (let z = cz; z < cz + fz && z < field.height; z++)
          for (let c = cx; c < cx + fx && c < field.width; c++) {
            const value = field.metal[z * field.width + c];
            if (value <= 0) continue;
            ctx.fillStyle = `rgba(${90 + (value >> 1)},200,255,${(40 + (value / 255) * 170) / 255})`;
            ctx.fillRect(X(c * 16), Y(z * 16 - lift), 16 * scale, 16 * scale);
          }
      }
      ctx.restore();
    }
    counts.features = drawn;
    counts.wrecksDrawn = wrecksDrawn;
  }

  // Shots, explosions and spray, over the units.
  function over(ctx, v, placing) {
    const [X, Y] = screen(ctx, v);
    view = v;
    const scale = v.scale,
      t = now();
    const dt = Math.min(0.25, Math.max(0, t - lastFrame / 1000));
    lastFrame = t * 1000;
    ctx.save();
    // Shots.
    for (let j = shots.length - 1; j >= 0; j--) {
      const s = shots[j];
      const age = t - s.start;
      if (age >= s.flight) {
        shots.splice(j, 1);
        explode(s.weapon, s.to);
        continue;
      }
      const f = age / s.flight;
      const dx = s.to.x - s.from.x,
        dy = s.to.y - s.from.y;
      const head = {
        x: s.from.x + dx * (s.beam ? 1 : f),
        y: s.from.y + dy * (s.beam ? 1 : f),
      };
      const arc = s.ballistic
        ? Math.sin(Math.PI * f) * Math.hypot(dx, dy) * 0.2
        : 0;
      if (s.type === RENDER.laser || !s.weapon) {
        // A laser runs from where it is back toward its origin, the
        // secondary colour beside it (ProjectileRender::laser).
        const length = s.beam
          ? 1
          : Math.min(1, (s.speed * 0.04) / Math.hypot(dx, dy));
        const tail = {
          x: head.x - dx * (s.beam ? 1 : length),
          y: head.y - dy * (s.beam ? 1 : length),
        };
        ctx.lineWidth = Math.max(1, scale * 1.5);
        if (s.colour2) {
          ctx.strokeStyle = rgb(s.colour2);
          ctx.beginPath();
          ctx.moveTo(X(head) + 1, Y(head) - 1);
          ctx.lineTo(X(tail) + 1, Y(tail) - 1);
          ctx.stroke();
        }
        ctx.strokeStyle = rgb(s.colour);
        ctx.beginPath();
        ctx.moveTo(X(head), Y(head));
        ctx.lineTo(X(tail), Y(tail));
        ctx.stroke();
      } else if (s.type === RENDER.lightning) {
        const segments = Math.floor(Math.hypot(dx, dy) / LIGHTNING_SEGMENT);
        ctx.strokeStyle = rgb(s.colour);
        ctx.lineWidth = Math.max(1, scale);
        for (let pass = 0; pass < LIGHTNING_PASSES; pass++) {
          ctx.beginPath();
          ctx.moveTo(X(s.from), Y(s.from));
          for (let k = 1; k <= segments; k++) {
            const jitter = () => (Math.random() * 2 - 1) * LIGHTNING_JITTER;
            ctx.lineTo(
              X(s.from.x + (dx * k) / segments + jitter()),
              Y(s.from.y + (dy * k) / segments + jitter()),
            );
          }
          ctx.stroke();
        }
      } else if (s.type === RENDER.plasma || s.type === RENDER.flame) {
        const name =
          s.type === RENDER.flame
            ? "flamestream"
            : PLASMA_SPRITES[num(s.weapon.color)];
        const sheet = name && unitArt.sheet("fx", name);
        if (sheet) {
          // Plasma cycles its frames; a flame grows through them as it
          // flies.
          const frame =
            s.type === RENDER.flame
              ? Math.min(sheet.frames - 1, Math.floor(f * sheet.frames))
              : Math.floor(age * FX_TICKS_PER_SECOND) % sheet.frames;
          drawSheet(ctx, sheet, frame, X(head), Y(head) - arc * scale, scale);
        } else dot(ctx, X(head), Y(head) - arc * scale, scale);
      } else if (s.weapon.model) {
        // A missile, rocket or bomb: the weapon's own model, turned toward
        // its target.
        if (
          !drawModel(
            ctx,
            s.weapon.model,
            s.heading,
            X(head),
            Y(head) - arc * scale,
            scale,
          )
        )
          dot(ctx, X(head), Y(head) - arc * scale, scale);
      } else dot(ctx, X(head), Y(head) - arc * scale, scale);
    }
    // Explosions: the sequence once through; without one, a flash.
    for (let j = bursts.length - 1; j >= 0; j--) {
      const b = bursts[j];
      const ticks = Math.floor((t - b.start) * FX_TICKS_PER_SECOND);
      const sheet = b.archive && unitArt.sheet(b.archive, b.sequence);
      if (sheet) {
        const frame = frameAt(sheet, ticks, false);
        if (frame === null) {
          bursts.splice(j, 1);
          continue;
        }
        drawSheet(ctx, sheet, frame, X(b), Y(b), scale);
      } else if (
        ticks > 20 ||
        (b.archive &&
          unitArt.sheet(b.archive, b.sequence) === null &&
          ticks > 20)
      ) {
        bursts.splice(j, 1);
      } else if (!b.archive || ticks < 8) {
        ctx.fillStyle = `rgba(255,${180 - ticks * 15},60,${1 - ticks / 10})`;
        ctx.beginPath();
        ctx.arc(
          X(b),
          Y(b),
          Math.max(2, (4 + ticks * 2) * scale),
          0,
          Math.PI * 2,
        );
        ctx.fill();
      }
    }
    // Nano spray from each builder at work.
    for (const { u, target } of builders.values()) {
      const n = Math.min(
        12,
        Math.round(dt * FX_TICKS_PER_SECOND * NANO_STREAMS),
      );
      for (let k = 0; k < n; k++) {
        const wide = target.right - target.left,
          deep = target.bottom - target.top;
        const to = {
          x: target.left + wide * (4 / 11 + (Math.random() * 3) / 11),
          y: target.top + deep * (4 / 11 + (Math.random() * 3) / 11),
        };
        particles.push({
          x: u.x,
          y: u.y,
          to,
          colour: NANO_PALETTE + (k % 7),
          steps: Math.ceil(Math.hypot(to.x - u.x, to.y - u.y) / NANO_STEP),
          age: 0,
        });
      }
    }
    while (particles.length > PARTICLE_LIMIT) particles.shift();
    const advance = dt * FX_TICKS_PER_SECOND;
    const side = Math.max(1, NANO_SIDE * scale);
    for (let j = particles.length - 1; j >= 0; j--) {
      const q = particles[j];
      q.age += advance;
      const f = Math.min(1, q.age / Math.max(1, q.steps));
      if (f >= 1) {
        particles.splice(j, 1);
        continue;
      }
      // Each step cycles the colour's low nibble through 1 to 7.
      const colour =
        (q.colour & 0xf0) |
        ((((q.colour & 15) - 1 + Math.floor(q.age)) % 7) + 1);
      ctx.fillStyle = rgb(palette[colour]) || "#7dffa0";
      const px = q.x + (q.to.x - q.x) * f,
        py = q.y + (q.to.y - q.y) * f;
      ctx.fillRect(X(px), Y(py), side, side);
    }
    // An extractor being placed: the metal it would take there.
    if (placing?.extracts && sim.extraction) {
      const rate = sim.extraction(placing.t, placing.at.x, placing.at.y);
      ctx.fillStyle = "#e8f6ff";
      ctx.font = "bold 13px system-ui";
      ctx.textAlign = "center";
      ctx.fillText(
        "+" + rate.toFixed(rate < 10 ? 2 : 1) + " metal",
        X(placing.at),
        Y(placing.at) - 18,
      );
    }
    ctx.restore();
    counts.shots = shots.length;
    counts.bursts = bursts.length;
    counts.particles = particles.length;
  }
  function dot(ctx, sx, sy, scale) {
    ctx.fillStyle = "#ffe9a0";
    ctx.fillRect(
      sx - 1,
      sy - 1,
      Math.max(2, 2 * scale),
      Math.max(2, 2 * scale),
    );
  }

  // The information panel for the selected unit, as the game's bottom bar
  // gives it: picture, name and description, health, its economy, its
  // weapons and what it builds.
  let panelFor = null;
  function panel(box, u, count) {
    if (!box) return;
    if (!u || count !== 1) {
      box.hidden = true;
      panelFor = null;
      return;
    }
    box.hidden = false;
    if (panelFor !== u.id || !box.querySelector("canvas")) {
      panelFor = u.id;
      box.replaceChildren();
      const art = unitArt.picture(u.name);
      if (art) {
        const icon = document.createElement("canvas");
        icon.width = art.canvas.width;
        icon.height = art.canvas.height;
        icon.getContext("2d").drawImage(art.canvas, 0, 0);
        box.append(icon);
      } else box.append(document.createElement("i"));
      const text = document.createElement("div");
      const title = document.createElement("b");
      title.textContent = u.title;
      const about = document.createElement("small");
      about.textContent = u.t.description || "";
      const health = document.createElement("meter");
      health.className = "health";
      const figures = document.createElement("span");
      figures.className = "figures";
      text.append(title, about, health, figures);
      const lines = document.createElement("ul");
      for (const w of u.t.weapons) {
        const named = catalog?.weapons?.[w.id]?.name || w.id || "Weapon";
        const li = document.createElement("li");
        li.textContent =
          named +
          " · range " +
          Math.round(w.range) +
          " · " +
          Math.round(w.damage) +
          " damage every " +
          (w.reload / 10).toFixed(1) +
          " s";
        lines.append(li);
      }
      const menu = u.t.menu.flat();
      if (menu.length) {
        const li = document.createElement("li");
        li.textContent =
          "Builds " +
          menu.length +
          ": " +
          menu
            .slice(0, 12)
            .map((n) => sim.typeOf(n).title)
            .join(", ") +
          (menu.length > 12 ? "…" : "");
        lines.append(li);
      }
      text.append(lines);
      box.append(text);
    }
    const health = box.querySelector("meter");
    health.max = u.max;
    health.value = Math.max(0, u.hp);
    health.low = u.max * 0.34;
    health.high = u.max * 0.67;
    health.optimum = u.max;
    const parts = [Math.ceil(Math.max(0, u.hp)) + " / " + u.max + " health"];
    if (!u.done) parts.push(Math.floor(u.progress * 100) + "% built");
    if (u.metalMake) parts.push("+" + u.metalMake.toFixed(2) + " metal/s");
    const energy = u.t.energyMake - u.t.energyUse;
    if (energy)
      parts.push((energy > 0 ? "+" : "") + energy.toFixed(1) + " energy/s");
    if (u.t.worker) parts.push("build power " + u.t.worker);
    box.querySelector(".figures").textContent = parts.join(" · ");
  }

  // The page's parts: the panel under the selection's line, and the Metal
  // and sound controls among the commands.
  function mount(repaint) {
    const picked = document.getElementById("picked");
    let box = document.getElementById("unitInfo");
    if (!box && picked) {
      box = document.createElement("div");
      box.id = "unitInfo";
      box.className = "unitInfo";
      box.hidden = true;
      picked.after(box);
    }
    const commands = document.querySelector("#live .commands");
    let button = document.getElementById("metalMap");
    if (commands && !button) {
      button = document.createElement("button");
      button.id = "metalMap";
      button.textContent = "Metal";
      button.title = "Show the map's metal";
      commands.append(button);
      const control = taSounds.control();
      if (control) commands.append(control);
    }
    if (button) {
      button.classList.toggle("on", showMetal);
      button.onclick = () => {
        button.classList.toggle("on", (showMetal = !showMetal));
        repaint();
      };
    }
  }

  return {
    mount,
    effects: !!effects,
    step,
    under,
    over,
    panel,
    selected: (u) => u && unitSound(u, "select"),
    ordered: (u) => u && unitSound(u, "ok"),
    toggleMetal() {
      showMetal = !showMetal;
      return showMetal;
    },
    get metalShown() {
      return showMetal;
    },
    set metalShown(on) {
      showMetal = !!on;
    },
    status: () => ({
      ...counts,
      featuresPlaced: field?.features.length || 0,
      shotsLive: shots.length,
      wrecks: wrecks.length,
      wreckAt: wrecks.length ? [wrecks[0].x, wrecks[0].y] : null,
      builders: builders.size,
    }),
  };
}
