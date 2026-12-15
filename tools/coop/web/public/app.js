// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// A single-player room opens with "#launch=" and a one-time token, which
// leaves the address at once; any other fragment is a seat invitation.
const fragment = location.hash.slice(1);
const launch = fragment.startsWith("launch=") ? fragment.slice(7) : "";
const invite = launch ? "" : fragment;
if (launch) history.replaceState(null, "", location.pathname);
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
  revision = -1,
  solo = false;
const atlas = makeAtlas(
  (message) => worker.postMessage(message),
  (point, e, scale) =>
    game
      ? battleClick(point, e, scale)
      : solo
        ? undefined
        : send("/mark", { point }),
  (...args) => game?.paint(...args),
  (...args) => game?.box(...args),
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
    const refusal = await response.json().catch(() => ({}));
    resetBattle();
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
    } else if (refusal.solo) {
      // Single player has no password: only the host window lets you in.
      el("login").hidden = true;
      error(
        Error(
          "This game link has been used or has expired. Choose Open game in the TA-COOP window.",
        ),
      );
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
  if (s.solo !== solo) soloView(s.solo === true);
  el("map").dataset.revision = String(revision);
  selection = s.selection;
  for (const key of solo ? ["host"] : ["host", "guest"]) {
    el(key + "Name").textContent =
      s.names[key] || (key === "host" ? "Host" : "Guest");
    el(key).textContent = s.seats[key] + (seat === key ? " · you" : "");
    el(key).classList.toggle("active", s.seats[key] === "verified");
  }
  if (!loaded) return;
  battleState(s);
  el("role").textContent = s.battle
    ? {
        skirmish: solo ? "SKIRMISH" : "ALLIED SKIRMISH",
        duel: "DEATHMATCH",
        campaign: "CAMPAIGN",
      }[s.battle.settings.mode]
    : seat === "host"
      ? "CHOOSE A MAP"
      : "HOST’S SELECTION";
  el("map").disabled = seat !== "host" || choosing || !!s.battle;
  el("unmark").disabled = !s.pins[seat];
  el("unmark").hidden ||= solo;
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
// Single player: one seat against the computer, so no guest, sign-out,
// markers for a teammate or deathmatch. The server says which room it is.
function soloView(on) {
  solo = on;
  el("badge").textContent = on ? "SINGLE PLAYER" : "PRIVATE SERVER";
  el("guestSeat").hidden = on;
  el("exit").hidden ||= on;
  el("sideA").parentElement.firstChild.textContent = on ? "Your side" : "Host";
  el("restart").hidden = !on;
  const options = el("mode").options;
  for (const option of options) {
    if (option.value === "duel") option.hidden = option.disabled = on;
    if (option.value === "skirmish")
      option.textContent = on ? "Skirmish · you v computer" : "Allied skirmish";
    if (option.value === "campaign")
      option.textContent = on ? "Campaign" : "Campaign co-op";
  }
  if (on && el("mode").value === "duel") el("mode").value = "skirmish";
  if (on && el("maps").hidden)
    el("instruction").textContent =
      "Prepare your files to explore the terrain and start a battle.";
  modeInfo();
}
async function enter() {
  if (launch) {
    // Spend the one-time token before anything else asks for a session.
    if (!(await api("/launch", { launch }))) return;
  }
  const s = await api("/state");
  if (!s) return;
  const m = await api("/manifest");
  if (!m) return;
  el("login").hidden = true;
  el("exit").hidden = s.solo === true;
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
    el("instruction").textContent = solo
      ? "Prepare your files to explore the terrain and start a battle."
      : "Prepare your files to explore the terrain and share markers with your teammate.";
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
  mapData = p;
  atlas.start(p);
  if (lastState) battleState(lastState);
  canvas.dataset.map = p.map;
  el("mapinfo").textContent =
    [p.missionName || p.map, p.planet, p.mapSize].filter(Boolean).join(" · ") +
    " · read from this computer";
}
function readMap() {
  mapData = null;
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

let mapData, lastState, game;
function resetBattle() {
  game = null;
  lastState = null;
  mapData = null;
  el("battlePanel").hidden = true;
  el("storage").hidden = false;
}
function modeInfo() {
  const mode = el("mode").value,
    mission = mode === "campaign";
  el("modeNote").textContent = mission
    ? solo
      ? "Command the mission's army. Select a mission with starting units. Only basic objectives are supported."
      : "Share one army. Select a mission with starting units. Only basic objectives are supported."
    : mode === "duel"
      ? "Two opposing armies. Each player controls their own base."
      : solo
        ? "Your base against one computer army."
        : "Two allied bases against one computer army.";
  for (const k of ["sideA", "sideB", "victory"])
    el(k).parentElement.hidden = mission || (solo && k === "sideB");
  el("difficulty").parentElement.hidden = mode === "duel";
}
el("mode").onchange = modeInfo;
modeInfo();
el("start").onclick = () => {
  const value = (k) => el(k).value;
  const settings = {
    mode: value("mode"),
    host: value("sideA"),
    guest: value("sideB"),
    fog: value("fog") === "on",
    difficulty: value("difficulty"),
    resources: +value("resources"),
    speed: +value("speed"),
    limit: +value("limit"),
    victory: value("victory"),
  };
  try {
    battleSimulation(mapData, { ...settings, solo });
  } catch (e) {
    return error(e);
  }
  send("/start", { settings });
};
el("pause").onclick = () => send("/pause", {});
el("end").onclick = () => {
  if (confirm(solo ? "End the battle?" : "End the battle for both players?"))
    send("/end", {});
};
el("restart").onclick = () => {
  if (confirm("Restart this battle from the beginning?")) send("/restart", {});
};
function battleState(s) {
  lastState = s;
  const on = !!s.battle,
    host = seat === "host";
  el("battlePanel").hidden = !mapData?.world || mapData.map !== s.selection;
  el("setup").hidden = on || !host;
  el("start").disabled = !Object.values(s.seats).every((v) => v === "verified");
  el("start").textContent = el("start").disabled
    ? solo
      ? "Prepare this computer first"
      : "Waiting for both players"
    : "Start battle";
  el("live").hidden = !on;
  el("waiting").hidden = host || on;
  el("unmark").hidden = on;
  el("storage").hidden = on;
  el("end").hidden = !host;
  if (!on) el("nextMission").hidden = true;
  el("field").classList.toggle("battling", on);
  if (!on) {
    game = null;
    el("hint").textContent = "";
    return;
  }
  if (
    game?.revision === s.revision ||
    !mapData?.world ||
    mapData.map !== s.selection
  )
    return;
  try {
    game = playBattle(mapData, { ...s.battle.settings, solo });
    game.begin();
  } catch (e) {
    error(e);
  }
}
function battleClick(point, e, scale) {
  game.click(point, e, scale);
}
function playBattle(p, c) {
  const sim = battleSimulation(p, c),
    i = sim.owner(seat),
    team = sim.team(i);
  let ids = [],
    intent = "move",
    kind = "",
    cursor = 0,
    queue = [],
    lastKind = null,
    lastShot = [],
    paused = false;
  const groups = new Map();
  const match = { revision, begin, paint, click, box, shortcut };
  function box(a, b, add) {
    const list = own().filter(
      (u) =>
        u.speed &&
        (u.x - a.x) * (u.x - b.x) <= 0 &&
        (u.y - a.y) * (u.y - b.y) <= 0,
    );
    select(add ? [...new Set([...selected(), ...list])] : list);
  }
  function shortcut(e) {
    if (/^Digit[0-9]$/.test(e.code)) {
      e.preventDefault();
      if (e.ctrlKey) groups.set(e.code, ids.slice());
      else if (groups.has(e.code))
        select(own().filter((u) => groups.get(e.code).includes(u.id)));
    } else if (e.key === "Escape") select([]);
    else if (!e.ctrlKey && !e.altKey && !e.metaKey) {
      const id = { a: "attack", s: "stop", p: "patrol", h: "home" }[
        e.key.toLowerCase()
      ];
      if (id) el(id).click();
    }
  }
  const own = () => sim.units.filter((u) => u.i === i);
  const selected = () => own().filter((u) => ids.includes(u.id));
  const focus = () => {
    const a = own(),
      u =
        a.find((u) => u.kind === "commander") || a.find((u) => u.speed) || a[0];
    if (u) atlas.focus(u.x, u.y);
  };
  function select(list) {
    ids = list.slice(0, 40).map((u) => u.id);
    intent = "move";
    kind = "";
    refresh();
    atlas.repaint();
  }
  function order(op, point = [0, 0], type = "") {
    if (sim.winner !== null) return;
    send("/order", { ids, op, point, kind: type });
    intent = "move";
    kind = "";
    refresh();
  }
  function click(point, e, scale) {
    const a = sim.point(point);
    const near = own()
      .filter((u) => sim.dist(a, u) < (16 / scale) ** 2)
      .sort((u, v) => sim.dist(u, a) - sim.dist(v, a))[0];
    if (kind) {
      if (sim.dist(selected()[0] || a, a) > 300 ** 2)
        return error(Error("Build within the gold circle."));
      order("build", point, kind);
    } else if (e.button !== 2 && near && intent === "move") {
      select(
        e.shiftKey
          ? ids.includes(near.id)
            ? selected().filter((u) => u !== near)
            : [...selected(), near]
          : [near],
      );
    } else if (selected().some((u) => u.speed)) order(intent, point);
  }
  function begin() {
    el("objective").textContent =
      sim.objective +
      " · " +
      (solo
        ? { campaign: "Campaign", skirmish: "Skirmish" }
        : {
            campaign: "Shared army",
            duel: "Deathmatch",
            skirmish: "Allied skirmish",
          })[c.mode];
    el("nextMission").hidden = true;
    const mission = /^(.*?)([0-9]+)$/.exec(p.map);
    const next =
      mission &&
      mission[1] + String(+mission[2] + 1).padStart(mission[2].length, "0");
    if (
      next &&
      c.mode === "campaign" &&
      seat === "host" &&
      Array.from(el("map").options).some((o) => o.value === next)
    ) {
      el("nextMission").onclick = async () => {
        await send("/end", {});
        if (game) return;
        el("map").value = next;
        await chooseMap();
      };
      match.next = true;
    }
    el("home").onclick = focus;
    el("army").onclick = () =>
      select(own().filter((u) => u.speed && u.kind !== "commander"));
    el("stop").onclick = () => order("stop");
    el("surrender").onclick = () => {
      if (confirm(solo ? "Concede the battle?" : "Concede for your team?"))
        order("surrender");
    };
    for (const op of ["attack", "patrol"])
      el(op).onclick = () => {
        intent = op;
        kind = "";
        refresh();
      };
    focus();
    select([
      own().find((u) => u.kind === "commander") ||
        own().find((u) => u.speed) ||
        own()[0],
    ]);
    poll();
  }
  function refresh() {
    const a = selected(),
      u = a[0],
      b = sim.banks[i];
    el("stock").textContent =
      "M " + b.m + "   ·   E " + b.e + "   ·   " + own().length + "/" + c.limit;
    el("picked").textContent =
      a.length > 1
        ? a.length + " units selected"
        : u
          ? u.title +
            " · " +
            u.hp +
            "/" +
            u.max +
            (u.orders.length
              ? " · " +
                u.orders[0].kind +
                " " +
                Math.ceil(Math.max(0, u.orders[0].remaining) / 10) +
                "s (" +
                u.orders.length +
                ")"
              : "")
          : "Select a friendly unit";
    el("hint").textContent = kind
      ? "Place " + kind + " inside the circle"
      : intent !== "move"
        ? intent.toUpperCase() + " · Choose destination"
        : "";
    const menu = a.length === 1 ? u.kind : "";
    if (lastKind !== menu) {
      lastKind = menu;
      el("choices").replaceChildren();
      for (const k of products[menu] || []) {
        const btn = document.createElement("button"),
          cost = document.createElement("small");
        btn.textContent = k;
        btn.dataset.product = k;
        const portrait = p.scenario.portraits[sim.code(k, i)];
        if (portrait) {
          const icon = document.createElement("canvas");
          icon.width = icon.height = 96;
          icon
            .getContext("2d")
            .putImageData(new ImageData(portrait, 96, 96), 0, 0);
          btn.prepend(icon);
        }
        cost.textContent = roster[k][6] + " M · " + roster[k][7] + " E";
        btn.append(cost);
        btn.onclick = () => {
          if (menu === "commander") {
            kind = k;
            refresh();
            atlas.repaint();
          } else order("build", [0, 0], k);
        };
        el("choices").append(btn);
      }
    }
    for (const btn of el("choices").children) {
      const r = roster[btn.dataset.product];
      btn.disabled =
        b.m < r[6] ||
        b.e < r[7] ||
        own().length >= c.limit ||
        u?.orders.length >= 8;
    }
  }
  async function poll() {
    if (game !== match) return;
    try {
      const r = await api("/turn", {
        cursor,
        revision: match.revision,
        version,
      });
      if (!r || game !== match) return;
      queue.push(...r.orders);
      cursor += r.orders.length;
      if (!r.more) {
        for (
          let n = 0;
          n < 80 && sim.tick < r.tick && sim.winner === null;
          n++
        ) {
          while (queue.length && queue[0][0] <= sim.tick + 1)
            sim.apply(queue.shift());
          if (sim.winner !== null) break;
          sim.step();
          if (sim.shots.length) lastShot = [sim.tick, sim.shots.slice()];
        }
      }
      if (sim.winner === team && match.next) el("nextMission").hidden = false;
      paused = r.paused;
      el("pause").textContent = paused ? "Resume" : "Pause";
      el("result").textContent =
        sim.winner !== null
          ? sim.winner === team
            ? "Victory"
            : "Defeat"
          : r.waiting
            ? "Waiting for player"
            : paused
              ? "Paused"
              : Math.floor(sim.tick / 600) +
                ":" +
                String(Math.floor(sim.tick / 10) % 60).padStart(2, "0") +
                " · " +
                c.speed +
                "×";
      refresh();
      atlas.repaint();
    } catch (e) {
      if (game === match) el("result").textContent = "Reconnecting…";
    }
    if (game === match && sim.winner === null) setTimeout(poll, 110);
  }
  function paint(ctx, mini, v) {
    const x = (u) => (u.x - v.x) * v.scale + ctx.canvas.width / 2,
      y = (u) => (u.y - v.y) * v.scale + ctx.canvas.height / 2;
    const ring = (u, r, color) => {
      ctx.strokeStyle = color;
      ctx.beginPath();
      ctx.arc(x(u), y(u), r, 0, Math.PI * 2);
      ctx.stroke();
    };
    ctx.save();
    ctx.lineWidth = 2;
    if (c.fog) {
      ctx.fillStyle = "#06101bb0";
      ctx.fillRect(0, 0, ctx.canvas.width, ctx.canvas.height);
      ctx.globalCompositeOperation = "destination-out";
      ctx.fillStyle = "black";
      for (const u of sim.units)
        if (sim.team(u.i) === team) {
          ctx.beginPath();
          ctx.arc(x(u), y(u), u.sight * v.scale, 0, Math.PI * 2);
          ctx.fill();
        }
      ctx.globalCompositeOperation = "source-over";
    }
    if (sim.goal && c.mode === "campaign") {
      const beacon = { x: sim.goal[1], y: sim.goal[2] };
      ring(beacon, Math.max(14, sim.goal[3] * v.scale), "#ffcd59");
      mini.fillStyle = "#ffcd59";
      mini.fillRect(beacon.x * v.u - 4, beacon.y * v.v - 4, 8, 8);
    }
    if (sim.tick - lastShot[0] < 3)
      for (const [a, b] of lastShot[1])
        if (sim.visible(a, i) && sim.visible(b, i)) {
          ctx.beginPath();
          ctx.moveTo(x(a), y(a));
          ctx.lineTo(x(b), y(b));
          ctx.strokeStyle = "#ffdb74";
          ctx.stroke();
        }
    for (const u of sim.units) {
      if (!sim.visible(u, i)) continue;
      const color =
        u.i === i ? "#75ffd6" : sim.team(u.i) === team ? "#80bfff" : "#ff786b";
      mini.fillStyle = color;
      mini.fillRect(u.x * v.u - 2, u.y * v.v - 2, 4, 4);
      const chosen = ids.includes(u.id),
        r =
          Math.max(5, Math.min(18, v.scale * 12)) +
          (u.kind === "commander" ? 4 : 0);
      if (chosen) {
        ring(u, r + 4, "#fff");
        if (kind) ring(u, 300 * v.scale, "#ffcd59");
        if (u.dest) {
          ctx.strokeStyle = "#acebd595";
          ctx.beginPath();
          ctx.moveTo(x(u), y(u));
          ctx.lineTo(x(u.dest), y(u.dest));
          ctx.stroke();
        }
      }
      ctx.save();
      ctx.translate(x(u), y(u));
      ctx.fillStyle = "#101920";
      ctx.strokeStyle = color;
      ctx.beginPath();
      if (!u.speed) ctx.rect(-r, -r, r * 2, r * 2);
      else if (u.kind === "commander") {
        ctx.moveTo(0, -r);
        ctx.lineTo(r, 0);
        ctx.lineTo(0, r);
        ctx.lineTo(-r, 0);
        ctx.closePath();
      } else ctx.arc(0, 0, r, 0, Math.PI * 2);
      ctx.fill();
      ctx.stroke();
      ctx.fillStyle = color;
      ctx.font = "bold " + Math.max(9, r) + "px system-ui";
      ctx.textAlign = "center";
      ctx.fillText(
        {
          turret: "T",
          tank: "▰",
          airfield: "A",
          artillery: "↗",
          fighter: "✈",
          scout: "›",
          solar: "☼",
        }[u.kind] || u.kind[0].toUpperCase(),
        0,
        r * 0.34,
      );
      if (chosen || u.hp < u.max)
        ctx.fillRect(-r, -r - 7, (2 * r * u.hp) / u.max, 3);
      ctx.restore();
    }
    ctx.restore();
  }
  return match;
}
window.addEventListener("keydown", (e) => {
  if (!e.repeat && !["SELECT", "INPUT", "TEXTAREA"].includes(e.target.tagName))
    game?.shortcut(e);
});
enter().catch(error);
