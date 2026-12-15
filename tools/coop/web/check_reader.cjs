// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Reads a folder's archives through reader.wasm and the page's own calls
// into it, and writes the files reader-native writes, for check_reader.py.
//
//   node check_reader.cjs <reader.wasm> <archive folder> <output folder> [path ...]
const fs = require("fs");
const path = require("path");
const TaReader = require("./public/reader.js");

const [wasm, folder, out, ...paths] = process.argv.slice(2);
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
const save = (name, data) => fs.writeFileSync(path.join(out, name), data);

const mounts = reader.mount(files);
save(
  "mounts.txt",
  mounts.mounted.map((name) => name + "\n").join("") +
    "records " +
    mounts.records +
    "\n",
);
const maps = reader.list(TaReader.MAPS_FOLDER, TaReader.DESCRIPTION_PATTERN);
save("maps.txt", maps.map((name) => name + "\n").join(""));
maps.forEach((file, i) => {
  const map = file.slice(0, -4);
  let p;
  try {
    p = reader.picture(map);
  } catch (e) {
    save("map-" + i + ".txt", map + "\nerror: " + e.message + "\n");
    return;
  }
  save(
    "map-" + i + ".txt",
    [
      map,
      p.missionName,
      p.planet,
      p.mapSize,
      "squares " + p.squaresWide + "x" + p.squaresHigh,
      "minimap " + p.width + "x" + p.height,
    ].join("\n") + "\n",
  );
  save("map-" + i + ".rgba", p.rgba);
  save("map-" + i + ".idx", p.indices);
});
const menu = reader.menuArt();
save("menu.txt", menu.text);
save("menu.rgba", menu.pixels);
paths.forEach((wanted, i) => {
  const bytes = reader.read(wanted);
  if (bytes) save("file-" + i + ".bin", bytes);
  else save("file-" + i + ".missing", wanted + "\n");
});
save(
  "outcomes.txt",
  files.map((file, i) => file.name + ": " + mounts.outcomes[i] + "\n").join(""),
);
