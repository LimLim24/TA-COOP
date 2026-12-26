// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Starts the game built for WebAssembly (open-annihilation.js) over the
// player's own archives.
//
// The archives and the music are kept in this origin's private file system
// (OPFS), copied there once: from the folder the player picks, or, when the
// page is served by a room (serve.py --game-dir), from the room itself. The
// game reads them where they are kept: each appears in the game's file
// system under /game as a file whose reads a worker answers from the kept
// file (startArchiveReader), so only the parts the game reads are ever in
// memory. The game's own folder, its settings, saves and campaign progress,
// is kept there too, so a later visit goes on where the last one stopped.
//
// Query parameters, for a player or a test: args adds command-line options,
// separated by spaces (as ?args=--resolution+1280x800); autoplay starts the
// game as soon as archives are kept, without the Play button.
"use strict";

// The files of a game folder the game reads: its archives (HPI and the
// formats that share it) and the music folder's tracks.
const ARCHIVE_PATTERN = /\.(hpi|ufo|ccx|gpf|gp3|gp4|sd7)$/i;
const MUSIC_PATTERN = /^music\/[^/]+\.(mp3|ogg|wav)$/i;
const STORE_NAME = "total-annihilation";
const USER_STORE = "open-annihilation";
// Where the game finds them, and its own folder, in its file system.
const GAME_DIR = "/game";
// The game's home folder, where it keeps its settings (.config) and its
// saves, progress and logs (.local/share).
const USER_DIR = "/home/web_user";
// What is not kept between visits: the lock of a running game and its logs.
const NOT_KEPT = /(\.lock$|\/logs\/)/;
// The most bytes the archive reader moves in one request.
const READ_CHUNK = 4 << 20;
// The oldest Chrome and Edge with JavaScript promise integration, which the
// game's loop waits through.
const LEAST_CHROME = 137;

const $ = (id) => document.getElementById(id);
const status = $("status");
const progress = $("progress");
const params = new URLSearchParams(location.search);

// What the page and the game report, for a player reading the console and
// for check.py, which reads window.oaLog, window.oaState and window.oaTimes.
window.oaLog = [];
window.oaState = "checking";
window.oaTimes = {};
function note(line) {
  window.oaLog.push(line);
  console.log(line);
}
function mark(name) {
  window.oaTimes[name] = Math.round(performance.now());
  note(`page: ${name} at ${(performance.now() / 1000).toFixed(1)} s`);
}
let lastShown = "";
function show(text, fraction) {
  status.textContent = text;
  const logged = text.replace(/[0-9]+ of/, "");
  if (fraction === undefined) {
    progress.hidden = true;
  } else {
    progress.hidden = false;
    if (fraction === null) progress.removeAttribute("value");
    else progress.value = fraction;
  }
  if (logged !== lastShown) note(`page: ${text}`);
  lastShown = logged;
}
function panel(name) {
  for (const id of ["unsupported", "choose", "parts", "ready"])
    $(id).hidden = id !== name;
}

// Why this browser cannot run the game, or null when it can.
function unsupported() {
  const chrome = /(?:Chrome|Chromium)\/(\d+)/.exec(navigator.userAgent);
  const version = chrome ? Number(chrome[1]) : 0;
  if (typeof WebAssembly.Suspending !== "function")
    return version
      ? `This is version ${version}; the game needs ${LEAST_CHROME} or newer.`
      : "This browser cannot pause WebAssembly the way the game needs.";
  if (!window.crossOriginIsolated || typeof SharedArrayBuffer !== "function")
    return "The page was not served with its isolation headers (serve.py), so the game's threads cannot start.";
  if (!navigator.storage?.getDirectory)
    return "This browser has no private file system to keep the archives in.";
  return null;
}

// The name a picked file is kept under: its path inside the chosen folder,
// with the folder's own name left out; null for a file the game does not read.
function keptName(path) {
  const parts = path.split("/");
  const inside = parts.length > 1 ? parts.slice(1).join("/") : parts[0];
  const lower = inside.toLowerCase();
  if (!lower.includes("/") && ARCHIVE_PATTERN.test(lower)) return lower;
  if (MUSIC_PATTERN.test(lower)) return lower;
  return null;
}

async function storeRoot() {
  const root = await navigator.storage.getDirectory();
  return root.getDirectoryHandle(STORE_NAME, { create: true });
}

// Every file kept, as [name, File] pairs, music under music/.
async function keptFiles() {
  const root = await storeRoot();
  const found = [];
  for await (const [name, handle] of root.entries()) {
    if (handle.kind === "file") {
      found.push([name, await handle.getFile()]);
    } else if (name === "music") {
      for await (const [track, trackHandle] of handle.entries())
        if (trackHandle.kind === "file")
          found.push([`music/${track}`, await trackHandle.getFile()]);
    }
  }
  return found.sort((a, b) => a[0].localeCompare(b[0]));
}

// Writes [name, size, open] entries into the private file system, where open()
// gives the file's bytes as a stream, with the progress shown.
async function keep(entries) {
  if (!entries.some(([name]) => ARCHIVE_PATTERN.test(name))) {
    show(
      "No Total Annihilation archives (such as totala1.hpi) were in what you chose.",
    );
    return false;
  }
  await navigator.storage.persist?.();
  const root = await storeRoot();
  const total = entries.reduce((sum, [, size]) => sum + size, 0);
  let done = 0;
  for (const [name, size, open] of entries) {
    show(
      `Keeping your game files in this browser: ${name} (${Math.round(done / 1048576)} of ${Math.round(total / 1048576)} MB)…`,
      done / total,
    );
    let folder = root;
    let leaf = name;
    if (name.startsWith("music/")) {
      folder = await root.getDirectoryHandle("music", { create: true });
      leaf = name.slice("music/".length);
    }
    const handle = await folder.getFileHandle(leaf, { create: true });
    const writable = await handle.createWritable();
    await (await open()).pipeTo(writable);
    done += size;
  }
  return true;
}

function keepPicked(fileList) {
  const entries = [...fileList]
    .map((file) => [
      keptName(file.webkitRelativePath || file.name),
      file.size,
      async () => file.stream(),
      file,
    ])
    .filter(([name]) => name);
  return replaceKept(entries);
}

// Keeps the files picked in place of the ones kept before, which go only
// when the pick holds a game of its own. Other archives, such as a map, are
// added to the ones kept.
async function replaceKept(entries) {
  if (entries.some(([name]) => /^totala1\.hpi$/i.test(name))) {
    $("back").disabled = true;
    await dropKept();
  }
  const kept = await keep(entries);
  $("back").disabled = false;
  return kept && refresh();
}

// A room started by serve.py --game-dir offers the player's folder itself,
// so the page keeps it without asking. Only names and sizes that differ from
// what is kept are copied again.
async function keepOffered() {
  let offered;
  try {
    const response = await fetch("game-files.json");
    if (!response.ok) return false;
    offered = await response.json();
  } catch {
    return false;
  }
  const kept = new Map(
    (await keptFiles()).map(([name, file]) => [name, file.size]),
  );
  const missing = offered.files.filter(
    ({ name, size }) => kept.get(name) !== size && keptName(`x/${name}`),
  );
  // The server says what each file is for (serve.py, game_parts). Every
  // battle needs the game's own; the campaign and the music are the
  // player's choice, asked once and remembered in this browser.
  const partOf = (file) => file.part || "game";
  let choice = partsChosen();
  if (!choice && missing.some((file) => partOf(file) !== "game"))
    choice = await askParts(missing, partOf);
  choice = choice || { campaign: true, music: true };
  const chosen = (file) =>
    partOf(file) === "game" ||
    (partOf(file) === "campaign" && choice.campaign) ||
    (partOf(file) === "music" && choice.music);
  const wanted = missing.filter(chosen);
  leftOut = missing.filter((file) => !chosen(file));
  if (wanted.length === 0) return true;
  return keep(
    wanted.map(({ name, size }) => [
      name,
      size,
      async () => {
        const response = await fetch(
          `game-files/${name.split("/").map(encodeURIComponent).join("/")}`,
        );
        if (!response.ok) throw new Error(`${name}: ${response.status}`);
        return response.body;
      },
    ]),
  );
}

// The offered files this player chose to leave out, and what the page says
// of them: which parts they are and how large.
let leftOut = [];
const megabytes = (files) =>
  Math.round(files.reduce((sum, file) => sum + file.size, 0) / 1048576);
function restText() {
  if (leftOut.length === 0) return "";
  const parts = new Set(leftOut.map((file) => file.part));
  const names = ["campaign", "music"].filter((part) => parts.has(part));
  return `Download the ${names.join(" and ")} (${megabytes(leftOut)} MB)`;
}

// The player's remembered answer to what they will play, or null.
const PARTS_KEY = "ta-coop-parts";
function partsChosen() {
  try {
    const choice = JSON.parse(localStorage.getItem(PARTS_KEY));
    return choice && typeof choice === "object" ? choice : null;
  } catch {
    return null;
  }
}
function rememberParts(choice) {
  try {
    localStorage.setItem(PARTS_KEY, JSON.stringify(choice));
  } catch {}
}

// Asks what the player will play. Each answer's button says what it
// downloads; the game's look draws them in the menu's own slots.
function askParts(missing, partOf) {
  const of = (...parts) =>
    megabytes(missing.filter((file) => parts.includes(partOf(file))));
  const music = of("music");
  const label = () => {
    const extra = $("partsmusic").checked ? music : 0;
    $("partsbattles").textContent = `Skirmish only (${of("game") + extra} MB)`;
    $("partsall").textContent =
      `Skirmish and campaign (${of("game", "campaign") + extra} MB)`;
    $("partsbattles").dataset.size = `${of("game") + extra} MB`;
    $("partsall").dataset.size = `${of("game", "campaign") + extra} MB`;
  };
  $("partsmusictext").textContent = `Music too (${music} MB)`;
  $("partsmusicrow").hidden = music === 0;
  $("partsall").hidden = of("campaign") === 0;
  $("partsmusic").onchange = label;
  label();
  panel("parts");
  show("What will you play?");
  return new Promise((resolve) => {
    const answer = (campaign) => () => {
      const choice = { campaign, music: $("partsmusic").checked };
      rememberParts(choice);
      panel(null);
      resolve(choice);
    };
    $("partsbattles").onclick = answer(false);
    $("partsall").onclick = answer(true);
  });
}

async function dropKept() {
  const root = await navigator.storage.getDirectory();
  try {
    await root.removeEntry(STORE_NAME, { recursive: true });
  } catch (error) {
    if (error.name !== "NotFoundError") throw error;
  }
}

// Asks for another folder. The files kept stay until one is picked, so Back
// leaves everything as it was.
function chooseAnother() {
  panel("choose");
  $("backrow").hidden = false;
  show("Choose another Total Annihilation folder, or go back.");
}

async function refresh() {
  const files = await keptFiles();
  const archives = files.filter(([name]) => !name.startsWith("music/"));
  if (archives.length === 0) {
    panel("choose");
    $("backrow").hidden = true;
    show("Choose your Total Annihilation folder to play.");
    return false;
  }
  const bytes = files.reduce((sum, [, file]) => sum + file.size, 0);
  panel("ready");
  for (const id of ["play", "host"]) $(id).disabled = false;
  $("rest").textContent = restText();
  $("restrow").hidden = leftOut.length === 0;
  show(
    `${archives.length} archives and ${files.length - archives.length} music tracks ` +
      `(${Math.round(bytes / 1048576)} MB) are kept in this browser.`,
  );
  return true;
}

// Fetches the game's program with its progress shown, so the 27 MB on a
// slow disk or link do not look like a stall.
async function fetchProgram() {
  const response = await fetch("open-annihilation.wasm");
  if (!response.ok)
    throw new Error(`open-annihilation.wasm: ${response.status}`);
  const total = Number(response.headers.get("Content-Length")) || 0;
  const reader = response.body.getReader();
  const parts = [];
  let got = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    parts.push(value);
    got += value.length;
    show(
      `Loading the game (${Math.round(got / 1048576)} of ${Math.round(total / 1048576)} MB)…`,
      total ? got / total : null,
    );
  }
  const bytes = new Uint8Array(got);
  let at = 0;
  for (const part of parts) {
    bytes.set(part, at);
    at += part.length;
  }
  return bytes.buffer;
}

// A spinner painted by a worker on its own canvas, shown whenever the game
// has not given the page a frame for over a second: the first start and a
// mission's loading keep the page's own thread busy, and the worker's canvas
// still turns then.
function startBusyIndicator() {
  const canvas = $("busy");
  if (!canvas.transferControlToOffscreen) return () => {};
  const source = `
    let canvas, beat = performance.now(), on = false, angle = 0, text = "";
    onmessage = (event) => {
      if (event.data.canvas) canvas = event.data.canvas;
      if (event.data.text !== undefined) text = event.data.text;
      beat = performance.now();
    };
    setInterval(() => {
      if (!canvas) return;
      const context = canvas.getContext("2d");
      const late = performance.now() - beat > 1200;
      if (!late) {
        if (on) context.clearRect(0, 0, canvas.width, canvas.height);
        on = false;
        return;
      }
      on = true;
      angle += 0.35;
      context.clearRect(0, 0, canvas.width, canvas.height);
      context.fillStyle = "rgba(0,0,0,0.7)";
      context.fillRect(0, 0, canvas.width, canvas.height);
      context.strokeStyle = "#8d8";
      context.lineWidth = 4;
      context.beginPath();
      context.arc(22, 22, 11, angle, angle + 4.2);
      context.stroke();
      context.fillStyle = "#ddd";
      context.font = "14px system-ui, sans-serif";
      context.fillText(text, 44, 27);
    }, 80);
  `;
  const worker = new Worker(
    URL.createObjectURL(new Blob([source], { type: "text/javascript" })),
  );
  const offscreen = canvas.transferControlToOffscreen();
  worker.postMessage({ canvas: offscreen, text: "Loading…" }, [offscreen]);
  let running = true;
  const beat = () => {
    if (!running) return;
    worker.postMessage({});
    requestAnimationFrame(beat);
  };
  requestAnimationFrame(beat);
  return (text) => worker.postMessage({ text });
}

// Browsers start sound only after the player has pressed something; SDL
// makes its audio context when the game opens its sound device, so the
// context is resumed at the next press if it started suspended.
function resumeSoundOnPress() {
  const resume = () => {
    const context = window.Module?.SDL3?.audioContext;
    if (context && context.state === "suspended") context.resume();
  };
  for (const type of ["pointerdown", "keydown"])
    window.addEventListener(type, resume, { capture: true });
}

// Full screen with the keyboard locked lets Escape, Ctrl+number and the
// other keys the browser would take reach the game.
async function enterFullScreen() {
  try {
    await document.documentElement.requestFullscreen({ navigationUI: "hide" });
    await navigator.keyboard?.lock?.();
  } catch (error) {
    note(`page: full screen was not given: ${error}`);
  }
}

// The game opens its window as a plain one, which its window library asks the
// page to leave full screen for. The player has just asked for full screen,
// so what the game asks before the player's next press is not passed on.
const leaveFullScreen = document.exitFullscreen?.bind(document);
let gameStarting = false;
if (leaveFullScreen)
  document.exitFullscreen = () =>
    gameStarting ? Promise.resolve() : leaveFullScreen();
function holdFullScreenAtStart() {
  gameStarting = true;
  const press = (event) => {
    if (window.oaState !== "running" || !event.isTrusted) return;
    gameStarting = false;
    for (const type of ["pointerdown", "keydown"])
      window.removeEventListener(type, press, { capture: true });
  };
  for (const type of ["pointerdown", "keydown"])
    window.addEventListener(type, press, { capture: true });
}

// The browser drops full screen when Escape is held, when it shows a prompt
// of its own and sometimes when another window takes over, and gives it back
// only at a press. So while the player wants it, the next click in the game
// takes it again; F11 says whether they want it.
let wantFullScreen = false;
function keepFullScreen() {
  wantFullScreen = true;
  window.addEventListener(
    "pointerdown",
    () => {
      if (wantFullScreen && !document.fullscreenElement) enterFullScreen();
    },
    { capture: true },
  );
  window.addEventListener(
    "keydown",
    (event) => {
      if (event.key !== "F11" || event.repeat) return;
      event.preventDefault();
      wantFullScreen = !document.fullscreenElement;
      if (wantFullScreen) enterFullScreen();
      else document.exitFullscreen();
    },
    { capture: true },
  );
}

// The archive reader: a worker that holds the kept files open and reads
// from them synchronously, which only a worker may. The game reads its files
// on the page's thread, through Emscripten's file system, and cannot wait
// for a promise there; so the page asks through shared memory and spins
// until the worker has answered, which takes well under a millisecond for
// the 64 KB pieces the game reads. Returns read(index, position, target):
// the bytes of the indexth file from position into the Uint8Array target,
// and how many there were.
async function startArchiveReader(names) {
  const source = `
    onmessage = async (event) => {
      const { names, store, control, data } = event.data;
      const root = await (await navigator.storage.getDirectory())
        .getDirectoryHandle(store);
      const files = [];
      for (const name of names) {
        const slash = name.lastIndexOf("/");
        const folder = slash < 0 ? root
          : await root.getDirectoryHandle(name.slice(0, slash));
        const handle = await folder.getFileHandle(name.slice(slash + 1));
        let access = null;
        try {
          access = await handle.createSyncAccessHandle({ mode: "read-only" });
        } catch {}
        files.push(access ? { access } : { file: await handle.getFile() });
      }
      const ask = new Int32Array(control);
      const bytes = new Uint8Array(data);
      postMessage("ready");
      for (;;) {
        // Wait for a question: the state turns to 1 (asked).
        for (let state; (state = Atomics.load(ask, 0)) !== 1; )
          Atomics.wait(ask, 0, state);
        const index = ask[1];
        const at = ask[3] * 4294967296 + (ask[2] >>> 0);
        const length = ask[4];
        const entry = files[index];
        let count = 0;
        try {
          if (entry.access) {
            const piece = new Uint8Array(length);
            count = entry.access.read(piece, { at });
            bytes.set(piece.subarray(0, count));
          } else {
            const piece = new FileReaderSync().readAsArrayBuffer(
              entry.file.slice(at, at + length));
            bytes.set(new Uint8Array(piece));
            count = piece.byteLength;
          }
        } catch (error) {
          count = -1;
        }
        ask[5] = count;
        Atomics.store(ask, 0, 2);
      }
    };
  `;
  const worker = new Worker(
    URL.createObjectURL(new Blob([source], { type: "text/javascript" })),
  );
  // ask: [state (0 idle, 1 asked, 2 answered), file, position low, position
  // high, length, count read].
  const control = new SharedArrayBuffer(6 * 4);
  const data = new SharedArrayBuffer(READ_CHUNK);
  const ask = new Int32Array(control);
  const bytes = new Uint8Array(data);
  await new Promise((resolve, reject) => {
    worker.onmessage = resolve;
    worker.onerror = (error) => reject(error.message || error);
    worker.postMessage({ names, store: STORE_NAME, control, data });
  });
  window.oaReads = { count: 0, bytes: 0, ms: 0 };
  return (index, position, target) => {
    const started = performance.now();
    let done = 0;
    while (done < target.length) {
      const length = Math.min(READ_CHUNK, target.length - done);
      const at = position + done;
      ask[1] = index;
      ask[2] = (at % 4294967296) | 0;
      ask[3] = Math.floor(at / 4294967296);
      ask[4] = length;
      Atomics.store(ask, 0, 1);
      Atomics.notify(ask, 0);
      while (Atomics.load(ask, 0) !== 2);
      const count = ask[5];
      Atomics.store(ask, 0, 0);
      if (count < 0) throw new Error("the archive could not be read");
      target.set(bytes.subarray(0, count), done);
      done += count;
      if (count < length) break;
    }
    window.oaReads.count++;
    window.oaReads.bytes += done;
    window.oaReads.ms += performance.now() - started;
    return done;
  };
}

// Puts a kept file in the game's file system as a read-only file whose reads
// go to read(position, target) rather than to bytes held in memory, as
// Emscripten's own lazily loaded files do.
function keepInPlace(FS, name, size, read) {
  const slash = name.lastIndexOf("/");
  const folder = slash < 0 ? GAME_DIR : `${GAME_DIR}/${name.slice(0, slash)}`;
  const node = FS.createFile(folder, name.slice(slash + 1), {}, true, false);
  node.contents = null;
  Object.defineProperty(node, "usedBytes", { get: () => size });
  const operations = { ...node.stream_ops };
  operations.read = (stream, buffer, offset, length, position) => {
    if (position >= size) return 0;
    const count = Math.min(length, size - position);
    const target = new Uint8Array(
      buffer.buffer,
      buffer.byteOffset + offset,
      count,
    );
    return read(position, target);
  };
  operations.mmap = (stream, length, position) => {
    const pointer = window.Module._malloc?.(length);
    if (!pointer) throw new FS.ErrnoError(48);
    read(position, window.Module.HEAPU8.subarray(pointer, pointer + length));
    return { ptr: pointer, allocated: true };
  };
  node.stream_ops = operations;
}

// The game's own folder (settings, saves, campaign progress) lives in memory
// while it runs and is kept in the private file system between visits:
// restored before the game starts, and written back every few seconds.
async function userStore() {
  const root = await navigator.storage.getDirectory();
  return root.getDirectoryHandle(USER_STORE, { create: true });
}

async function restoreUserFolder(FS) {
  const known = new Map();
  FS.mkdirTree(USER_DIR);
  const walk = async (handle, path) => {
    for await (const [name, entry] of handle.entries()) {
      const inside = `${path}/${name}`;
      if (entry.kind === "directory") {
        FS.mkdirTree(inside);
        await walk(entry, inside);
      } else {
        const file = await entry.getFile();
        FS.writeFile(inside, new Uint8Array(await file.arrayBuffer()));
        known.set(inside, fileStamp(FS, inside));
      }
    }
  };
  await walk(await userStore(), USER_DIR);
  note(`page: ${known.size} files of the game's own folder restored`);
  return known;
}

// The computer player that plays the Hard seats. The room gives its two
// files, and they go in the game's own Brains folder before the game starts,
// fresh each time so a newer room's version replaces an older one. Without
// them the game's built-in computer player plays Hard, as it did.
const HARD_BRAIN_DIR = `${USER_DIR}/Documents/Open Annihilation/Brains/warlord`;
async function installHardBrain(FS) {
  try {
    const files = [];
    for (const name of ["oabrain.yaml", "brain.lua"]) {
      const reply = await fetch(`brain/${name}`, { cache: "no-store" });
      if (!reply.ok) throw new Error(`${name}: ${reply.status}`);
      files.push([name, new Uint8Array(await reply.arrayBuffer())]);
    }
    FS.mkdirTree(HARD_BRAIN_DIR);
    for (const [name, bytes] of files)
      FS.writeFile(`${HARD_BRAIN_DIR}/${name}`, bytes);
    note("page: the Hard computer player (Warlord) is in place");
  } catch (error) {
    note(`page: no Hard computer player from the room (${error.message})`);
  }
}

function fileStamp(FS, path) {
  const stat = FS.stat(path);
  return `${stat.size}:${+stat.mtime}`;
}

// The game's own log of this run, for a player or a check reading the console.
window.oaGameLog = () => {
  const FS = window.Module.FS;
  const folder = `${USER_DIR}/.local/share/open-annihilation/logs`;
  const names = FS.readdir(folder).filter((name) => name.endsWith(".log"));
  return names.length
    ? FS.readFile(`${folder}/${names.sort().at(-1)}`, { encoding: "utf8" })
    : "";
};

function keepUserFolder(FS, known) {
  let busy = false;
  const save = async () => {
    if (busy || window.oaState !== "running") return;
    busy = true;
    try {
      const seen = new Map();
      const walk = (path) => {
        for (const name of FS.readdir(path)) {
          if (name === "." || name === "..") continue;
          const inside = `${path}/${name}`;
          if (FS.isDir(FS.stat(inside).mode)) walk(inside);
          else if (!NOT_KEPT.test(inside))
            seen.set(inside, fileStamp(FS, inside));
        }
      };
      walk(USER_DIR);
      const root = await userStore();
      const folderOf = async (path, create) => {
        const parts = path.slice(USER_DIR.length + 1).split("/");
        let folder = root;
        for (const part of parts.slice(0, -1))
          folder = await folder.getDirectoryHandle(part, { create });
        return [folder, parts.at(-1)];
      };
      for (const [path, stamp] of seen) {
        if (known.get(path) === stamp) continue;
        const bytes = FS.readFile(path);
        const [folder, leaf] = await folderOf(path, true);
        const writable = await (
          await folder.getFileHandle(leaf, { create: true })
        ).createWritable();
        await writable.write(bytes);
        await writable.close();
        known.set(path, stamp);
      }
      for (const path of [...known.keys()]) {
        if (seen.has(path)) continue;
        try {
          const [folder, leaf] = await folderOf(path, false);
          await folder.removeEntry(leaf);
        } catch {}
        known.delete(path);
      }
    } catch (error) {
      note(`page: the game's own folder was not kept: ${error}`);
    } finally {
      busy = false;
    }
  };
  setInterval(save, 5000);
  window.oaSaveUserFolder = save;
}

// The pages' network. A page has no sockets of the kind the game's network
// play uses, so the game built for the browser (web_sockets.cpp) calls
// these in their place, and they carry its datagrams and connections
// through this page's server (page_network.py) to the other pages playing.
// Answers below zero are web_sockets.cpp's: again, in use, refused, reset,
// bad socket, in progress, not connected.
const NET = {
  AGAIN: -1,
  IN_USE: -2,
  REFUSED: -3,
  RESET: -4,
  BAD: -5,
  IN_PROGRESS: -6,
  NOT_CONNECTED: -7,
};
function openNetwork() {
  return new Promise((resolve) => {
    const scheme = location.protocol === "https:" ? "wss:" : "ws:";
    let link;
    try {
      link = new WebSocket(`${scheme}//${location.host}/net`);
    } catch {
      resolve(null);
      return;
    }
    link.binaryType = "arraybuffer";
    // ?nettrace keeps a line per message in window.oaNetTrace, for checks.
    const tracing = params.has("nettrace");
    if (tracing) window.oaNetTrace = [];
    const trace = (way, bytes) => {
      if (!tracing || window.oaNetTrace.length > 4000) return;
      const head = [...bytes.subarray(0, 14)].map((b) =>
        b.toString(16).padStart(2, "0"),
      );
      window.oaNetTrace.push(
        `${(performance.now() / 1000).toFixed(1)} ${way} op=${bytes[0]} len=${bytes.length} ${head.join("")}`,
      );
    };
    const sockets = new Map();
    const links = new Map(); // a connection's number on the relay -> its socket
    const ports = { 0: new Set(), 1: new Set() }; // bound, by datagram or stream
    let nextFd = 1000;
    let nextLink = 1;
    let nextPort = 49152;
    // A message: its operation, then byte arrays and the numbers u16 and
    // u32 make, big-endian.
    const u16 = (value) => ({ value, size: 2 });
    const u32 = (value) => ({ value, size: 4 });
    const pack = (op, ...parts) => {
      const size = parts.reduce(
        (sum, part) => sum + (part.size ?? part.length),
        1,
      );
      const out = new Uint8Array(size);
      const view = new DataView(out.buffer);
      out[0] = op;
      let at = 1;
      for (const part of parts) {
        if (part.size === 2) view.setUint16(at, part.value);
        else if (part.size === 4) view.setUint32(at, part.value);
        else out.set(part, at);
        at += part.size ?? part.length;
      }
      trace("out", out);
      link.send(out);
    };
    const freePort = (kind) => {
      for (let tries = 0; tries < 16000; tries++) {
        const port = nextPort;
        nextPort = nextPort >= 65000 ? 49152 : nextPort + 1;
        if (!ports[kind].has(port)) return port;
      }
      return 0;
    };
    const claim = (socket, port) => {
      const kind = socket.stream ? 1 : 0;
      if (!port) port = freePort(kind);
      if (!port || ports[kind].has(port)) return false;
      ports[kind].add(port);
      socket.port = port;
      if (!socket.stream) pack(1, u16(port));
      return true;
    };
    const net = {
      ip: null,
      // Tells the relay this page has a battle room open under name.
      hosting(name) {
        if (link.readyState === WebSocket.OPEN)
          pack(10, new TextEncoder().encode(name));
      },
      open(stream) {
        if (link.readyState !== WebSocket.OPEN) return NET.BAD;
        const fd = nextFd++;
        sockets.set(fd, {
          stream: !!stream,
          port: 0,
          state: "new", // new, listening, connecting, connected, refused, closed
          queue: [], // bytes received, or datagrams
          waiting: [], // accepted sockets not yet taken
          link: 0,
          peer: null,
          ended: false, // the other end closed
        });
        return fd;
      },
      bind(fd, ip, port) {
        const socket = sockets.get(fd);
        if (!socket) return NET.BAD;
        return claim(socket, port) ? 0 : NET.IN_USE;
      },
      listen(fd) {
        const socket = sockets.get(fd);
        if (!socket || !socket.stream) return NET.BAD;
        if (!socket.port && !claim(socket, 0)) return NET.IN_USE;
        socket.state = "listening";
        pack(3, u16(socket.port));
        return 0;
      },
      accept(fd) {
        const socket = sockets.get(fd);
        if (!socket) return NET.BAD;
        return socket.waiting.length ? socket.waiting.shift() : NET.AGAIN;
      },
      connect(fd, ip, port) {
        const socket = sockets.get(fd);
        if (!socket || !socket.stream) return NET.BAD;
        if (socket.state === "connected") return 0;
        if (socket.state === "connecting") return NET.IN_PROGRESS;
        if (socket.state === "refused") return NET.REFUSED;
        if (!socket.port && !claim(socket, 0)) return NET.IN_USE;
        socket.state = "connecting";
        socket.link = nextLink++;
        socket.peer = { ip, port };
        links.set(socket.link, socket);
        pack(4, u32(socket.link), ip, u16(port), u16(socket.port));
        return NET.IN_PROGRESS;
      },
      send(fd, data) {
        const socket = sockets.get(fd);
        if (!socket) return NET.BAD;
        if (socket.state === "connecting") return NET.AGAIN;
        if (socket.state !== "connected") return NET.NOT_CONNECTED;
        if (socket.ended) return NET.RESET;
        pack(5, u32(socket.link), data);
        return data.length;
      },
      recv(fd, most) {
        const socket = sockets.get(fd);
        if (!socket) return NET.BAD;
        if (!socket.queue.length) {
          if (socket.ended) return 0;
          return socket.state === "connected" ? NET.AGAIN : NET.NOT_CONNECTED;
        }
        const first = socket.queue[0];
        if (first.length <= most) {
          socket.queue.shift();
          return first;
        }
        socket.queue[0] = first.subarray(most);
        return first.subarray(0, most);
      },
      sendto(fd, data, ip, port) {
        const socket = sockets.get(fd);
        if (!socket || socket.stream) return NET.BAD;
        if (!socket.port && !claim(socket, 0)) return NET.IN_USE;
        pack(2, ip, u16(port), u16(socket.port), data);
        return data.length;
      },
      recvfrom(fd, most) {
        const socket = sockets.get(fd);
        if (!socket || socket.stream) return NET.BAD;
        const got = socket.queue.shift();
        if (!got) return NET.AGAIN;
        // What does not fit is lost, as a datagram's is.
        return { ...got, data: got.data.subarray(0, most) };
      },
      // 1 readable, 2 writable, 4 failed, 8 not a socket.
      state(fd) {
        const socket = sockets.get(fd);
        if (!socket) return 8;
        if (!socket.stream) return (socket.queue.length ? 1 : 0) | 2;
        if (socket.state === "listening") return socket.waiting.length ? 1 : 0;
        if (socket.state === "refused") return 2 | 4;
        if (socket.state !== "connected") return 0;
        return (socket.queue.length || socket.ended ? 1 : 0) | 2;
      },
      error(fd) {
        const socket = sockets.get(fd);
        if (!socket) return NET.BAD;
        return socket.state === "refused" ? NET.REFUSED : 0;
      },
      name(fd, peer) {
        const socket = sockets.get(fd);
        if (!socket) return NET.BAD;
        if (peer) return socket.peer ?? NET.NOT_CONNECTED;
        return { ip: net.ip, port: socket.port };
      },
      close(fd) {
        const socket = sockets.get(fd);
        if (!socket) return NET.BAD;
        sockets.delete(fd);
        for (const waiting of socket.waiting) net.close(waiting);
        if (socket.link) {
          links.delete(socket.link);
          if (link.readyState === WebSocket.OPEN) pack(6, u32(socket.link));
        }
        // An accepted socket shares its listener's port, which stays bound.
        if (socket.port && !socket.accepted) {
          ports[socket.stream ? 1 : 0].delete(socket.port);
          const open = link.readyState === WebSocket.OPEN;
          if (open && (socket.state === "listening" || !socket.stream))
            pack(9, [socket.stream ? 3 : 1], u16(socket.port));
        }
        return 0;
      },
    };
    link.onmessage = (event) => {
      const data = new Uint8Array(event.data);
      trace("in", data);
      const view = new DataView(event.data);
      const op = data[0];
      if (op === 0) {
        net.ip = data.slice(1, 5);
        note(`page: on the pages' network as ${net.ip.join(".")}`);
        resolve(net);
      } else if (op === 2) {
        const port = view.getUint16(7);
        for (const socket of sockets.values())
          if (
            !socket.stream &&
            socket.port === port &&
            socket.queue.length < 512
          )
            socket.queue.push({
              ip: data.slice(1, 5),
              port: view.getUint16(5),
              data: data.slice(9),
            });
      } else if (op === 4 || op === 7) {
        const socket = links.get(view.getUint32(1));
        if (socket) socket.state = op === 4 ? "connected" : "refused";
        if (socket && op === 7) links.delete(socket.link);
      } else if (op === 8) {
        const port = view.getUint16(5);
        const listener = [...sockets.values()].find(
          (socket) => socket.state === "listening" && socket.port === port,
        );
        const number = view.getUint32(1);
        if (!listener) {
          pack(6, u32(number));
          return;
        }
        const fd = nextFd++;
        const accepted = {
          stream: true,
          port,
          accepted: true,
          state: "connected",
          queue: [],
          waiting: [],
          link: number,
          peer: { ip: data.slice(7, 11), port: view.getUint16(11) },
          ended: false,
        };
        sockets.set(fd, accepted);
        links.set(number, accepted);
        listener.waiting.push(fd);
      } else if (op === 5) {
        const socket = links.get(view.getUint32(1));
        if (socket) socket.queue.push(data.slice(5));
      } else if (op === 6) {
        const socket = links.get(view.getUint32(1));
        if (socket) socket.ended = true;
      }
    };
    link.onclose = () => {
      for (const socket of sockets.values())
        if (socket.stream) socket.ended = true;
      resolve(null);
    };
    link.onerror = () => resolve(null);
  });
}

// Whether the server has other players: "solo" on this computer alone, or
// "player" on a server people sign in to (serve.py), where the page also
// offers to host a multiplayer game or to join one that is open.
let seat = "solo";
let hosts = []; // the battle rooms open now: each one's address and name
async function findSeat() {
  try {
    const answer = await (
      await fetch("seat.json", { cache: "no-store" })
    ).json();
    if (answer.seat === "player") seat = "player";
  } catch {}
  if (seat === "solo") return;
  let kept = "";
  try {
    kept = localStorage.getItem("oa-player-name") || "";
  } catch {}
  $("name").value = kept || "Player";
  for (const id of ["seat", "host", "join", "seattext"]) $(id).hidden = false;
  $("play").textContent = "Play alone";
  watchHosts();
}

// Keeps the Join button to what is true now: someone has a battle room open.
async function watchHosts() {
  while (window.oaState !== "loading" && window.oaState !== "running") {
    try {
      hosts = (await (await fetch("hosts.json", { cache: "no-store" })).json())
        .hosts;
    } catch {
      hosts = [];
    }
    const open = hosts[0];
    $("join").disabled = !open || $("play").disabled;
    $("join").textContent = open ? `Join ${open.name}'s game` : "Join a game";
    $("seattext").textContent = open
      ? `${open.name} has a battle room open.`
      : "Nobody is hosting yet. Host a game, or wait for a friend to.";
    await new Promise((resolve) => setTimeout(resolve, 2000));
  }
}

// The name the battle room shows: at most 16 characters, as the game allows.
function playerName() {
  const typed = $("name").value.replace(/\s+/g, " ").trim().slice(0, 16);
  const name = typed || "Player";
  try {
    localStorage.setItem("oa-player-name", name);
  } catch {}
  return name;
}

// How this page starts the game: "menu" for its main menu, "host" to open a
// battle room, or the address of one to join.
let multiplayer = "menu";

async function play() {
  for (const id of ["play", "host", "join"]) $(id).disabled = true;
  if ($("fullscreen").checked && !params.has("autoplay")) {
    enterFullScreen();
    keepFullScreen();
    holdFullScreenAtStart();
  }
  window.oaState = "loading";
  mark("play");
  const busyText = startBusyIndicator();
  resumeSoundOnPress();
  let program;
  try {
    program = await fetchProgram();
  } catch (error) {
    show(`The game could not be loaded: ${error}`);
    return;
  }
  mark("program-fetched");
  show("Starting the game…", null);
  const extra = (params.get("args") || "").split(" ").filter(Boolean);
  window.Module = {
    canvas: $("canvas"),
    wasmBinary: program,
    print: (line) => note(line),
    printErr: (line) => note(line),
    onAbort: (reason) => {
      window.oaState = "aborted";
      note(`page: the game stopped: ${reason}`);
      gameStarting = false;
      $("start").hidden = false;
      panel(null);
      show(`The game stopped (${reason}). Reload the page to play again.`);
    },
    onExit: (code) => {
      window.oaState = "exited";
      note(`page: the game exited with ${code}`);
      gameStarting = false;
      if (document.fullscreenElement) document.exitFullscreen();
      $("start").hidden = false;
      panel(null);
      show(`The game ended. Reload the page to play again.`);
    },
    onRuntimeInitialized: async () => {
      mark("runtime-ready");
      const FS = window.Module.FS;
      show("Opening your game files…", null);
      const files = await keptFiles();
      const reader = await startArchiveReader(files.map(([name]) => name));
      FS.mkdirTree(`${GAME_DIR}/music`);
      files.forEach(([name, file], index) =>
        keepInPlace(FS, name, file.size, (...read) => reader(index, ...read)),
      );
      const userFiles = await restoreUserFolder(FS);
      await installHardBrain(FS);
      keepUserFolder(FS, userFiles);
      // Before the game looks for its network: none (a server without the
      // relay, or one that is full) leaves single player as it was.
      globalThis.oaNet = await openNetwork();
      if (!globalThis.oaNet)
        note("page: no pages' network; single player only");
      const args = ["--game-dir", GAME_DIR];
      // Hosting and joining go straight to the game's battle room, over
      // the pages' network; the relay is told who hosts so the others'
      // pages can offer to join.
      if (multiplayer !== "menu" && globalThis.oaNet) {
        const name = playerName();
        if (multiplayer === "host") {
          args.push("--host", "--game-name", "TA-COOP");
          globalThis.oaNet.hosting(name);
        } else args.push("--join", multiplayer);
        args.push("--player-name", name);
      }
      args.push("--skip-intro", ...extra);
      note(`page: open-annihilation ${args.join(" ")}`);
      $("start").hidden = true;
      window.oaState = "running";
      busyText("Working… a mission can take a minute");
      $("canvas").focus();
      mark("main");
      window.Module.callMain(args);
    },
  };
  const script = document.createElement("script");
  script.src = "open-annihilation.js";
  document.body.appendChild(script);
}

$("folder").addEventListener("change", (event) =>
  keepPicked(event.target.files),
);
$("files").addEventListener("change", (event) =>
  keepPicked(event.target.files),
);
$("play").addEventListener("click", play);
$("host").addEventListener("click", () => {
  multiplayer = "host";
  play();
});
$("join").addEventListener("click", () => {
  if (!hosts[0]) return;
  multiplayer = hosts[0].address;
  play();
});
$("forget").addEventListener("click", chooseAnother);
$("back").addEventListener("click", refresh);
// The parts left out before are downloaded after all.
$("rest").addEventListener("click", async () => {
  rememberParts({ campaign: true, music: true });
  $("restrow").hidden = true;
  await keepOffered();
  await refresh();
});

(async () => {
  const problem = unsupported();
  if (problem) {
    window.oaState = "unsupported";
    // The browser line only when it is the browser that cannot.
    panel(typeof WebAssembly.Suspending === "function" ? null : "unsupported");
    show(problem);
    return;
  }
  if (!document.createElement("canvas").getContext("webgl2"))
    note("page: no WebGL 2 here; the game draws with SDL's software renderer");
  await findSeat();
  await keepOffered();
  const kept = await refresh();
  window.oaState = "ready";
  if (kept && params.has("autoplay")) play();
})();

// Fills the window on both sides of the menu's picture (`box`, on the page)
// with the plate, mirrored outwards from the picture's edges.
function paintSides(plate, box) {
  const sides = $("sides");
  const dense = devicePixelRatio || 1;
  const width = Math.round(box.left * dense);
  sides.hidden = width < 32;
  if (sides.hidden) return;
  sides.width = Math.round(innerWidth * dense);
  sides.height = Math.round(innerHeight * dense);
  const top = Math.round(box.top * dense);
  const height = Math.round(box.height * dense);
  const pen = sides.getContext("2d");
  const right = Math.round(box.right * dense);
  for (const [edge, outward] of [
    [width, -1],
    [right, 1],
  ]) {
    pen.save();
    // x now counts from the picture's edge outwards.
    pen.setTransform(outward, 0, 0, 1, edge, top);
    pen.beginPath();
    pen.rect(0, 0, width, height);
    pen.clip();
    for (let row = 0; row * plate.height < height; row++)
      for (let column = 0; column * plate.width < width; column++) {
        const flipX = column % 2 ? -1 : 1;
        const flipY = row % 2 ? -1 : 1;
        pen.save();
        pen.translate(
          (column + (flipX < 0 ? 1 : 0)) * plate.width,
          (row + (flipY < 0 ? 1 : 0)) * plate.height,
        );
        pen.scale(flipX, flipY);
        pen.drawImage(plate, 0, 0);
        pen.restore();
      }
    const dark = pen.createLinearGradient(0, 0, width, 0);
    dark.addColorStop(0, "rgba(0,0,0,0.05)");
    dark.addColorStop(1, "rgba(0,0,0,0.5)");
    pen.fillStyle = dark;
    pen.fillRect(0, 0, width, height);
    const shadow = pen.createLinearGradient(13, 0, 27, 0);
    shadow.addColorStop(0, "rgba(0,0,0,0.65)");
    shadow.addColorStop(1, "rgba(0,0,0,0)");
    pen.fillStyle = shadow;
    pen.fillRect(13, 0, 14, height);
    for (const [from, to, colour] of [
      [0, 2, "#060708"],
      [2, 4, "#707375"],
      [4, 11, "#3a3c3e"],
      [11, 13, "#18191a"],
    ]) {
      pen.fillStyle = colour;
      pen.fillRect(from, 0, to - from, height);
    }
    pen.restore();
  }
}

// The start page in the game's own menu art, where the host's server offers
// it (look/…, drawn from the host's game folder by game_look.py): the game's
// main menu with a button in each of its four slots, the player's name in a
// slot copied from them, and every word in the game's lettering. The page's
// real controls lie unseen over what is drawn (index.html, "game-look"), so
// this only draws what they say. A server without the art leaves the page
// plain.
(async function gameLook() {
  let places, art;
  try {
    const answer = await fetch("look/look.json", { cache: "no-store" });
    if (!answer.ok) return;
    places = await answer.json();
    const picture = (name) =>
      new Promise((resolve, reject) => {
        const image = new Image();
        image.onload = () => resolve(image);
        image.onerror = reject;
        image.src = `look/${name}`;
      });
    // With larger pictures of the art (look.json's scale), each button face
    // is a picture of its own and the slot is cut from the menu's.
    const fine = places.scale > 1;
    const [menu, big, small, ...rest] = await Promise.all(
      [
        "menu.png",
        "big.png",
        "small.png",
        ...(fine
          ? ["button0.png", "button1.png", "button2.png"]
          : ["slot.png", "buttons.png"]),
      ].map(picture),
    );
    art = fine
      ? { menu, big, small, faces: rest }
      : { menu, big, small, slot: rest[0], buttons: rest[1] };
  } catch {
    return;
  }
  // The pictures are `scale` times the menu's 640 by 480, and so is the
  // canvas; everything below is placed in the menu's own pixels.
  const scale = places.scale > 1 ? places.scale : 1;
  const look = $("look");
  look.width = places.width * scale;
  look.height = places.height * scale;
  const pen = look.getContext("2d");
  pen.scale(scale, scale);
  // Finer pictures are smoothed to the window's size; the game's own
  // pixels are kept as they are.
  pen.imageSmoothingEnabled = scale > 1;
  pen.imageSmoothingQuality = "high";
  if (scale > 1) look.style.imageRendering = "auto";
  document.body.classList.add("game-look");
  // The window beside the menu's picture is filled with armour plates, a
  // steel edge against the picture, as the game fills it beside its menus.
  if (places.plate) {
    const plate = new Image();
    plate.onload = () => {
      const paint = () => paintSides(plate, look.getBoundingClientRect());
      addEventListener("resize", paint);
      paint();
    };
    plate.src = "look/plate.png";
  }
  // Draws a part of a picture, given and placed in the menu's own pixels.
  const stamp = (image, left, top, width, height, x, y) =>
    pen.drawImage(
      image,
      left * scale,
      top * scale,
      width * scale,
      height * scale,
      x,
      y,
      width,
      height,
    );
  const [slotLeft, slotTop, slotRight, slotBottom] = places.slot || [
    0, 0, 0, 0,
  ];
  const slotWidth = art.slot ? art.slot.width : slotRight - slotLeft;

  // The game's fonts have Latin-1 alone; what they lack becomes plain.
  const plain = (text) =>
    text.replace(/…/g, "...").replace(/[‘’]/g, "'").replace(/[“”]/g, '"');
  const glyph = (font, character) => {
    const glyphs = places.fonts[font].glyphs;
    return glyphs[character.charCodeAt(0)] || glyphs[63] || [0, 0, 0, 0, 0];
  };
  const widthOf = (font, text, gap = 1) => {
    let width = 0;
    for (const character of text) width += glyph(font, character)[1] + gap;
    return text ? width - gap : 0;
  };
  // Writes a text with the top of its capitals at y; returns where it ends.
  const write = (font, x, y, text, gap = 1) => {
    const baseline = places.fonts[font].baseline;
    for (const character of text) {
      const [left, width, height, originX, originY] = glyph(font, character);
      if (width && character !== " ")
        stamp(
          art[font],
          left,
          0,
          width,
          height,
          x - originX,
          y + baseline - originY,
        );
      x += width + gap;
    }
    return x;
  };
  const [buttonWidth, buttonHeight] = places.button;
  let held = null; // the control held down, by its id

  // One button: its face raised, pressed or greyed, and its caption.
  const button = (slot, id, caption, greyed) => {
    const [x, y] = places.slots[slot];
    const face = greyed ? 2 : held === id ? 1 : 0;
    if (art.faces)
      pen.drawImage(art.faces[face], x, y, buttonWidth, buttonHeight);
    else
      stamp(
        art.buttons,
        0,
        face * buttonHeight,
        buttonWidth,
        buttonHeight,
        x,
        y,
      );
    const gap = widthOf("big", caption, 1) <= buttonWidth - 10 ? 1 : 0;
    const down = face === 1 ? 1 : 0;
    // A greyed button's caption is dimmed with it.
    pen.globalAlpha = greyed ? 0.4 : 1;
    write(
      "big",
      x + Math.floor((buttonWidth - widthOf("big", caption, gap)) / 2) + down,
      y + Math.floor((buttonHeight - places.fonts.big.height) / 2) + down,
      caption,
      gap,
    );
    pen.globalAlpha = 1;
  };

  const draw = () => {
    pen.drawImage(art.menu, 0, 0, places.width, places.height);
    const shown = (id) => !$(id).hidden;
    if (shown("ready")) {
      button(
        0,
        "play",
        plain($("play").textContent).toUpperCase(),
        $("play").disabled,
      );
      if (shown("host")) button(1, "host", "HOST GAME", $("host").disabled);
      if (shown("join")) button(2, "join", "JOIN GAME", $("join").disabled);
      button(
        3,
        "fullscreenrow",
        $("fullscreen").checked ? "FULL SCREEN" : "WINDOWED",
        false,
      );
      if (shown("seat")) {
        const [x, y] = places.name;
        if (art.slot) pen.drawImage(art.slot, x, y);
        else
          stamp(
            art.menu,
            slotLeft,
            slotTop,
            slotRight - slotLeft,
            slotBottom - slotTop,
            x,
            y,
          );
        const label = "Your Name";
        write(
          "small",
          x + Math.floor((slotWidth - widthOf("small", label, 2)) / 2),
          y - 13,
          label,
          2,
        );
        // The name as typed, with a mark after it while it has the keys.
        const typing =
          document.activeElement === $("name") &&
          Math.floor(performance.now() / 500) % 2 === 0;
        const name = plain($("name").value) + (typing ? "_" : "");
        write(
          "big",
          x +
            Math.floor(
              (slotWidth - widthOf("big", plain($("name").value))) / 2,
            ),
          y + 12,
          name,
        );
        const said = plain($("seattext").textContent);
        write(
          "small",
          Math.floor((places.width - widthOf("small", said)) / 2),
          457,
          said,
        );
      }
      const intro = "Watch 8K Intro";
      write("small", 8, 6, intro);
      const other = "Use a different game folder";
      write("small", places.width - 8 - widthOf("small", other), 6, other);
      if (shown("restrow")) {
        const rest = plain($("rest").textContent);
        write("small", places.width - 8 - widthOf("small", rest), 22, rest);
      }
    }
    if (shown("parts")) {
      // What will be played: an answer in each of the top slots, what it
      // downloads under it, and the music beside them.
      const sized = (slot, id, caption) => {
        button(slot, id, caption, false);
        const [x, y] = places.slots[slot];
        const size = $(id).dataset.size || "";
        write(
          "small",
          x + Math.floor((buttonWidth - widthOf("small", size)) / 2),
          y - 13,
          size,
        );
      };
      sized(0, "partsbattles", "SKIRMISH");
      if (shown("partsall")) sized(1, "partsall", "CAMPAIGN");
      if (shown("partsmusicrow"))
        button(
          3,
          "partsmusicrow",
          $("partsmusic").checked ? "MUSIC ON" : "MUSIC OFF",
          false,
        );
    }
    const state = plain(status.textContent);
    write("small", places.width - 8 - widthOf("small", state), 469, state);
  };

  for (const id of [
    "play",
    "host",
    "join",
    "fullscreenrow",
    "partsbattles",
    "partsall",
    "partsmusicrow",
  ]) {
    $(id).addEventListener("pointerdown", () => {
      held = id;
      draw();
    });
  }
  addEventListener("pointerup", () => {
    held = null;
  });
  // Redrawn a few times a second while the page is in front of the game:
  // what it shows changes from several places, and the name's mark blinks.
  setInterval(() => {
    if (!$("start").hidden) draw();
  }, 100);
  draw();
})();

// Skippable 8K intro modal (Kbot Studios YouTube embed, credentialless for COEP).
(() => {
  const modal = $("intro-modal");
  const frame = $("intro-frame");
  const openBtn = $("watchintro");
  const closeBtn = $("intro-close");
  if (!modal || !frame || !openBtn || !closeBtn) return;
  const EMBED_URL =
    "https://www.youtube.com/embed/OU-cZIZYOfM?autoplay=1&rel=0";
  const open = () => {
    frame.src = EMBED_URL;
    modal.hidden = false;
    closeBtn.focus();
  };
  const close = () => {
    if (modal.hidden) return;
    modal.hidden = true;
    frame.src = "";
  };
  openBtn.addEventListener("click", open);
  closeBtn.addEventListener("click", close);
  modal.addEventListener("click", (event) => {
    if (event.target === modal) close();
  });
  addEventListener("keydown", (event) => {
    if (event.key === "Escape" && !modal.hidden) {
      event.preventDefault();
      close();
    }
  });
})();
