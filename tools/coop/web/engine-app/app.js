// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Starts the game built for WebAssembly (open-annihilation.js) over the
// player's own archives. The player picks their Total Annihilation folder,
// or its files, once; the archives and the music are copied into this
// origin's private file system (OPFS) and stay there for the next visit.
// Play reads them into the game's file system under /game, as the folder
// the game is started on (--game-dir /game).
//
// Query parameters, for a player or a test: args adds command-line options,
// separated by spaces (as ?args=--skip-intro); autoplay starts the game as
// soon as archives are kept.
"use strict";

// The files of a game folder the game reads: its archives (HPI and the
// formats that share it) and the music folder's tracks.
const ARCHIVE_PATTERN = /\.(hpi|ufo|ccx|gpf|gp3|gp4|sd7)$/i;
const MUSIC_PATTERN = /^music\/[^/]+\.(mp3|ogg|wav)$/i;
const STORE_NAME = "total-annihilation";
const GAME_DIR = "/game";

const status = document.getElementById("status");
const playButton = document.getElementById("play");
const startPanel = document.getElementById("start");
const params = new URLSearchParams(location.search);

// What the page and the game report, for a player reading the console and
// for check.py, which reads window.oaLog.
window.oaLog = [];
window.oaState = "choosing";
function note(line) {
  window.oaLog.push(line);
  console.log(line);
}
function show(text) {
  status.textContent = text;
  note(`page: ${text}`);
}

// The name a picked file is kept under: its path inside the chosen folder,
// with the folder's own name left out; null for a file the game does not read.
function keptName(file) {
  const parts = (file.webkitRelativePath || file.name).split("/");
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

async function keep(fileList) {
  const picked = [...fileList]
    .map((file) => [keptName(file), file])
    .filter(([name]) => name);
  if (!picked.some(([name]) => ARCHIVE_PATTERN.test(name))) {
    show(
      "No Total Annihilation archives (such as totala1.hpi) were in what you chose.",
    );
    return;
  }
  await navigator.storage.persist?.();
  const root = await storeRoot();
  let done = 0;
  for (const [name, file] of picked) {
    show(`Keeping ${name} (${++done} of ${picked.length})…`);
    let folder = root;
    let leaf = name;
    if (name.startsWith("music/")) {
      folder = await root.getDirectoryHandle("music", { create: true });
      leaf = name.slice("music/".length);
    }
    const handle = await folder.getFileHandle(leaf, { create: true });
    const writable = await handle.createWritable();
    await file.stream().pipeTo(writable);
  }
  await refresh();
}

async function refresh() {
  const files = await keptFiles();
  const archives = files.filter(([name]) => !name.startsWith("music/"));
  if (archives.length === 0) {
    playButton.disabled = true;
    show("Choose your Total Annihilation folder to play.");
    return false;
  }
  const bytes = files.reduce((sum, [, file]) => sum + file.size, 0);
  playButton.disabled = false;
  show(
    `${archives.length} archives and ${files.length - archives.length} music tracks ` +
      `(${Math.round(bytes / 1048576)} MB) are kept in this browser.`,
  );
  return true;
}

// Reads every kept file into the game's file system and starts the game.
async function play() {
  playButton.disabled = true;
  window.oaState = "loading";
  const files = await keptFiles();
  const loaded = [];
  for (const [name, file] of files) {
    show(`Reading ${name}…`);
    loaded.push([name, new Uint8Array(await file.arrayBuffer())]);
  }
  const extra = (params.get("args") || "").split(" ").filter(Boolean);
  const args = ["--game-dir", GAME_DIR, ...extra];
  show(`Starting the game: open-annihilation ${args.join(" ")}`);
  window.Module = {
    canvas: document.getElementById("canvas"),
    print: (line) => note(line),
    printErr: (line) => note(line),
    onAbort: (reason) => {
      window.oaState = "aborted";
      note(`page: the game stopped: ${reason}`);
    },
    onExit: (code) => {
      window.oaState = "exited";
      note(`page: the game exited with ${code}`);
      startPanel.hidden = false;
      show(`The game ended (status ${code}). Reload the page to play again.`);
    },
    onRuntimeInitialized: () => {
      const FS = window.Module.FS;
      FS.mkdirTree(`${GAME_DIR}/music`);
      for (const [name, bytes] of loaded) {
        const slash = name.lastIndexOf("/");
        const folder =
          slash < 0 ? GAME_DIR : `${GAME_DIR}/${name.slice(0, slash)}`;
        // The file system takes the bytes over rather than copying them.
        FS.createDataFile(
          folder,
          name.slice(slash + 1),
          bytes,
          true,
          false,
          true,
        );
      }
      loaded.length = 0;
      startPanel.hidden = true;
      window.oaState = "running";
      document.getElementById("canvas").focus();
      window.Module.callMain(args);
    },
  };
  const script = document.createElement("script");
  script.src = "open-annihilation.js";
  document.body.appendChild(script);
}

document
  .getElementById("folder")
  .addEventListener("change", (event) => keep(event.target.files));
document
  .getElementById("files")
  .addEventListener("change", (event) => keep(event.target.files));
playButton.addEventListener("click", play);

(async () => {
  if (!window.crossOriginIsolated) {
    show(
      "This page must be served with its isolation headers (serve.py) for the game's threads.",
    );
    return;
  }
  if (!navigator.gpu && !document.createElement("canvas").getContext("webgl2"))
    note(
      "page: no WebGL 2 or WebGPU here; the game draws with SDL's software renderer",
    );
  const kept = await refresh();
  window.oaState = "ready";
  if (kept && params.has("autoplay")) play();
})();
