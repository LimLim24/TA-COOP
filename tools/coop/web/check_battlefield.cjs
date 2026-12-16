// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Reads a folder's battlefield data through reader.wasm and the page's own
// calls into it, and writes the files reader-battlefield writes, for
// check_battlefield.py.
//
//   node check_battlefield.cjs <reader.wasm> <archive folder> <output folder> [item ...]
//
// An item is map:<name>, sheet:<archive>:<sequence> or sound:<name>.
const fs = require("fs");
const path = require("path");
const TaReader = require("./public/reader.js");

const [wasm, folder, out, ...items] = process.argv.slice(2);
fs.mkdirSync(out, { recursive: true });
const files = fs
  .readdirSync(folder)
  .sort()
  .filter((name) => fs.statSync(path.join(folder, name)).isFile())
  .map((name) => ({
    name,
    size: fs.statSync(path.join(folder, name)).size,
    fd: fs.openSync(path.join(folder, name), "r"),
  }));
const reader = TaReader.create(
  new WebAssembly.Module(fs.readFileSync(wasm)),
  (file, at, bytes) => fs.readSync(files[file].fd, bytes, 0, bytes.length, at),
);
reader.mount(files);
const save = (name, data) => fs.writeFileSync(path.join(out, name), data);
const part = (text) => text.replace(/[^A-Za-z0-9]/g, "_");
save("effects.json", JSON.stringify(reader.effects()));
function blob(name, head, bytes) {
  if (!head) {
    save(name, "error\n");
    return;
  }
  save(name, Buffer.concat([Buffer.from(JSON.stringify(head) + "\n"), bytes]));
}
for (const item of items) {
  const [kind, ...rest] = item.split(":");
  if (kind === "map")
    save(
      "map-" + part(rest.join(":")) + ".json",
      JSON.stringify(reader.battlefield(rest.join(":"))),
    );
  else if (kind === "sheet") {
    const [archive, sequence = ""] = rest;
    const sheet = reader.sheet(archive, sequence);
    blob(
      "sheet-" + part(archive) + "-" + part(sequence) + ".bin",
      sheet && {
        width: sheet.width,
        height: sheet.height,
        originX: sheet.originX,
        originY: sheet.originY,
        frames: sheet.frames,
        duration: sheet.duration,
      },
      sheet && Buffer.from(sheet.rgba.buffer),
    );
  } else if (kind === "sound") {
    const sound = reader.sound(rest.join(":"));
    blob(
      "sound-" + part(rest.join(":")) + ".bin",
      sound && { rate: sound.rate, bits: sound.bits, channels: sound.channels },
      sound && Buffer.from(sound.bytes),
    );
  }
}
