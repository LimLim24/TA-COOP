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
      frame: { w, h, x, y, scale, remastered, id: ++serial },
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
  // The worker computes the enhanced copy while scrolling. Only a switch
  // from Classic before the next frame needs to compute it on the page.
  let terrainFrame = null;
  function drawTerrain() {
    if (!terrainFrame) return;
    const { w, h, bytes } = terrainFrame;
    if (remastered && !terrainFrame.enhanced)
      terrainFrame.enhanced = terrainDetail(
        new Uint8ClampedArray(bytes),
        w,
        h,
      ).buffer;
    const data = new Uint8ClampedArray(
      remastered ? terrainFrame.enhanced : bytes,
    );
    field.getContext("2d").putImageData(new ImageData(data, w, h), 0, 0);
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

// Shared with worker.js. Work across the assembled tiles so tile borders
// receive the same small contrast adjustment as interior pixels.
function terrainDetail(src, w, h) {
  const dst = src.slice(),
    row = w * 4;
  // The same correction on all channels preserves the original hue.
  // Avoid the black margin where the map ends.
  const luma = (i) => src[i] + 2 * src[i + 1] + src[i + 2];
  for (let y = 1; y < h - 1; y++) {
    const end = (y + 1) * row - 4;
    for (let i = y * row + 4; i < end; i += 4) {
      if (
        !src[i + 3] ||
        !src[i - row + 3] ||
        !src[i + row + 3] ||
        !src[i - 1] ||
        !src[i + 7]
      )
        continue;
      const detail =
        4 * luma(i) - luma(i - row) - luma(i + row) - luma(i - 4) - luma(i + 4);
      const boost = Math.max(-8, Math.min(8, Math.round(detail / 64)));
      dst[i] += boost;
      dst[i + 1] += boost;
      dst[i + 2] += boost;
    }
  }
  return dst;
}
