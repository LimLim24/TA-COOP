// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The units' pictures in this browser: build pictures, models drawn in
// sixteen headings, and the game's pointers, each asked of the worker once
// and kept as a canvas. Until one arrives, or when the archives hold none,
// the battle draws the tactical symbol and the menu a plain button.
//
// On the engine's simulation a unit's model is drawn as its script poses
// it instead (pose below): the reader draws the model with each piece
// placed, turned, shown or hidden as the engine's snapshot gives it, and
// the whole turned by the unit's heading, bank and pitch, through the
// engine's own transforms and projection (reader/units.hpp paint_posed).
// A picture is kept for each distinct pose, so units standing alike share
// one and a unit whose script moves nothing is drawn again only when it
// turns; only units on screen are asked for. A unit shows its last picture
// until its next arrives.
const unitArt = (() => {
  // Map pixels a model image pixel: the worker draws two samples a pixel.
  const SAMPLES = 2;
  const HEADINGS = 16;
  // The pointers the battle shows (cursors.gaf's sequences).
  const POINTERS = [
    "cursornormal",
    "cursorselect",
    "cursormove",
    "cursorattack",
    "cursortoofar",
    "cursordefend",
    "cursorpatrol",
  ];
  // Posed pictures kept, the most asked for at once, and the poses one
  // request carries.
  let POSES_KEPT = 1500;
  const POSE_REQUESTS = 2,
    POSES_PER_REQUEST = 32;
  // The engine's model drawing keeps a unit's root turn until a word of it
  // moves this far (shift_threshold of src/present/model), 65536 a turn.
  const SHIFT_THRESHOLD = 8;
  let held = new Map(),
    post = null,
    serial = 0;
  // key -> { bitmap, originX, originY, samples } or { missing: true }.
  let posed = new Map(),
    // Each unit's root turn, last picture and its time: id -> state.
    poseOf = new Map(),
    // Poses to ask for, the latest a unit, and the keys asked for.
    poseWanted = new Map(),
    poseAsked = new Set(),
    poseRequests = 0;
  function keepPose(key, entry) {
    posed.delete(key);
    posed.set(key, entry);
    while (posed.size > POSES_KEPT) {
      const [oldest, gone] = posed.entries().next().value;
      posed.delete(oldest);
      gone.bitmap?.close?.();
    }
  }
  function askPoses() {
    while (poseRequests < POSE_REQUESTS && poseWanted.size && post) {
      const list = [];
      for (const [id, want] of poseWanted) {
        poseWanted.delete(id);
        if (posed.has(want.key) || poseAsked.has(want.key)) continue;
        poseAsked.add(want.key);
        list.push(want);
        if (list.length >= POSES_PER_REQUEST) break;
      }
      if (!list.length) return;
      poseRequests++;
      post({ poses: { serial, list } });
    }
  }
  function canvasOf(image) {
    const canvas = document.createElement("canvas");
    canvas.width = image.width;
    canvas.height = image.height;
    canvas
      .getContext("2d")
      .putImageData(
        new ImageData(
          new Uint8ClampedArray(image.rgba),
          image.width,
          image.height,
        ),
        0,
        0,
      );
    return canvas;
  }
  // Cache just the headings actually displayed. Four finishes can share
  // the original atlas without keeping four complete copies of every sheet.
  const frames = new Map(),
    pictureOwners = new Map();
  let framePixels = 0,
    sheetId = 0;
  function heading(art, index, finish) {
    const w = art.canvas.width,
      h = art.canvas.height / HEADINGS;
    if (!w || !Number.isInteger(h) || h <= 0 || w * h > 1048576) return null;
    art.sheetId ??= ++sheetId;
    const key = art.sheetId + "/" + index + "/" + finish;
    if (frames.has(key)) {
      const hit = frames.get(key);
      frames.delete(key);
      frames.set(key, hit);
      return hit;
    }
    const pixels = art.canvas.getContext("2d").getImageData(0, index * h, w, h);
    surfaceDetail(pixels.data, w, h, finish);
    const canvas = document.createElement("canvas");
    canvas.width = w;
    canvas.height = h;
    canvas.getContext("2d").putImageData(pixels, 0, 0);
    frames.set(key, canvas);
    framePixels += w * h;
    while (framePixels > 4194304 || frames.size > 1024) {
      const [oldest, old] = frames.entries().next().value;
      frames.delete(oldest);
      framePixels -= old.width * old.height;
    }
    return canvas;
  }

  // Identify shared placeholder pictures regardless of request order.
  function recordPicture(unit, image) {
    let hash = 2166136261;
    for (const byte of image.rgba) hash = Math.imul(hash ^ byte, 16777619);
    const signature = image.width + "/" + image.height + "/" + hash;
    const original = pictureOwners.get(signature);
    if (original && original !== unit) {
      held.get("picture:" + original).duplicate = true;
      held.get("picture:" + unit).duplicate = true;
    } else pictureOwners.set(signature, unit);
  }
  function portrait(unit, remastered, object) {
    const key = "picture:" + unit;
    const source = ask(key, { picture: unit });
    if (!remastered) return source;
    const entry = held.get(key);
    if (!source && !entry.missing) return null;
    if (object && (entry.duplicate || entry.missing)) {
      if (entry.preview) return entry.preview;
      const art = ask("model:" + object + ":0", { model: object, team: 0 });
      if (art) {
        const model = heading(art, 2, 1);
        if (model) {
          const canvas = document.createElement("canvas");
          canvas.width = canvas.height = 128;
          const ctx = canvas.getContext("2d");
          const light = ctx.createRadialGradient(52, 45, 0, 64, 64, 86);
          light.addColorStop(0, "#58666c");
          light.addColorStop(1, "#10191c");
          ctx.fillStyle = light;
          ctx.fillRect(0, 0, 128, 128);
          const scale = 112 / Math.max(model.width, model.height);
          const w = model.width * scale,
            h = model.height * scale;
          ctx.imageSmoothingQuality = "high";
          ctx.shadowColor = "#000a";
          ctx.shadowBlur = 6;
          ctx.shadowOffsetY = 5;
          ctx.drawImage(model, (128 - w) / 2, (128 - h) / 2, w, h);
          entry.preview = { canvas };
          return entry.preview;
        }
      }
    }
    if (
      !source ||
      !source.canvas.width ||
      !source.canvas.height ||
      source.canvas.width > 256 ||
      source.canvas.height > 256
    )
      return source;
    if (!entry.enlarged) {
      const canvas = document.createElement("canvas");
      const w = (canvas.width = source.canvas.width * 2),
        h = (canvas.height = source.canvas.height * 2);
      const ctx = canvas.getContext("2d");
      ctx.imageSmoothingQuality = "high";
      ctx.drawImage(source.canvas, 0, 0, w, h);
      const pixels = ctx.getImageData(0, 0, w, h);
      surfaceDetail(pixels.data, w, h, 0);
      ctx.putImageData(pixels, 0, 0);
      entry.enlarged = { canvas };
    }
    return entry.enlarged;
  }
  function ask(key, want) {
    const known = held.get(key);
    if (known) return known.ready ? known : null;
    held.set(key, { ready: false });
    post?.({ art: { ...want, serial } });
    return null;
  }
  return {
    SAMPLES,
    HEADINGS,
    // How many poses' pictures are kept, for the checks.
    get posesKept() {
      return POSES_KEPT;
    },
    set posesKept(n) {
      POSES_KEPT = Math.max(1, n | 0);
    },
    // A new worker: forget everything the last one drew.
    reset(send) {
      frames.clear();
      pictureOwners.clear();
      framePixels = 0;
      held = new Map();
      for (const entry of posed.values()) entry.bitmap?.close?.();
      posed = new Map();
      poseOf = new Map();
      poseWanted = new Map();
      poseAsked = new Set();
      poseRequests = 0;
      post = send;
      serial++;
      if (typeof taSounds !== "undefined") taSounds.reset();
    },
    receivePoses(answer) {
      if (answer.serial !== serial) return;
      poseRequests = Math.max(0, poseRequests - 1);
      for (const { key, image } of answer.answers) {
        poseAsked.delete(key);
        keepPose(key, image ? { ...image } : { missing: true });
      }
      askPoses();
      this.changed?.();
    },
    // A unit's model as the engine's snapshot poses it: { bitmap, originX,
    // originY, samples } (the picture `samples` pixels a map pixel, its
    // anchor over the unit's place), the unit's last picture while this
    // pose is being drawn, or null. `e` is the unit's snapshot record
    // (engine_host.js): its root turn and piece words. `every` is the
    // least milliseconds between two new pictures of the unit, so that a
    // far view, where the motion barely shows, asks for few.
    pose(id, object, team, e, samples, every = 0, now = 0, finish = 0) {
      if (!e.poseWords || !post) return null;
      let unit = poseOf.get(id);
      if (
        !unit ||
        unit.object !== object ||
        unit.finish !== finish ||
        unit.team !== team
      ) {
        unit = { object, finish, team, root: e.root, last: null, at: -1e9 };
        poseOf.set(id, unit);
      }
      // A new root turn once a word of it moved shift_threshold or more.
      const turn = e.root;
      if (
        turn.some(
          (w, k) =>
            Math.abs((((w - unit.root[k]) << 16) >> 16) | 0) >= SHIFT_THRESHOLD,
        )
      )
        unit.root = turn;
      // A picture the cache let go is closed (an ImageBitmap of no size):
      // drawing it throws, so the unit waits for its next one.
      if (unit.last?.bitmap && !unit.last.bitmap.width) unit.last = null;
      if (unit.last && unit.last.samples === samples && now - unit.at < every)
        return unit.last;
      const key =
        finish +
        "/" +
        object +
        "/" +
        team +
        "/" +
        samples +
        "/" +
        unit.root.join(",") +
        "/" +
        e.poseWords.join(",");
      unit.wanted = key;
      const known = posed.get(key);
      if (known) {
        posed.delete(key);
        posed.set(key, known);
        if (known.missing) return unit.last;
        unit.last = { ...known, samples };
        unit.at = now;
        return unit.last;
      }
      if (!poseAsked.has(key))
        poseWanted.set(id, {
          key,
          object,
          team,
          samples,
          finish,
          root: unit.root,
          pieces: e.poseWords,
        });
      queueMicrotask(askPoses);
      return unit.last;
    },
    // Whether a unit's latest pose is still being drawn (for the checks).
    posing: (id) => {
      const unit = poseOf.get(id);
      return !!unit && unit.wanted !== undefined && !posed.has(unit.wanted);
    },
    // Forgets the units no longer in the battle.
    keepPosesOf(ids) {
      for (const id of poseOf.keys()) if (!ids.has(id)) poseOf.delete(id);
    },
    receive(answer) {
      if (answer.serial !== serial) return;
      if (answer.sound !== undefined) {
        held.delete("sound:" + answer.sound);
        if (typeof taSounds !== "undefined")
          taSounds.receive(answer.sound, answer.samples ?? null);
        return;
      }
      if (answer.sheet !== undefined) {
        const image = answer.image;
        held.set("sheet:" + answer.sheet + ":" + answer.sequence, {
          ready: !!image,
          canvas: image ? canvasOf(image) : null,
          originX: image?.originX,
          originY: image?.originY,
          frames: image?.frames || 1,
          duration: image?.duration || [],
          cell: image ? image.height / (image.frames || 1) : 0,
          missing: !image,
        });
        this.changed?.();
        return;
      }
      const key = answer.picture
        ? "picture:" + answer.picture
        : answer.model
          ? "model:" + answer.model + ":" + answer.team
          : "pointer:" + answer.pointer;
      const image = answer.image;
      held.set(key, {
        ready: !!image,
        canvas: image ? canvasOf(image) : null,
        originX: image?.originX,
        originY: image?.originY,
        url: null,
        missing: !image,
      });
      if (answer.picture && image) recordPicture(answer.picture, image);
      if (!image) held.get(key).ready = false;
      this.changed?.();
    },
    // A unit's build picture canvas, or null for now.
    picture: portrait,
    heading,
    // A model's headings in one canvas, or null for now.
    model: (object, team) =>
      ask("model:" + object + ":" + team, { model: object, team }),
    // A GAF sequence of anims/<archive>.gaf, its frames in cells stacked
    // in one canvas, or null for now or when there is none.
    sheet: (archive, sequence) =>
      archive && sequence
        ? ask("sheet:" + archive + ":" + sequence, {
            sheet: archive,
            sequence,
          })
        : null,
    // Asks for a sound's samples; taSounds receives them.
    sound(name) {
      post?.({ art: { sound: name, serial } });
    },
    // Whether a model has been asked for and the archives hold none.
    missing: (object, team) =>
      !!held.get("model:" + object + ":" + team)?.missing,
    // The CSS cursor value for a pointer, or the fallback.
    pointer(name, fallback) {
      const entry = ask("pointer:" + name, { pointer: name });
      if (!entry) return fallback;
      entry.url ??= entry.canvas.toDataURL();
      return `url(${entry.url}) ${entry.originX} ${entry.originY}, ${fallback}`;
    },
    preload() {
      for (const name of POINTERS) ask("pointer:" + name, { pointer: name });
    },
  };
})();
