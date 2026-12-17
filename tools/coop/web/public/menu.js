// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The classic main menu. It is drawn with the game's own FrontendX,
// MAINMENU.GUI buttons, caption font and button sounds when this browser's
// archives hold them (reader/menu_art.hpp reads them; nothing is sent to or
// from the server), and with the page's own art when they do not. Its four
// places are MAINMENU.GUI's SINGLE, MULTI, INTRO and EXIT; each page puts
// its entries in them.
//
// Other parts of the page plug in with TaMenu.provide(name, fn):
//   "single" fn(kind)  kind "campaign" or "skirmish": start single player
//                      (single-player rooms only; a two-seat room says where
//                      single player starts, and a single-player room says
//                      multiplayer needs Host online)
//   "audio"  fn()      open the audio options
// An entry whose part is absent says it is not available yet.
const TaMenu = (() => {
  const WIDTH = 640,
    HEIGHT = 480;
  // MAINMENU.GUI's records, and where the page's own art puts them.
  const PLACES = {
    SINGLE: [139, 393, 96, 20],
    MULTI: [139, 430, 96, 20],
    INTRO: [409, 393, 96, 20],
    EXIT: [409, 430, 96, 20],
  };
  // A caption shows no wider than its button less this, as the game's do.
  const CAPTION_MARGIN = 6;
  // [place, action, caption, key, what it does]
  const PAGES = {
    main: [
      "Main menu",
      [
        [
          "SINGLE",
          "single",
          "SINGLE",
          "S",
          "Single player: campaign or skirmish",
        ],
        ["MULTI", "multi", "MULTI", "M", "Multiplayer with your teammate"],
        ["INTRO", "options", "OPTIONS", "O", "Options"],
        ["EXIT", "quit", "QUIT", "Q", "Quit: sign out of the room"],
      ],
    ],
    guest: [
      "Main menu",
      [
        [
          "SINGLE",
          "single",
          "SINGLE",
          "S",
          "Single player: campaign or skirmish",
        ],
        ["MULTI", "join", "JOIN", "J", "Join the host's battle room"],
        ["INTRO", "options", "OPTIONS", "O", "Options"],
        ["EXIT", "quit", "QUIT", "Q", "Quit: sign out of the room"],
      ],
    ],
    single: [
      "Single player",
      [
        ["SINGLE", "campaign", "CAMPAIGN", "C", "Campaign on your own"],
        ["MULTI", "skirmish", "SKIRMISH", "S", "Skirmish against the computer"],
        ["EXIT", "back", "BACK", "B", "Back to the main menu"],
      ],
    ],
    multi: [
      "Multiplayer",
      [
        [
          "SINGLE",
          "campaign-coop",
          "CO-OP",
          "C",
          "Campaign co-op: share one army",
        ],
        [
          "MULTI",
          "allied",
          "ALLIED",
          "A",
          "Allied skirmish: two bases against the computer",
        ],
        [
          "INTRO",
          "deathmatch",
          "DEATHMATCH",
          "D",
          "Deathmatch: one against one",
        ],
        ["EXIT", "back", "BACK", "B", "Back to the main menu"],
      ],
    ],
    graphics: [
      "Graphics",
      [
        ["SINGLE", "classic", "CLASSIC", "C", "Classic graphics"],
        ["MULTI", "remastered", "REMASTERED", "R", "Remastered graphics"],
        ["EXIT", "back", "BACK", "B", "Back to options"],
      ],
    ],
    options: [
      "Options",
      [
        ["INTRO", "graphics", "GRAPHICS", "G", "Graphics"],
        ["SINGLE", "audio", "AUDIO", "A", "Audio: music and sound volume"],
        [
          "MULTI",
          "movie",
          "LOCAL FILM",
          "L",
          "Play a cinematic from this computer",
        ],
        ["EXIT", "back", "BACK", "B", "Back to the main menu"],
      ],
    ],
  };
  // The room's game modes the multiplayer entries choose.
  const MODES = {
    "campaign-coop": "campaign",
    allied: "skirmish",
    deathmatch: "duel",
  };
  const hooks = {};
  const el = (id) => document.getElementById(id);
  let root, screen, backdrop, bands, title, status, note, decorations;
  let page = "main",
    seat = null,
    solo = false,
    opened = false,
    art = null,
    peek = null,
    audio = null;
  const sounds = {};

  // Parses the lines describe_menu_art writes.
  function parse({ text, pixels, sounds: bytes }) {
    const result = { buttons: {}, glyphs: [], problems: [], sounds: bytes };
    const picture = (f) => {
      const [left, top, width, height, offset] = f.map(Number);
      if (!(width > 0 && height > 0)) return null;
      const rgba = pixels.subarray(offset, offset + width * height * 4);
      if (rgba.length !== width * height * 4) return null;
      return { left, top, width, height, rgba };
    };
    for (const line of text.split("\n")) {
      const f = line.split("\t");
      if (f[0] === "problem") result.problems.push(f.slice(1).join(": "));
      else if (f[0] === "background") result.background = picture(f.slice(1));
      else if (f[0] === "button")
        result.buttons[f[1]] = {
          name: f[1],
          rect: f.slice(2, 6).map(Number),
          caption: f.slice(7).join("\t"),
        };
      else if (
        (f[0] === "resting" || f[0] === "pressed") &&
        result.buttons[f[1]]
      )
        result.buttons[f[1]][f[0]] = picture(f.slice(2));
      else if (f[0] === "font") result.lineHeight = Number(f[1]);
      else if (f[0] === "glyph")
        result.glyphs[Number(f[1])] = {
          originX: Number(f[2]),
          originY: Number(f[3]),
          picture: picture(f.slice(4)),
        };
    }
    // The game's art needs its background and every place's button.
    result.usable =
      !!result.background &&
      Object.keys(PLACES).every((name) => result.buttons[name]);
    return result;
  }

  function canvasOf(picture) {
    const canvas = document.createElement("canvas");
    canvas.width = picture.width;
    canvas.height = picture.height;
    canvas
      .getContext("2d")
      .putImageData(
        new ImageData(
          new Uint8ClampedArray(picture.rgba),
          picture.width,
          picture.height,
        ),
        0,
        0,
      );
    return canvas;
  }

  // Draws a caption as the game draws a centred one: in the caption font,
  // half the span the button leaves, one pixel right and down while held.
  function caption(ctx, text, width, height, held) {
    const glyphs = art?.glyphs || [];
    const codes = Array.from(text, (c) => c.charCodeAt(0));
    const fits =
      art?.lineHeight &&
      codes.every((c) => c < 256 && glyphs[c]?.picture) &&
      codes.reduce((sum, c) => sum + glyphs[c].picture.width, 0) <=
        width - CAPTION_MARGIN;
    if (!fits) {
      ctx.font = "bold 10px system-ui, sans-serif";
      ctx.textAlign = "center";
      ctx.textBaseline = "middle";
      ctx.fillStyle = "#f4e7a1";
      ctx.fillText(text, width / 2 + held, height / 2 + held, width - 4);
      return;
    }
    const textWidth = codes.reduce((s, c) => s + glyphs[c].picture.width, 0);
    let pen = Math.trunc((width - 1 - textWidth) / 2) + held + 1;
    const y = Math.trunc((height - 1 - art.lineHeight) / 2) + held;
    for (const c of codes) {
      const glyph = glyphs[c];
      if (c !== 32) {
        glyph.canvas ??= canvasOf(glyph.picture);
        ctx.drawImage(glyph.canvas, pen - glyph.originX, y - glyph.originY);
      }
      pen += glyph.picture.width;
    }
  }

  function paint(button, held) {
    const record = art?.usable && art.buttons[button.dataset.place];
    const canvas = button.firstChild;
    if (!record) return;
    const [, , width, height] = record.rect;
    canvas.width = width;
    canvas.height = height;
    const ctx = canvas.getContext("2d");
    const frame = held ? record.pressed : record.resting;
    // A held button without a second frame shows its caption alone.
    if (frame) {
      frame.canvas ??= canvasOf(frame);
      ctx.drawImage(frame.canvas, 0, 0);
    }
    caption(ctx, button.dataset.caption, width, height, held ? 1 : 0);
  }

  function play(kind) {
    const bytes = art?.usable && art.sounds?.[kind];
    const level = window.TaMusic?.muted
      ? 0
      : (window.TaMusic?.volume ?? TaMenu.volume);
    if (!bytes || !(level > 0)) return;
    try {
      audio ??= new AudioContext();
      sounds[kind] ??= audio.decodeAudioData(bytes.slice().buffer);
      sounds[kind]
        .then((buffer) => {
          const source = audio.createBufferSource(),
            gain = audio.createGain();
          gain.gain.value = level;
          source.buffer = buffer;
          source.connect(gain).connect(audio.destination);
          source.start();
        })
        .catch(() => {});
    } catch {
      // A browser without audio stays silent.
    }
  }

  function build() {
    root = document.createElement("div");
    root.id = "taMenu";
    root.className = "ta-menu";
    root.hidden = true;
    root.setAttribute("role", "dialog");
    root.setAttribute("aria-modal", "true");
    root.setAttribute("aria-label", "Main menu");
    bands = document.createElement("canvas");
    bands.className = "ta-menu-bands";
    bands.setAttribute("aria-hidden", "true");
    screen = document.createElement("div");
    screen.className = "ta-menu-screen";
    backdrop = document.createElement("canvas");
    backdrop.className = "ta-menu-backdrop";
    backdrop.width = WIDTH;
    backdrop.height = HEIGHT;
    backdrop.setAttribute("aria-hidden", "true");
    decorations = document.createElement("div");
    decorations.setAttribute("aria-hidden", "true");
    const head = document.createElement("div");
    head.className = "ta-menu-head";
    title = document.createElement("h2");
    status = document.createElement("p");
    status.setAttribute("role", "status");
    note = document.createElement("small");
    head.append(title, status, note);
    const fallbackTitle = document.createElement("div");
    fallbackTitle.className = "ta-menu-name";
    fallbackTitle.setAttribute("aria-hidden", "true");
    fallbackTitle.innerHTML = "TA<span> / </span>CO-OP";
    screen.append(backdrop, fallbackTitle, decorations, head);
    for (const place of Object.keys(PLACES)) {
      const button = document.createElement("button");
      button.className = "ta-menu-entry";
      button.dataset.place = place;
      button.append(document.createElement("canvas"));
      button.append(document.createElement("span"));
      const release = () => {
        if (button.dataset.held) {
          delete button.dataset.held;
          paint(button, false);
        }
      };
      const hold = () => {
        button.dataset.held = "1";
        paint(button, true);
      };
      button.addEventListener("pointerdown", hold);
      button.addEventListener("pointerup", release);
      button.addEventListener("pointerleave", release);
      button.addEventListener("keydown", (e) => {
        if (e.key === "Enter" || e.key === " ") hold();
      });
      button.addEventListener("keyup", release);
      button.addEventListener("blur", release);
      button.addEventListener("focus", () => {
        status.textContent = button.dataset.help;
      });
      button.addEventListener("click", () => act(button.dataset.action));
      screen.append(button);
    }
    root.append(bands, screen);
    document.body.append(root);
    root.addEventListener("keydown", key);
    window.addEventListener("resize", fit);
    // The header's way back to the menu.
    const reopen = document.createElement("button");
    reopen.id = "menuOpen";
    reopen.textContent = "Menu";
    reopen.hidden = el("room").hidden;
    reopen.onclick = () => open("main");
    el("exit")?.before(reopen);
    // Signing out, or a lost session, leaves the room: the menu goes too.
    new MutationObserver(() => {
      const inRoom = !el("room").hidden;
      reopen.hidden = !inRoom;
      if (!inRoom) {
        close();
        opened = false;
        seat = null;
      }
    }).observe(el("room"), { attributes: true, attributeFilter: ["hidden"] });
    draw();
  }

  // menu.css lays the screen out at the largest 4:3 size the window holds;
  // at twice the game's size or more its pixels are kept square.
  function fit() {
    if (!root || root.hidden) return;
    root.classList.toggle(
      "sharp",
      Math.min(innerWidth / WIDTH, innerHeight / HEIGHT) >= 2,
    );
  }

  function draw() {
    if (!root) return;
    const usable = !!art?.usable;
    root.dataset.art = usable ? "archive" : "fallback";
    root.dataset.sounds = Object.keys((usable && art.sounds) || {}).join(" ");
    const ctx = backdrop.getContext("2d");
    ctx.clearRect(0, 0, WIDTH, HEIGHT);
    decorations.replaceChildren();
    if (usable) {
      art.background.canvas ??= canvasOf(art.background);
      ctx.drawImage(art.background.canvas, 0, 0);
      bands.width = WIDTH;
      bands.height = HEIGHT;
      bands.getContext("2d").drawImage(art.background.canvas, 0, 0);
      // MAINMENU.GUI's other buttons, such as Credits, are drawn as they
      // rest and take no press.
      for (const button of Object.values(art.buttons)) {
        if (PLACES[button.name] || !button.resting) continue;
        const picture = canvasOf(button.resting);
        picture.className = "ta-menu-decoration";
        place(picture, button.rect);
        decorations.append(picture);
      }
    }
    show(page);
  }

  function place(node, [x, y, width, height]) {
    node.style.left = (x / WIDTH) * 100 + "%";
    node.style.top = (y / HEIGHT) * 100 + "%";
    node.style.width = (width / WIDTH) * 100 + "%";
    node.style.height = (height / HEIGHT) * 100 + "%";
  }

  function show(name, focusAction) {
    page = name;
    root.dataset.page = name;
    const [heading, entries] = PAGES[name];
    title.textContent =
      name === "graphics"
        ? "Graphics · " + (atlas.remastered ? "Remastered" : "Classic")
        : heading;
    status.textContent = "";
    note.textContent = art?.usable
      ? ""
      : art
        ? "Your game files hold no usable menu art; showing the room's own."
        : solo
          ? "Choose Single to load your game files."
          : "Choose Multi to set up a match.";
    for (const button of screen.querySelectorAll(".ta-menu-entry")) {
      const entry = entries.find(([where]) => where === button.dataset.place);
      button.hidden = !entry;
      if (!entry) continue;
      const [where, action, text, letter, help] = entry;
      button.dataset.action = action;
      button.dataset.caption = text;
      button.dataset.key = letter;
      button.dataset.help = help;
      button.setAttribute("aria-label", help);
      if (name === "graphics" && action !== "back")
        button.setAttribute(
          "aria-pressed",
          String((action === "remastered") === atlas.remastered),
        );
      else button.removeAttribute("aria-pressed");
      button.lastChild.textContent = text;
      const record = art?.usable ? art.buttons[where] : null;
      place(button, record ? record.rect : PLACES[where]);
      paint(button, false);
    }
    const first =
      screen.querySelector(
        `.ta-menu-entry[data-action="${focusAction}"]:not([hidden])`,
      ) || screen.querySelector(".ta-menu-entry:not([hidden])");
    if (!root.hidden) first?.focus();
  }

  function unavailable(what) {
    status.textContent = what + " is not available in this version yet.";
  }

  function act(action) {
    play(action === "back" ? "back" : "click");
    switch (action) {
      case "multi":
        // A single-player room has one seat.
        if (solo)
          return (status.textContent =
            "Multiplayer needs Host online: choose it in the TA-COOP window.");
        return show(action);
      case "single":
      case "options":
        return show(action);
      case "join":
        return close();
      case "graphics":
        return show(action, atlas.remastered ? "remastered" : "classic");
      case "classic":
      case "remastered":
        atlas.setGraphics(action === "remastered");
        return show("graphics", action);
      case "back":
        if (page === "graphics") return show("options", "graphics");
        return show(seat === "guest" ? "guest" : "main", page);
      case "quit":
        // Single player has no sign-in to leave: the window ends the room.
        if (solo)
          return (status.textContent =
            "Close this tab to leave. End room in the TA-COOP window stops the game.");
        if (confirm("Sign out of the battle room?")) el("exit")?.click();
        return;
      case "campaign":
      case "skirmish":
        if (!solo)
          return (status.textContent =
            "Single player starts from the TA-COOP window: choose Single player there.");
        return hooks.single
          ? (close(), hooks.single(action))
          : unavailable("Single player");
      case "movie":
        return hooks.movie ? hooks.movie() : unavailable("Local film");
      case "audio":
        return hooks.audio ? hooks.audio() : unavailable("Audio options");
      default:
        if (MODES[action]) {
          const mode = el("mode");
          if (mode) {
            mode.value = MODES[action];
            mode.dispatchEvent(new Event("change"));
          }
          close();
          // The room needs this computer's files before a battle.
          if (el("sync") && !el("sync").disabled && el("maps")?.hidden)
            el("sync").click();
        }
    }
  }

  // Arrow keys move to the nearest entry that way, Escape goes back (or,
  // from the first page, to the room), and an entry's letter presses it.
  function key(e) {
    if (e.ctrlKey || e.altKey || e.metaKey) return;
    const entries = Array.from(
      screen.querySelectorAll(".ta-menu-entry:not([hidden])"),
    );
    const current = entries.includes(document.activeElement)
      ? document.activeElement
      : null;
    const way = {
      ArrowUp: [0, -1],
      ArrowDown: [0, 1],
      ArrowLeft: [-1, 0],
      ArrowRight: [1, 0],
    }[e.key];
    if (way) {
      e.preventDefault();
      if (!current) return entries[0]?.focus();
      const centre = (b) => {
        const r = b.getBoundingClientRect();
        return [r.left + r.width / 2, r.top + r.height / 2];
      };
      const [cx, cy] = centre(current);
      let best = null,
        bestScore = Infinity;
      for (const b of entries) {
        if (b === current) continue;
        const [x, y] = centre(b);
        const along = (x - cx) * way[0] + (y - cy) * way[1];
        if (along <= 1) continue;
        const across = Math.abs((x - cx) * way[1] + (y - cy) * way[0]);
        const score = along + across * 2;
        if (score < bestScore) [best, bestScore] = [b, score];
      }
      best?.focus();
    } else if (e.key === "Escape") {
      e.preventDefault();
      if (page === "main" || page === "guest") close();
      else act("back");
    } else if (/^[a-z]$/i.test(e.key) && !e.repeat) {
      const match = entries.find((b) => b.dataset.key === e.key.toUpperCase());
      if (match) {
        e.preventDefault();
        match.focus();
        match.click();
      }
    }
  }

  // Looks for art in this browser's cached archives once a visit, unless
  // the room's own check has already given it.
  function look() {
    if (art || peek || !window.Worker) return;
    try {
      peek = new Worker("/menu_worker.js");
    } catch {
      return;
    }
    peek.onmessage = ({ data }) => {
      stopLooking();
      if (data.art) receive(data.art);
    };
    peek.onerror = stopLooking;
    peek.postMessage({ invite: location.hash.slice(1) });
  }

  function stopLooking() {
    peek?.terminate();
    peek = "done";
  }

  function receive(given) {
    try {
      art = given ? parse(given) : null;
    } catch {
      art = null;
    }
    if (root) draw();
  }

  function open(name) {
    if (!root) build();
    root.hidden = false;
    document.body.classList.add("ta-menu-open");
    fit();
    show(name === "main" && seat === "guest" ? "guest" : name);
    look();
  }

  function close() {
    if (!root || root.hidden) return;
    // The room's worker opens the cached files next; this one lets go.
    if (peek && peek !== "done") {
      peek.terminate();
      peek = null;
    }
    root.hidden = true;
    document.body.classList.remove("ta-menu-open");
    el("menuOpen")?.focus();
  }

  return {
    // Effects volume, 0 to 1; the audio options may change it.
    volume: 0.8,
    provide(name, fn) {
      hooks[name] = fn;
    },
    open,
    close,
    // The room's state: the host meets the menu on entering a room with no
    // battle under way; a guest goes straight in and can open it later.
    state(s) {
      if (!root) build();
      const first = seat === null;
      seat = s.seat;
      solo = s.solo === true;
      if (first && !opened && seat === "host" && !s.battle) {
        opened = true;
        open("main");
      }
    },
    // The art a check of this browser's archives read, or null.
    art(given) {
      if (peek && peek !== "done") stopLooking();
      if (given) receive(given);
    },
  };
})();
