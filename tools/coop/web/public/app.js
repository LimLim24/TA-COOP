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
      ? game.click(point, e, scale)
      : solo
        ? undefined
        : send("/mark", { point }),
  (...args) => game?.paint(...args),
  (...args) => game?.box(...args),
  (...args) => game?.hover(...args),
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
    hideGuide();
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
    if (invite) {
      el("intro").textContent =
        "Enter your name and password. Joining downloads game files and keeps them in this browser. Use a trusted computer.";
      el("login").querySelector("button").textContent = "Join and load game →";
    }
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
  TaMenu.state(s);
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
  document.body.classList.toggle("solo", on);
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
async function enter(joining = false) {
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
  // An invited player has opted in at login. A reload in a live game
  // restores the archived data and rejoins the synchronized turn stream.
  if ((joining && invite) || s.battle) await run(false);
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
    await enter(true);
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
    // Release the menu's read handles before taking exclusive cache access.
    hideGuide();
    TaMenu.art(null);
    worker?.terminate();
    loaded = false;
    mapData = null;
    el("battlePanel").hidden = true;
    atlas.reset();
    el("prepareTitle").textContent = clear
      ? "Clearing local files"
      : "Loading game files";
    el("instruction").textContent = "Checking this computer’s saved copy…";
    el("maps").hidden = true;
    el("empty").hidden = false;
    worker = new Worker("/worker.js");
    unitArt.reset((message) => worker.postMessage(message));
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
    if (d.engine) return engineSim.receive(d.engine);
    if (d.progress) {
      el("progress").value = d.progress / total;
      el("instruction").textContent =
        d.name + " · " + Math.round((100 * d.progress) / total) + "%";
      el("report").textContent = d.name + " · " + size(d.progress) + " checked";
      return;
    }
    if (d.frame) return atlas.receive(d.frame);
    if (d.art) return unitArt.receive(d.art);
    if (d.menuArt !== undefined) return TaMenu.art(d.menuArt);
    if (d.hudArt) return taHud.receive(d.hudArt);
    if (d.poses) return unitArt.receivePoses(d.poses);
    if (d.picture) {
      if (d.picture.map === el("map").value) draw(d.picture);
      return;
    }
    if (d.error && d.map !== undefined) {
      if (d.map !== el("map").value) return;
      atlas.reset();
      el("hint").textContent = "Preview unavailable";
      el("mapinfo").textContent =
        d.map +
        " · " +
        d.error +
        (el("map").selectedOptions[0]?.dataset.missing
          ? " · Add the archive containing maps/" +
            d.map +
            ".tnt and reopen the room."
          : "");
      el("minimap").hidden = true;
      return;
    }
    busy(false);
    if (d.error) {
      el("prepareTitle").textContent = "Could not load files";
      el("instruction").textContent = d.error;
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
    if (clear) {
      el("order").textContent = "";
      el("prepareTitle").textContent = "Local files cleared";
      el("instruction").textContent =
        "Choose Prepare this computer to play again.";
    } else {
      maps(d);
      worker.postMessage({ menuArt: true });
    }
    try {
      const result = await api("/ready", { version: clear ? null : version });
      if (!result) return;
      show(result);
      if (loaded && seat === "host" && !selection) await chooseMap();
      if (loaded && singleKind) single(singleKind);
    } catch (err) {
      error(err);
    }
  };
  worker.postMessage({ clear, version, invite });
}
// The maps the mounted archives hold, and the first one's stored minimap.
function maps(d) {
  const missing = new Set(d.missing);
  const available = d.maps.filter((name) => !missing.has(name));
  el("order").textContent =
    "Mounted in the game's order: " +
    d.mounted.join(", ") +
    (d.unused.length ? " · not mounted: " + d.unused.join(", ") : "");
  // A map the engine cannot start a skirmish on (worker.js skirmishMaps)
  // is marked, so a skirmish never picks it first.
  const skirmish = new Set(d.skirmishMaps || []);
  el("map").replaceChildren(
    ...d.maps.map((name) => {
      const option = document.createElement("option");
      option.value = name;
      option.textContent = missing.has(name)
        ? name + " · missing terrain"
        : name;
      if (missing.has(name)) option.dataset.missing = "true";
      if (skirmish.has(name)) option.dataset.skirmish = "1";
      return option;
    }),
  );
  el("instruction").textContent = available.length
    ? "Prepare your files to view the map."
    : "No maps found. Add archives containing matching OTA and TNT files to the server.";
  if (!available.length) {
    el("prepareTitle").textContent = "No playable maps";
    return;
  }
  atlas.reset();
  loaded = true;
  el("empty").hidden = true;
  el("maps").hidden = false;
  if (selection && d.maps.includes(selection)) el("map").value = selection;
  else if (seat === "host") {
    const desired = (singleKind || el("mode").value) === "campaign";
    const first =
      (desired
        ? available.find((n) => /^ac01$/i.test(n))
        : available.find((n) => /^metal heck$/i.test(n))) ||
      available.find((n) => MISSION.test(n) === desired);
    el("map").value = first || available[0];
  }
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
  const option = el("map").selectedOptions[0];
  if (option && p.missionName && option.value !== p.missionName)
    option.textContent = p.map + " · " + p.missionName;
  mapData = p;
  el("guideOpen").hidden = !Object.keys(p.scenario?.catalog?.units || {})
    .length;
  atlas.start(p);
  if (lastState) battleState(lastState);
  canvas.dataset.map = p.map;
  el("mapinfo").textContent = [
    p.missionName || p.map,
    p.planet,
    p.mapSize,
    p.generated ? "Overview rebuilt from terrain" : "",
    !p.world ? "Preview only · " + (p.warning || "terrain unavailable") : "",
    p.world && "Scroll to zoom",
    p.world && "Drag to pan",
  ]
    .filter(Boolean)
    .join(" · ");
}
function readMap() {
  hideGuide();
  mapData = null;
  el("battlePanel").hidden = true;
  el("start").disabled = true;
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
  window.TaMusic?.setScene("menu");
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
      ? "Pick a campaign mission or a scenario with starting units."
      : "You both control the same army. Choose a mission and start from its briefing."
    : mode === "duel"
      ? "Two opposing armies. Each player controls their own base."
      : solo
        ? "Choose the computer players and their teams below."
        : "Team up against the computer. Set the enemy teams below.";
  for (const k of ["sideA", "sideB", "victory"])
    el(k).parentElement.hidden = mission || (solo && k === "sideB");
  el("difficulty").parentElement.hidden = mode === "duel";
}
el("mode").onchange = modeInfo;
modeInfo();
// The main menu's Single entries set up a single-player battle: the mode,
// a map that suits it, and Start battle. Before the files are prepared they
// wait for the check. A two-seat room plays single player only when the
// TA-COOP window starts it with Single player.
let singleKind = null;
const MISSION = /^[a-z]+[0-9]{2}$/i;
function single(kind) {
  if (!solo)
    return error(
      Error(
        "Single player starts from the TA-COOP window: choose Single player there.",
      ),
    );
  el("mode").value = kind;
  modeInfo();
  if (!loaded) {
    singleKind = kind;
    el("instruction").textContent =
      "Prepare your files, then start your " + kind + " battle.";
    if (!el("sync").disabled) run(false);
    return;
  }
  singleKind = null;
  const options = Array.from(el("map").options).filter(
      (o) => !o.dataset.missing,
    ),
    names = options.map((o) => o.value),
    current = el("map").value,
    // A skirmish takes a map with a multiplayer schema, which the engine
    // can start (worker.js skirmishMaps); a mission map is never its first
    // pick.
    startable = new Set(
      options.filter((o) => o.dataset.skirmish).map((o) => o.value),
    ),
    fits = (name) =>
      kind === "campaign"
        ? MISSION.test(name)
        : !MISSION.test(name) && (!startable.size || startable.has(name));
  const map = fits(current)
    ? current
    : kind === "campaign"
      ? names.find((name) => /^ac0?1$/i.test(name)) ||
        names.find((name) => fits(name) && /01$/.test(name)) ||
        names.find(fits)
      : names.find(fits) || names.find((name) => !MISSION.test(name));
  if (map && map !== current && !game && seat === "host") {
    el("map").value = map;
    chooseMap();
  }
  // A campaign starts from its chooser and briefing (campaign.js).
  if (kind === "campaign" && typeof campaignScreen !== "undefined") {
    el("mode").dispatchEvent(new Event("change"));
    campaignScreen.offer();
    return;
  }
  startReady();
}
// Start battle shows once the chosen map is read: focus it then.
let focusStart = false;
function startReady() {
  focusStart = el("battlePanel").hidden;
  if (focusStart) return;
  el("start").scrollIntoView({ block: "nearest" });
  el("start").focus();
}
TaMenu.provide("single", single);
// Options > Audio: the music options (public/music.js) over the room.
TaMenu.provide("audio", () => {
  if (!window.TaMusic) return;
  TaMenu.close();
  window.TaMusic.openOptions();
});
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
    // The skirmish setup screen's players and rules (setup.js).
    skirmishSetup.extend(settings);
    // Campaign mode plays the map's campaign mission on the engine, which
    // its own conditions decide (campaign.js, engine_sim.js).
    if (settings.mode === "campaign" && typeof campaignScreen !== "undefined")
      Object.assign(settings, campaignScreen.forMap(mapData?.map) || {});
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
el("resync").onclick = () => send("/resync", {});
el("restart").onclick = () => {
  if (confirm("Restart this battle from the beginning?")) send("/restart", {});
};
function battleState(s) {
  lastState = s;
  const on = !!s.battle,
    host = seat === "host";
  el("battlePanel").hidden = !mapData?.world || mapData.map !== s.selection;
  if (focusStart && !el("battlePanel").hidden) startReady();
  el("setup").hidden = on || !host;
  el("start").disabled = !Object.values(s.seats).every((v) => v === "verified");
  el("start").textContent = el("start").disabled
    ? solo
      ? "Prepare this computer first"
      : "Waiting for both players"
    : "Start battle";
  if (on === el("live").hidden) el("guide").close();
  el("live").hidden = !on;
  el("waiting").hidden = host || on;
  el("unmark").hidden = on;
  el("storage").hidden = on;
  el("end").hidden = !host;
  if (!on) el("nextMission").hidden = true;
  el("field").classList.toggle("battling", on);
  if (!on) {
    simplifiedFor = null;
    // The next battle says again which simulation plays it.
    el("simulation").textContent = "";
    if (el("engineRefused").open) el("engineRefused").close();
    window.TaMusic?.setScene("menu");
    // The engine's match ends with the battle.
    game?.sim?.close?.();
    game = null;
    taHud.end();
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
    // The engine's simulation when it starts, else the script's. A battle
    // made again (a resync or a restart) ends the last one's engine match
    // first, so none of its steps reach the new one.
    game?.sim?.close?.();
    const settings = { ...s.battle.settings, seed: s.battle.seed, solo };
    // A battle the player chose to play with the simplified rules, after
    // the engine refused its map, stays with them when it is made again
    // (a resync or a restart).
    if (simplifiedFor === battleKey(s)) settings.engine = false;
    const started = playBattle(mapData, settings);
    el("guide").close();
    game = started;
    el("simulation").textContent = "Starting battle…";
    started.sim.ready.then((ok) => {
      if (game !== started) return;
      try {
        const why = started.sim.failure;
        // A map the engine refuses is never swapped for the simplified
        // rules silently: the player is told and chooses.
        if (!ok && why && !why.missing)
          return engineRefused(started, why, settings);
        if (!ok) game = playBattle(mapData, { ...settings, engine: false });
        el("simulation").textContent =
          game.sim.kind === "engine"
            ? "Full simulation"
            : "Simplified rules · engine unavailable for this setup";
        game.begin();
      } catch (e) {
        error(e);
      }
    });
  } catch (e) {
    error(e);
  }
}
// The battle the player chose the simplified rules for (engineRefused).
let simplifiedFor = null;
// The engine refuses a map whatever the seed, so the choice holds for the
// same map and settings (a restart or a resync makes the battle again with
// a new seed); other settings ask again.
const battleKey = (s) =>
  s.selection + "\n" + JSON.stringify(s.battle?.settings ?? null);
// The engine could not start the battle's map. The host may end the battle
// and choose another map, and either seat may play the map with the
// simplified script rules instead.
function engineRefused(started, why, settings) {
  const box = el("engineRefused"),
    name = mapData?.missionName || mapData?.map || settings.map || "This map",
    option = Array.from(el("map").options).find(
      (o) => o.value === mapData?.map,
    ),
    marked = Array.from(el("map").options).some((o) => o.dataset.skirmish),
    mission =
      settings.mode !== "campaign" &&
      marked &&
      option &&
      !option.dataset.skirmish;
  el("engineRefusedText").textContent =
    `“${name}” did not start in the original engine (${why.reason}). ` +
    (mission
      ? "It is a single-player mission map with no multiplayer layout, so the engine cannot play a skirmish on it. "
      : "") +
    (seat === "host"
      ? "Choose another map, or play this one with the simplified rules."
      : "The host can choose another map, or you can play this one with the simplified rules.");
  el("otherMap").hidden = seat !== "host";
  el("otherMap").onclick = async () => {
    box.close();
    started.sim.close?.();
    if (game === started) game = null;
    await send("/end", {});
    // The skirmish setup screen's map list (setup.js), or the map choice,
    // once the ended battle's setup is drawn again.
    let tries = 20;
    const focus = () => {
      const list = el("setupMaps") || el("map");
      if (list.offsetParent) list.focus();
      if (document.activeElement !== list && --tries > 0)
        setTimeout(focus, 150);
    };
    setTimeout(focus, 150);
  };
  el("scriptRules").onclick = () => {
    box.close();
    if (game !== started) return;
    try {
      if (lastState?.battle) simplifiedFor = battleKey(lastState);
      game = playBattle(mapData, { ...settings, engine: false });
      el("simulation").textContent =
        "Simplified rules · the original engine cannot start this map";
      game.begin();
    } catch (e) {
      error(e);
    }
  };
  box.oncancel = (e) => e.preventDefault();
  box.showModal();
}
window.addEventListener("keydown", (e) => {
  if (
    (!e.repeat || e.key.startsWith("Arrow")) &&
    !["SELECT", "INPUT", "TEXTAREA"].includes(e.target.tagName)
  )
    game?.shortcut(e);
});
enter().catch(error);

// Look up the build chain in the mounted menus. A unit in the archives
// may be mission-only, unavailable on this map, or outside the build tree.
function hideGuide() {
  el("guide").close();
  el("guideOpen").hidden = true;
}
function unitRoutes(catalog, available) {
  const routes = new Map(),
    producers = new Map();
  const existing = (key) => Object.hasOwn(catalog.units, key) && available(key);
  for (const side of catalog.sides) {
    const key = side.commander?.toLowerCase();
    if (existing(key)) routes.set(key, []);
  }
  for (const [builder, pages] of Object.entries(catalog.menus)) {
    if (!existing(builder)) continue;
    for (const key of pages.flat()) {
      if (!producers.has(key)) producers.set(key, new Set());
      producers.get(key).add(builder);
    }
  }
  // Map iteration visits newly added entries in breadth-first order.
  for (const [builder, path] of routes) {
    for (const key of (catalog.menus[builder] || []).flat()) {
      if (existing(key) && !routes.has(key))
        routes.set(key, [...path, builder]);
    }
  }
  return { routes, producers };
}
function showGuide() {
  const catalog = mapData?.scenario?.catalog;
  if (!catalog) return;
  const match = game;
  const available = (key) => match?.sim.buildable?.(key) ?? true;
  const { routes, producers } = unitRoutes(catalog, available);
  const title = (key) => catalog.units[key]?.name || key.toUpperCase();
  const keys = Object.keys(catalog.units).sort((a, b) =>
    title(a).localeCompare(title(b)),
  );
  const side = el("guideSide"),
    search = el("guideQuery");
  const sides = [
    ...new Set(keys.map((k) => catalog.units[k].side).filter(Boolean)),
  ].sort();
  side.replaceChildren(
    new Option("All sides", ""),
    ...sides.map((s) => new Option(s, s)),
  );
  search.value = "";
  el("guideInfo").textContent =
    keys.length +
    " unit definitions in your files · " +
    (match
      ? (match.sim.kind === "engine"
          ? keys.filter(available).length + " in this match"
          : "Simplified rules") + " · Battle continues while open"
      : "Mission restrictions apply after launch");
  function render() {
    const query = search.value.trim().toLowerCase();
    const rows = document.createDocumentFragment();
    for (const key of keys) {
      const unit = catalog.units[key];
      if (side.value && side.value !== unit.side) continue;
      const builders = [...(producers.get(key) || [])];
      const path = routes.get(key);
      const label = !available(key)
        ? "Unavailable in this match"
        : path
          ? path.length
            ? path.map(title).join(" → ")
            : "Starting commander"
          : builders.length
            ? "Built by " + builders.map(title).join(", ")
            : "No build menu entry";
      if (
        ![key, title(key), unit.description, label, ...builders.map(title)]
          .join(" ")
          .toLowerCase()
          .includes(query)
      )
        continue;
      const row = document.createElement("article");
      row.dataset.unit = key;
      const name = document.createElement("strong"),
        detail = document.createElement("span"),
        chain = document.createElement("div"),
        cost = document.createElement("small");
      name.textContent = title(key);
      detail.textContent = [unit.side, unit.description]
        .filter(Boolean)
        .join(" · ");
      chain.textContent = label;
      cost.textContent =
        "Metal " +
        (unit.buildcostmetal ?? "–") +
        "   Energy " +
        (unit.buildcostenergy ?? "–");
      row.append(name, cost, detail, chain);
      const hud = match?.hud;
      if (hud && hud.selected().length === 1) {
        const page = hud
          .menuOf(hud.lead())
          .findIndex((names) => names.includes(key));
        if (page >= 0) {
          const button = document.createElement("button");
          button.textContent = "Show build page " + (page + 1);
          button.onclick = () => {
            el("guide").close();
            if (game === match) hud.showPage(page);
          };
          row.append(button);
        }
      }
      rows.append(row);
    }
    el("guideCount").textContent =
      rows.childElementCount + " of " + keys.length + " units";
    el("guideList").replaceChildren(rows);
    el("guideList").scrollTop = 0;
  }
  search.oninput = side.onchange = render;
  render();
  el("guide").showModal();
  search.focus();
}
el("guideOpen").onclick = showGuide;
el("guideClose").onclick = () => el("guide").close();
el("guide").onkeydown = (e) => {
  e.stopPropagation();
  if (e.key === "Escape") {
    e.preventDefault();
    el("guide").close();
  }
};
el("guide").onclose = () => {
  el("guideList").replaceChildren();
  el("guideQuery").oninput = el("guideSide").onchange = null;
};
