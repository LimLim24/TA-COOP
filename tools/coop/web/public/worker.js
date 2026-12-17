// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
importScripts("/atlas.js", "/reader.js", "/opponent.js", "/engine_host.js");
let inviteHeaders = {};
async function get(path) {
  const response = await fetch(path, { headers: inviteHeaders });
  if (!response.ok)
    throw Error(
      response.status === 409
        ? "Archives changed. Ask the host to restart."
        : "Transfer failed. Sign in again or retry.",
    );
  return response;
}
async function sha(bytes) {
  const hash = await crypto.subtle.digest("SHA-256", bytes);
  return Array.from(new Uint8Array(hash), (x) =>
    x.toString(16).padStart(2, "0"),
  ).join("");
}
// The local files of the last check, open for the reader, in the manifest's
// order, and the reader mounted on them.
let handles = [],
  files = [],
  reader = null,
  wasm = null,
  catalog = null,
  effects = null;
function close() {
  for (const handle of handles) handle.close();
  handles = [];
  reader = null;
  catalog = null;
  effects = null;
}
async function sync({ version, clear }) {
  if (!navigator.storage?.getDirectory)
    throw Error(
      "Local storage requires HTTPS or localhost and a current desktop browser.",
    );
  close();
  const root = await navigator.storage.getDirectory();
  if (clear) {
    try {
      await root.removeEntry("ta-cache", { recursive: true });
    } catch (e) {
      if (e.name !== "NotFoundError") throw e;
    }
    return { cleared: true };
  }
  const manifest = await (await get("/manifest")).json();
  if (version !== manifest.version)
    throw Error("The server updated. Reload this page.");
  const dir = await root.getDirectoryHandle("ta-cache", { create: true });
  files = manifest.files;
  let downloaded = 0,
    progress = 0;
  for (const file of manifest.files) {
    const key = await sha(new TextEncoder().encode(file.name));
    const ref = await dir.getFileHandle(key, { create: true });
    const handle = await ref.createSyncAccessHandle();
    handles.push(handle);
    for (const [i, digest] of file.hashes.entries()) {
      const at = i * manifest.chunk,
        len = Math.min(manifest.chunk, file.size - at);
      const cached = new Uint8Array(len);
      if (
        handle.read(cached, { at }) !== len ||
        (await sha(cached)) !== digest
      ) {
        const bytes = new Uint8Array(
          await (await get("/chunk/" + digest)).arrayBuffer(),
        );
        if (bytes.length !== len || (await sha(bytes)) !== digest)
          throw Error("Integrity check failed for " + file.name);
        if (handle.write(bytes, { at }) !== len)
          throw Error("Insufficient space for " + file.name);
        downloaded += len;
      }
      progress += len;
      postMessage({ progress, name: file.name });
    }
    handle.truncate(file.size);
    handle.flush();
  }
  // Every archive is verified; mount them in the engine's order. The reader
  // takes each byte from the local files, never from the server.
  wasm ??= await WebAssembly.compileStreaming(get("/reader.wasm"));
  reader = TaReader.create(wasm, (file, at, bytes) =>
    handles[file].read(bytes, { at }),
  );
  const mounts = reader.mount(
    manifest.files.map(({ name, size }) => ({ name, size })),
  );
  const rejected = manifest.files.filter(
    (_, i) => mounts.outcomes[i] === "rejected",
  );
  if (rejected.length) throw Error("The engine rejected " + rejected[0].name);
  const maps = reader
    .list(TaReader.MAPS_FOLDER, TaReader.DESCRIPTION_PATTERN)
    .map((name) => name.slice(0, -4));
  return {
    count: mounts.records,
    downloaded,
    mounted: mounts.mounted,
    unused: manifest.files
      .filter((_, i) => mounts.outcomes[i] !== "mounted")
      .map((file) => file.name),
    maps,
    skirmishMaps: skirmishMaps(maps),
    missing: maps.filter((name) => reader.find("maps/" + name + ".tnt") < 64),
  };
}

// The maps the engine can start a skirmish on: those whose OTA has a
// "Network 1" to "Network 4" schema with a start position, as the engine's
// skirmish start asks (find_matching_schema in
// src/data/campaign/src/campaign_file.cpp). A mission map, such as Battle
// Tactics' "A Gentle Time", has only Easy, Medium and Hard schemas.
function skirmishMaps(names) {
  return names.filter((map) => {
    const path = "maps/" + map + ".ota";
    const size = reader.find(path);
    if (!(size > 0 && size <= 2 * 1024 * 1024)) return false;
    const ota = new TextDecoder("windows-1252")
      .decode(reader.read(path))
      .replace(/\/\/[^\n]*/g, "");
    return ota
      .split(/\[schema\s*\d+\]/i)
      .slice(1)
      .some(
        (schema) =>
          /\btype\s*=\s*network\s*[1-4]\s*;/i.test(schema) &&
          /\bspecialwhat\s*=\s*startpos/i.test(schema),
      );
  });
}
let terrain;
function picture(map) {
  terrain = null;
  if (!reader) throw Error("Prepare this computer first.");
  let p;
  try {
    p = reader.picture(map);
  } catch (error) {
    // Only a missing radar picture is recoverable. Require a valid
    // description and a complete, bounded terrain grid.
    if (!error.message.includes("no minimap")) throw error;
    try {
      terrain = openTerrain(map);
      const { width, height } = terrain;
      const scale = Math.min(1, 256 / Math.max(width, height));
      const w = Math.ceil(width * scale),
        h = Math.ceil(height * scale);
      const rgba = new Uint8Array(
        terrain.render(
          {
            w,
            h,
            x: width / 2,
            y: height / 2,
            scale,
          },
          true,
        ).buffer,
      );
      p = {
        width: w,
        height: h,
        rgba,
        indices: new Uint8Array(),
        generated: true,
      };
    } catch (failure) {
      if (failure instanceof WebAssembly.RuntimeError) throw failure;
      throw Error(error.message + " · " + failure.message);
    }
  }
  try {
    terrain ??= openTerrain(map);
    p.scenario = scenario(map);
    p.world = { width: terrain.width, height: terrain.height };
    p.battlefield = battlefield(map);
    if (p.battlefield?.sea > 0 && !Number(p.scenario.header.lavaworld))
      p.battlefield.water = terrain.water(p.battlefield);
  } catch (error) {
    if (error instanceof WebAssembly.RuntimeError) throw error;
    p.warning = error.message;
  }
  postMessage({ picture: { map, ...p } }, [p.rgba.buffer, p.indices.buffer]);
}
// The engine's simulation, over the same open files (engine_host.js).
const engine = engineWorker(
  () =>
    handles.map((handle, i) => ({
      name: files[i].name,
      size: files[i].size,
      read: (bytes, at) => handle.read(bytes, { at }),
    })),
  get,
  (answer, transfer = []) => postMessage({ engine: answer }, transfer),
);
onmessage = async ({ data }) => {
  if (data.engine) return engine(data.engine);
  try {
    if (data.invite) inviteHeaders = { "X-Room-Invite": data.invite };
    if (data.hudArt) {
      // One side's in-game interface art (hud.js); none leaves the page
      // its own panel.
      let hud = null;
      try {
        hud = reader?.hudArt(data.hudArt) ?? null;
      } catch {}
      postMessage(
        { hudArt: { side: data.hudArt, art: hud } },
        hud ? [hud.pixels.buffer] : [],
      );
      return;
    }
    if (data.menuArt) {
      // Missing or unreadable menu art leaves the menu its own art.
      let art = null;
      try {
        art = reader?.menuArt() ?? null;
      } catch {}
      postMessage({ menuArt: art }, art ? [art.pixels.buffer] : []);
    } else if (data.art) art(data.art);
    else if (data.poses) await poses(data.poses);
    else if (data.frame) {
      if (terrain?.map === data.map) terrain.render(data.frame);
    } else if (data.map !== undefined) picture(data.map);
    else postMessage({ done: await sync(data) });
  } catch (e) {
    // A stopped module cannot be called again; the next check makes a new one.
    if (e instanceof WebAssembly.RuntimeError) {
      close();
      postMessage({
        error: "The local reader stopped on this data. Check again.",
        map: data.map,
      });
    } else {
      if (data.map === undefined) close();
      postMessage({ error: e.message, map: data.map });
    }
  }
};

// Read the visible part of a TNT through the mounted archive. Grid cells are
// little-endian tile indices. Each unique tile holds 32 x 32 palette indices.
function openTerrain(map) {
  const path = "maps/" + map + ".tnt",
    size = reader.find(path);
  const head = new DataView(reader.range(path, 0, 64).buffer);
  const field = (n) => head.getUint32(n, true);
  const cols = Math.floor(field(4) / 2),
    rows = Math.floor(field(8) / 2);
  const grid = field(12),
    pixels = field(20),
    tiles = field(24);
  if (
    ![0x2000, 0x1020].includes(field(0)) ||
    size > 256 * 1024 ** 2 ||
    !cols ||
    !rows ||
    cols > 2048 ||
    rows > 2048 ||
    !tiles ||
    tiles > 65536 ||
    grid < 64 ||
    pixels < 64 ||
    grid + cols * rows * 2 > size ||
    pixels + tiles * 1024 > size
  )
    throw Error("No usable terrain tiles.");
  const palette = reader.range("palettes/palette.pal", 0, 1024);
  for (let i = 3; i < 1024; i += 4) palette[i] = 255;
  const colours = new Uint32Array(palette.buffer);
  const ids = new Uint16Array(cols * rows);
  for (let i = 0; i < ids.length; i += 1048576) {
    const count = Math.min(1048576, ids.length - i);
    ids.set(
      new Uint16Array(reader.range(path, grid + i * 2, count * 2).buffer),
      i,
    );
  }
  if (ids.some((id) => id >= tiles)) throw Error("Invalid terrain tile.");
  // Absolute positions are aligned to the archive reader's 64 KiB blocks.
  // At most 64 MiB of indexed tiles, independent of map dimensions.
  const blocks = [];
  const width = cols * 32,
    height = rows * 32;
  function sample(at) {
    const page = at >>> 16;
    const bytes = (blocks[page] ??= reader.range(
      path,
      page * 65536,
      Math.min(65536, size - page * 65536),
    ));
    return colours[bytes[at & 65535]];
  }
  // Average palette colours once per unique tile to avoid flickering grass and
  // water at tactical zoom. Cache a single level, bounded by the tile count.
  let step = 0,
    reduced = [];
  function downsample(id) {
    const side = 32 / step,
      out = new Uint32Array(side * side),
      area = step * step;
    const start = pixels + id * 1024;
    for (let j = 0; j < side; j++)
      for (let i = 0; i < side; i++) {
        let r = 0,
          g = 0,
          b = 0;
        for (let v = 0; v < step; v++)
          for (let u = 0; u < step; u++) {
            const c = sample(start + (j * step + v) * 32 + i * step + u);
            r += c & 255;
            g += (c >>> 8) & 255;
            b += (c >>> 16) & 255;
          }
        out[j * side + i] =
          0xff000000 |
          ((b / area) << 16) |
          ((g / area) << 8) |
          ((r / area) | 0);
      }
    return out;
  }
  function render({ w, h, x, y, scale, id, remastered }, preview = false) {
    if (
      !Number.isInteger(w) ||
      !Number.isInteger(h) ||
      w <= 0 ||
      h <= 0 ||
      w * h > 3000000 ||
      !(scale > 0)
    )
      return;
    const level = scale < 0.12 ? 8 : scale < 0.33 ? 4 : scale < 0.72 ? 2 : 1;
    if (step !== level) {
      step = level;
      reduced = [];
    }
    const frame = new Uint32Array(w * h);
    for (let j = 0; j < h; j++) {
      const sy = Math.floor(y + (j - h / 2) / scale);
      if (sy < 0 || sy >= height) continue;
      const row = (sy >> 5) * cols,
        offset = pixels + (sy & 31) * 32;
      for (let i = 0; i < w; i++) {
        const sx = Math.floor(x + (i - w / 2) / scale);
        if (sx < 0 || sx >= width) continue;
        const tile = ids[row + (sx >> 5)];
        if (step === 1)
          frame[j * w + i] = sample(offset + tile * 1024 + (sx & 31));
        else {
          const source = (reduced[tile] ??= downsample(tile));
          frame[j * w + i] =
            source[
              Math.floor((sy & 31) / step) * (32 / step) +
                Math.floor((sx & 31) / step)
            ];
        }
      }
    }
    if (preview) return frame;
    const enhanced = remastered
      ? terrainDetail(new Uint8ClampedArray(frame.buffer), w, h).buffer
      : null;
    postMessage(
      { frame: { map, w, h, id, bytes: frame.buffer, enhanced } },
      enhanced ? [frame.buffer, enhanced] : [frame.buffer],
    );
  }
  // Both TNT layouts store elevation in the first byte of each 16px
  // plot. Keep only one bit per plot, even on the largest sea maps.
  function water({ width: w, height: h, sea }) {
    const start = field(16),
      stride = field(0) === 0x2000 ? 4 : 8;
    if (
      !sea ||
      sea > 255 ||
      w !== field(4) ||
      h !== field(8) ||
      w > 4096 ||
      h > 4096 ||
      start < 64 ||
      start + w * h * stride > size
    )
      return null;
    const mask = new Uint8Array(Math.ceil((w * h) / 8));
    for (let i = 0; i < w * h; i += 65536) {
      const count = Math.min(65536, w * h - i);
      const cells = reader.range(path, start + i * stride, count * stride);
      for (let k = 0; k < count; k++)
        if (cells[k * stride] < sea) mask[(i + k) >> 3] |= 1 << (k & 7);
    }
    return mask;
  }
  return { map, width, height, render, water };
}

// Read the selected map's scenario and unit definitions from local mounts.
function scenario(map) {
  const text = (path) => {
    const n = reader.find(path);
    return n > 0 && n <= 2 * 1024 * 1024
      ? new TextDecoder("windows-1252").decode(reader.read(path))
      : "";
  };
  const fields = (t) =>
    Object.fromEntries(
      Array.from(t.matchAll(/(\w+)\s*=\s*([^;{}\n]*)/g), (m) => [
        m[1].toLowerCase(),
        m[2].trim(),
      ]),
    );
  const [head, ...parts] = text("maps/" + map + ".ota")
    .replace(/\/\/[^\n]*/g, "")
    .split(/\[schema\s*\d+\]/i);
  const schemas = parts.slice(0, 10).map((t) => ({
    type: fields(t.split("[")[0]).type,
    surfacemetal: fields(t.split("[")[0]).surfacemetal,
    units: Array.from(t.matchAll(/\[unit\d+\]\s*\{([^{}]*)\}/gi), (m) =>
      fields(m[1]),
    ).slice(0, 800),
    starts: Array.from(t.matchAll(/\[special\d+\]\s*\{([^{}]*)\}/gi), (m) =>
      fields(m[1]),
    ).filter((x) => /^startpos/i.test(x.specialwhat)),
  }));
  // The units of the mounts, read once a mount by the engine's parsers.
  catalog ??= reader.unitCatalog();
  return { header: fields(head), schemas, catalog };
}

// Pictures the page asks for: a unit's build picture, its model drawn in
// sixteen headings at two samples a map pixel in a team's colour, or the
// game's pointers. Each answer names what it answers; a missing one is null.
function art(want) {
  if (!reader) return;
  let image = null;
  try {
    if (want.picture) image = reader.unitPicture(want.picture);
    else if (want.model)
      image = reader.unitModel(
        want.model,
        want.team,
        MODEL_HEADINGS,
        MODEL_SAMPLES,
      );
    else if (want.pointer) image = reader.pointer(want.pointer);
    else if (want.sheet) image = reader.sheet(want.sheet, want.sequence);
    else if (want.sound) {
      const samples = reader.sound(want.sound);
      postMessage(
        { art: { ...want, samples } },
        samples ? [samples.bytes.buffer] : [],
      );
      return;
    }
  } catch {
    // The battle draws the tactical symbol in its place.
    image = null;
  }
  postMessage({ art: { ...want, image } }, image ? [image.rgba.buffer] : []);
}
const MODEL_HEADINGS = 16,
  MODEL_SAMPLES = 2;

// A map's features and metal and the battle's effects catalog
// (reader/battlefield.hpp), with the metal a plot by plot: -1 where the
// schema's SurfaceMetal stands.
function battlefield(map) {
  effects ??= reader.effects();
  const field = reader.battlefield(map);
  const metal = new Int16Array(field.width * field.height);
  for (let i = 0; i < metal.length; i++) {
    const pair = field.metal.substr(i * 2, 2);
    metal[i] = pair === "--" ? -1 : parseInt(pair, 16);
  }
  return { ...field, metal, effects };
}
// Models in the poses the engine's unit scripts left them in (units.js
// asks): each drawn by the reader and answered as an ImageBitmap, or null.
async function poses(want) {
  const answers = [];
  for (const pose of want.list) {
    let image = null;
    try {
      if (reader)
        image = reader.unitPose(
          pose.object,
          pose.team,
          pose.samples,
          pose.root,
          pose.pieces,
        );
    } catch (e) {
      if (e instanceof WebAssembly.RuntimeError) throw e;
    }
    answers.push({
      key: pose.key,
      image:
        image && image.width && image.height
          ? {
              originX: image.originX,
              originY: image.originY,
              bitmap: await createImageBitmap(
                new ImageData(image.rgba, image.width, image.height),
              ),
            }
          : null,
    });
  }
  postMessage(
    { poses: { serial: want.serial, answers } },
    answers.flatMap((a) => (a.image ? [a.image.bitmap] : [])),
  );
}
