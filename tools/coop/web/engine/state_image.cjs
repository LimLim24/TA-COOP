// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Compares two state images of the browser's engine module
// (oa_web_state_image in engine/saves.cpp, Match::write_state_image) and
// names where they first differ: the section, and in the world's tables the
// record and its field, by the offsets src/core's records pin
// (OA_ASSERT_OFFSET).
//
//   node tools/coop/web/engine/state_image.cjs [--fields] FIRST SECOND

const fs = require("node:fs");
const path = require("node:path");

const CORE = path.resolve(__dirname, "../../../../src/core/include/oa/core");

// Each record's size and its fields' offsets, from the core headers.
function coreLayouts() {
  const layouts = {};
  for (const file of fs.readdirSync(CORE)) {
    if (!file.endsWith(".h")) continue;
    const text = fs.readFileSync(path.join(CORE, file), "latin1");
    for (const m of text.matchAll(
      /OA_ASSERT_SIZE\(\s*(\w+)\s*,\s*(0x[0-9a-fA-F]+|\d+)\s*\)/g,
    ))
      (layouts[m[1]] ||= { fields: [] }).size = Number(m[2]);
    for (const m of text.matchAll(
      /OA_ASSERT_OFFSET\(\s*(\w+)\s*,\s*(\w+)\s*,\s*(0x[0-9a-fA-F]+|\d+)\s*\)/g,
    ))
      (layouts[m[1]] ||= { fields: [] }).fields.push([m[2], Number(m[3])]);
  }
  for (const layout of Object.values(layouts))
    layout.fields.sort((a, b) => a[1] - b[1]);
  return layouts;
}

// The record type of each world table whose records the core pins.
const TABLE_RECORDS = {
  "world.game": "Game",
  "world.units": "Unit",
  "world.projectiles": "Projectile",
  "world.plots": "MapPlot",
  "world.player_setup": "PlayerSetupInfo",
};
// Arrays of records inside a record, by field name.
const NESTED = { players: "Player", weapons: "UnitWeapon" };

let layouts;

// Names the field at `offset` of a record of `type`.
function fieldAt(type, offset) {
  layouts ||= coreLayouts();
  const layout = layouts[type];
  if (!layout || !layout.size) return `+${offset}`;
  const index = Math.floor(offset / layout.size);
  const inside = offset % layout.size;
  let name = `+${inside}`;
  let start = 0;
  for (const [field, at] of layout.fields)
    if (at <= inside) [name, start] = [field, at];
  const nested = NESTED[name];
  const tail =
    nested && layouts[nested]
      ? `.${name}${fieldAt(nested, inside - start)}`
      : `.${name}${inside === start ? "" : `+${inside - start}`}`;
  return `[${index}]${tail}`;
}

// Splits an image into its sections, in order.
function sections(bytes) {
  const out = [];
  let at = 0;
  while (at < bytes.length) {
    const length = bytes[at];
    const name = bytes.toString("latin1", at + 1, at + 1 + length);
    const size = bytes.readUInt32LE(at + 1 + length);
    const start = at + 1 + length + 4;
    out.push({ name, data: bytes.subarray(start, start + size) });
    at = start + size;
  }
  return out;
}

// Every section that differs, with its first differing byte named; [] when
// the images are the same.
function compare(first, second) {
  const a = sections(Buffer.from(first));
  const b = sections(Buffer.from(second));
  const differences = [];
  for (let i = 0; i < Math.max(a.length, b.length); i++) {
    const x = a[i];
    const y = b[i];
    if (!x || !y || x.name !== y.name) {
      differences.push(
        `section ${i}: ${x ? x.name : "none"} against ${y ? y.name : "none"}`,
      );
      break;
    }
    const length = Math.min(x.data.length, y.data.length);
    let at = 0;
    while (at < length && x.data[at] === y.data[at]) at++;
    if (at === length && x.data.length === y.data.length) continue;
    let count = 0;
    for (let k = at; k < length; k++) count += x.data[k] !== y.data[k] ? 1 : 0;
    const record = TABLE_RECORDS[x.name];
    differences.push(
      `${x.name}${record ? fieldAt(record, at) : ""} (byte ${at}` +
        (x.data.length !== y.data.length
          ? `; ${x.data.length} against ${y.data.length} bytes`
          : `; ${count} bytes differ`) +
        ")",
    );
  }
  return differences;
}

// Every field of the world's tables that differs, and the other sections
// that differ, one line each.
function fields(first, second) {
  const a = sections(Buffer.from(first));
  const b = sections(Buffer.from(second));
  const lines = [];
  for (let i = 0; i < Math.min(a.length, b.length); i++) {
    const record = TABLE_RECORDS[a[i].name];
    const x = a[i].data;
    const y = b[i].data;
    let last = "";
    for (let at = 0; at < Math.min(x.length, y.length); at++) {
      if (x[at] === y[at]) continue;
      const name = record
        ? a[i].name + fieldAt(record, at).replace(/\+\d+$/, "")
        : `${a[i].name} byte ${at}`;
      if (name !== last) lines.push(name);
      last = name;
      if (!record) break;
    }
    if (x.length !== y.length)
      lines.push(`${a[i].name}: ${x.length} against ${y.length} bytes`);
  }
  return lines;
}

module.exports = { compare, fields, fieldAt, sections };

if (require.main === module) {
  const all = process.argv.includes("--fields");
  const [first, second] = process.argv.slice(2).filter((a) => a !== "--fields");
  const differences = (all ? fields : compare)(
    fs.readFileSync(first),
    fs.readFileSync(second),
  );
  console.log(differences.length ? differences.join("\n") : "the same");
}
