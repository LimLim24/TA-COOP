// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
// An intact rectangular terrain with two tile colours and no stored radar.
const fs = require("node:fs"),
  vm = require("node:vm"),
  assert = require("node:assert/strict");
const bytes = new Uint8Array(2116),
  palette = new Uint8Array(1024);
new Uint32Array(bytes.buffer, 0, 7).set([8192, 4, 2, 64, 0, 68, 2]);
bytes[66] = 1;
bytes.fill(1, 1092);
palette[0] = 255;
palette[5] = 255;
let answer;
const context = vm.createContext({
  importScripts() {},
  engineWorker() {},
  onmessage: null,
  postMessage(data) {
    answer = data.picture;
  },
  fake: {
    picture() {
      throw Error("the map file stores no minimap");
    },
    find() {
      return bytes.length;
    },
    range(path, at, n) {
      return path.endsWith(".pal") ? palette.slice() : bytes.slice(at, at + n);
    },
  },
});
vm.runInContext(
  fs.readFileSync(__dirname + "/public/worker.js", "utf8") +
    '\nreader=fake;scenario=()=>({});battlefield=()=>({});picture("Two");',
  context,
);
assert.equal(answer.generated, true);
assert.equal(answer.width, 64);
assert.equal(answer.height, 32);
assert.deepEqual([...answer.rgba.slice(0, 4)], [255, 0, 0, 255]);
assert.deepEqual([...answer.rgba.slice(-4)], [0, 255, 0, 255]);
bytes[66] = 3;
assert.throws(
  () => vm.runInContext('picture("Bad")', context),
  /Invalid terrain tile/,
);
console.log("Recovered both terrain tiles and rejected corrupt terrain.");
