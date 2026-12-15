// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The units' pictures in this browser: build pictures, models drawn in
// sixteen headings, and the game's pointers, each asked of the worker once
// and kept as a canvas. Until one arrives, or when the archives hold none,
// the battle draws the tactical symbol and the menu a plain button.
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
  let held = new Map(),
    post = null,
    serial = 0;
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
    // A new worker: forget everything the last one drew.
    reset(send) {
      held = new Map();
      post = send;
      serial++;
    },
    receive(answer) {
      if (answer.serial !== serial) return;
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
      if (!image) held.get(key).ready = false;
      this.changed?.();
    },
    // A unit's build picture canvas, or null for now.
    picture: (unit) => ask("picture:" + unit, { picture: unit }),
    // A model's headings in one canvas, or null for now.
    model: (object, team) =>
      ask("model:" + object + ":" + team, { model: object, team }),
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
