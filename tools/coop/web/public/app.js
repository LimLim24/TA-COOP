// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
const invite = location.hash.slice(1);
const inviteHeaders = invite ? { "X-Room-Invite": invite } : {};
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
let worker,
  timer,
  version,
  total,
  seat,
  selection,
  loaded = false,
  choosing = false,
  revision = -1;
const atlas = makeAtlas(
  (message) => worker.postMessage(message),
  (point) => send("/mark", { point }),
);
el("unmark").onclick = () => send("/mark", { point: null });
async function send(path, data) {
  try {
    show(await api(path, { ...data, revision, version }));
    el("error").textContent = "";
  } catch (err) {
    error(err);
    await api("/state").then(show).catch(error);
  }
}
const size = (n) => (n / 1048576).toFixed(1) + " MiB";
async function api(path, data) {
  const response = await fetch(
    path,
    data
      ? {
          method: "POST",
          headers: { ...inviteHeaders, "Content-Type": "application/json" },
          body: JSON.stringify(data),
        }
      : { headers: inviteHeaders },
  );
  if (response.status === 401 || response.status === 403) {
    if (response.status === 401 && path === "/login")
      throw Error(
        "Check your invitation and password, or wait a minute and retry.",
      );
    clearInterval(timer);
    worker?.terminate();
    loaded = false;
    revision = -1;
    selection = null;
    atlas.reset();
    el("instruction").textContent =
      "Prepare your files to explore the terrain and share markers with your teammate.";
    el("maps").hidden = true;
    el("empty").hidden = false;
    el("exit").hidden = true;
    el("report").textContent = "Files stay on this computer after sign-out.";
    el("progress").value = 0;
    el("order").textContent = "";
    el("files").replaceChildren();
    busy(false);
    el("room").hidden = true;
    el("login").hidden = false;
    el("intro").textContent = "Enter your name and the room password.";
    if (response.status === 403) {
      el("login").hidden = true;
      error(Error("Access denied. Check your room address."));
    }
    return null;
  }
  if (response.status === 409) throw Error((await response.json()).error);
  if (!response.ok) throw Error("Server unavailable. Reload to reconnect.");
  return response.json();
}
function error(e) {
  el("error").textContent = e.message;
}
function show(s) {
  if (!s || s.revision < revision) return;
  seat = s.seat;
  revision = s.revision;
  el("map").dataset.revision = String(revision);
  selection = s.selection;
  for (const key of ["host", "guest"]) {
    el(key + "Name").textContent =
      s.names[key] || (key === "host" ? "Host" : "Guest");
    el(key).textContent = s.seats[key] + (seat === key ? " · you" : "");
    el(key).classList.toggle("active", s.seats[key] === "verified");
  }
  if (!loaded) return;
  el("role").textContent =
    seat === "host" ? "CHOOSE A MAP" : "HOST’S SELECTION";
  el("map").disabled = seat !== "host" || choosing;
  el("unmark").disabled = !s.pins[seat];
  atlas.show(s.pins);
  if (selection && selection !== el("map").value && !choosing) {
    el("map").value = selection;
    if (el("map").value) readMap();
    else {
      atlas.reset();
      el("mapinfo").textContent =
        "Shared map unavailable. Check your files again.";
    }
  }
}
async function enter() {
  const s = await api("/state");
  if (!s) return;
  const m = await api("/manifest");
  if (!m) return;
  el("login").hidden = true;
  el("exit").hidden = false;
  el("room").hidden = false;
  show(s);
  el("intro").textContent =
    "Game data stays on this browser after sign-out. Use a trusted computer.";
  version = m.version;
  total = m.files.reduce((sum, f) => sum + f.size, 0);
  const edition = m.files.some((f) => f.name === "totala1.hpi")
    ? "Total Annihilation"
    : m.files.some((f) => f.name === "tademo.hpi")
      ? "1997 demo"
      : "Partial game data";
  el("summary").textContent = edition + " · " + size(total);
  el("files").replaceChildren();
  for (const f of m.files) {
    const li = document.createElement("li");
    li.textContent = f.name + " · " + size(f.size);
    el("files").append(li);
  }
  clearInterval(timer);
  timer = setInterval(() => api("/state").then(show).catch(error), 1500);
}
el("login").onsubmit = async (e) => {
  e.preventDefault();
  el("error").textContent = "";
  try {
    const name = el("playerName").value.trim();
    if ((invite && !name) || (name && !/^[\p{L}\p{N}_ .’-]{1,18}$/u.test(name)))
      throw Error(
        "Use 1–18 letters, numbers, spaces, underscores, dots, apostrophes or hyphens.",
      );
    await api("/login", { name, code: el("code").value.trim() });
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
    loaded = false;
    atlas.reset();
    el("instruction").textContent =
      "Prepare your files to explore the terrain and share markers with your teammate.";
    el("maps").hidden = true;
    el("empty").hidden = false;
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
    if (d.frame) return atlas.receive(d.frame);
    if (d.picture) {
      if (d.picture.map === el("map").value) draw(d.picture);
      return;
    }
    if (d.error && d.map !== undefined) {
      if (d.map !== el("map").value) return;
      atlas.reset();
      el("hint").textContent = "Preview unavailable";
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
    if (clear) el("order").textContent = "";
    else maps(d);
    try {
      const result = await api("/ready", { version: clear ? null : version });
      if (!result) return;
      show(result);
      if (loaded && seat === "host" && !selection) await chooseMap();
    } catch (err) {
      error(err);
    }
  };
  worker.postMessage({ clear, version, invite });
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
  el("instruction").textContent = d.maps.length
    ? "Prepare your files to view the map."
    : "No maps found. Add archives containing matching OTA and TNT files to the server.";
  if (!d.maps.length) return;
  atlas.reset();
  loaded = true;
  el("empty").hidden = true;
  el("maps").hidden = false;
  if (selection && d.maps.includes(selection)) el("map").value = selection;
  if (seat === "guest" && !selection) {
    el("map").selectedIndex = -1;
    el("title").textContent = "Waiting for host";
    el("mapinfo").textContent = "Waiting for a shared map.";
  } else if (selection) readMap();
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
  el("overview").hidden = false;
  el("title").textContent = p.missionName || p.map;
  atlas.start(p);
  canvas.dataset.map = p.map;
  el("mapinfo").textContent =
    [p.missionName || p.map, p.planet, p.mapSize].filter(Boolean).join(" · ") +
    " · read from this computer";
}
function readMap() {
  atlas.reset();
  el("title").textContent = el("map").value;
  el("mapinfo").textContent = "Reading…";
  worker.postMessage({ map: el("map").value });
}
async function chooseMap() {
  if (!loaded || seat !== "host") return;
  choosing = true;
  el("map").disabled = true;
  readMap();
  await send("/select", { map: el("map").value });
  choosing = false;
  el("map").disabled = false;
}
el("map").onchange = chooseMap;
el("sync").onclick = () => run(false);
el("clear").onclick = () => {
  if (confirm("Delete TA-COOP archives cached in this browser?")) run(true);
};
// Presence polls do not extend a session. Report real local camera activity
// at most once per minute, without transmitting the camera coordinates.
let lastActivity = 0;
function activity(e) {
  const now = Date.now();
  if (e.isTrusted && !el("room").hidden && now - lastActivity >= 60000) {
    lastActivity = now;
    api("/activity", {}).catch(error);
  }
}
for (const type of ["pointerdown", "wheel", "keydown"])
  el("room").addEventListener(type, activity, { passive: true });
enter().catch(error);
