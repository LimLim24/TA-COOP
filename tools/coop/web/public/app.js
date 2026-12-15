// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
const el = (id) => document.getElementById(id);
const ctx = el("terrain").getContext("2d");
ctx.strokeStyle = "#83afbd";
ctx.lineWidth = 1.6;
for (let n = 0; n < 52; n++) {
  ctx.beginPath();
  for (let j = 0; j <= 300; j++) {
    const a = (j * Math.PI) / 150,
      r =
        (32 + 13 * n) *
        (1 + 0.12 * Math.sin(a * 4 + n / 14) + 0.08 * Math.cos(7 * a));
    ctx.lineTo(780 + r * Math.cos(a), 190 + 0.75 * r * Math.sin(a));
  }
  ctx.stroke();
}
let worker, timer, version, total;
const size = (n) => (n / 1048576).toFixed(1) + " MiB";
async function api(path, data) {
  const response = await fetch(
    path,
    data
      ? {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify(data),
        }
      : {},
  );
  if (response.status === 401) {
    if (path === "/login")
      throw Error("Check your player code or wait a minute and retry.");
    clearInterval(timer);
    worker?.terminate();
    el("room").hidden = true;
    el("login").hidden = false;
    el("intro").textContent = "Use your private player code to connect.";
    return null;
  }
  if (!response.ok) throw Error("Server unavailable. Reload to reconnect.");
  return response.json();
}
function error(e) {
  el("error").textContent = e.message;
}
function show(s) {
  if (!s) return;
  for (const seat of ["host", "guest"])
    el(seat).textContent = s.seats[seat] + (s.seat === seat ? " · you" : "");
}
async function enter() {
  const s = await api("/state");
  if (!s) return;
  const m = await api("/manifest");
  if (!m) return;
  el("login").hidden = true;
  el("room").hidden = false;
  show(s);
  el("intro").textContent =
    "Game data stays on this browser after sign-out. Use a trusted computer.";
  version = m.version;
  total = m.files.reduce((sum, f) => sum + f.size, 0);
  el("summary").textContent =
    m.files.length +
    " archive(s)  /  " +
    size(total) +
    (m.files.some((f) => f.name === "totala1.hpi")
      ? ""
      : "  /  Base game missing");
  el("files").replaceChildren();
  for (const f of m.files) {
    const li = document.createElement("li");
    li.textContent = f.name + " · " + size(f.size);
    el("files").append(li);
  }
  clearInterval(timer);
  timer = setInterval(() => api("/state").then(show).catch(error), 5000);
}
el("login").onsubmit = async (e) => {
  e.preventDefault();
  el("error").textContent = "";
  try {
    await api("/login", { code: el("code").value.trim() });
    el("code").value = "";
    await enter();
  } catch (err) {
    error(err);
  }
};
el("exit").onclick = async () => {
  try {
    await api("/logout", {});
    location.reload();
  } catch (err) {
    error(err);
  }
};
function busy(on) {
  el("sync").disabled = el("clear").disabled = on;
}
async function run(clear) {
  busy(true);
  el("error").textContent = "";
  el("progress").value = 0;
  el("report").textContent = clear
    ? "Clearing this browser…"
    : "Checking local files…";
  try {
    const state = await api("/ready", { version: null });
    if (!state) {
      busy(false);
      return;
    }
    show(state);
    // A new worker for every check: ending the last one releases its files.
    worker?.terminate();
    el("maps").hidden = true;
    worker = new Worker("/worker.js");
  } catch (err) {
    busy(false);
    error(err);
    return;
  }
  worker.onerror = () => {
    busy(false);
    error(Error("Local reader failed. Try a current desktop browser."));
  };
  worker.onmessage = async ({ data: d }) => {
    if (d.progress) {
      el("progress").value = d.progress / total;
      el("report").textContent = d.name + " · " + size(d.progress) + " checked";
      return;
    }
    if (d.picture) return draw(d.picture);
    if (d.error && d.map !== undefined) {
      el("mapinfo").textContent = d.map + " · " + d.error;
      el("minimap").hidden = true;
      return;
    }
    busy(false);
    if (d.error) {
      worker.terminate();
      error(Error(d.error));
      el("report").textContent = "Check incomplete.";
      return;
    }
    d = d.done;
    if (clear) worker.terminate();
    el("report").textContent = clear
      ? "Local archives cleared."
      : d.count +
        " entries read locally · " +
        size(d.downloaded) +
        " downloaded · " +
        size(total - d.downloaded) +
        " reused";
    el("sync").textContent = clear ? "Prepare this computer" : "Check again";
    if (!clear) maps(d);
    try {
      show(await api("/ready", { version: clear ? null : version }));
    } catch (err) {
      error(err);
    }
  };
  worker.postMessage({ clear, version });
}
// The maps the mounted archives hold, and the first one's stored minimap.
function maps(d) {
  el("order").textContent =
    "Mounted in the game's order: " +
    d.mounted.join(", ") +
    (d.unused.length ? " · not mounted: " + d.unused.join(", ") : "");
  el("map").replaceChildren(
    ...d.maps.map((name) => {
      const option = document.createElement("option");
      option.textContent = option.value = name;
      return option;
    }),
  );
  el("maps").hidden = false;
  if (d.maps.length) worker.postMessage({ map: el("map").value });
  else el("mapinfo").textContent = "These archives hold no maps.";
}
function draw(p) {
  const canvas = el("minimap");
  canvas.width = p.width;
  canvas.height = p.height;
  canvas
    .getContext("2d")
    .putImageData(
      new ImageData(new Uint8ClampedArray(p.rgba.buffer), p.width, p.height),
      0,
      0,
    );
  canvas.hidden = false;
  canvas.dataset.map = p.map;
  el("mapinfo").textContent =
    [p.missionName || p.map, p.planet, p.mapSize].filter(Boolean).join(" · ") +
    " · read from this computer";
}
el("map").onchange = () => {
  el("mapinfo").textContent = "Reading…";
  worker.postMessage({ map: el("map").value });
};
el("sync").onclick = () => run(false);
el("clear").onclick = () => {
  if (confirm("Delete TA-COOP archives cached in this browser?")) run(true);
};
enter().catch(error);
