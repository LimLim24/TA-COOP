// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// Reads the main menu's art from the archives an earlier check left in this
// browser, before this visit's check: the manifest names them, and each
// cached file of the manifest's size is mounted as it is, unverified. It
// downloads no archive bytes and changes no file. The page ends this worker
// before the room's own worker opens the same files.
importScripts("/reader.js");
async function key(name) {
  const hash = await crypto.subtle.digest(
    "SHA-256",
    new TextEncoder().encode(name),
  );
  return Array.from(new Uint8Array(hash), (x) =>
    x.toString(16).padStart(2, "0"),
  ).join("");
}
onmessage = async ({ data }) => {
  const headers = data.invite ? { "X-Room-Invite": data.invite } : {};
  const handles = [];
  try {
    const root = await navigator.storage.getDirectory();
    let cache;
    try {
      cache = await root.getDirectoryHandle("ta-cache");
    } catch {
      return postMessage({ art: null, reason: "not prepared" });
    }
    const response = await fetch("/manifest", { headers });
    if (!response.ok) throw Error("The manifest is unavailable.");
    const files = [];
    for (const file of (await response.json()).files) {
      let handle;
      try {
        const ref = await cache.getFileHandle(await key(file.name));
        handle = await ref.createSyncAccessHandle();
      } catch {
        continue;
      }
      if (handle.getSize() !== file.size) {
        handle.close();
        continue;
      }
      handles.push(handle);
      files.push({ name: file.name, size: file.size });
    }
    if (!files.length)
      return postMessage({ art: null, reason: "not prepared" });
    const module = await WebAssembly.compileStreaming(
      fetch("/reader.wasm", { headers }),
    );
    const reader = TaReader.create(module, (file, at, bytes) =>
      handles[file].read(bytes, { at }),
    );
    reader.mount(files);
    const art = reader.menuArt();
    postMessage({ art }, [art.pixels.buffer]);
  } catch (e) {
    postMessage({ art: null, reason: e.message });
  } finally {
    for (const handle of handles) handle.close();
  }
};
