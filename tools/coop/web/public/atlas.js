// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// In a battle the pointer follows the game's left-click interface (see
// play.js): the left button selects, drags a box and gives orders, the
// right button clicks (it cancels or deselects), Ctrl and the right button
// drag the view (mouse look), and `hover` hears every move.
function makeAtlas(request, mark, render, boxSelect, hover = () => {}) {
  const get = (id) => document.getElementById(id);
  const field = get("field"),
    pins = get("pins"),
    mini = get("minimap"),
    bounds = get("bounds");
  // Display preferences stay on this browser, outside the shared match.
  const preference = "ta-coop.graphics";
  let remastered = false;
  try {
    remastered = localStorage.getItem(preference) === "remastered";
  } catch {
    // Private windows can disable storage.
  }
  const graphics = get("graphics");
  function labelGraphics() {
    document.documentElement.classList.toggle("remastered", remastered);
    graphics.textContent = remastered ? "Remastered" : "Classic";
    graphics.setAttribute("aria-pressed", String(remastered));
    graphics.setAttribute("aria-label", "Remastered graphics");
  }
  labelGraphics();
  function setGraphics(enabled) {
    remastered = enabled;
    labelGraphics();
    try {
      localStorage.setItem(preference, enabled ? "remastered" : "classic");
    } catch {
      // Keep the choice for this page.
    }
    if (world) {
      resizeOverlay();
      drawTerrain();
      overlay();
    }
  }
  graphics.onclick = () => setGraphics(!remastered);
  let world = null,
    scale = 1,
    min = 1,
    x = 0,
    y = 0,
    busy = false,
    dirty = false,
    serial = 0,
    drag,
    markers = {},
    fit = true,
    stamp = 0;
  const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
  function overlay() {
    if (!world) return;
    const ctx = pins.getContext("2d");
    ctx.clearRect(0, 0, pins.width, pins.height);
    const box = bounds.getContext("2d");
    box.clearRect(0, 0, bounds.width, bounds.height);
    const u = bounds.width / world.width,
      v = bounds.height / world.height;
    box.strokeStyle = "#fff";
    box.lineWidth = 2;
    box.strokeRect(
      (x - field.width / scale / 2) * u,
      (y - field.height / scale / 2) * v,
      (field.width / scale) * u,
      (field.height / scale) * v,
    );
    render(ctx, box, {
      x,
      y,
      scale,
      u,
      v,
      width: field.width,
      height: field.height,
      remastered,
    });
    if (drag?.area && drag.end) {
      ctx.save();
      ctx.translate(field.width / 2, field.height / 2);
      ctx.strokeStyle = "#8efcd2";
      ctx.fillStyle = "#8efcd227";
      const rect = [
        ...drag.pos,
        drag.end[0] - drag.pos[0],
        drag.end[1] - drag.pos[1],
      ];
      ctx.fillRect(...rect);
      ctx.strokeRect(...rect);
      ctx.restore();
    }
    for (const [seat, point] of Object.entries(markers)) {
      const px = (point[0] / 65535) * world.width,
        py = (point[1] / 65535) * world.height;
      const colour = seat === "host" ? "#ffc35a" : "#7ce5ff";
      box.fillStyle = colour;
      box.fillRect(px * u - 4, py * v - 4, 8, 8);
      ctx.save();
      ctx.translate(
        (px - x) * scale + field.width / 2,
        (py - y) * scale + field.height / 2,
      );
      ctx.fillStyle = "#101820";
      ctx.strokeStyle = colour;
      ctx.lineWidth = 3;
      ctx.beginPath();
      ctx.arc(0, 0, 9, 0, Math.PI * 2);
      ctx.fill();
      ctx.stroke();
      ctx.fillRect(-28, -39, 56, 22);
      ctx.fillStyle = colour;
      ctx.font = "bold 13px system-ui";
      ctx.textAlign = "center";
      ctx.fillText(seat.toUpperCase(), 0, -23);
      ctx.restore();
    }
  }
  function paint() {
    if (!world) return;
    const w = field.width,
      h = field.height;
    const dx = Math.min(world.width / 2, w / scale / 2),
      dy = Math.min(world.height / 2, h / scale / 2);
    x = clamp(x, dx, world.width - dx);
    y = clamp(y, dy, world.height - dy);
    overlay();
    get("coords").textContent =
      Math.round(scale * 100) + "%  /  " + Math.round(x) + ", " + Math.round(y);
    if (busy) {
      dirty = true;
      return;
    }
    busy = true;
    request({
      map: world.map,
      frame: { w, h, x, y, scale, id: ++serial },
    });
  }
  // Render the transparent battlefield layer at up to two samples per
  // logical pixel, bounded by a 4K buffer. Leave clicks, zoom, terrain
  // requests and the minimap in their original coordinate system.
  function resizeOverlay() {
    const { width, height } = field;
    if (!width || !height) return;
    const density = remastered
      ? Math.min(2, Math.sqrt(8294400 / (width * height)))
      : 1;
    pins.width = Math.floor(width * density);
    pins.height = Math.floor(height * density);
    const ctx = pins.getContext("2d");
    ctx.setTransform(pins.width / width, 0, 0, pins.height / height, 0, 0);
    if (remastered) ctx.imageSmoothingQuality = "high";
  }
  // Keep detail processing off the game worker. Present the base frame
  // immediately and coalesce pans to one in-flight job and the newest view.
  let terrainFrame = null,
    detailWorker = null,
    pending = null,
    unavailable = false;
  function failedDetail() {
    detailWorker?.terminate();
    detailWorker = null;
    pending = null;
    unavailable = true;
    field.dataset.detail = "unavailable";
  }
  function requestDetail() {
    if (
      !terrainFrame ||
      terrainFrame.enhanced ||
      !remastered ||
      pending ||
      unavailable
    )
      return;
    try {
      if (!detailWorker) {
        detailWorker = new Worker("/atlas.js", { name: "ta-terrain" });
        detailWorker.onerror = failedDetail;
        detailWorker.onmessage = ({ data }) => {
          const ready = pending;
          pending = null;
          if (ready && ready === terrainFrame && ready.id === data.id) {
            ready.enhanced = data.enhanced;
            if (remastered) drawTerrain();
          } else requestDetail();
        };
      }
      pending = terrainFrame;
      // Keep the raw bytes for immediate Classic switching.
      detailWorker.postMessage(pending);
    } catch {
      failedDetail();
    }
  }
  function drawTerrain() {
    if (!terrainFrame) return;
    const { w, h, bytes, enhanced } = terrainFrame;
    const data = new Uint8ClampedArray(
      remastered && enhanced ? enhanced : bytes,
    );
    field.getContext("2d").putImageData(new ImageData(data, w, h), 0, 0);
    field.dataset.detail = !remastered
      ? "classic"
      : enhanced
        ? "ready"
        : unavailable
          ? "unavailable"
          : "pending";
    requestDetail();
  }
  function resize() {
    if (!world) return;
    const w = field.clientWidth,
      h = field.clientHeight;
    if (!w || !h) return;
    const ratio = Math.min(1, Math.sqrt(3000000 / (w * h)));
    terrainFrame = null;
    field.width = Math.floor(w * ratio);
    field.height = Math.floor(h * ratio);
    resizeOverlay();
    min = Math.min(field.width / world.width, field.height / world.height);
    scale = fit ? min : Math.max(scale, min);
    paint();
  }
  function zoom(factor, a = 0, b = 0) {
    if (!world) return;
    const next = clamp(scale * factor, min, Math.max(min, 4));
    x += a * (1 / scale - 1 / next);
    y += b * (1 / scale - 1 / next);
    scale = next;
    fit = scale === min;
    paint();
  }
  function position(e) {
    const rect = field.getBoundingClientRect();
    return [
      ((e.clientX - rect.left - rect.width / 2) * field.width) / rect.width,
      ((e.clientY - rect.top - rect.height / 2) * field.height) / rect.height,
    ];
  }
  field.onwheel = (e) => {
    if (world) {
      e.preventDefault();
      zoom(e.deltaY < 0 ? 1.25 : 0.8, ...position(e));
    }
  };
  const battling = () => field.classList.contains("battling");
  field.onpointerdown = (e) => {
    if (!world || !e.isPrimary) return;
    const look = e.button === 2 && e.ctrlKey && battling();
    const right = e.button === 2 && battling() && !look;
    if (e.button !== 0 && e.button !== 1 && !look && !right) return;
    field.setPointerCapture(e.pointerId);
    drag = {
      button: e.button,
      right,
      area: e.button === 0 && battling(),
      pos: position(e),
      x,
      y,
      moved: false,
      id: e.pointerId,
    };
  };
  field.onpointermove = (e) => {
    if (world && (!drag || drag.area)) {
      const [a, b] = position(e);
      hover({ x: x + a / scale, y: y + b / scale }, e, scale);
    }
    if (!drag || drag.id !== e.pointerId) return;
    const [a, b] = position(e),
      dx = a - drag.pos[0],
      dy = b - drag.pos[1];
    if (!drag.moved && Math.hypot(dx, dy) < 4) return;
    drag.moved = true;
    if (drag.right) return;
    if (drag.area) {
      drag.end = [a, b];
      overlay();
      return;
    }
    x = drag.x - dx / scale;
    y = drag.y - dy / scale;
    paint();
  };
  field.onpointerup = (e) => {
    if (!drag || drag.id !== e.pointerId) return;
    if (drag.area && drag.moved) {
      const pos = ([a, b]) => ({ x: x + a / scale, y: y + b / scale });
      const start = pos(drag.pos);
      drag = null;
      boxSelect(start, pos(position(e)), e);
      overlay();
      return;
    }
    const click = !drag.moved && (drag.button !== 2 || drag.right);
    drag = null;
    if (!click || !world || (busy && !battling())) return;
    const [a, b] = position(e),
      u = (x + a / scale) / world.width,
      v = (y + b / scale) / world.height;
    if (u >= 0 && u < 1 && v >= 0 && v < 1)
      mark([Math.round(u * 65535), Math.round(v * 65535)], e, scale);
  };
  field.oncontextmenu = (e) => {
    if (!world) return;
    e.preventDefault();
    // A battle takes the right button's click on its release.
    if (battling()) return;
    const [a, b] = position(e);
    mark(
      [
        clamp(Math.round(((x + a / scale) / world.width) * 65535), 0, 65535),
        clamp(Math.round(((y + b / scale) / world.height) * 65535), 0, 65535),
      ],
      e,
      scale,
    );
  };
  field.onlostpointercapture = () => {
    drag = null;
  };
  field.onkeydown = (e) => {
    if (!world) return;
    const step = 80 / scale;
    if (e.key === "ArrowLeft") x -= step;
    else if (e.key === "ArrowRight") x += step;
    else if (e.key === "ArrowUp") y -= step;
    else if (e.key === "ArrowDown") y += step;
    else return;
    e.preventDefault();
    paint();
  };
  mini.onclick = (e) => {
    if (!world) return;
    x = (e.offsetX / get("overview").clientWidth) * world.width;
    y = (e.offsetY / get("overview").clientHeight) * world.height;
    if (fit) zoom(3);
    else paint();
  };
  get("plus").onclick = () => zoom(1.5);
  get("minus").onclick = () => zoom(1 / 1.5);
  get("fit").onclick = () => {
    fit = true;
    resize();
  };
  get("expand").onclick = async () => {
    try {
      if (document.fullscreenElement) await document.exitFullscreen();
      else {
        await get("viewport").requestFullscreen();
        // In full screen the browser passes the game its Ctrl and Alt
        // keys (groups) where it can.
        await navigator.keyboard?.lock?.().catch(() => {});
      }
    } catch {
      get("hint").textContent = "Full screen is unavailable in this browser.";
    }
  };
  new ResizeObserver(resize).observe(field);
  function reset() {
    terrainFrame = null;
    detailWorker?.terminate();
    detailWorker = pending = null;
    unavailable = false;
    delete field.dataset.detail;
    world = null;
    drag = null;
    dirty = busy = false;
    serial++;
    for (const canvas of [field, pins, bounds])
      canvas.getContext("2d").clearRect(0, 0, canvas.width, canvas.height);
    mini.hidden = get("overview").hidden = get("tools").hidden = true;
    delete mini.dataset.map;
    delete field.dataset.map;
    get("coords").textContent = get("hint").textContent = "";
  }
  return {
    reset,
    setGraphics,
    get remastered() {
      return remastered;
    },
    start(p) {
      get("hint").textContent =
        p.warning || "Drag to pan · Scroll to zoom · Click to pin";
      // Match the engine's meaningful_span while preserving the raw pixels.
      const a = p.squaresWide * 16 - 32,
        b = p.squaresHigh * 16 - 128;
      let mw = p.width,
        mh = p.height;
      if (a > 0 && b > 0) {
        if (a >= b) mh = Math.floor((mh * b) / a) || mh;
        else mw = Math.floor((mw * a) / b) || mw;
      }
      get("overview").style.aspectRatio = mw + " / " + mh;
      mini.style.width = (100 * p.width) / mw + "%";
      get("overview").classList.toggle("only", !p.world);
      if (!p.world) return;
      world = { ...p.world, map: p.map };
      fit = false;
      scale = Math.min(
        1,
        Math.max(
          field.clientWidth / world.width,
          field.clientHeight / world.height,
        ),
      );
      get("tools").hidden = false;
      x = world.width / 2;
      y = world.height / 2;
      bounds.width = mw;
      bounds.height = mh;
      resize();
    },
    view: () => ({ x, y, scale, width: field.width, height: field.height }),
    pan(dx, dy) {
      x += dx / scale;
      y += dy / scale;
      fit = false;
      paint();
    },
    focus(a, b) {
      x = a;
      y = b;
      scale = Math.max(min, 1);
      fit = false;
      paint();
    },
    repaint: overlay,
    show(data) {
      markers = data;
      overlay();
    },
    receive(frame) {
      if (!world || frame.id !== serial) return;
      busy = false;
      if (dirty) {
        dirty = false;
        paint();
        return;
      }
      terrainFrame = frame;
      drawTerrain();
      field.dataset.map = frame.map;
      field.dataset.frame = String(++stamp);
    },
  };
}

if (
  typeof self !== "undefined" &&
  self.name === "ta-terrain" &&
  typeof document === "undefined"
) {
  self.onmessage = ({ data }) => {
    const { bytes, w, h, id } = data;
    const enhanced = terrainDetail(
      new Uint8ClampedArray(bytes),
      w,
      h,
      data,
    ).buffer;
    self.postMessage({ id, enhanced }, [enhanced]);
  };
}

// Work across the assembled tiles so tile borders
// receive the same small contrast adjustment as interior pixels.
function terrainDetail(src, w, h, camera) {
  const variation = camera?.scale ? groundVariation(camera, w, h) : null;
  const dst = src.slice();
  if (w < 3 || h < 3) return dst;
  // Cache luminance for three scanlines. Use -1 for the transparent apron.
  let above = new Int16Array(w),
    current = new Int16Array(w),
    below = new Int16Array(w);
  function read(line, y) {
    for (let x = 0, i = y * w * 4; x < w; x++, i += 4)
      line[x] = src[i + 3] ? src[i] + 2 * src[i + 1] + src[i + 2] : -1;
  }
  read(above, 0);
  read(current, 1);
  for (let y = 1; y < h - 1; y++) {
    read(below, y + 1);
    const tint = variation?.(y);
    for (let x = 1, i = (y * w + 1) * 4; x < w - 1; x++, i += 4) {
      const l = current[x],
        a = above[x],
        b = below[x],
        c = current[x - 1],
        d = current[x + 1];
      if ((l | a | b | c | d) < 0) continue;
      const boost = Math.max(
        -8,
        Math.min(8, (4 * l - a - b - c - d + 32) >> 6),
      );
      const tone = tint ? tint[x] : 0;
      const shade = (tone * Math.min(128, l, 1020 - l)) >> 7;
      dst[i] = src[i] + boost + shade + (shade >> 3);
      dst[i + 1] = src[i + 1] + boost + shade;
      dst[i + 2] = src[i + 2] + boost + shade - (shade >> 2);
    }
    const old = above;
    above = current;
    current = below;
    below = old;
  }
  return dst;
}
// Smooth, map-seeded variation breaks up repeated 32px tiles. Evaluate
// only the lattice rows in view. Both ends of a pan sample the same world
// coordinates, including when a camera crosses a tile boundary.
function groundVariation({ x, y, scale, map }, w, h) {
  let seed = 5381;
  for (const c of map || "") seed = Math.imul(seed, 33) ^ c.charCodeAt(0);
  const hash = (x, y) => {
    let n = seed ^ Math.imul(x, 374761393) ^ Math.imul(y, 668265263);
    n = Math.imul(n ^ (n >>> 13), 1274126177);
    return ((n ^ (n >>> 16)) >>> 0) / 2147483648 - 1;
  };
  const smooth = (t) => t * t * (3 - 2 * t);
  const bands = [];
  const out = new Float32Array(w);
  for (const [size, strength] of [
    [193, 16],
    [53, 10],
    [13, 5],
  ]) {
    const amplitude = strength * Math.min(1, (scale * size) / 4);
    const start = (x - w / 2 / scale) / size,
      base = Math.floor(start);
    const count = Math.ceil(w / scale / size) + 3;
    // A very distant view must never allocate a whole world-sized row.
    if (count > 16384 || scale * size < 1) continue;
    const weight = new Float32Array(w),
      cell = new Uint16Array(w);
    for (let i = 0; i < w; i++) {
      const at = start + i / scale / size;
      cell[i] = Math.floor(at) - base;
      weight[i] = smooth(at - Math.floor(at));
    }
    let previous = NaN;
    const lo = new Float32Array(count),
      hi = new Float32Array(count),
      line = new Float32Array(count);
    bands.push((j) => {
      const at = (y + (j - h / 2) / scale) / size,
        row = Math.floor(at);
      if (row !== previous) {
        for (let k = 0; k < count; k++) {
          lo[k] = hash(base + k, row) * amplitude;
          hi[k] = hash(base + k, row + 1) * amplitude;
        }
        previous = row;
      }
      const f = smooth(at - row);
      for (let k = 0; k < count; k++) line[k] = lo[k] + (hi[k] - lo[k]) * f;
      for (let i = 0; i < w; i++) {
        const k = cell[i];
        out[i] += line[k] + (line[k + 1] - line[k]) * weight[i];
      }
    });
  }
  return (j) => {
    out.fill(0);
    for (const add of bands) add(j);
    return out;
  };
}

// Pick up plate edges and seams from neighbouring opaque pixels. A unit's
// finish is fixed across animation frames. Preserve saturated team markings,
// silhouettes and alpha, and never sample the next heading in a sprite sheet.
function surfaceDetail(data, w, h, finish) {
  const src = data.slice(),
    row = 4 * w;
  const lum = (i) => (src[i] + src[i + 1] * 2 + src[i + 2]) / 4;
  for (let y = 1; y < h - 1; y++)
    for (let i = y * row + 4; i < (y + 1) * row - 4; i += 4) {
      if (!src[i + 3]) continue;
      const r = src[i],
        g = src[i + 1],
        b = src[i + 2];
      const saturation = Math.max(r, g, b) - Math.min(r, g, b);
      if (saturation > 85) continue;
      const center = lum(i);
      const left = src[i - 1] ? lum(i - 4) : center,
        right = src[i + 7] ? lum(i + 4) : center;
      const top = src[i - row + 3] ? lum(i - row) : center,
        bottom = src[i + row + 3] ? lum(i + row) : center;
      const edge = center - (left + right + top + bottom) / 4;
      const rim =
        !src[i - row + 3] || !src[i - 1]
          ? 14
          : !src[i + row + 3] || !src[i + 7]
            ? -12
            : 0;
      const relief = Math.max(
        -19,
        Math.min(19, edge * 0.54 + (bottom - top + right - left) * 0.05 + rim),
      );
      const mid =
        Math.min(1, center / 60, (255 - center) / 60) * (1 - saturation / 86);
      // Vary the response of light and dark panels without adding noise
      // tied to screen pixels, which would slide as a turret rotates.
      const panel = (center - 128) / 128;
      const tone =
        finish === 1 ? 8 + panel * 6 : finish === 2 ? -9 + panel * 8 : 0;
      const warmth = finish === 3 ? 8 : finish === 4 ? -7 : 0;
      const value = relief + mid * tone;
      data[i] += value + mid * warmth;
      data[i + 1] += value;
      data[i + 2] += value - mid * warmth;
    }
}
