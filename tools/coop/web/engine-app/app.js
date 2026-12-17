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
  for (const id of ["unsupported", "choose", "ready"])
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
  return keep(entries).then((kept) => kept && refresh());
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
  const wanted = offered.files.filter(
    ({ name, size }) => kept.get(name) !== size && keptName(`x/${name}`),
  );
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

async function forget() {
  const root = await navigator.storage.getDirectory();
  await root.removeEntry(STORE_NAME, { recursive: true });
  await refresh();
}

async function refresh() {
  const files = await keptFiles();
  const archives = files.filter(([name]) => !name.startsWith("music/"));
  if (archives.length === 0) {
    panel("choose");
    show("Choose your Total Annihilation folder to play.");
    return false;
  }
  const bytes = files.reduce((sum, [, file]) => sum + file.size, 0);
  panel("ready");
  $("play").disabled = false;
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

async function play() {
  $("play").disabled = true;
  if ($("fullscreen").checked && !params.has("autoplay")) {
    enterFullScreen();
    keepFullScreen();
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
      $("start").hidden = false;
      panel(null);
      show(`The game stopped (${reason}). Reload the page to play again.`);
    },
    onExit: (code) => {
      window.oaState = "exited";
      note(`page: the game exited with ${code}`);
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
      keepUserFolder(FS, userFiles);
      const args = ["--game-dir", GAME_DIR];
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
$("forget").addEventListener("click", forget);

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
  await keepOffered();
  const kept = await refresh();
  window.oaState = "ready";
  if (kept && params.has("autoplay")) play();
})();
