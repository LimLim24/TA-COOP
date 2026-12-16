// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The calls into reader.wasm, for the page's worker and for
// tools/coop/web/check_reader.cjs under Node. A call that stops the module
// (a C++ throw, an out-of-memory) throws a WebAssembly.RuntimeError; the
// reader is then spent and the caller makes a new one.
const TaReader = (() => {
  const OUTCOMES = ["mounted", "not named", "rejected", "over limit"];
  // Most bytes read(path) returns; a larger file is read in ranges instead.
  const WHOLE_FILE_LIMIT = 64 * 1024 * 1024;
  const PIECE = 4 * 1024 * 1024;

  // module: a compiled WebAssembly.Module.
  // readLocal(file, at, bytes): fills bytes from the caller's file number
  // `file` at offset `at` and returns the count read.
  function create(module, readLocal) {
    const stub = () => 8;
    let x;
    const instance = new WebAssembly.Instance(module, {
      wasi_snapshot_preview1: { fd_seek: stub, fd_write: stub, fd_close: stub },
      local: {
        read: (file, at, ptr, n) =>
          readLocal(
            file >>> 0,
            at >>> 0,
            new Uint8Array(x.memory.buffer, ptr >>> 0, n >>> 0),
          ),
      },
    });
    x = instance.exports;
    x._initialize();
    const encoder = new TextEncoder(),
      decoder = new TextDecoder();
    // Calls fn(ptr, length, ...) with text copied into the module.
    function withText(texts, fn) {
      const held = texts.map((text) => {
        const bytes = encoder.encode(text);
        const at = x.alloc(bytes.length || 1);
        if (!at) throw Error("The reader is out of memory.");
        new Uint8Array(x.memory.buffer, at, bytes.length).set(bytes);
        return [at, bytes.length];
      });
      try {
        return fn(...held.flat());
      } finally {
        for (const [at] of held) x.release(at);
      }
    }
    // Reads a text the module gives through (dest, room) -> length.
    function text(give) {
      const length = give(0, 0);
      if (length < 0) return null;
      const at = x.alloc(length || 1);
      if (!at) throw Error("The reader is out of memory.");
      try {
        give(at, length);
        return decoder.decode(new Uint8Array(x.memory.buffer, at, length));
      } finally {
        x.release(at);
      }
    }
    const lines = (value) => (value ? value.split("\n").slice(0, -1) : []);
    return {
      // files: [{name, size}], numbered by position for readLocal.
      mount(files) {
        files.forEach((file, number) => {
          if (
            withText([file.name], (at, n) => x.offer(number, at, n, file.size))
          )
            throw Error("The reader refused the name " + file.name);
        });
        const count = x.mount();
        const mounted = [];
        for (let i = 0; i < count; i++)
          mounted.push(text((at, room) => x.mounted_name(i, at, room)));
        return {
          mounted,
          outcomes: files.map((_, number) => OUTCOMES[x.outcome(number)]),
          records: x.file_records(),
        };
      },
      // The decoded size of the file at a path, or -1.
      find: (path) => withText([path], (at, n) => x.find(at, n)),
      // Copy a bounded span. A malformed offset never reaches the Wasm ABI.
      range(path, offset, length) {
        if (
          !Number.isSafeInteger(offset) ||
          !Number.isSafeInteger(length) ||
          offset < 0 ||
          length <= 0 ||
          length > PIECE ||
          offset + length > this.find(path)
        )
          throw Error("Invalid terrain range.");
        return withText([path], (at, n) => {
          const buffer = x.alloc(length);
          if (!buffer) throw Error("Terrain buffer unavailable.");
          try {
            if (x.read(at, n, offset, buffer, length) !== length)
              throw Error("Incomplete terrain data.");
            return new Uint8Array(x.memory.buffer, buffer, length).slice();
          } finally {
            x.release(buffer);
          }
        });
      },
      // The whole file at a path, or null when no mount holds one.
      read(path) {
        return withText([path], (at, n) => {
          const size = x.find(at, n);
          if (size < 0) return null;
          if (size > WHOLE_FILE_LIMIT)
            throw Error(path + " is too large to read whole.");
          const out = new Uint8Array(size);
          const buffer = x.alloc(Math.min(size, PIECE) || 1);
          if (!buffer) throw Error("The reader is out of memory.");
          try {
            for (let done = 0; done < size;) {
              const got = x.read(
                at,
                n,
                done,
                buffer,
                Math.min(PIECE, size - done),
              );
              if (got <= 0)
                throw Error(
                  "Reading " +
                    path +
                    " failed: " +
                    text((to, room) => x.error_text(to, room)),
                );
              out.set(new Uint8Array(x.memory.buffer, buffer, got), done);
              done += got;
            }
          } finally {
            x.release(buffer);
          }
          return out;
        });
      },
      // A folder's file names matching an engine wildcard pattern.
      list: (folder, pattern) =>
        lines(
          withText([folder, pattern], (f, fn, p, pn) =>
            text((at, room) => x.list(f, fn, p, pn, at, room)),
          ),
        ),
      // The main menu's art: the lines menu_art.hpp describes, the pixels
      // they point into, and the bytes of each sound they name.
      menuArt() {
        if (x.menu_art()) return null;
        const lines = text((at, room) => x.menu_art_text(at, room));
        const pixels = new Uint8Array(
          x.memory.buffer,
          x.menu_art_pixels(),
          x.menu_art_pixel_bytes(),
        ).slice();
        const sounds = {};
        for (const [, kind, path] of lines.matchAll(/^sound\t(\w+)\t(.*)$/gm))
          sounds[kind] = this.read(path);
        return { text: lines, pixels, sounds };
      },
      // One side's in-game interface art: the lines reader/hud_art.hpp
      // describes and the pixels they point into, or null before a mount.
      hudArt(side) {
        if (withText([side], (at, n) => x.hud_art(at, n))) return null;
        const lines = text((at, room) => x.hud_art_text(at, room));
        const pixels = new Uint8Array(
          x.memory.buffer,
          x.hud_art_pixels(),
          x.hud_art_pixel_bytes(),
        ).slice();
        return { text: lines, pixels };
      },
      // A map's description and stored minimap; throws with the reason.
      picture(map) {
        const code = withText([map], (at, n) => x.picture(at, n));
        if (code) throw Error(text((at, room) => x.error_text(at, room)));
        const width = x.picture_width(),
          height = x.picture_height();
        const copy = (at, n) => new Uint8Array(x.memory.buffer, at, n).slice();
        const [missionName, planet, mapSize] = text((at, room) =>
          x.picture_text(at, room),
        ).split("\n");
        return {
          missionName,
          planet,
          mapSize,
          squaresWide: x.picture_squares_wide(),
          squaresHigh: x.picture_squares_high(),
          width,
          height,
          rgba: copy(x.picture_rgba(), width * height * 4),
          indices: copy(x.picture_indices(), width * height),
        };
      },
      // The units of the mounts: sides, unit fields, weapons and the build
      // menus (reader/units.hpp unit_catalog), parsed.
      unitCatalog() {
        const json = text((at, room) => x.unit_catalog(at, room));
        return json ? JSON.parse(json) : null;
      },
      // A unit's build picture, a model drawn in headings stacked top to
      // bottom, or one of the game's pointers: {width, height, originX,
      // originY, rgba}, or null when there is none.
      unitPicture: (unit) =>
        image(withText([unit], (at, n) => x.unit_picture(at, n))),
      unitModel: (object, team, headings, samples) =>
        image(
          withText([object], (at, n) =>
            x.unit_model(at, n, team, headings, samples),
          ),
        ),
      pointer: (name) => image(withText([name], (at, n) => x.pointer(at, n))),
      // A map's features and metal, and the effects catalog
      // (reader/battlefield.hpp battlefield_map and effects_catalog),
      // parsed; null when there are no mounts.
      battlefield(map) {
        const json = withText([map], (m, mn) =>
          text((at, room) => x.field_text(0, m, mn, at, room)),
        );
        return json ? JSON.parse(json) : null;
      },
      effects() {
        const json = withText([""], (m, mn) =>
          text((at, room) => x.field_text(1, m, mn, at, room)),
        );
        return json ? JSON.parse(json) : null;
      },
      // A GAF sequence of anims/<archive>.gaf, its frames stacked in cells:
      // {width, height, originX, originY, frames, duration, rgba}; or a
      // sound's samples: {rate, bits, channels, bytes}. Null when absent.
      sheet(archive, sequence) {
        const head = blob(0, archive + "\n" + sequence);
        return (
          head && { ...head, rgba: new Uint8ClampedArray(head.bytes.buffer) }
        );
      },
      sound: (name) => blob(1, name),
      // A model in one pose (reader/units.hpp paint_posed): `root` the
      // unit's [bank, heading, pitch] and `pieces` the engine snapshot's
      // piece words, eight a piece; the same image record, or null.
      unitPose(object, team, samples, root, pieces) {
        const at = x.alloc(pieces.length * 4 || 4);
        if (!at) throw Error("The reader is out of memory.");
        try {
          new Int32Array(x.memory.buffer, at, pieces.length).set(pieces);
          return image(
            withText([object], (name, n) =>
              x.unit_pose(
                name,
                n,
                team,
                samples,
                root[0],
                root[1],
                root[2],
                at,
                pieces.length >> 3,
              ),
            ),
          );
        } finally {
          x.release(at);
        }
      },
    };
    function blob(kind, name) {
      if (withText([name], (at, n) => x.field_blob(kind, at, n))) return null;
      const head = JSON.parse(text((at, room) => x.field_head(at, room)));
      head.bytes = new Uint8Array(
        x.memory.buffer,
        x.field_bytes(),
        x.field_size(),
      ).slice();
      return head;
    }
    function image(code) {
      if (code) return null;
      const width = x.image_width(),
        height = x.image_height();
      return {
        width,
        height,
        originX: x.image_origin_x(),
        originY: x.image_origin_y(),
        rgba: new Uint8ClampedArray(
          new Uint8Array(x.memory.buffer, x.image_rgba(), width * height * 4),
        ),
      };
    }
  }
  return { create, MAPS_FOLDER: "maps", DESCRIPTION_PATTERN: "*.ota" };
})();
if (typeof module !== "undefined") module.exports = TaReader;
