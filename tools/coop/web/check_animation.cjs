// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The WebAssembly half of check_animation.py: plays the engine module's
// animation scene (engine/bridge.cpp oa_web_start_animation_scene) through
// public/engine_host.js for some ticks, writing after each tick the line
// oa-web-animation prints, to lines.txt; then draws every unit of every
// line in its pose through reader.wasm and public/reader.js, as the page's
// worker does, writing pose-<tick>-<slot>.rgba files as reader-poses
// writes them.
//
//   node check_animation.cjs <reader.wasm> <engine folder> <archive folder>
//        <object> <team> <samples> <ticks> <output folder>

const fs = require("fs");
const path = require("path");
const TaReader = require("./public/reader.js");
const host = require("./public/engine_host.js");

// As animation_main.cpp: the second walker is sent off on this tick.
const ORDER_TICK = 30,
  ORDER_X = 120,
  ORDER_Z = 420;

async function main() {
  const [wasm, engineFolder, folder, object, team, samples, ticks, out] =
    process.argv.slice(2);
  fs.mkdirSync(out, { recursive: true });
  const factory = require(path.resolve(engineFolder, "oa-web-bridge.js"));
  const e = host.engineInterface(
    await factory({ print: () => {}, printErr: () => {} }),
  );
  e.startAnimationScene(2);
  const second = e.snapshot(host.ENGINE_WANT_PIECES).units[1].id;
  const lines = [];
  const poses = [];
  for (let tick = 0; tick < +ticks; tick++) {
    if (tick === ORDER_TICK)
      if (
        e.order(
          0,
          host.ENGINE_ORDERS.move,
          second,
          0,
          ORDER_X,
          ORDER_Z,
          0,
          0,
        ) !== 1
      )
        throw Error("the order was refused");
    e.step(1);
    const state = e.snapshot(host.ENGINE_WANT_PIECES);
    let line = "tick " + tick;
    for (const u of state.units) {
      line += " u " + [u.id, u.root[1], u.root[0], u.root[2]].join(" ");
      for (let k = 0; k < u.poseWords.length; k += 8)
        line += " p " + Array.from(u.poseWords.subarray(k, k + 8)).join(" ");
      poses.push({
        tick,
        slot: u.id,
        root: u.root,
        pieces: u.poseWords.slice(),
      });
    }
    lines.push(line);
  }
  e.close();
  fs.writeFileSync(path.join(out, "lines.txt"), lines.join("\n") + "\n");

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
    (file, at, bytes) =>
      fs.readSync(files[file].fd, bytes, 0, bytes.length, at),
  );
  reader.mount(files);
  const started = process.hrtime.bigint();
  for (const pose of poses) {
    const picture = reader.unitPose(
      object,
      +team,
      +samples,
      pose.root,
      pose.pieces,
    );
    const name = path.join(out, `pose-${pose.tick}-${pose.slot}.rgba`);
    if (!picture) {
      fs.writeFileSync(name, "error\n");
      continue;
    }
    const head = Buffer.from(
      [picture.width, picture.height, picture.originX, picture.originY].join(
        " ",
      ) + "\n",
    );
    fs.writeFileSync(
      name,
      Buffer.concat([head, Buffer.from(picture.rgba.buffer)]),
    );
  }
  const spent = Number(process.hrtime.bigint() - started) / 1e6;
  console.log(
    `${poses.length} poses drawn in WebAssembly, ${(spent / poses.length).toFixed(3)} ms each`,
  );
}

main().catch((e) => {
  console.error(e);
  process.exit(1);
});
