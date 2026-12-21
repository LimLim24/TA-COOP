// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Parse only the local payload. Never execute the viewer's embedded scripts.
const fs = require("node:fs");
const path = require("node:path");
const { crc32, deflateSync } = require("node:zlib");
const makeRenderer = require("./model_renderer.js");

function word(value) {
  const bytes = Buffer.alloc(4);
  bytes.writeUInt32BE(value);
  return bytes;
}

function chunk(name, bytes) {
  const body = Buffer.concat([Buffer.from(name), bytes]);
  return Buffer.concat([word(bytes.length), body, word(crc32(body))]);
}

function png(size, pixels) {
  const stride = 4 * size;
  const rows = Buffer.alloc(size * (stride + 1));
  for (let y = 0; y < size; y++) {
    rows.set(pixels.subarray(y * stride, (y + 1) * stride), y * (stride + 1) + 1);
  }
  const header = Buffer.concat([word(size), word(size), Buffer.from([8, 6, 0, 0, 0])]);
  return Buffer.concat([
    Buffer.from("89504e470d0a1a0a", "hex"),
    chunk("IHDR", header),
    chunk("IDAT", deflateSync(rows)),
    chunk("IEND", Buffer.alloc(0)),
  ]);
}

function main([source, unit, output, yaw = "37", pitch = "30", opening = "100"]) {
  if (!output || !source || !unit || !crc32) {
    throw Error("Use Node 22+ with VIEWER.html UNIT OUTPUT.png [yaw pitch openingPercent]");
  }
  const root = fs.realpathSync(path.resolve(__dirname, "../../.."));
  const folder = fs.realpathSync(path.dirname(output));
  if (folder === root || folder.startsWith(root + path.sep)) {
    throw Error("Keep private images outside the checkout");
  }
  const html = fs.readFileSync(source, "utf8");
  const payload = html.match(/<script id="models" type="application\/json">([^<]+)<\/script>/);
  if (!payload) throw Error("Rebuild the viewer with model_viewer.py");
  const [data] = JSON.parse(payload[1]);
  const id = unit.toLowerCase();
  if (!Object.hasOwn(data[0], id)) throw Error("Unknown unit " + unit);
  if (![yaw, pitch, opening].every(v => Number.isFinite(Number(v))) ||
      Math.abs(pitch) > 90 || opening < 0 || opening > 100) {
    throw Error("Check angles and opening percentage");
  }
  const size = 512;
  const pixels = makeRenderer(data)(id, size, +yaw, +pitch, opening / 100, 0);
  fs.writeFileSync(output, png(size, pixels), { flag: "wx" });
}

main(process.argv.slice(2));
