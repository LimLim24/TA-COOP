// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The campaigns of the player's archives, their briefings and saved games,
// on the engine's simulation (engine/campaign.cpp, engine/saves.cpp).
//
// With "Campaign" chosen, the host picks a campaign the archives hold, the
// side where a campaign names both, a mission from its list and the
// difficulty. The mission's briefing then shows its text and plays its
// narration, both read from the archives by the engine's campaign loader;
// sound starts only from a click. Start selects the mission's map and
// starts the battle with the campaign, mission and side, which the engine
// starts as the game's campaign start does. Each browser remembers the
// missions won in each campaign and offers the next one after a victory.
//
// During an engine battle Save writes the match in the game's own save
// format, kept in this browser's IndexedDB with what the page needs to
// start it again. In single player the saved games are listed with Load,
// Delete and Export, and a save of the game (.sav) can be imported.
//
// app.js, engine_sim.js and play.js call campaignBegin(match, settings),
// campaignObjective(conditions) and campaignSaves.bytes(name).

// Where the missions won are kept, per campaign.
const CAMPAIGN_PROGRESS_KEY = "ta-coop.campaign-progress.v1";
const CAMPAIGN_SAVES_DB = "ta-coop-saves";
const CAMPAIGN_SAVES_STORE = "saves";
// A save's name, as the room's settings take it (battle.py NAME).
const CAMPAIGN_SAVE_NAME = /^[A-Za-z0-9 _.,'()&!-]{1,64}$/;
// Briefing highlight colours by code (oa/ui/campaign/briefing_text.hpp):
// G green, Y yellow, anything else red.
const CAMPAIGN_HIGHLIGHTS = { G: "green", Y: "yellow" };
// Game ticks a second, as Summary "Game Time" counts them.
const CAMPAIGN_TICKS_PER_SECOND = 30;

// The engine's answers through the page's reader worker.
function campaignAsk(request) {
  return new Promise((resolve, reject) => {
    if (typeof worker === "undefined" || !worker)
      return reject(Error("Prepare your files first."));
    engineSim.ask(
      (m) => worker.postMessage({ engine: m }),
      request,
      (reply) => (reply.error ? reject(Error(reply.error)) : resolve(reply)),
    );
  });
}

// The missions won, per campaign: { [campaign]: [index, ...] }.
const campaignProgress = {
  all() {
    try {
      return JSON.parse(localStorage.getItem(CAMPAIGN_PROGRESS_KEY)) || {};
    } catch {
      return {};
    }
  },
  won(campaign) {
    return new Set(this.all()[campaign] || []);
  },
  record(campaign, mission) {
    const all = this.all();
    all[campaign] = [...new Set([...(all[campaign] || []), mission])].sort(
      (a, b) => a - b,
    );
    localStorage.setItem(CAMPAIGN_PROGRESS_KEY, JSON.stringify(all));
  },
  // The furthest mission the player may start: the one after the last won.
  reach(campaign) {
    const won = [...this.won(campaign)];
    return won.length ? Math.max(...won) + 1 : 0;
  },
};

// Saved games in IndexedDB: { name, bytes, summary, meta, time }. `meta`
// holds what the page starts the save with: { mode, map, campaign,
// mission, side, settings }.
const campaignSaves = (() => {
  let opened = null;
  const open = () =>
    (opened ??= new Promise((resolve, reject) => {
      const request = indexedDB.open(CAMPAIGN_SAVES_DB, 1);
      request.onupgradeneeded = () =>
        request.result.createObjectStore(CAMPAIGN_SAVES_STORE, {
          keyPath: "name",
        });
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => reject(request.error);
    }));
  async function run(mode, use) {
    const db = await open();
    return new Promise((resolve, reject) => {
      const t = db.transaction(CAMPAIGN_SAVES_STORE, mode);
      const request = use(t.objectStore(CAMPAIGN_SAVES_STORE));
      t.oncomplete = () => resolve(request?.result);
      t.onerror = () => reject(t.error);
    });
  }
  return {
    list: () => run("readonly", (s) => s.getAll()),
    get: (name) => run("readonly", (s) => s.get(name)),
    put: (record) => run("readwrite", (s) => s.put(record)),
    remove: (name) => run("readwrite", (s) => s.delete(name)),
    async bytes(name) {
      const record = await this.get(name);
      if (!record) throw Error("No saved game " + name);
      return new Uint8Array(record.bytes);
    },
  };
})();

// The words of a mission's victory and defeat conditions, as the
// scenario controller holds them (engine/campaign.cpp oa_web_conditions).
function campaignObjective(conditions) {
  if (!conditions) return "Mission objectives";
  const name = (t) => (t ? t.toUpperCase() : "a unit");
  const say = (v) =>
    ({
      KillEnemyCommander: () => "Destroy the enemy Commander",
      DestroyAllUnits: () => "Destroy every enemy unit",
      KillAllMobileUnits: () => "Destroy every enemy mobile unit",
      BuildUnitType: () => "Build " + name(v.type),
      CaptureUnitType: () => "Capture " + name(v.type),
      KillAllOfType: () => "Destroy every " + name(v.type),
      KillUnitType: () =>
        "Destroy " +
        name(v.type) +
        (v.left > 1 ? " (" + v.left + " left)" : ""),
      MoveUnitToRadius: () =>
        "Bring " + (v.type ? name(v.type) : "a unit") + " to the beacon",
      UnitTypePassesX: () => "Take " + name(v.type) + " past the line",
      UnitTypePassesZ: () => "Take " + name(v.type) + " past the line",
      VictoryTimerRunsOut: () => "Hold out until the timer runs out",
      CommanderKilled: () => "Commander",
      AllUnitsKilled: () => "all your units",
      AllUnitsKilledOfType: () => "every " + name(v.type),
      UnitTypeKilled: () => name(v.type),
      DeathTimerRunsOut: () => "the time",
      AnyUnitPassesX: () => "the line",
      AnyUnitPassesZ: () => "the line",
    })[v.key]?.() || v.key;
  const goals = conditions.victory.map(
    (v) => (v.satisfied ? "✓ " : "") + say(v),
  );
  const losses = conditions.defeat.map(say);
  return (
    goals.join(" · ") +
    (losses.length ? " — do not lose " + losses.join(", ") : "")
  );
}

// The briefing text with its highlights: `&Xword&` marks a word, X its
// colour code.
function campaignBriefingNodes(text) {
  const nodes = [];
  const parts = String(text || "")
    .replace(/\r\n?/g, "\n")
    .split("&");
  parts.forEach((part, k) => {
    if (k % 2 === 0) {
      if (part) nodes.push(document.createTextNode(part));
      return;
    }
    const mark = document.createElement("mark");
    mark.className = CAMPAIGN_HIGHLIGHTS[part[0]] || "red";
    mark.textContent = part.slice(1);
    nodes.push(mark);
  });
  return nodes;
}

const campaignScreen = (() => {
  let campaigns = null,
    loading = null,
    // The narration's decoded sound, the source playing it, and the
    // context, made by a click (browsers start sound only from one).
    narration = null,
    speaking = null,
    audio = null,
    shown = null;
  const make = (tag, props = {}, children = []) => {
    const node = Object.assign(document.createElement(tag), props);
    node.append(...children);
    return node;
  };
  // The chooser, under the game mode's note.
  const chooser = make("div", { id: "campaignChooser", hidden: true });
  const status = make("p", { id: "campaignStatus" });
  const campaignList = make("select", { id: "campaignName" });
  const sideList = make("select", { id: "campaignSide" });
  const missionList = make("select", { id: "campaignMission", size: 8 });
  const anyMission = make("input", { type: "checkbox", id: "campaignAny" });
  const briefingButton = make("button", {
    id: "campaignBriefing",
    className: "primary",
    textContent: "Mission briefing",
  });
  chooser.append(
    make("label", {}, ["Campaign", campaignList]),
    make("label", {}, ["Side", sideList]),
    make("label", { className: "missions" }, ["Mission", missionList]),
    make("label", { className: "any" }, [anyMission, " Any mission"]),
    briefingButton,
    status,
  );
  // The saved games of this browser.
  const saves = make("div", { id: "campaignSaves", hidden: true });
  const saveList = make("ul");
  const importFile = make("input", {
    type: "file",
    accept: ".sav,.SAV",
    id: "campaignImport",
  });
  saves.append(
    make("h3", { textContent: "Saved games" }),
    saveList,
    make("label", { className: "import" }, [
      "Import a saved game ",
      importFile,
    ]),
  );
  // The briefing, over the map.
  const briefing = make("section", { id: "briefing", hidden: true });
  const briefTitle = make("h2");
  const briefFacts = make("p", { className: "facts" });
  const briefText = make("div", { className: "text", tabIndex: 0 });
  const voice = make("button", { id: "briefingVoice" });
  const start = make("button", {
    id: "briefingStart",
    className: "primary",
    textContent: "Start mission",
  });
  const back = make("button", { id: "briefingBack", textContent: "Back" });
  briefing.append(
    make("small", { textContent: "MISSION BRIEFING" }),
    briefTitle,
    briefFacts,
    briefText,
    make("div", { className: "actions" }, [voice, back, start]),
  );

  function attach() {
    if (chooser.isConnected || !el("modeNote")) return;
    el("modeNote").after(chooser);
    el("setup").after(saves);
    el("stage").append(briefing);
    el("mode").addEventListener("change", modeChanged);
    campaignList.onchange = () => fillSides();
    sideList.onchange = () => fillMissions();
    missionList.ondblclick = () => openBriefing();
    anyMission.onchange = () => fillMissions();
    briefingButton.onclick = () => openBriefing();
    back.onclick = () => closeBriefing();
    start.onclick = () => startMission();
    voice.onclick = () => (speaking ? stopVoice() : (wake(), play()));
    importFile.onchange = () => importSave(importFile.files[0]);
    setInterval(watch, 500);
  }
  const chosen = () => el("mode").value === "campaign";

  // Shows the chooser while the host sets up a campaign battle, and the
  // saved games in single player.
  function watch() {
    const setupShown = !el("setup").hidden && !el("battlePanel").hidden;
    chooser.hidden = !(setupShown && chosen());
    if (!chooser.hidden)
      el("modeNote").textContent =
        "Play a campaign from your archives on the engine: choose a mission, " +
        "read its briefing and start it from there. Start battle plays the " +
        "map above as the first campaign mission on it.";
    saves.hidden = !(setupShown && solo);
    if (!chooser.hidden && !campaigns && !loading) loadCampaigns();
    if (!saves.hidden && !saves.dataset.listed) listSaves();
  }
  function modeChanged() {
    watch();
  }
  async function loadCampaigns() {
    status.textContent = "Reading the campaigns…";
    loading = campaignAsk({ op: "campaigns" })
      .then((reply) => {
        campaigns = reply.campaigns;
        campaignList.replaceChildren(
          ...campaigns.map((c, k) =>
            make("option", { value: k, textContent: c.name.trim() }),
          ),
        );
        status.textContent = campaigns.length
          ? ""
          : "These archives hold no campaigns.";
        fillSides();
      })
      .catch((e) => {
        status.textContent = "Campaigns need the engine module: " + e.message;
      })
      .finally(() => (loading = null));
  }
  const current = () => campaigns?.[+campaignList.value];
  function fillSides() {
    const c = current();
    if (!c) return;
    sideList.replaceChildren(
      ...c.sides.map((s) => make("option", { value: s, textContent: s })),
    );
    sideList.disabled = c.sides.length < 2;
    fillMissions();
  }
  function fillMissions() {
    const c = current();
    if (!c) return;
    const won = campaignProgress.won(c.name),
      reach = campaignProgress.reach(c.name);
    missionList.replaceChildren(
      ...c.missions.map((m, k) =>
        make("option", {
          value: k,
          textContent: (won.has(k) ? "✓ " : "") + m.title,
          disabled: !anyMission.checked && k > reach,
        }),
      ),
    );
    missionList.value = String(Math.min(reach, c.missions.length - 1));
  }
  const difficultyIndex = () =>
    ({ Easy: 0, Medium: 1, Hard: 2 })[el("difficulty").value] ?? 1;

  // Reads the mission's briefing and narration and shows them.
  async function openBriefing(c = current(), mission = +missionList.value) {
    if (!c || !(mission >= 0)) return;
    stopVoice();
    // The click that opens the briefing lets it speak.
    wake();
    status.textContent = "Reading the briefing…";
    try {
      const reply = await campaignAsk({
        op: "mission",
        campaign: c.name,
        mission,
        difficulty: difficultyIndex(),
      });
      status.textContent = "";
      shown = { campaign: c, mission, info: reply.info };
      briefTitle.textContent = reply.info.title;
      briefFacts.textContent = [
        c.name.trim(),
        reply.info.planet,
        el("difficulty").value,
        "Start: " +
          Math.round(reply.info.humanMetal) +
          " metal, " +
          Math.round(reply.info.humanEnergy) +
          " energy",
      ]
        .filter(Boolean)
        .join(" · ");
      briefText.replaceChildren(...campaignBriefingNodes(reply.info.briefing));
      narration = null;
      if (reply.narration && audio)
        narration = await audio
          .decodeAudioData(reply.narration.buffer)
          .catch(() => null);
      voice.hidden = !narration;
      start.hidden = seat !== "host" || !!lastState?.battle;
      briefing.hidden = false;
      briefText.scrollTop = 0;
      play();
    } catch (e) {
      status.textContent = "The briefing does not load: " + e.message;
    }
  }
  // Makes or resumes the sound context; called from a click.
  function wake() {
    try {
      audio ??= new AudioContext();
      audio.resume();
    } catch {
      audio = null;
    }
  }
  async function play() {
    if (!narration || !audio) return showVoice();
    if (audio.state !== "running") await audio.resume().catch(() => {});
    // A browser that kept the sound blocked leaves Play narration to click.
    if (audio.state !== "running") return showVoice();
    stopVoice();
    const source = audio.createBufferSource();
    source.buffer = narration;
    source.connect(audio.destination);
    source.onended = () => {
      if (speaking === source) speaking = null;
      showVoice();
    };
    source.start();
    speaking = source;
    showVoice();
  }
  function stopVoice() {
    const source = speaking;
    speaking = null;
    try {
      source?.stop();
    } catch {}
    showVoice();
  }
  function showVoice() {
    voice.textContent = speaking ? "Stop narration" : "Play narration";
    briefing.dataset.speaking = speaking ? "1" : "";
  }
  function closeBriefing() {
    stopVoice();
    briefing.hidden = true;
  }
  // The mission's map, as the room's map list names it.
  const mapOf = (file) => String(file || "").replace(/\.[^.]*$/, "");
  async function selectMap(map) {
    const option = Array.from(el("map").options).find(
      (o) => o.value.toLowerCase() === map.toLowerCase(),
    );
    if (!option) throw Error("The map " + map + " is not in your archives.");
    if (mapData?.map !== option.value) {
      el("map").value = option.value;
      await chooseMap();
    }
    for (let k = 0; k < 200 && mapData?.map !== option.value; k++)
      await new Promise((r) => setTimeout(r, 50));
    if (mapData?.map !== option.value) throw Error("The map did not load.");
  }
  function settings(extra) {
    const value = (k) => el(k).value;
    return {
      mode: "campaign",
      host: extra.side || value("sideA"),
      guest: extra.side || value("sideB"),
      fog: value("fog") === "on",
      difficulty: value("difficulty"),
      resources: +value("resources"),
      speed: +value("speed"),
      limit: +value("limit"),
      victory: value("victory"),
      ...extra,
    };
  }
  async function startMission() {
    if (!shown) return;
    const { campaign, mission, info } = shown;
    closeBriefing();
    try {
      await selectMap(mapOf(info.map));
      await send("/start", {
        settings: settings({
          campaign: campaign.name,
          mission,
          side: sideList.value || campaign.sides[0],
        }),
      });
    } catch (e) {
      error(e);
    }
  }

  // Saved games.
  async function listSaves() {
    saves.dataset.listed = "1";
    let records = [];
    try {
      records = await campaignSaves.list();
    } catch (e) {
      saveList.replaceChildren(
        make("li", {
          textContent: "Saved games are unavailable: " + e.message,
        }),
      );
      return;
    }
    records.sort((a, b) => b.time - a.time);
    saveList.replaceChildren(
      ...records.map((r) => {
        const when = new Date(r.time).toLocaleString();
        const minutes = Math.floor(
          (r.summary?.tick || 0) / CAMPAIGN_TICKS_PER_SECOND / 60,
        );
        const load = make("button", { textContent: "Load" }),
          remove = make("button", { textContent: "Delete" }),
          exported = make("a", {
            textContent: "Export",
            download: r.name + ".sav",
          });
        load.onclick = () => loadSave(r);
        remove.onclick = async () => {
          if (!confirm("Delete the saved game " + r.name + "?")) return;
          await campaignSaves.remove(r.name);
          delete saves.dataset.listed;
        };
        exported.onclick = () => {
          exported.href = URL.createObjectURL(new Blob([r.bytes]));
          setTimeout(() => URL.revokeObjectURL(exported.href), 10000);
        };
        return make("li", {}, [
          make("b", { textContent: r.name }),
          make("small", {
            textContent:
              " " +
              (r.summary?.mission || r.meta.map) +
              " · " +
              minutes +
              " min · " +
              when,
          }),
          make("span", {}, [load, remove, exported]),
        ]);
      }),
    );
    if (!records.length)
      saveList.replaceChildren(make("li", { textContent: "None yet." }));
  }
  async function loadSave(record) {
    try {
      if (!solo) throw Error("Saved games load in single player.");
      await selectMap(record.meta.map);
      await send("/start", {
        settings: { ...record.meta.settings, save: record.name },
      });
    } catch (e) {
      error(e);
    }
  }
  // A unique name for a save, from its own words.
  async function freeName(wanted) {
    const base =
      String(wanted || "")
        .replace(/[^A-Za-z0-9 _.,'()&!-]/g, " ")
        .replace(/\s+/g, " ")
        .trim()
        .slice(0, 56) || "Saved game";
    const taken = new Set((await campaignSaves.list()).map((r) => r.name));
    let name = base;
    for (let k = 2; taken.has(name); k++) name = base + " " + k;
    return name;
  }
  // Keeps a save of the game, from this browser or from the game itself.
  async function importSave(file) {
    if (!file) return;
    try {
      const bytes = new Uint8Array(await file.arrayBuffer());
      const { summary } = await campaignAsk({ op: "summary", bytes });
      if (!summary) throw Error("This is not a saved game.");
      let meta;
      if (summary.type === "campaign") {
        if (!campaigns) await (loading || loadCampaigns());
        const c = campaigns?.find(
          (k) =>
            k.name.trim().toLowerCase() ===
            summary.campaign.trim().toLowerCase(),
        );
        const mission = c?.missions.findIndex(
          (m) => m.title === summary.mission,
        );
        if (!c || mission < 0)
          throw Error(
            "Its mission is not in your archives: " + summary.mission,
          );
        const side = summary.side === 1 ? "CORE" : "ARM";
        meta = {
          mode: "campaign",
          map: mapOf(c.missions[mission].file),
          settings: settings({ campaign: c.name, mission, side }),
        };
      } else
        meta = {
          mode: "skirmish",
          map: summary.map,
          settings: { ...settings({}), mode: "skirmish" },
        };
      meta.settings.difficulty =
        ["Easy", "Medium", "Hard"][summary.difficulty] || "Medium";
      const name = await freeName(file.name.replace(/\.sav$/i, ""));
      await campaignSaves.put({
        name,
        bytes: bytes.buffer,
        summary,
        meta,
        time: Date.now(),
      });
      delete saves.dataset.listed;
    } catch (e) {
      error(e);
    }
    importFile.value = "";
  }
  async function saveMatch(match, c) {
    const label =
      (c.campaign !== undefined
        ? shownTitle(c)
        : mapData?.missionName || mapData?.map) +
      " " +
      new Date().toLocaleTimeString().replace(/:/g, "-");
    const wanted = prompt("Name this saved game", label);
    if (wanted === null) return;
    try {
      const name = await freeName(wanted);
      const reply = await match.sim.save(name, Date.now() / 1000);
      const settingsNow = { ...c };
      delete settingsNow.solo;
      delete settingsNow.save;
      delete settingsNow.engine;
      // The battle's seed is the room's to choose for each battle.
      delete settingsNow.seed;
      await campaignSaves.put({
        name,
        bytes: reply.save.buffer,
        summary: reply.summary,
        digest: reply.digest,
        meta: { mode: c.mode, map: mapData.map, settings: settingsNow },
        time: Date.now(),
      });
      delete saves.dataset.listed;
      el("result").textContent = "Saved " + name;
      const button = el("campaignSave");
      if (button) {
        button.dataset.saved = name;
        button.textContent = "Saved ✓";
        setTimeout(() => (button.textContent = "Save"), 2000);
      }
    } catch (e) {
      error(e);
    }
  }
  const shownTitle = (c) =>
    campaigns?.find((k) => k.name === c.campaign)?.missions[c.mission]?.title ||
    c.campaign;

  // A battle begins: the in-game briefing and Save, and after a victory in
  // a campaign the next mission.
  function begin(match, c) {
    const commands = document.querySelector("#live .commands");
    for (const id of ["campaignSave", "campaignInGameBriefing"])
      el(id)?.remove();
    // Saved games are single player's only.
    if (match.sim.kind === "engine" && solo) {
      const saveButton = make("button", {
        id: "campaignSave",
        textContent: "Save",
      });
      saveButton.onclick = () => saveMatch(match, c);
      commands.prepend(saveButton);
    }
    if (c.campaign === undefined) return;
    if (!campaigns && !loading) loadCampaigns();
    const inGame = make("button", {
      id: "campaignInGameBriefing",
      textContent: "Briefing",
    });
    inGame.onclick = async () => {
      if (!campaigns) await loading;
      const campaign = campaigns?.find((k) => k.name === c.campaign);
      if (campaign) openBriefing(campaign, c.mission);
    };
    commands.prepend(inGame);
    match.next = false;
    const seen = setInterval(async () => {
      if (game !== match) return clearInterval(seen);
      if (match.sim.note) el("error").textContent = match.sim.note;
      if (match.sim.winner === null) return;
      clearInterval(seen);
      if (match.sim.winner !== 0) return;
      campaignProgress.record(c.campaign, c.mission);
      if (current()?.name === c.campaign) fillMissions();
      if (!campaigns) await loading;
      const campaign = campaigns?.find((k) => k.name === c.campaign);
      if (!campaign || c.mission + 1 >= campaign.missions.length) return;
      if (seat !== "host") return;
      el("nextMission").hidden = false;
      el("nextMission").onclick = async () => {
        await send("/end", {});
        openBriefing(campaign, c.mission + 1);
      };
    }, 300);
  }
  // The main menu's SINGLE > CAMPAIGN: the chooser, with the next mission
  // of the campaign shown picked, and its Mission briefing focused.
  async function offer() {
    // The chooser shows once the room's map is read.
    for (let k = 0; k < 100 && (watch(), chooser.hidden); k++)
      await new Promise((r) => setTimeout(r, 100));
    if (chooser.hidden) return;
    if (!campaigns) await (loading || loadCampaigns());
    chooser.scrollIntoView({ block: "nearest" });
    briefingButton.focus();
  }
  // A campaign mission on a map, for Start battle in Campaign mode: the
  // first campaign whose missions play on it, its index there and its side;
  // null before the campaigns are read or for a map no mission plays on.
  function forMap(map) {
    for (const c of campaigns || []) {
      const mission = c.missions.findIndex(
        (m) => mapOf(m.file).toLowerCase() === String(map).toLowerCase(),
      );
      if (mission >= 0)
        return { campaign: c.name, mission, side: c.sides[0] };
    }
    return null;
  }
  return { attach, begin, openBriefing, listSaves, offer, forMap };
})();

function campaignBegin(match, c) {
  campaignScreen.begin(match, c);
}

if (typeof document !== "undefined") {
  if (document.readyState === "loading")
    document.addEventListener("DOMContentLoaded", () =>
      campaignScreen.attach(),
    );
  else campaignScreen.attach();
}
