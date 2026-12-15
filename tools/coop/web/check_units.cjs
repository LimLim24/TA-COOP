// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Reads a folder's units through reader.wasm and the page's own calls into
// it, and writes the files reader-units writes, for check_units.py.
//
//   node check_units.cjs <reader.wasm> <archive folder> <output folder> [object[:team] ...]
const fs = require("fs");
const path = require("path");
const TaReader = require("./public/reader.js");

const [wasm, folder, out, ...objects] = process.argv.slice(2);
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
// The catalog as the module wrote it, before the page parses it.
save("catalog.json", JSON.stringify(reader.unitCatalog()));
function image(name, picture) {
  if (!picture) {
    // reader-units writes the reason; the page only learns there is none.
    save(name, "error\n");
    return;
  }
  const head = Buffer.from(
    [picture.width, picture.height, picture.originX, picture.originY].join(
      " ",
    ) + "\n",
  );
  save(name, Buffer.concat([head, Buffer.from(picture.rgba.buffer)]));
}
for (const wanted of objects) {
  const [object, team = "0"] = wanted.split(":");
  image("picture-" + object + ".rgba", reader.unitPicture(object));
  image(
    "model-" + object + "-" + team + ".rgba",
    reader.unitModel(object, +team, 16, 2),
  );
}
for (const pointer of ["cursormove", "cursorattack", "cursorselect"])
  image("pointer-" + pointer + ".rgba", reader.pointer(pointer));
