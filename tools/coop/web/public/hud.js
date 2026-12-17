// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The battle screen as Total Annihilation draws it, from the player's own
// art (reader/hud_art.cpp reads it): the side column with the order, build
// and idle pages and their buttons, the bars along the top and bottom with
// the resource readouts and the unit line, the minimap in the column, the
// fog of war, line of sight and radar from the engine's simulation, the
// game speed and pause, and the chat line. The engine reproduces 3.1c and
// is the reference; each rule below names the engine source it follows.
// Without the art, or on a screen too small for the game's 640 by 480
// layout, the page's own panel stays, and speed, pause and chat still work.
//
// play.js calls begin, refresh, fog, paintWorld, turn and key; app.js
// passes the worker's { hudArt } answers to receive and calls end.

const taHud = (() => {
  // The game's screen: a 640 by 480 source layout with the battlefield
  // from column 128 and between rows 32 and 448 (kBattlefieldLeft, Top and
  // Bottom in src/app/include/oa/app/app.hpp), the bar art from column 129
  // (kSourceBarArtLeft in src/ui/display-layout), the radar minimap in the
  // column's top 128 rows (radar_picture in src/ui/hud/src/resource_bar.cpp).
  const SOURCE_WIDTH = 640,
    SOURCE_HEIGHT = 480,
    COLUMN = 128,
    BAR = 32,
    BAR_ART_LEFT = 129,
    MINIMAP = 128;
  // The smallest view the game's layout is drawn in, in CSS pixels; below
  // it the page's own panel stays.
  const SMALLEST = { width: 560, height: 400 };
  // GUI attribute bit of FIREORD, MOVEORD, ONOFF and CLOAK: they show their
  // status as the frame of their art (shows_status_frame in
  // src/app/runtime_order_panel.cpp, attribute::cycle_frames).
  const CYCLE_FRAMES = 256;
  // commonattribs bit of a build page's unit button (kCommonUnitButton in
  // src/ui/hud/include/oa/ui/hud/order_panel.hpp).
  const UNIT_BUTTON = 4;
  // UI colour slots of the readouts: stores and capacities, production,
  // use (kReadoutTextColor, kReadoutProducedColor, kReadoutConsumedColor in
  // src/ui/hud/include/oa/ui/hud/resource_bar.hpp), taken from GUIPAL.PAL
  // as ensure_ui_colors (src/app/runtime_loading.cpp) maps them.
  const TEXT_SLOT = 15,
    PRODUCED_SLOT = 10,
    CONSUMED_SLOT = 12;
  // Energy beyond this many a second shows in thousands with a K
  // (format_energy_rate, src/ui/hud/src/resource_bar.cpp).
  const THOUSANDS_BEYOND = 99999;
  // The message log: from column 138 and row 52 of the screen
  // (kMessageLogLeft, kMessageLogTop in src/ui/hud/include/oa/ui/hud/
  // chat_panel.hpp), a chat line at most 128 characters (kChatDraftBytes).
  const LOG_LEFT = 0x8a,
    LOG_TOP = 0x34,
    CHAT_CHARACTERS = 128,
    LOG_LINES = 6,
    LOG_SECONDS = 12;
  // The game's speeds (src/sim/speed): 1 to 20, normal 10.
  const NORMAL_SPEED = 10;
  // The page's own army colours, by team, for the bars' logos where the
  // units' colours are not known.
  const TEAM_COLOURS = ["#2c58e0", "#d22b2b", "#e8e8e8", "#28b828", "#3a3ad0"];
  // The ten player colours of the game's skirmish screen, in its order.
  const PLAYER_COLOURS = [
    "#1f4fe0",
    "#d42020",
    "#f0f0f0",
    "#22b322",
    "#2020a8",
    "#8c2cd0",
    "#e8e020",
    "#202020",
    "#58b0f0",
    "#c89458",
  ];
  // Which command button arms which order (command_buttons.cpp's table);
  // STOP stops at once.
  const ARMS = {
    MOVE: "move",
    ATTACK: "attack",
    DEFEND: "guard",
    PATROL: "patrol",
    RECLAIM: "reclaim",
    REPAIR: "repair",
    CAPTURE: "capture",
    BLAST: "dgun",
  };

  const loaded = new Map(); // side name -> parsed art, or null for none
  let play = null, // play.js's interface (match.hud), while a battle runs
    match = null,
    side = "",
    scale = 1,
    drawn = false, // the game's layout is shown
    pressed = null, // the gadget held down
    over = null, // the gadget under the pointer
    rate = NORMAL_SPEED,
    paused = false,
    chatSerial = 0,
    log = [],
    dom = null;

  const el = (id) => document.getElementById(id);

  // ---- The art ------------------------------------------------------------

  function canvasOf(pixels, offset, width, height) {
    const canvas = document.createElement("canvas");
    canvas.width = Math.max(1, width);
    canvas.height = Math.max(1, height);
    if (width && height)
      canvas
        .getContext("2d")
        .putImageData(
          new ImageData(
            new Uint8ClampedArray(
              pixels.subarray(offset, offset + width * height * 4),
            ),
            width,
            height,
          ),
          0,
          0,
        );
    return canvas;
  }

  // Reads the lines describe_hud_art writes.
  function parse(text, pixels) {
    const out = {
      rects: {},
      bars: {},
      fonts: {},
      pages: {},
      problems: [],
      palette: null,
      gui: null,
    };
    for (const line of text.split("\n")) {
      const f = line.split("\t");
      const n = (k) => +f[k];
      switch (f[0]) {
        case "problem":
          out.problems.push(f[1] + ": " + f[2]);
          break;
        case "side":
          Object.assign(out, {
            side: f[1],
            prefix: f[2],
            commander: f[3],
            energyColor: n(5),
            metalColor: n(6),
          });
          break;
        case "rect":
          out.rects[f[1]] = { x1: n(2), y1: n(3), x2: n(4), y2: n(5) };
          break;
        case "palette":
          out[f[1] === "game" ? "palette" : "gui"] = pixels.slice(
            n(2),
            n(2) + 1024,
          );
          break;
        case "bar":
          out.bars[f[1]] = canvasOf(pixels, n(4), n(2), n(3));
          break;
        case "font":
          out.fonts[f[1]] = {
            lineHeight: n(3),
            lift: n(4),
            glyphs: [],
            tinted: new Map(),
          };
          break;
        case "glyph":
          out.fonts[f[1]].glyphs[n(2)] = {
            ox: n(3),
            oy: n(4),
            canvas: canvasOf(pixels, n(7), n(5), n(6)),
          };
          break;
        case "page":
          out.pages[f[1]] = { file: f[2], panel: f[3], art: null, gadgets: [] };
          break;
        case "panel":
          out.pages[f[1]].art = canvasOf(pixels, n(4), n(2), n(3));
          break;
        case "gadget":
          out.pages[f[1]].gadgets[n(2)] = {
            index: n(2),
            name: f[3],
            type: n(4),
            x: n(5),
            y: n(6),
            w: n(7),
            h: n(8),
            attribs: n(9),
            common: n(10),
            key: n(11),
            active: n(12),
            text: f[13] || "",
            frames: [],
          };
          break;
        case "frame":
          out.pages[f[1]].gadgets[n(2)].frames[n(3)] = canvasOf(
            pixels,
            n(6),
            n(4),
            n(5),
          );
          break;
      }
    }
    // The art is usable once the bars, the column and the order page are.
    out.usable =
      !!out.bars.PANELSIDE &&
      !!out.bars.PANELTOP &&
      !!out.bars.PANELBOT &&
      !!out.pages.orders?.gadgets.length &&
      !!out.palette;
    return out;
  }

  const rgb = (palette, index) =>
    palette
      ? "rgb(" +
        palette[index * 4] +
        "," +
        palette[index * 4 + 1] +
        "," +
        palette[index * 4 + 2] +
        ")"
      : "#fff";

  // ---- The game's fonts ---------------------------------------------------

  // A glyph in a colour, kept for the next time.
  function tint(font, code, colour) {
    const key = code + colour;
    let canvas = font.tinted.get(key);
    if (!canvas) {
      const glyph = font.glyphs[code];
      canvas = document.createElement("canvas");
      canvas.width = glyph.canvas.width;
      canvas.height = glyph.canvas.height;
      const g = canvas.getContext("2d");
      g.drawImage(glyph.canvas, 0, 0);
      g.globalCompositeOperation = "source-in";
      g.fillStyle = colour;
      g.fillRect(0, 0, canvas.width, canvas.height);
      font.tinted.set(key, canvas);
    }
    return canvas;
  }

  // Characters the game's 8-bit fonts hold: the text's own where they fit
  // a byte, else a question mark.
  const codes = (text) =>
    Array.from(String(text), (c) => {
      const code = c.codePointAt(0);
      return code < 256 ? code : 63;
    });

  // The width of a text: the sum of its glyphs' (measure_text in
  // src/formats/fnt/src/font.cpp).
  function measure(font, text) {
    let width = 0;
    for (const code of codes(text))
      if (code >= 32 && font.glyphs[code])
        width += font.glyphs[code].canvas.width;
    return width;
  }

  // Writes a text with its pen at (x, y) as raster_text does: each glyph
  // origin_x left of the pen and origin_y plus the font's lift above it.
  function write(ctx, font, text, x, y, colour) {
    if (!font) return x;
    for (const code of codes(text)) {
      const glyph = code >= 32 ? font.glyphs[code] : null;
      if (!glyph) continue;
      if (code !== 32)
        ctx.drawImage(
          tint(font, code, colour),
          x - glyph.ox,
          y - glyph.oy - font.lift,
        );
      x += glyph.canvas.width;
    }
    return x;
  }
  const writeRight = (ctx, font, text, x, y, colour) =>
    write(ctx, font, text, x - measure(font, text), y, colour);
  const writeCentred = (ctx, font, text, x, y, colour) =>
    write(ctx, font, text, x - Math.floor(measure(font, text) / 2), y, colour);

  // ---- The screen ---------------------------------------------------------

  function mount() {
    if (dom) return dom;
    const viewport = el("viewport");
    const make = (tag, id, cls) => {
      const node = document.createElement(tag);
      node.id = id;
      if (cls) node.className = cls;
      return node;
    };
    dom = {
      viewport,
      side: make("canvas", "hudSide", "hud-part"),
      top: make("canvas", "hudTop", "hud-part"),
      bottom: make("canvas", "hudBottom", "hud-part"),
      messages: make("canvas", "hudMessages", "hud-part"),
      // Every line is kept as text too, for screen readers and the page
      // without the art: written with textContent, never as markup.
      log: make("ol", "hudLog"),
      chat: make("input", "hudChat"),
      speed: make("div", "hudSpeed"),
    };
    dom.log.setAttribute("aria-live", "polite");
    dom.chat.maxLength = CHAT_CHARACTERS;
    dom.chat.hidden = true;
    dom.chat.placeholder = "Say to all";
    dom.chat.setAttribute("aria-label", "Chat");
    dom.chat.autocomplete = "off";
    for (const node of [
      dom.side,
      dom.top,
      dom.bottom,
      dom.messages,
      dom.log,
      dom.chat,
      dom.speed,
    ])
      viewport.append(node);
    dom.side.addEventListener("pointerdown", sideDown);
    dom.side.addEventListener("pointermove", sideMove);
    dom.side.addEventListener("pointerup", sideUp);
    dom.side.addEventListener("pointerleave", () => {
      over = pressed = null;
      draw();
    });
    dom.side.addEventListener("contextmenu", (e) => {
      e.preventDefault();
      sideClick(e, true);
    });
    dom.chat.addEventListener("keydown", chatKey);
    new ResizeObserver(() => layout()).observe(viewport);
    return dom;
  }

  // The art of the side shown, when it is usable.
  const current = () => {
    const art = loaded.get(side);
    return art?.usable ? art : null;
  };

  // Shows the game's layout over the battlefield when the art is there and
  // the view is large enough, at the scale that fits the column to the
  // view's height (the engine scales its 640 by 480 source the same way,
  // match_layout_.scale).
  function layout() {
    if (!dom) return;
    const box = dom.viewport.getBoundingClientRect();
    const art = play ? current() : null;
    const fits = box.width >= SMALLEST.width && box.height >= SMALLEST.height;
    const show = !!art && fits;
    if (show !== drawn) {
      drawn = show;
      dom.viewport.classList.toggle("ta-hud", show);
      if (!show) placeMinimap(null);
    }
    dom.viewport.classList.toggle("ta-hud-live", !!play);
    if (!show) {
      drawText();
      return;
    }
    scale = Math.max(0.5, box.height / SOURCE_HEIGHT);
    dom.viewport.style.setProperty("--hud-scale", String(scale));
    const across = Math.ceil(box.width / scale);
    size(dom.side, COLUMN, SOURCE_HEIGHT, atlas.remastered ? 2 : 1);
    size(dom.top, Math.max(1, across - COLUMN), BAR);
    size(dom.bottom, Math.max(1, across - COLUMN), BAR);
    size(dom.messages, Math.max(1, across - COLUMN), SOURCE_HEIGHT - 2 * BAR);
    placeMinimap(art);
    draw();
  }

  function size(canvas, width, height, factor = 1) {
    if (canvas.width !== width * factor) canvas.width = width * factor;
    if (canvas.height !== height * factor) canvas.height = height * factor;
    canvas.style.width = width * scale + "px";
    canvas.style.height = height * scale + "px";
  }

  // The minimap in the column's top 128 rows, as radar_picture places it:
  // the map's longer side across the square, centred on the other.
  function placeMinimap(art) {
    const overview = el("overview");
    if (!overview) return;
    if (!art) {
      overview.style.left = overview.style.top = overview.style.width = "";
      return;
    }
    const [w, h] = (overview.style.aspectRatio || "1 / 1")
      .split("/")
      .map(Number);
    let x = 0,
      y = 0,
      width = MINIMAP,
      height = MINIMAP;
    if (w < h) {
      width = Math.max(1, Math.floor((MINIMAP * w) / h));
      x = Math.floor((MINIMAP - width) / 2);
    } else {
      height = Math.max(1, Math.floor((MINIMAP * h) / w));
      y = Math.floor((MINIMAP - height) / 2);
    }
    overview.style.left = x * scale + "px";
    overview.style.top = y * scale + "px";
    overview.style.width = width * scale + "px";
  }

  // ---- The side column ----------------------------------------------------

  // The page the column shows (refresh_order_buttons and the panel loader
  // in src/ui/hud/src/order_panel.cpp): the idle page with nothing
  // selected, a builder's build page while its build menu is shown, else
  // the order page.
  function pageShown(art) {
    const lead = play.lead();
    if (!lead) return art.pages.idle?.gadgets.length ? "idle" : "orders";
    if (
      play.tab() === "build" &&
      play.selected().length === 1 &&
      play.menuOf(lead).length &&
      art.pages.build?.gadgets.length
    )
      return "build";
    return "orders";
  }

  // The unit names of the build page shown, in the order of its unit
  // buttons.
  function buildSlots(art) {
    const lead = play.lead();
    const menu = play.menuOf(lead);
    const page = menu[Math.min(play.page(), menu.length - 1)] || [];
    const slots = art.pages.build.gadgets.filter(
      (g) => g && g.type === 1 && g.common & UNIT_BUTTON,
    );
    return slots.map((g, at) => ({ gadget: g, name: page[at] || "" }));
  }

  // A summary of one standing order across the selection: its value, 3
  // when the units differ, null when none has it (summarize_selection).
  function summary(units, field) {
    if (!units.length) return null;
    const values = new Set(units.map((u) => u[field]));
    return values.size === 1 ? [...values][0] : 3;
  }

  // Each button's state: grayed, hidden, or its status, as
  // refresh_order_buttons sets them; an armed order shows held.
  function states(art, page) {
    const out = new Map();
    const units = play.selected();
    const lead = play.lead();
    const sim = play.sim;
    const mobile = units.some((u) => u.speed);
    const pages = lead && play.menuOf(lead).length && units.length === 1;
    const can = {
      MOVE: mobile,
      STOP: units.length > 0,
      ATTACK: units.some((u) => u.t.canAttack),
      DEFEND: units.some((u) => u.t.canGuard),
      PATROL: mobile,
      RECLAIM:
        units.some((u) => u.t.builder && u.speed) &&
        sim.orders.includes("reclaim"),
      REPAIR:
        units.some((u) => u.t.builder && u.speed) &&
        sim.orders.includes("repair"),
      CAPTURE:
        units.some((u) => u.t.commander) && sim.orders.includes("capture"),
      BLAST: units.some((u) => u.t.commander) && sim.orders.includes("dgun"),
    };
    const fire = summary(
      units.filter((u) => u.t.canAttack),
      "fire",
    );
    const move = summary(
      units.filter((u) => u.speed),
      "move",
    );
    const armed = play.armed();
    for (const g of art.pages[page].gadgets) {
      if (!g || g.type !== 1) continue;
      const word = g.name.slice(art.prefix.length).toUpperCase();
      const s = { grayed: false, hidden: !g.active, status: 0 };
      if (g.common & UNIT_BUTTON) {
        out.set(g, s);
        continue;
      }
      switch (word) {
        case "BUILD":
          if (!pages) s.grayed = true;
          else s.status = play.tab() === "build" ? 1 : 0;
          break;
        case "ORDERS":
          if (!pages) s.grayed = true;
          else s.status = play.tab() === "build" ? 0 : 1;
          break;
        case "FIREORD":
          if (fire === null) s.grayed = true;
          else s.status = fire;
          break;
        case "MOVEORD":
          if (move === null) s.grayed = true;
          else s.status = move;
          break;
        // On and off and cloaking are not ordered from the browser yet.
        case "ONOFF":
        case "CLOAK":
        case "ACTIVATE":
          s.grayed = true;
          break;
        // A page may put LOAD and BLAST in one place, BLAST over LOAD:
        // without transports both take no click.
        case "LOAD":
        case "UNLOAD":
          s.grayed = true;
          break;
        case "PREV":
        case "NEXT":
          break;
        default:
          if (word in can) {
            if (!can[word]) s.grayed = true;
            else if (ARMS[word] && armed === ARMS[word]) s.status = 1;
          } else if (!units.length) s.grayed = true;
      }
      if (pressed === g && !s.grayed) s.status = 1;
      out.set(g, s);
    }
    return out;
  }

  // The frame a button shows (the button drawing of
  // src/ui/gadget-render/src/gadget_types.cpp and match_status_frame): a
  // status-frame button its status, else its last frame when grayed; any
  // other its first frame, the second while held or armed, the third when
  // grayed.
  function frameOf(g, s) {
    const last = g.frames.length - 1;
    if (last < 0) return null;
    if (g.attribs & CYCLE_FRAMES)
      return g.frames[s.grayed ? last : Math.min(Math.max(0, s.status), last)];
    if (s.grayed) return g.frames[Math.min(s.status + 2, last)];
    return g.frames[Math.min(s.status ? 1 : 0, last)];
  }

  function drawSide(art) {
    const factor = atlas.remastered ? 2 : 1;
    if (dom.side.width !== COLUMN * factor)
      size(dom.side, COLUMN, SOURCE_HEIGHT, factor);
    const ctx = dom.side.getContext("2d");
    ctx.setTransform(factor, 0, 0, factor, 0, 0);
    ctx.imageSmoothingEnabled = false;
    ctx.fillStyle = "#000";
    ctx.fillRect(0, 0, COLUMN, SOURCE_HEIGHT);
    // PANELSIDE at the column's top left (load_match_hud_layout).
    ctx.drawImage(art.bars.PANELSIDE, 0, 0);
    const page = pageShown(art);
    const shown = art.pages[page];
    const header = shown.gadgets[0];
    // The page's panel art at the root's place, under its controls.
    if (shown.art) ctx.drawImage(shown.art, header.x, header.y);
    const font = art.fonts.page || art.fonts.side;
    const white = rgb(art.gui, TEXT_SLOT);
    const state = states(art, page);
    const slots = page === "build" ? buildSlots(art) : [];
    for (const g of shown.gadgets) {
      if (!g || g.type !== 1) continue;
      const s = state.get(g);
      if (!s || s.hidden) continue;
      const slot = slots.find((v) => v.gadget === g);
      if (slot) {
        drawBuildButton(ctx, g, slot.name, font);
        continue;
      }
      const frame = frameOf(g, s);
      if (frame) ctx.drawImage(frame, g.x, g.y);
    }
    // The idle page's labels: the player's units on its TOTALUNITS label.
    if (page === "idle")
      for (const g of shown.gadgets)
        if (g?.type === 5 && g.name.toUpperCase() === "TOTALUNITS")
          write(
            ctx,
            art.fonts.side,
            "Units " + play.own().length,
            g.x,
            g.y + art.fonts.side.lineHeight - 2,
            white,
          );
  }

  // A build page's unit button: the unit's build picture fitted to the
  // button, held down while it is being placed, its queued count along the
  // bottom 4 rows above the edge (button_caption_pen in
  // src/ui/gui-layout).
  function drawBuildButton(ctx, g, name, font) {
    if (!name) return;
    const picture = unitArt.picture(
      name,
      atlas.remastered,
      play.sim.typeOf(name).object,
    );
    const placing = play.placing() === name;
    const held = pressed === g || placing;
    if (picture) {
      ctx.drawImage(
        picture.canvas,
        g.x + (held ? 1 : 0),
        g.y + (held ? 1 : 0),
        g.w,
        g.h,
      );
    } else {
      ctx.fillStyle = "#1c2a24";
      ctx.fillRect(g.x, g.y, g.w, g.h);
      write(
        ctx,
        font,
        play.sim.typeOf(name).title.slice(0, 10),
        g.x + 3,
        g.y + 14,
        "#d8d8d8",
      );
    }
    ctx.strokeStyle = held ? "#fff" : "#0008";
    ctx.strokeRect(g.x + 0.5, g.y + 0.5, g.w - 1, g.h - 1);
    if (play.full()) {
      ctx.fillStyle = "#0009";
      ctx.fillRect(g.x, g.y, g.w, g.h);
    }
    const queued = play.queued(name);
    if (queued && font)
      writeCentred(
        ctx,
        font,
        String(queued),
        g.x + g.w / 2,
        g.y + g.h - 4 - font.lineHeight + font.lift + 2,
        "#fff",
      );
  }

  // The gadget under a point of the column, the topmost first.
  function gadgetAt(e) {
    const art = current();
    if (!art || !play) return null;
    const rect = dom.side.getBoundingClientRect();
    const x = ((e.clientX - rect.left) * COLUMN) / rect.width,
      y = ((e.clientY - rect.top) * SOURCE_HEIGHT) / rect.height;
    const page = pageShown(art);
    const state = states(art, page);
    const list = art.pages[page].gadgets;
    for (let k = list.length - 1; k > 0; k--) {
      const g = list[k];
      const s = g && state.get(g);
      if (!s || s.hidden) continue;
      if (x >= g.x && x < g.x + g.w && y >= g.y && y < g.y + g.h)
        return s.grayed ? null : g;
    }
    return null;
  }

  function sideDown(e) {
    if (e.button !== 0) return;
    pressed = gadgetAt(e);
    dom.side.setPointerCapture(e.pointerId);
    draw();
  }
  function sideMove(e) {
    const g = gadgetAt(e);
    if (g !== over) {
      over = g;
      draw();
    }
  }
  function sideUp(e) {
    const held = pressed;
    pressed = null;
    if (e.button === 0 && held && gadgetAt(e) === held)
      sideClick(e, false, held);
    draw();
  }

  // A click on a button: the order, page or build it stands for.
  function sideClick(e, right, g = gadgetAt(e)) {
    const art = current();
    if (!g || !art || !play) return;
    const page = pageShown(art);
    const slot =
      page === "build" ? buildSlots(art).find((v) => v.gadget === g) : null;
    if (slot) {
      if (slot.name) (right ? play.unbuild : play.build)(slot.name, e);
      draw();
      return;
    }
    if (right) return;
    const word = g.name.slice(art.prefix.length).toUpperCase();
    if (word === "PREV") play.showPage(play.page() - 1);
    else if (word === "NEXT") play.showPage(play.page() + 1);
    else if (word === "BUILD") play.setTab("build");
    else if (word === "ORDERS") play.setTab("orders");
    else if (word === "FIREORD") play.stepStanding("firestate");
    else if (word === "MOVEORD") play.stepStanding("movestate");
    else if (word === "STOP") play.stop();
    else if (ARMS[word])
      play.armed() === ARMS[word] ? play.disarm() : play.arm(ARMS[word]);
    draw();
  }

  // ---- The bars -----------------------------------------------------------

  // The top bar: PANELTOP from column 129, then PANELBOT at its own width
  // to the right edge; the bottom bar: PANELBOT from column 129 at its own
  // width (draw_match_bars in src/app/runtime_match_menus.cpp). The canvases
  // start at column 128.
  function drawBars(art) {
    const top = dom.top.getContext("2d"),
      bottom = dom.bottom.getContext("2d");
    for (const ctx of [top, bottom]) {
      ctx.imageSmoothingEnabled = false;
      ctx.fillStyle = "#000";
      ctx.fillRect(0, 0, ctx.canvas.width, BAR);
    }
    let x = BAR_ART_LEFT - COLUMN;
    top.drawImage(art.bars.PANELTOP, x, 0);
    x += art.bars.PANELTOP.width;
    const piece = art.bars.PANELBOT;
    for (; x < dom.top.width; x += piece.width) top.drawImage(piece, x, 0);
    for (x = BAR_ART_LEFT - COLUMN; x < dom.bottom.width; x += piece.width)
      bottom.drawImage(piece, x, 0);
    readout(art, top);
    unitLine(art, bottom);
  }

  // A rectangle of SIDEDATA on a bar's canvas: columns from 128, rows
  // from the bar's first.
  const at = (rect, row0) => ({
    x: rect.x1 - COLUMN,
    y: rect.y1 - row0,
    x2: rect.x2 - COLUMN,
    y2: rect.y2 - row0,
  });

  // A trough's fill: from its left column to left + (right - left) *
  // shown / capacity (trough_columns in src/ui/hud/src/resource_bar.cpp).
  function trough(ctx, rect, shown, capacity, colour) {
    if (!rect || capacity <= 0) return;
    const r = at(rect, 0);
    const right =
      r.x + Math.trunc(((r.x2 - r.x) * Math.max(0, shown)) / capacity);
    ctx.fillStyle = colour;
    ctx.fillRect(r.x, r.y, Math.min(right, r.x2) - r.x + 1, r.y2 - r.y + 1);
  }

  const whole = (v) => String(Math.trunc(v || 0));
  function energyRate(v, produced) {
    v = v || 0;
    if (produced)
      return v > THOUSANDS_BEYOND
        ? Math.trunc(Math.trunc(v) / 1000) + "K"
        : whole(v);
    return v >= -THOUSANDS_BEYOND
      ? String(Math.abs(Math.trunc(v)))
      : Math.trunc(Math.trunc(v) / 1000) + "K";
  }
  const metalRate = (v, produced) =>
    (produced ? v || 0 : Math.abs(v || 0)).toFixed(1);

  // The resource readout (draw_resource_readout in
  // src/app/runtime_hud.cpp): the player's colour, each resource's trough,
  // its store, 0 and its capacity, and what it makes and uses a second.
  function readout(art, ctx) {
    const r = art.rects,
      font = art.fonts.side;
    const bank = play.bank();
    const text = rgb(art.gui, TEXT_SLOT),
      made = rgb(art.gui, PRODUCED_SLOT),
      used = rgb(art.gui, CONSUMED_SLOT);
    if (r.logo) {
      const a = at(r.logo, 0);
      ctx.fillStyle = play.colour(play.army());
      ctx.fillRect(a.x, a.y, a.x2 - a.x + 1, a.y2 - a.y + 1);
    }
    const label = (rect, value, colour) =>
      rect && write(ctx, font, value, rect.x1 - COLUMN, rect.y1, colour);
    for (const [kind, store, cap, rateMade, rateUsed, colour, format] of [
      [
        "energy",
        bank.e,
        bank.eCap,
        bank.eIncome,
        bank.eUse,
        art.energyColor,
        energyRate,
      ],
      [
        "metal",
        bank.m,
        bank.mCap,
        bank.mIncome,
        bank.mUse,
        art.metalColor,
        metalRate,
      ],
    ]) {
      trough(ctx, r[kind + "bar"], store, cap, rgb(art.palette, colour));
      label(r[kind + "num"], whole(store), text);
      label(r[kind + "0"], "0", text);
      if (r[kind + "max"])
        writeRight(
          ctx,
          font,
          whole(cap),
          r[kind + "max"].x1 - COLUMN,
          r[kind + "max"].y1,
          text,
        );
      label(r[kind + "produced"], format(rateMade, true), made);
      label(r[kind + "consumed"], format(rateUsed, false), used);
    }
  }

  // The unit line along the bottom (draw_unit_panel in
  // src/app/runtime_hud.cpp): the unit under the pointer, else the one
  // selected; its owner's colour, its name, its health, and for the
  // player's own its make and use a second and what it builds. Over a
  // build button the line names that unit and its cost instead.
  function unitLine(art, ctx) {
    const r = art.rects,
      font = art.fonts.side;
    const row0 = SOURCE_HEIGHT - BAR;
    const text = rgb(art.gui, TEXT_SLOT),
      made = rgb(art.gui, PRODUCED_SLOT),
      used = rgb(art.gui, CONSUMED_SLOT);
    const put = (rect, value, colour, centred = false) =>
      rect &&
      (centred ? writeCentred : write)(
        ctx,
        font,
        value,
        rect.x1 - COLUMN,
        rect.y1 - row0,
        colour,
      );
    const page = pageShown(art);
    const slot =
      over && page === "build"
        ? buildSlots(art).find((v) => v.gadget === over)
        : null;
    if (slot?.name) {
      const t = play.sim.typeOf(slot.name);
      put(
        r.name,
        t.title + "  Metal " + whole(t.metal) + "  Energy " + whole(t.energy),
        text,
      );
      put(r.description, t.description, text);
      return;
    }
    const u = play.pointed() || play.lead();
    if (!u) return;
    if (r.logo2) {
      const a = at(r.logo2, row0);
      ctx.fillStyle = play.colour(u.i);
      ctx.fillRect(a.x, a.y, a.x2 - a.x + 1, a.y2 - a.y + 1);
    }
    put(r.unitname, u.title, text, true);
    meter(ctx, r.damagebar, row0, u.hp, u.max);
    if (u.i !== play.army()) return;
    const t = u.t;
    put(r.unitmetalmake, "+" + Math.max(0, t.metalMake).toFixed(1), made);
    put(r.unitmetaluse, "-" + Math.max(0, t.metalUse || 0).toFixed(1), used);
    put(r.unitenergymake, "+" + Math.max(0, t.energyMake).toFixed(0), made);
    put(r.unitenergyuse, "-" + Math.max(0, t.energyUse).toFixed(0), used);
    const status = u.making
      ? "Building"
      : u.queue?.length
        ? "Moving"
        : u.done
          ? "Standby"
          : "Being built";
    put(r.missiontext, status, text, true);
    if (u.making) {
      put(r.unitname2, play.sim.typeOf(u.making.kind).title, text, true);
      meter(ctx, r.damagebar2, row0, u.making.progress, 1);
    }
  }

  // A health or progress meter over a SIDEDATA rectangle.
  function meter(ctx, rect, row0, value, most) {
    if (!rect || most <= 0) return;
    const a = at(rect, row0);
    const share = Math.max(0, Math.min(1, value / most));
    ctx.fillStyle = "#000";
    ctx.fillRect(a.x, a.y, a.x2 - a.x + 1, a.y2 - a.y + 1);
    ctx.fillStyle =
      share > 0.5 ? "#20d020" : share > 0.25 ? "#e8d020" : "#e02020";
    ctx.fillRect(
      a.x,
      a.y,
      Math.round((a.x2 - a.x + 1) * share),
      a.y2 - a.y + 1,
    );
  }

  // ---- The message log and the chat line ----------------------------------

  function addLine(text, kind = "system") {
    const line = { text, kind, time: performance.now() };
    log.push(line);
    if (log.length > 50) log.shift();
    if (dom) {
      const item = document.createElement("li");
      item.className = kind;
      item.textContent = text;
      dom.log.append(item);
      while (dom.log.children.length > 50) dom.log.firstChild.remove();
    }
    draw();
  }

  // The newest lines, oldest first, from the log's top left, one font
  // height apart (draw_message_log in src/ui/hud/src/chat_panel.cpp).
  function drawText() {
    if (!dom) return;
    const ctx = dom.messages.getContext("2d");
    ctx.clearRect(0, 0, dom.messages.width, dom.messages.height);
    const art = current();
    const now = performance.now();
    const shown = log
      .filter((line) => now - line.time < LOG_SECONDS * 1000)
      .slice(-LOG_LINES);
    dom.log.classList.toggle("recent", shown.length > 0);
    if (!drawn || !art) return;
    const font = art.fonts.side;
    let y = LOG_TOP - BAR + font.lineHeight;
    for (const line of shown) {
      write(
        ctx,
        font,
        line.text,
        LOG_LEFT - COLUMN,
        y,
        line.kind === "chat"
          ? rgb(art.gui, TEXT_SLOT)
          : rgb(art.gui, PRODUCED_SLOT),
      );
      y += font.lineHeight;
    }
    if (paused) {
      const words = "PAUSED";
      writeCentred(
        ctx,
        font,
        words,
        Math.floor(dom.messages.width / 2),
        Math.floor(dom.messages.height / 2),
        rgb(art.gui, TEXT_SLOT),
      );
    }
  }

  function openChat() {
    if (!play || !dom) return;
    dom.chat.hidden = false;
    dom.chat.value = "";
    dom.chat.focus();
  }
  function chatKey(e) {
    e.stopPropagation();
    if (e.key === "Escape") {
      dom.chat.hidden = true;
      el("field").focus();
      return;
    }
    if (e.key !== "Enter") return;
    e.preventDefault();
    const text = dom.chat.value.trim().slice(0, CHAT_CHARACTERS);
    dom.chat.hidden = true;
    el("field").focus();
    if (text) send("/chat", { text });
  }

  // ---- What play.js calls -------------------------------------------------

  function draw() {
    if (!dom || !play) return;
    const art = current();
    if (drawn && art) {
      drawSide(art);
      drawBars(art);
    }
    drawText();
    dom.speed.textContent = speedText();
  }

  // The game's own speed line (format_message in src/sim/speed):
  // "Game Speed Normal", else the step from normal with its sign.
  function speedText(value = rate) {
    if (value === NORMAL_SPEED) return "Game Speed Normal";
    const step = value - NORMAL_SPEED;
    return "Game Speed  " + (step > 0 ? "+" : " ") + step;
  }

  function begin(hud, m, sideName) {
    play = hud;
    match = m;
    side = String(sideName || "").toUpperCase();
    mount();
    rate = NORMAL_SPEED * (m.speed || 1);
    paused = false;
    chatSerial = 0;
    log = [];
    dom.log.replaceChildren();
    if (side && !loaded.has(side) && typeof worker !== "undefined" && worker) {
      loaded.set(side, null);
      worker.postMessage({ hudArt: side });
    }
    layout();
  }

  function receive({ side: name, art }) {
    const parsed = art ? parse(art.text, art.pixels) : null;
    loaded.set(String(name).toUpperCase(), parsed);
    if (parsed && !parsed.usable)
      console.info("hud: the game's art is incomplete:", parsed.problems);
    layout();
  }

  function end() {
    play = null;
    match = null;
    pressed = over = null;
    if (dom) {
      dom.chat.hidden = true;
      layout();
    }
  }

  // A turn's answer from the room: its speed, pause and chat lines.
  function turn(r) {
    if (!play) return;
    if (typeof r.rate === "number" && r.rate !== rate) {
      rate = r.rate;
      addLine(speedText());
    }
    if (r.paused !== paused) {
      paused = !!r.paused;
      addLine(paused ? "Game Paused" : "Game Resumed");
    }
    for (const [serial, from, text] of r.chat || []) {
      if (serial <= chatSerial) continue;
      chatSerial = serial;
      const name = el(from + "Name")?.textContent || from;
      addLine("<" + name + "> " + text, "chat");
    }
  }

  // The keys the interface takes before the battle's own: Enter opens the
  // chat line, = + and - step the game speed (game.speed-up and
  // game.speed-down in src/data/input-actions/registry/actions.yaml).
  function key(e) {
    if (!play) return false;
    if (e.key === "Enter" && !e.ctrlKey && !e.altKey) {
      e.preventDefault();
      openChat();
      return true;
    }
    if (e.ctrlKey || e.altKey || e.metaKey) return false;
    if (e.key === "+" || e.key === "=" || e.code === "NumpadAdd") {
      send("/speed", { step: 1 });
      return true;
    }
    if (e.key === "-" || e.code === "NumpadSubtract") {
      send("/speed", { step: -1 });
      return true;
    }
    return false;
  }

  // The fog over the battlefield from the engine's sight grid (apply_match_fog
  // in src/app/runtime_fog.cpp): black where the player has not mapped the
  // ground, darkened where it is mapped but out of line of sight. Each cell
  // is a pixel of a small picture the view enlarges, so the edges soften as
  // the game's fog tiles soften them. False when the simulation gives no
  // grid, for play.js to draw its own.
  let fogPicture = null;
  function fog(ctx, mini, v, world) {
    const sight = play?.sim.sight;
    if (!sight) return false;
    const { width, height, cells, rules } = sight;
    const mapping = !!(rules & 1),
      lineOfSight = !!(rules & 2);
    if (
      !fogPicture ||
      fogPicture.width !== width ||
      fogPicture.height !== height
    ) {
      fogPicture = document.createElement("canvas");
      fogPicture.width = width;
      fogPicture.height = height;
    }
    const g = fogPicture.getContext("2d");
    const image = g.createImageData(width, height);
    for (let k = 0; k < cells.length; k++) {
      const mapped = !mapping || cells[k] & 2;
      const seen = !lineOfSight || cells[k] & 1;
      image.data[k * 4 + 3] = !mapped ? 255 : seen ? 0 : 120;
    }
    g.putImageData(image, 0, 0);
    const cellX = world.width / width,
      cellY = world.height / height;
    ctx.save();
    ctx.imageSmoothingEnabled = true;
    ctx.drawImage(
      fogPicture,
      (0 - v.x) * v.scale +
        (v.width ?? ctx.canvas.width) / 2 -
        (cellX * v.scale) / 2,
      (0 - v.y) * v.scale +
        (v.height ?? ctx.canvas.height) / 2 -
        (cellY * v.scale) / 2,
      width * cellX * v.scale,
      height * cellY * v.scale,
    );
    ctx.restore();
    mini.save();
    mini.imageSmoothingEnabled = true;
    mini.globalAlpha = 0.85;
    mini.drawImage(fogPicture, 0, 0, mini.canvas.width, mini.canvas.height);
    mini.restore();
    return true;
  }

  // Radar and sonar contacts out of sight: a dot in the owner's colour on
  // the battlefield and the minimap, as the game shows a radar blip.
  function paintWorld(ctx, mini, v) {
    if (!play) return;
    const sim = play.sim,
      i = play.army();
    if (!sim.radar) return;
    for (const u of sim.units) {
      if (sim.visible(u, i) || !sim.radar(u, i)) continue;
      const x = (u.x - v.x) * v.scale + (v.width ?? ctx.canvas.width) / 2,
        y = (u.y - v.y) * v.scale + (v.height ?? ctx.canvas.height) / 2;
      ctx.fillStyle = play.colour(u.i);
      ctx.strokeStyle = "#000";
      ctx.beginPath();
      ctx.arc(x, y, 4, 0, Math.PI * 2);
      ctx.fill();
      ctx.stroke();
      mini.fillStyle = play.colour(u.i);
      mini.fillRect(u.x * v.u - 1.5, u.y * v.v - 1.5, 3, 3);
    }
  }

  return {
    begin,
    receive,
    end,
    refresh: draw,
    turn,
    key,
    fog,
    paintWorld,
    addLine,
    // For the checks: whether the game's layout is drawn and its state.
    state: () => ({
      drawn,
      side,
      art: loaded.has(side) ? !!current() : null,
      page: play && current() ? pageShown(current()) : "",
      rate,
      paused,
      lines: log.map((line) => line.text),
      scale,
    }),
    speedText,
    colours: PLAYER_COLOURS,
    teamColours: TEAM_COLOURS,
  };
})();
