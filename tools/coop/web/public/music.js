// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The player's own soundtrack, played as the engine's CD music plays it
// (src/audio/README.md, src/app/runtime_music.cpp):
// - `<n>.<ext>` is disc track n; track 1 is data and never plays; the disc
//   runs from 2 up to the last number with no gap below it. A folder with no
//   numbered tracks plays every audio file, sorted by name without case, as
//   tracks 2 and on (the folder layout a mod profile may choose).
// - Files 2-8 are battle and 9 on calm: the kinds the CD player gives the
//   game's disc, whose music tracks 1-7 are battle and 8-16 calm, counted
//   from the first music track (file 2). Every disc gets them here.
// - Menus are silent (the main menu stops the music); a match starts calm
//   and the combat mood moves it to battle and back.
// - Within a kind the next track is the n-th following track of that kind,
//   n drawn from 1..15. Leaving a kind fades the track out over 1.2 s; calm
//   then waits 4 s before its next track, battle starts at once.
// Tracks come from files this browser's player picks, which never leave the
// browser, or, in a loopback room only, from the room's music folder.
// Nothing plays before the first click or key press on the page.
//
// window.TaMusic:
//   setScene("menu" | "calm" | "battle")  choose the music kind
//   battleStep(sim, player)  after each battle step: mood, end of match
//   volume (0..1) and muted  read and set; kept in this browser
//   openOptions(), closeOptions(), renderOptions(container)
//   chooseFolder(), chooseFiles(), play(), next(), stop(), status()
(() => {
  const CALM = 0,
    BATTLE = 1,
    STOP = 4;
  const SCENES = { menu: STOP, calm: CALM, battle: BATTLE };
  const FIRST_TRACK = 2,
    MAX_TRACK = 99,
    LAST_BATTLE_TRACK = 8;
  // In the order a number with several files prefers.
  const FORMATS = {
    mp3: 'audio/mpeg; codecs="mp3"',
    ogg: 'audio/ogg; codecs="vorbis"',
    wav: 'audio/wav; codecs="1"',
    flac: "audio/flac",
  };
  const FADE_STEPS = 18,
    FADE_STEP_MS = 1000 / 15,
    CALM_PAUSE_MS = 4000,
    NOTE_MS = 9000;
  // Combat mood: one update per game second (10 browser battle ticks) over
  // a ring of 30 updates. Hits on or by the player add 1, the player's kills
  // add 5. After 10 updates, a ring total of 51 or a newest-five total of 31
  // with at least 31 units of the player's own turns battle; a ring total of
  // at most 9 with nothing in the newest five, 61 updates after the last
  // switch, turns calm.
  const MOOD = {
    interval: 10,
    slots: 30,
    recent: 5,
    warmup: 10,
    battleTotal: 51,
    battleRecent: 31,
    battleUnits: 31,
    calmTotal: 9,
    calmUpdates: 61,
    hit: 1,
    kill: 5,
  };
  const keys = { volume: "ta-music-volume", muted: "ta-music-muted" };
  // The game's default music volume, 32 of 64.
  const DEFAULT_VOLUME = 0.5;

  const audio = new Audio();
  audio.preload = "auto";
  let disc = [],
    source = "",
    room = null,
    unlocked = false,
    kind = STOP,
    scene = "menu",
    current = 0,
    playing = false,
    paused = false,
    stopped = false,
    menuPlay = false,
    fade = null,
    fadeLevel = 1,
    loading = 0,
    url = "",
    match = null,
    mood = freshMood();
  const skipped = new Map(),
    notes = [];
  let volume = readVolume(),
    muted = localStorage.getItem(keys.muted) === "1";

  function readVolume() {
    const v = parseFloat(localStorage.getItem(keys.volume));
    return Number.isFinite(v) && v >= 0 && v <= 1 ? v : DEFAULT_VOLUME;
  }
  function freshMood() {
    return {
      last: 0,
      since: 0,
      ring: 0,
      activity: new Array(MOOD.slots).fill(0),
      applied: -1,
    };
  }
  function applyGain() {
    audio.volume = Math.max(0, Math.min(1, volume * fadeLevel));
    audio.muted = muted;
  }
  applyGain();

  // ----- disc layout ------------------------------------------------------
  const extension = (name) => {
    const m = /\.([a-z0-9]+)$/i.exec(name);
    return m && m[1].toLowerCase() in FORMATS ? m[1].toLowerCase() : "";
  };
  const trackNumber = (name) => {
    const m = /^([0-9]{1,2})\.[^.]+$/.exec(name);
    return m && extension(name) ? +m[1] : 0;
  };
  const kindOf = (track) => (track <= LAST_BATTLE_TRACK ? BATTLE : CALM);
  const KIND_NAMES = { [CALM]: "calm", [BATTLE]: "battle", [STOP]: "menu" };

  // entries: [{name, folder (lower-case path of its folder), file}]
  function layDisc(entries) {
    const inMusic = entries.filter((e) => /(^|\/)music$/.test(e.folder));
    const numbered = (list) => {
      const found = new Map();
      for (const e of list) {
        const n = trackNumber(e.name);
        if (n < FIRST_TRACK || n > MAX_TRACK) continue;
        const rank = Object.keys(FORMATS).indexOf(extension(e.name));
        const old = found.get(n);
        if (!old || rank < Object.keys(FORMATS).indexOf(extension(old.name)))
          found.set(n, e);
      }
      const out = [];
      for (let n = FIRST_TRACK; found.has(n); n++) out.push([n, found.get(n)]);
      return out;
    };
    let tracks = numbered(inMusic.length ? inMusic : entries);
    if (!tracks.length && inMusic.length) tracks = numbered(entries);
    if (!tracks.length) {
      const any = (inMusic.length ? inMusic : entries)
        .filter((e) => extension(e.name))
        .sort((a, b) => {
          const x = a.name.toUpperCase(),
            y = b.name.toUpperCase();
          return x < y ? -1 : x > y ? 1 : a.name < b.name ? -1 : 1;
        })
        .slice(0, MAX_TRACK - FIRST_TRACK + 1);
      tracks = any.map((e, j) => [FIRST_TRACK + j, e]);
    }
    return tracks.map(([track, e]) => ({
      track,
      format: extension(e.name),
      kind: kindOf(track),
      name: e.name,
      file: e.file,
    }));
  }

  function useLocal(entries) {
    const tracks = layDisc(entries);
    if (!tracks.length) {
      note("No MP3, OGG, FLAC or WAV files found in that selection.");
      return false;
    }
    disc = tracks;
    source = "local";
    skipped.clear();
    current = 0;
    note(
      tracks.length +
        " track" +
        (tracks.length === 1 ? "" : "s") +
        " from this computer. They stay in this browser.",
    );
    restart();
    return true;
  }

  async function roomDisc() {
    if (room === false || source === "local") return;
    try {
      const r = await fetch("/music", { credentials: "same-origin" });
      if (r.status === 401) return; // not signed in yet; ask again later
      if (!r.ok) {
        room = false;
        return;
      }
      const list = (await r.json()).tracks || [];
      room = true;
      if (source === "local") return;
      disc = list
        .filter((t) => Number.isInteger(t.track) && t.format in FORMATS)
        .map((t) => ({
          track: t.track,
          format: t.format,
          kind: t.kind === "battle" ? BATTLE : CALM,
          name: "Track " + t.track,
        }));
      source = disc.length ? "room" : "";
      render();
    } catch {
      // The room is unreachable; local files still work.
    }
  }

  // ----- playback ---------------------------------------------------------
  function note(text) {
    notes.push(text);
    if (notes.length > 20) notes.shift();
    const box = ui.note;
    box.textContent = text;
    box.hidden = false;
    clearTimeout(note.timer);
    note.timer = setTimeout(() => (box.hidden = true), NOTE_MS);
    render();
  }
  const playable = (t) => !skipped.has(t.track);
  function skip(t, why) {
    if (skipped.has(t.track)) return;
    skipped.set(t.track, why);
    note("Skipped " + t.name + ": " + why + ".");
  }
  function cancelFade() {
    clearInterval(fade?.step);
    clearTimeout(fade?.wait);
    fade = null;
  }
  function silence() {
    loading++;
    audio.pause();
    audio.removeAttribute("src");
    audio.load();
    if (url) URL.revokeObjectURL(url);
    url = "";
    playing = false;
  }

  // The n-th following playable track of the kind, n from 1..15, as the CD
  // player picks; any playable track when the disc has none of the kind.
  function pick(wanted, sequential) {
    const list = disc.filter(playable);
    if (!list.length) return null;
    const after = (t) => t.track > current;
    if (sequential) return list.find(after) || list[0];
    let pool = list.filter((t) => t.kind === wanted);
    if (!pool.length) pool = list;
    let skipCount = Math.max(1, Math.floor(Math.random() * 16));
    const start = pool.findIndex(after);
    let j = start < 0 ? 0 : start;
    while (--skipCount > 0) j = (j + 1) % pool.length;
    return pool[j];
  }

  async function advance(force = false) {
    if (!unlocked || paused || stopped) return;
    if (kind === STOP && !menuPlay) return silence();
    if (!disc.length) await roomDisc();
    if (!disc.length) {
      if (!advance.told) {
        advance.told = true;
        note(
          "No music yet. Choose your music folder or files under Music to hear your soundtrack.",
        );
      }
      return;
    }
    const now = disc.find((t) => t.track === current);
    fadeLevel = 1;
    applyGain();
    if (
      !force &&
      playing &&
      now &&
      playable(now) &&
      (kind === STOP || now.kind === kind)
    )
      return;
    const t = pick(kind, kind === STOP);
    if (!t) {
      silence();
      note("No playable tracks. Check the music files.");
      return;
    }
    await start(t);
  }

  async function start(t) {
    silence();
    const id = loading;
    current = t.track;
    if (!audio.canPlayType(FORMATS[t.format])) {
      skip(t, "this browser cannot play " + t.format.toUpperCase());
      return void setTimeout(advance, 0);
    }
    let blob;
    if (t.file) blob = t.file;
    else {
      try {
        const r = await fetch("/music/" + t.track, {
          credentials: "same-origin",
        });
        if (!r.ok) throw Error();
        blob = await r.blob();
      } catch {
        if (id !== loading) return;
        skip(t, "the file is missing");
        return void setTimeout(advance, 0);
      }
    }
    if (id !== loading || paused || stopped) return;
    url = URL.createObjectURL(blob);
    audio.src = url;
    audio.dataset.track = String(t.track);
    playing = true;
    render();
    try {
      await audio.play();
    } catch (e) {
      if (id !== loading) return;
      if (e.name === "NotAllowedError") {
        playing = false;
        unlocked = false;
        note("Click the page to start the music.");
        render();
      }
      // A decoding failure also raises the element's error event.
    }
  }
  audio.addEventListener("error", () => {
    const t = disc.find((x) => x.track === current);
    if (!t || !audio.getAttribute("src")) return;
    silence();
    skip(t, "the file could not be decoded");
    setTimeout(advance, 0);
  });
  audio.addEventListener("ended", () => {
    playing = false;
    // The CD player starts the next track when one plays out.
    advance();
  });

  // Switching kind fades the track out, then calm waits before its next.
  function setKind(next) {
    if (next === kind) return;
    const previous = kind;
    kind = next;
    stopped = false;
    if (next === STOP) {
      // Leaving a match stops the music at once.
      cancelFade();
      menuPlay = false;
      silence();
      render();
      return;
    }
    menuPlay = false;
    if (previous === STOP || !playing) {
      cancelFade();
      fadeLevel = 1;
      advance();
    } else if (!fade) {
      let level = FADE_STEPS;
      fade = {
        step: setInterval(() => {
          fadeLevel = --level / FADE_STEPS;
          applyGain();
          if (level > 0) return;
          clearInterval(fade.step);
          audio.pause();
          playing = false;
          if (kind === CALM)
            fade.wait = setTimeout(() => {
              fade = null;
              advance();
            }, CALM_PAUSE_MS);
          else {
            fade = null;
            advance();
          }
        }, FADE_STEP_MS),
      };
    } else {
      cancelFade();
      advance(true);
    }
    render();
  }
  function restart() {
    cancelFade();
    playing = false;
    if (kind !== STOP || menuPlay) advance(true);
    else silence();
  }

  function setScene(name) {
    if (!(name in SCENES)) throw Error("Unknown music scene: " + name);
    if (name === scene && SCENES[name] === kind) return;
    scene = name;
    paused = false;
    if (name === "menu") {
      match = null;
      mood = freshMood();
    }
    setKind(SCENES[name]);
  }

  // Called after each battle step with the simulation of public/battle.js
  // and the viewing player's army index.
  function battleStep(sim, player) {
    if (!match || match.sim !== sim) {
      // A new match: the mood starts afresh and the music calm.
      match = { sim, player, over: false };
      mood = freshMood();
      paused = false;
      scene = "calm";
      setKind(CALM);
    }
    const killed = new Set();
    for (const [a, b] of sim.shots) {
      if (a.i === player || b.i === player)
        mood.activity[mood.ring] += MOOD.hit;
      if (a.i === player && b.hp <= 0 && !killed.has(b)) {
        killed.add(b);
        mood.activity[mood.ring] += MOOD.kill;
      }
    }
    if (sim.winner !== null && !match.over) {
      // The music stops where it is when the game ends.
      match.over = true;
      paused = true;
      cancelFade();
      loading++; // a track still loading does not start
      audio.pause();
      render();
      return;
    }
    const units = sim.units.reduce((n, u) => n + (u.i === player), 0);
    updateMood(sim.tick, units);
  }
  function updateMood(now, units) {
    const m = mood;
    if (now <= m.last + MOOD.interval) return;
    m.since++;
    if (m.since > MOOD.warmup) {
      let total = 0,
        recent = 0;
      for (let k = 1; k <= MOOD.slots; k++) {
        const v = m.activity[(m.ring - k + MOOD.slots) % MOOD.slots];
        total += v;
        if (k <= MOOD.recent) recent += v;
      }
      let wanted = -1;
      if (
        kind === CALM &&
        (total >= MOOD.battleTotal || recent >= MOOD.battleRecent) &&
        units >= MOOD.battleUnits
      )
        wanted = BATTLE;
      else if (
        kind === BATTLE &&
        total <= MOOD.calmTotal &&
        recent === 0 &&
        m.since >= MOOD.calmUpdates
      )
        wanted = CALM;
      if (wanted >= 0 && wanted !== m.applied) {
        scene = wanted === BATTLE ? "battle" : "calm";
        setKind(wanted);
        m.since = 0;
        m.applied = wanted;
      }
    }
    m.ring = (m.ring + 1) % MOOD.slots;
    m.activity[m.ring] = 0;
    m.last = now;
  }

  // ----- first gesture ----------------------------------------------------
  function unlock(e) {
    if (!e.isTrusted || unlocked) return;
    unlocked = true;
    render();
    roomDisc().then(() => {
      if (kind !== STOP || menuPlay) advance();
    });
  }
  for (const type of ["pointerdown", "keydown"])
    window.addEventListener(type, unlock, { capture: true });

  // ----- local files --------------------------------------------------------
  const folderInput = Object.assign(document.createElement("input"), {
    type: "file",
    multiple: true,
    hidden: true,
    webkitdirectory: true,
  });
  const filesInput = Object.assign(document.createElement("input"), {
    type: "file",
    multiple: true,
    hidden: true,
    accept: "audio/*,.mp3,.ogg,.flac,.wav",
  });
  folderInput.id = "musicFolder";
  filesInput.id = "musicFiles";
  const fromInput = (input) => () => {
    const entries = Array.from(input.files, (file) => {
      const path = (file.webkitRelativePath || file.name).split("/");
      return {
        name: file.name,
        folder: path.slice(0, -1).join("/").toLowerCase(),
        file,
      };
    });
    input.value = "";
    if (entries.length) useLocal(entries);
  };
  folderInput.onchange = fromInput(folderInput);
  filesInput.onchange = fromInput(filesInput);

  async function chooseFolder() {
    if (!window.showDirectoryPicker) return folderInput.click();
    let dir;
    try {
      dir = await window.showDirectoryPicker({ id: "ta-music", mode: "read" });
    } catch {
      return; // cancelled
    }
    const entries = [];
    async function walk(handle, folder, depth) {
      for await (const item of handle.values()) {
        if (item.kind === "file" && extension(item.name))
          entries.push({ name: item.name, folder, file: await item.getFile() });
        else if (item.kind === "directory" && depth < 2)
          await walk(
            item,
            (folder ? folder + "/" : "") + item.name.toLowerCase(),
            depth + 1,
          );
      }
    }
    try {
      await walk(dir, dir.name.toLowerCase(), 0);
    } catch {
      return note("That folder could not be read.");
    }
    useLocal(entries);
  }

  // ----- options panel ----------------------------------------------------
  const make = (tag, props = {}, ...children) => {
    const node = Object.assign(document.createElement(tag), props);
    node.append(...children);
    return node;
  };
  const ui = {};
  ui.toggle = make("button", {
    id: "musicButton",
    type: "button",
    textContent: "♪ Music",
    title: "Music options",
  });
  ui.toggle.setAttribute("aria-expanded", "false");
  ui.note = make("span", { id: "musicNote", hidden: true });
  ui.note.setAttribute("role", "status");
  ui.status = make("p", { id: "musicStatus" });
  ui.volume = make("input", {
    id: "musicVolume",
    type: "range",
    min: 0,
    max: 100,
    value: Math.round(volume * 100),
  });
  ui.mute = make("input", {
    id: "musicMute",
    type: "checkbox",
    checked: muted,
  });
  ui.folder = make("button", {
    id: "musicChooseFolder",
    type: "button",
    textContent: "Choose music folder",
  });
  ui.files = make("button", {
    id: "musicChooseFiles",
    type: "button",
    textContent: "Choose files",
  });
  ui.play = make("button", {
    id: "musicPlay",
    type: "button",
    textContent: "Play",
  });
  ui.nextButton = make("button", {
    id: "musicNext",
    type: "button",
    textContent: "Next",
  });
  ui.stop = make("button", {
    id: "musicStop",
    type: "button",
    textContent: "Stop",
  });
  ui.list = make("ol", { id: "musicTracks" });
  ui.panel = make(
    "section",
    { id: "musicPanel", hidden: true },
    make("h2", { textContent: "Music" }),
    ui.status,
    // The units' sounds (sounds.js) follow the same volume and mute.
    make("label", {}, "Volume, music and sounds ", ui.volume),
    make("label", {}, ui.mute, " Mute music and sounds"),
    make("div", { className: "musicRow" }, ui.folder, ui.files),
    make("div", { className: "musicRow" }, ui.play, ui.nextButton, ui.stop),
    make("details", {}, make("summary", { textContent: "Tracks" }), ui.list),
    make("p", {
      className: "musicPrivacy",
      textContent:
        "Use your own Total Annihilation soundtrack: the music folder of your installation, or any MP3, OGG, FLAC or WAV files. Files you choose stay in this browser. Menus are silent, as in the game; Play starts the disc here.",
    }),
    folderInput,
    filesInput,
  );
  ui.panel.setAttribute("aria-label", "Music options");
  ui.volume.setAttribute("aria-label", "Music volume");
  ui.toggle.onclick = () => (ui.panel.hidden ? openOptions() : closeOptions());
  ui.volume.oninput = () => (api.volume = ui.volume.value / 100);
  ui.mute.onchange = () => (api.muted = ui.mute.checked);
  ui.folder.onclick = () => chooseFolder();
  ui.files.onclick = () => filesInput.click();
  ui.play.onclick = () => play();
  ui.nextButton.onclick = () => next();
  ui.stop.onclick = () => stop();

  function render() {
    const t = disc.find((x) => x.track === current);
    ui.status.textContent = !unlocked
      ? "Click anywhere to allow music."
      : !disc.length
        ? "No music chosen."
        : (playing && t ? "Playing " + t.name : "Ready") +
          " · " +
          (source === "room" ? "room music folder" : "files on this computer") +
          " · " +
          KIND_NAMES[kind];
    ui.panel.dataset.kind = KIND_NAMES[kind];
    ui.panel.dataset.state = !unlocked
      ? "locked"
      : playing
        ? "playing"
        : "idle";
    ui.list.replaceChildren(
      ...disc.map((x) =>
        make("li", {
          textContent:
            x.track +
            " · " +
            x.name +
            " · " +
            KIND_NAMES[x.kind] +
            (skipped.has(x.track) ? " · skipped: " + skipped.get(x.track) : ""),
          className: x.track === current && playing ? "current" : "",
        }),
      ),
    );
  }

  function openOptions() {
    ui.panel.hidden = false;
    ui.toggle.setAttribute("aria-expanded", "true");
    render();
  }
  function closeOptions() {
    ui.panel.hidden = true;
    ui.toggle.setAttribute("aria-expanded", "false");
  }
  // Moves the options into another container, such as a menu's audio page.
  function renderOptions(container) {
    container.append(ui.panel);
    ui.panel.hidden = false;
    render();
    return ui.panel;
  }
  function play() {
    stopped = false;
    paused = false;
    if (kind === STOP) menuPlay = true;
    if (!playing) advance(true);
    else if (audio.paused) audio.play().catch(() => {});
  }
  function next() {
    stopped = false;
    paused = false;
    if (kind === STOP) menuPlay = true;
    cancelFade();
    advance(true);
  }
  function stop() {
    stopped = true;
    menuPlay = false;
    cancelFade();
    silence();
    render();
  }

  const api = {
    setScene,
    battleStep,
    get volume() {
      return volume;
    },
    set volume(v) {
      volume = Math.max(0, Math.min(1, +v || 0));
      localStorage.setItem(keys.volume, String(volume));
      ui.volume.value = Math.round(volume * 100);
      applyGain();
    },
    get muted() {
      return muted;
    },
    set muted(v) {
      muted = !!v;
      localStorage.setItem(keys.muted, muted ? "1" : "0");
      ui.mute.checked = muted;
      applyGain();
    },
    openOptions,
    closeOptions,
    renderOptions,
    chooseFolder,
    chooseFiles: () => filesInput.click(),
    play,
    next,
    stop,
    status: () => ({
      unlocked,
      scene,
      kind: KIND_NAMES[kind],
      source,
      track: playing ? current : 0,
      playing,
      paused: audio.paused,
      volume: audio.volume,
      time: audio.currentTime,
      duration: audio.duration,
      muted: audio.muted,
      tracks: disc.map((t) => ({
        track: t.track,
        format: t.format,
        kind: KIND_NAMES[t.kind],
      })),
      skipped: Array.from(skipped.keys()),
      notes: notes.slice(),
    }),
  };
  window.TaMusic = api;

  function mount() {
    const header = document.querySelector("header");
    const exit = document.getElementById("exit");
    if (header) header.insertBefore(ui.toggle, exit || null);
    if (header) header.insertBefore(ui.note, ui.toggle);
    (document.querySelector("main") || document.body).append(ui.panel);
    render();
  }
  if (document.readyState === "loading")
    document.addEventListener("DOMContentLoaded", mount);
  else mount();
})();
