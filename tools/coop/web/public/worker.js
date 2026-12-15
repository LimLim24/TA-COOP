// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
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
async function sync({ version, clear }) {
  if (!navigator.storage?.getDirectory)
    throw Error(
      "Local storage requires HTTPS or localhost and a current desktop browser.",
    );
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
  let handle,
    count = 0,
    downloaded = 0,
    progress = 0;
  const stub = () => 8;
  const { instance } = await WebAssembly.instantiateStreaming(
    get("/reader.wasm"),
    {
      wasi_snapshot_preview1: { fd_seek: stub, fd_write: stub, fd_close: stub },
      local: {
        read: (pos, ptr, n) =>
          handle.read(
            new Uint8Array(instance.exports.memory.buffer, ptr >>> 0, n >>> 0),
            { at: pos >>> 0 },
          ),
      },
    },
  );
  instance.exports._initialize();
  for (const file of manifest.files) {
    const key = await sha(new TextEncoder().encode(file.name));
    const ref = await dir.getFileHandle(key, { create: true });
    handle = await ref.createSyncAccessHandle();
    try {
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
      const files = instance.exports.inspect(file.size);
      if (files < 0) throw Error("The engine rejected " + file.name);
      count += files;
    } finally {
      handle.close();
    }
  }
  return { count, downloaded };
}
onmessage = ({ data }) =>
  sync(data)
    .then((result) => postMessage(result))
    .catch((e) => postMessage({ error: e.message }));
