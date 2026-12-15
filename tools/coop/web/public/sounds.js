// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The battle's sounds from the player's own archives: sounds/<name>.wav,
// read in the worker by the engine's wave loader (reader/battlefield.hpp
// sound) and played here through Web Audio. Nothing plays, and no audio
// context is made, before the player's first click or key on the page.
// The volume is the music's (window.TaMusic: its volume and mute) when the
// page has music, otherwise this browser's own setting.
const taSounds = (() => {
  // The engine's point-sound volumes, in hundredths of a decibel: a sound
  // in view and one off it (point_sound_volume_near and _far of
  // src/sim/match-runtime).
  const NEAR = -585,
    FAR = -1585;
  // Most sounds playing at once, and the shortest gap between two starts
  // of one sound, in milliseconds.
  const VOICES = 16,
    REPEAT_MS = 60;
  const KEYS = { volume: "ta-sound-volume", muted: "ta-sound-muted" };
  let context = null,
    unlocked = false,
    playing = 0,
    started = new Map(),
    buffers = new Map(),
    // Sounds asked for before their samples arrived, played on arrival
    // when still fresh.
    waiting = new Map(),
    volume = (() => {
      const v = parseFloat(localStorage.getItem(KEYS.volume));
      return Number.isFinite(v) ? Math.max(0, Math.min(1, v)) : 0.6;
    })(),
    muted = localStorage.getItem(KEYS.muted) === "1",
    // What was played, for the page's checks.
    log = [];
  function unlock() {
    if (unlocked) return;
    unlocked = true;
    const Context = window.AudioContext || window.webkitAudioContext;
    if (!Context) return;
    context = new Context();
    context.resume?.();
  }
  for (const type of ["pointerdown", "keydown"])
    window.addEventListener(type, unlock, { capture: true });
  // The level the page's settings give.
  function level() {
    const music = window.TaMusic;
    if (music && "volume" in music) return music.muted ? 0 : +music.volume || 0;
    return muted ? 0 : volume;
  }
  // An AudioBuffer of a sound's PCM samples: 8-bit unsigned or 16-bit
  // signed little-endian, interleaved channels.
  function bufferOf(sound) {
    const bytes = new Uint8Array(sound.bytes.buffer ?? sound.bytes);
    const width = sound.bits / 8,
      channels = sound.channels;
    const frames = Math.floor(bytes.length / (width * channels));
    if (!frames) return null;
    const buffer = context.createBuffer(channels, frames, sound.rate);
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.length);
    for (let c = 0; c < channels; c++) {
      const out = buffer.getChannelData(c);
      for (let f = 0; f < frames; f++) {
        const at = (f * channels + c) * width;
        out[f] =
          width === 1
            ? (bytes[at] - 128) / 128
            : view.getInt16(at, true) / 32768;
      }
    }
    return buffer;
  }
  function start(name, near) {
    const entry = buffers.get(name);
    if (!entry || !context) return false;
    const now = performance.now();
    if (now - (started.get(name) || -1e9) < REPEAT_MS || playing >= VOICES)
      return false;
    const gain = level() * 10 ** ((near ? NEAR : FAR) / 2000) * 2;
    log.push({ name, gain, time: now });
    if (log.length > 200) log.shift();
    if (gain <= 0) return true;
    started.set(name, now);
    const source = context.createBufferSource();
    const amp = context.createGain();
    source.buffer = entry;
    amp.gain.value = gain;
    source.connect(amp).connect(context.destination);
    playing++;
    source.onended = () => playing--;
    source.start();
    return true;
  }
  return {
    // Plays sounds/<name>.wav, at the near volume or, off the view, the far
    // one. The first play of a sound asks the worker for it.
    play(name, near = true) {
      if (!unlocked || !name) return;
      const key = String(name)
        .toLowerCase()
        .replace(/\.wav$/, "");
      if (buffers.has(key)) {
        start(key, near);
        return;
      }
      if (!waiting.has(key)) {
        waiting.set(key, { near, time: performance.now() });
        unitArt.sound(key);
      }
    },
    // The worker's answer: the samples, or null when there is none.
    receive(name, sound) {
      const key = String(name).toLowerCase();
      const wanted = waiting.get(key);
      waiting.delete(key);
      if (!context) return;
      const buffer = sound ? bufferOf(sound) : null;
      buffers.set(key, buffer);
      if (buffer && wanted && performance.now() - wanted.time < 1500)
        start(key, wanted.near);
    },
    // A new worker: its sounds are asked for again.
    reset() {
      buffers = new Map();
      waiting = new Map();
    },
    // The volume control, when the page has no music to share one with.
    control() {
      if (window.TaMusic) return null;
      const label = document.createElement("label");
      label.className = "soundVolume";
      const range = document.createElement("input");
      range.type = "range";
      range.min = "0";
      range.max = "100";
      range.value = String(Math.round(volume * 100));
      range.setAttribute("aria-label", "Sound volume");
      const mute = document.createElement("input");
      mute.type = "checkbox";
      mute.checked = muted;
      mute.setAttribute("aria-label", "Mute sounds");
      range.oninput = () => {
        volume = range.value / 100;
        localStorage.setItem(KEYS.volume, String(volume));
      };
      mute.onchange = () => {
        muted = mute.checked;
        localStorage.setItem(KEYS.muted, muted ? "1" : "0");
      };
      label.append("Sound ", range, mute, " mute");
      return label;
    },
    status: () => ({
      unlocked,
      state: context?.state || "none",
      level: level(),
      loaded: [...buffers].filter(([, b]) => b).map(([k]) => k),
      played: log.slice(),
    }),
  };
})();
