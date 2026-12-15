// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
importScripts("/reader.js");
async function get(path) {
  const response = await fetch(path);
  if (!response.ok)
    throw Error(
      response.status === 409
        ? "Archives changed. Ask the host to restart."
        : "Transfer failed. Sign in again or retry.",
    );
  return response;
}
async function sha(bytes) {
  const hash = await crypto.subtle.digest("SHA-256", bytes);
  return Array.from(new Uint8Array(hash), (x) =>
    x.toString(16).padStart(2, "0"),
  ).join("");
}
// The local files of the last check, open for the reader, in the manifest's
// order, and the reader mounted on them.
let handles = [],
  reader = null,
  wasm = null;
function close() {
  for (const handle of handles) handle.close();
  handles = [];
  reader = null;
}
async function sync({ version, clear }) {
  if (!navigator.storage?.getDirectory)
    throw Error(
      "Local storage requires HTTPS or localhost and a current desktop browser.",
    );
  close();
  const root = await navigator.storage.getDirectory();
  if (clear) {
    try {
      await root.removeEntry("ta-cache", { recursive: true });
    } catch (e) {
      if (e.name !== "NotFoundError") throw e;
    }
    return { cleared: true };
  }
  const manifest = await (await get("/manifest")).json();
  if (version !== manifest.version)
    throw Error("The server updated. Reload this page.");
  const dir = await root.getDirectoryHandle("ta-cache", { create: true });
  let downloaded = 0,
    progress = 0;
  for (const file of manifest.files) {
    const key = await sha(new TextEncoder().encode(file.name));
    const ref = await dir.getFileHandle(key, { create: true });
    const handle = await ref.createSyncAccessHandle();
    handles.push(handle);
    for (const [i, digest] of file.hashes.entries()) {
      const at = i * manifest.chunk,
        len = Math.min(manifest.chunk, file.size - at);
      const cached = new Uint8Array(len);
      if (
        handle.read(cached, { at }) !== len ||
        (await sha(cached)) !== digest
      ) {
        const bytes = new Uint8Array(
          await (await get("/chunk/" + digest)).arrayBuffer(),
        );
        if (bytes.length !== len || (await sha(bytes)) !== digest)
          throw Error("Integrity check failed for " + file.name);
        if (handle.write(bytes, { at }) !== len)
          throw Error("Insufficient space for " + file.name);
        downloaded += len;
      }
      progress += len;
      postMessage({ progress, name: file.name });
    }
    handle.truncate(file.size);
    handle.flush();
  }
  // Every archive is verified; mount them in the engine's order. The reader
  // takes each byte from the local files, never from the server.
  wasm ??= await WebAssembly.compileStreaming(get("/reader.wasm"));
  reader = TaReader.create(wasm, (file, at, bytes) =>
    handles[file].read(bytes, { at }),
  );
  const mounts = reader.mount(
    manifest.files.map(({ name, size }) => ({ name, size })),
  );
  const rejected = manifest.files.filter(
    (_, i) => mounts.outcomes[i] === "rejected",
  );
  if (rejected.length) throw Error("The engine rejected " + rejected[0].name);
  return {
    count: mounts.records,
    downloaded,
    mounted: mounts.mounted,
    unused: manifest.files
      .filter((_, i) => mounts.outcomes[i] !== "mounted")
      .map((file) => file.name),
    maps: reader
      .list(TaReader.MAPS_FOLDER, TaReader.DESCRIPTION_PATTERN)
      .map((name) => name.slice(0, -4)),
  };
}
function picture(map) {
  if (!reader) throw Error("Prepare this computer first.");
  const p = reader.picture(map);
  postMessage({ picture: { map, ...p } }, [p.rgba.buffer, p.indices.buffer]);
}
onmessage = async ({ data }) => {
  try {
    if (data.map !== undefined) picture(data.map);
    else postMessage({ done: await sync(data) });
  } catch (e) {
    // A stopped module cannot be called again; the next check makes a new one.
    if (e instanceof WebAssembly.RuntimeError) {
      close();
      postMessage({
        error: "The local reader stopped on this data. Check again.",
        map: data.map,
      });
    } else {
      if (data.map === undefined) close();
      postMessage({ error: e.message, map: data.map });
    }
  }
};
