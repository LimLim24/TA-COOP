// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// One player's side of a browser battle: the mouse and keys as the game's
// own default controls work them, the build menu, the order buttons and the
// drawing of the units. The engine reproduces 3.1c and is the reference;
// each rule below names the engine source it follows. The page's globals
// (el, send, error, api, atlas, worker, seat, solo, revision, version, game,
// lastState, chooseMap) come from app.js; lockstep.js steps the simulation.

// The interface type the engine starts with: [Interface Type] 0, the
// left-click interface (reset_speed_options in
// src/ui/frontend-state/src/initialization.cpp), in which the left button
// selects and gives orders and the right button cancels an armed order or
// drops the selection (right_press and click_action in
// src/sim/gameplay-input/src/order_cursor.cpp).
const ORDER_KEYS = {
  // The 3.1c keys of src/data/input-actions/registry/actions.yaml.
  m: "move", // order.move
  a: "attack", // order.attack
  p: "patrol", // order.patrol
  g: "guard", // order.guard
};
// The double-press time the key bindings use when the system gives none
// (group_key_view_move in src/app/runtime_key_bindings.cpp), also taken
// here as the double-click time.
const DOUBLE_PRESS_MS = 500;
// The standing orders' names, by value (StandingFireOrder and
// StandingMoveOrder of a unit file).
const FIRE_STATES = ["Hold fire", "Return fire", "Fire at will"];
const MOVE_STATES = ["Hold position", "Manoeuvre", "Roam"];
// The frame of a team texture each army's units are drawn with.
const TEAM_FRAMES = [0, 3, 1];
// Below this many screen pixels a map pixel, units are drawn as symbols.
const SYMBOL_SCALE = 0.3;
// The room's answer to more orders a second than it takes (battle.py), and
// how long an order it refused waits before it is sent again.
const ORDER_LIMIT = "Order limit reached.";
const ORDER_RETRY_MS = 120;
// Below this many, the engine's posed models are drawn at one sample a map
// pixel and each unit's picture is renewed at most this often (ms).
const POSE_NEAR_SCALE = 1;
const POSE_FAR_EVERY = 500;

// A battle tick is a tenth of a game second. Measure completed work, as
// the worker may still be processing a batch already sent by the page.
function battleClock() {
  let sample = null,
    actual = null;
  return (tick, rate, running, now) => {
    if (!running || !sample || rate !== sample.rate || tick < sample.tick) {
      actual = null;
      sample = running ? { tick, rate, now } : null;
    } else if (now - sample.now >= 3000) {
      actual = Math.round(((tick - sample.tick) * 1000) / (now - sample.now));
      sample = { tick, rate, now };
    }
    const minutes = Math.floor(tick / 600);
    const seconds = String(Math.floor(tick / 10) % 60).padStart(2, "0");
    const speed =
      actual !== null && actual < rate - 1
        ? actual / 10 + "× (set " + rate / 10 + "×)"
        : rate / 10 + "×";
    return minutes + ":" + seconds + " · " + speed;
  };
}

// Keep the whole selection marked, but draw just one representative
// path when a large group shares the screen.
const MAX_ROUTES = 12;
function showRoute(count, id, leader) {
  return count <= MAX_ROUTES || id === leader;
}

function playBattle(p, c) {
  const clock = battleClock();
  const sim = makeSimulation(p, c),
    i = sim.owner(seat),
    team = sim.team(i),
    // Features, metal, effects, sounds and the unit panel (fx.js).
    field = battlefieldView(p, sim, i, p.scenario.catalog, c.difficulty);
  // The engine's snapshots carry the pieces its unit scripts pose.
  sim.wantPieces = true;
  // Orders reach the simulation only through the server's log, at the tick
  // it stamps; see lockstep.js.
  // The kind field says which simulation plays; `engine: false` only asks
  // for the script rules.
  const { solo: _, seed: __, engine: ___, ...settings } = c;
  const link = lockstepLink(sim, {
    post: api,
    revision,
    version,
    start: startState({
      map: p.map,
      settings,
      seed: c.seed,
      version,
      catalog: p.scenario.catalog,
      kind: sim.kind,
      engine:
        String(battleSimulation) +
        String(unitType) +
        (c.skirmish?.adaptive
          ? String(adaptiveOpponent) + String(engineOpponent)
          : "") +
        (sim.kind === "engine"
          ? String(engineSimulation) + String(engineOrdersFor)
          : ""),
    }),
    // Music: the combat mood and the end of the match (public/music.js).
    onStep: (s) => {
      field.step();
      window.TaMusic?.battleStep(s, i);
    },
  });
  let ids = [],
    primary = 0,
    armed = "",
    placing = "",
    // Why the last click did not place the building, while placing.
    refused = "",
    page = 0,
    tab = "build",
    lastMenu = null,
    lastShot = [],
    lastTick = 0,
    lastClick = { time: 0, id: 0 },
    lastGroup = { key: 0, time: 0 },
    hovered = null,
    note = "",
    symbols = false,
    paused = false;
  const groups = new Map(),
    bookmarks = new Map();
  // The page's checks read the simulation and how many units the last
  // frame drew with their models.
  const match = {
    revision,
    begin,
    paint,
    click,
    box,
    shortcut,
    hover,
    sim,
    link,
    field,
    models: 0,
  };
  const own = () => sim.units.filter((u) => u.i === i);
  const selectable = () => own().filter((u) => u.done);
  const selected = () => own().filter((u) => ids.includes(u.id));
  const lead = () => selected().find((u) => u.id === primary) || selected()[0];
  const teamFrame = (u) =>
    sim.colorOf?.(u.i) ??
    TEAM_FRAMES[c.mode === "campaign" ? (u.i ? 2 : 0) : u.i];
  // The unit under a map point: the nearest whose footprint, or a few
  // screen pixels round it, holds the point.
  function unitAt(at, scale, list = sim.units) {
    let best = null,
      d = Infinity;
    for (const u of list) {
      if (!sim.visible(u, i)) continue;
      const half = Math.max(8 / scale, (Math.max(...u.t.footprint) * 16) / 2);
      if (Math.abs(u.x - at.x) > half || Math.abs(u.y - at.y) > half) continue;
      const e = sim.dist(u, at);
      if (e < d) {
        d = e;
        best = u;
      }
    }
    return best;
  }
  function select(list, keepPrimary = false) {
    ids = list.map((u) => u.id);
    if (!keepPrimary || !ids.includes(primary)) primary = ids[0] || 0;
    if (ids.length) field.selected(lead());
    armed = placing = "";
    page = 0;
    refresh();
    atlas.repaint();
  }
  function order(op, at = [0, 0], extra = {}) {
    if (sim.winner !== null || !ids.length) return;
    field.ordered(lead());
    post({
      ids: ids.slice(),
      op,
      point: at,
      kind: extra.kind || "",
      queue: !!extra.queue,
      target: extra.target || 0,
    });
  }
  // Orders go to the room one at a time, in the order they were given. One
  // the room refuses for coming too quickly waits a moment and goes again,
  // so a quick run of clicks never shows the room's order limit.
  const outbox = [];
  let posting = false;
  function post(o) {
    outbox.push(o);
    if (!posting) deliver();
  }
  async function deliver() {
    posting = true;
    while (outbox.length && game === match) {
      try {
        const s = await api("/order", { ...outbox[0], revision, version });
        outbox.shift();
        if (!s) {
          outbox.length = 0;
          break;
        }
        show(s);
        el("error").textContent = "";
      } catch (e) {
        if (e.message === ORDER_LIMIT) {
          await new Promise((done) => setTimeout(done, ORDER_RETRY_MS));
          continue;
        }
        outbox.shift();
        error(e);
        await api("/state").then(show).catch(error);
      }
    }
    if (game !== match) outbox.length = 0;
    posting = false;
  }
  const mapPoint = (u) => [
    Math.round((u.x * 65535) / p.world.width),
    Math.round((u.y * 65535) / p.world.height),
  ];
  // An order the pointer gives ends the armed order, unless the queue key
  // (Shift) is held: "an armed order stays armed" (order.queue-modifier).
  function finish(e) {
    if (!e.shiftKey) armed = "";
    refresh();
  }
  // The cursor the pointer shows over a point: the order cursor of
  // order_cursor in src/sim/gameplay-input/src/order_cursor.cpp, for the
  // selection's lead unit.
  function cursorFor(at, scale, e) {
    const u = lead();
    if (placing) return "cursornormal";
    const target = unitAt(at, scale);
    const enemy = target && sim.team(target.i) !== team;
    const mine = target && target.i === i && target.done;
    if (!u) return mine ? "cursorselect" : "cursornormal";
    if (e?.ctrlKey && u.t.canAttack) return "cursorattack";
    switch (armed) {
      case "move":
        return u.speed
          ? target && !enemy && u.t.canGuard
            ? "cursordefend"
            : "cursormove"
          : "cursornormal";
      case "attack":
        if (!u.t.canAttack) return "cursornormal";
        if (!u.speed && sim.dist(u, at) > u.t.weapons[0].range ** 2)
          return "cursortoofar";
        return "cursorattack";
      case "patrol":
        return u.speed ? "cursorpatrol" : "cursornormal";
      case "guard":
        return target && !enemy && target !== u && u.t.canGuard
          ? "cursordefend"
          : "cursornormal";
    }
    if (enemy && u.t.canAttack) return "cursorattack";
    if (mine) return "cursorselect";
    return u.speed ? "cursormove" : "cursornormal";
  }
  const CSS_CURSORS = {
    cursornormal: "default",
    cursorselect: "pointer",
    cursormove: "crosshair",
    cursorattack: "crosshair",
    cursortoofar: "not-allowed",
    cursordefend: "cell",
    cursorpatrol: "crosshair",
  };
  function hover(at, e, scale) {
    hovered = { at, ctrl: e.ctrlKey, scale };
    taHud.refresh();
    const name = cursorFor(at, scale, e);
    el("field").style.cursor = unitArt.pointer(name, CSS_CURSORS[name]);
    if (placing) atlas.repaint();
  }
  // A click on the battlefield. Left: select, place, or give the order
  // under the cursor (handle_match_left_click in
  // src/app/runtime_selection.cpp). Right: cancel the armed order, else
  // drop the selection (handle_match_right_press in
  // src/app/runtime_pointer_press.cpp).
  function click(at65535, e, scale) {
    const at = sim.point(at65535);
    if (e.button === 2) {
      if (armed || placing) {
        armed = placing = "";
        refresh();
      } else select([]);
      atlas.repaint();
      return;
    }
    if (placing) {
      // A red ghost takes no click, as the game's cursorred: the engine
      // would refuse the site and the builder would stand idle.
      const t = sim.typeOf(placing),
        s = sim.site(t, at);
      const kind = placing,
        builders = ids,
        queue = e.shiftKey;
      function place(clear) {
        if (
          game !== match ||
          placing !== kind ||
          ids !== builders ||
          sim.winner !== null
        )
          return;
        if (!clear || sim.blocked(s)) {
          refused =
            "Cannot build " +
            t.title +
            " there. Check terrain, explore the site and move units clear.";
        } else {
          refused = "";
          order("build", at65535, { kind, queue });
          if (!queue) placing = "";
        }
        refresh();
        atlas.repaint();
      }
      const clear = sim.blocked(s)
        ? false
        : sim.placeable
          ? sim.placeable(t, s, place)
          : true;
      if (clear === undefined) {
        refused = "Checking site…";
        refresh();
      } else place(clear);
      return;
    }
    const target = unitAt(at, scale);
    const enemy = target && sim.team(target.i) !== team;
    const mine = target && target.i === i && target.done;
    const u = lead();
    const force = e.ctrlKey; // order.force-modifier
    if (force && u?.t.canAttack) {
      order("attack", at65535, { queue: e.shiftKey, target: target?.id });
      return finish(e);
    }
    if (!armed || armed === "move" || armed === "guard") {
      if (target && enemy && u?.t.canAttack && !armed) {
        order("attack", at65535, { queue: e.shiftKey, target: target.id });
        return finish(e);
      }
      if (
        mine &&
        (armed === "guard" || armed === "move") &&
        u &&
        target !== u
      ) {
        order("guard", at65535, { queue: e.shiftKey, target: target.id });
        return finish(e);
      }
      if (mine && !armed) return pick(target, e);
      // Guard over nothing stays armed.
      if (armed === "guard") return;
      if (!target || armed === "move") {
        if (selected().some((v) => v.speed)) {
          order("move", at65535, { queue: e.shiftKey });
          return finish(e);
        }
        return;
      }
      return;
    }
    if (sim.orders.includes(armed))
      order(armed, at65535, { queue: e.shiftKey, target: target?.id || 0 });
    else if (armed === "patrol")
      order("patrol", at65535, { queue: e.shiftKey });
    else if (armed === "attack")
      order("attack", at65535, {
        queue: e.shiftKey,
        target: enemy ? target.id : 0,
      });
    finish(e);
  }
  // A click on one of the player's units: it alone, toggled with Shift; a
  // double-click selects the units of its type the view shows, the
  // engine's default for Double-click selects (select_match_unit in
  // src/app/runtime_hotkeys.cpp, select_cursor_unit in
  // src/sim/selection/src/selection.cpp).
  function pick(target, e) {
    const now = performance.now();
    const double =
      !e.shiftKey &&
      lastClick.id === target.id &&
      now - lastClick.time <= DOUBLE_PRESS_MS;
    lastClick = { time: double ? 0 : now, id: target.id };
    if (e.shiftKey) {
      select(
        ids.includes(target.id)
          ? selected().filter((u) => u !== target)
          : [...selected(), target],
        true,
      );
      return;
    }
    if (double) {
      const shown = onScreen().filter((u) => u.name === target.name);
      select([target, ...shown.filter((u) => u !== target)]);
    } else select([target]);
  }
  function onScreen() {
    const v = atlas.view(),
      halfW = v.width / v.scale / 2,
      halfH = v.height / v.scale / 2;
    return selectable().filter(
      (u) => Math.abs(u.x - v.x) <= halfW && Math.abs(u.y - v.y) <= halfH,
    );
  }
  // A left drag selects the player's units inside it, buildings too; with
  // Shift each unit inside changes its state (select_units_taken in
  // src/sim/selection/src/selection.cpp).
  function box(a, b, e) {
    if (placing) return;
    const inside = selectable().filter(
      (u) => (u.x - a.x) * (u.x - b.x) <= 0 && (u.y - a.y) * (u.y - b.y) <= 0,
    );
    if (e.shiftKey) {
      const now = new Set(ids);
      for (const u of inside) now.has(u.id) ? now.delete(u.id) : now.add(u.id);
      select(
        selectable().filter((u) => now.has(u.id)),
        true,
      );
    } else select(inside);
  }
  // Keys: the 3.1c defaults of src/data/input-actions/registry/actions.yaml
  // as src/app/runtime_hotkeys.cpp handles them.
  function shortcut(e) {
    if (taHud.key(e)) return;
    const key = e.key.toLowerCase();
    const digit = /^(Digit|Numpad)([1-9])$/.exec(e.code)?.[2];
    if (digit) {
      e.preventDefault();
      const n = +digit;
      if (e.ctrlKey && !e.altKey) return assignGroup(n); // group.assign-n
      if (e.altKey) return selectGroup(n, e.shiftKey); // group.select-n, group.add-n
      if (!e.shiftKey) return showPage(n - 1); // build.page-n
      return;
    }
    if (e.key === "Escape") {
      // game.back: the armed order, then the selection.
      if (armed || placing) {
        armed = placing = "";
        refresh();
      } else select([]);
      return;
    }
    if (e.key === "Home") return home(); // camera.centre
    if (e.key === "Pause") return el("pause").click(); // game.pause
    const arrows = {
      ArrowLeft: [-80, 0],
      ArrowRight: [80, 0],
      ArrowUp: [0, -80],
      ArrowDown: [0, 80],
    }[e.key];
    if (arrows) {
      // camera.pan-*; the battlefield's own handler moves it when focused.
      if (e.target.id !== "field") {
        e.preventDefault();
        atlas.pan(...arrows);
      }
      return;
    }
    const bookmark = /^F([5-8])$/.exec(e.key)?.[1];
    if (bookmark) {
      e.preventDefault();
      // camera.bookmark-set-n with Ctrl, camera.bookmark-go-n without.
      if (e.ctrlKey) {
        const v = atlas.view();
        bookmarks.set(bookmark, [v.x, v.y]);
      } else if (bookmarks.has(bookmark))
        atlas.focus(...bookmarks.get(bookmark));
      return;
    }
    if (e.altKey || e.metaKey) return;
    if (e.ctrlKey) {
      const pickers = {
        a: () => selectable(), // select.all
        b: () => tagged("CTRL_B", (u) => u.t.builder && u.speed), // select.builders
        f: () => tagged("CTRL_F", (u) => u.t.builder && !u.speed), // select.factories
        v: () => tagged("CTRL_V", (u) => u.t.flies), // select.aircraft
        s: () => onScreen(), // select.on-screen
        z: () => {
          // select.same-type
          const kinds = new Set(selected().map((u) => u.name));
          return selectable().filter((u) => kinds.has(u.name));
        },
      };
      if (key === "c") {
        // select.commander and select.commander-add (with Shift)
        e.preventDefault();
        const com = selectable().filter((u) => u.t.commander);
        if (!com.length) return;
        select(e.shiftKey ? [...selected(), ...com] : com, e.shiftKey);
        if (!e.shiftKey) atlas.focus(com[0].x, com[0].y);
        return;
      }
      if (key === "d") {
        // order.self-destruct: starts or stops the countdown
        e.preventDefault();
        return order("selfd");
      }
      if (pickers[key] && !e.shiftKey) {
        e.preventDefault();
        select(pickers[key]());
      }
      return;
    }
    if (e.shiftKey) return;
    if (key === ",") return showPage(page - 1); // build.page-previous
    if (key === ".") return showPage(page + 1); // build.page-next
    if (key === "b" || key === "o") {
      // panel.build-tab, panel.orders-tab
      tab = key === "b" ? "build" : "orders";
      lastMenu = null;
      return refresh();
    }
    if (key === "s") return el("stop").click(); // order.stop: at once
    if (key === "f") return stepStanding("firestate"); // order.fire-state
    if (key === "v") return stepStanding("movestate"); // order.move-state
    // order.dgun, order.reclaim, order.repair, order.capture: the
    // engine's simulation takes them.
    const extra = { d: "dgun", e: "reclaim", r: "repair", c: "capture" }[key];
    if (extra) {
      if (sim.orders.includes(extra)) return arm(extra);
      if (key === "d") return say("D-gun needs the engine's simulation.");
    }
    if (ORDER_KEYS[key]) arm(ORDER_KEYS[key]);
  }
  // A short message under the battlefield until the next one.
  function say(text) {
    note = text;
    refresh();
  }
  function arm(op) {
    if (!ids.length) return;
    placing = "";
    armed = op;
    refresh();
  }
  // Units tagged with a selection category (CTRL_B, CTRL_F, CTRL_V in a
  // unit file's Category); the fallback roster has none and goes by kind.
  function tagged(tag, fallback) {
    return selectable().filter((u) =>
      sim.fallback ? fallback(u) : u.t.categories.includes(tag),
    );
  }
  // assign_squad of src/sim/selection: the selection becomes the group and
  // leaves no other unit in it.
  function assignGroup(n) {
    groups.set(n, ids.slice());
    say("Group " + n + " assigned");
  }
  // select_squad of src/sim/selection: the group, added to the selection
  // with Shift. A second press within the double-press time centres the
  // view on it, the engine's default for Group keys centre the view
  // (group_key_view_move in src/app/runtime_key_bindings.cpp).
  function selectGroup(n, add) {
    const members = selectable().filter((u) => groups.get(n)?.includes(u.id));
    const now = performance.now();
    const second =
      lastGroup.key === n && now - lastGroup.time <= DOUBLE_PRESS_MS;
    lastGroup = second ? { key: 0, time: 0 } : { key: n, time: now };
    if (!members.length) {
      say("Group " + n + " empty");
      return;
    }
    select(
      add
        ? [...selected(), ...members.filter((u) => !ids.includes(u.id))]
        : members,
      add,
    );
    if (second)
      atlas.focus(
        Math.trunc(members.reduce((s, u) => s + u.x, 0) / members.length),
        Math.trunc(members.reduce((s, u) => s + u.y, 0) / members.length),
      );
  }
  // camera.centre: the selected unit, or the commander, selected.
  function home() {
    let u = lead();
    if (!u) {
      u = selectable().find((v) => v.t.commander) || selectable()[0];
      if (u) select([u]);
    }
    if (u) atlas.focus(u.x, u.y);
  }
  // next_standing_order of src/ui/hud/src/order_panel.cpp: hold, return,
  // fire at will, and back; a mixed selection goes to the first.
  function stepStanding(op) {
    const field = op === "firestate" ? "fire" : "move";
    const able = selected().filter((u) =>
      field === "fire" ? u.t.canAttack : u.speed,
    );
    if (!able.length) return;
    const values = new Set(able.map((u) => u[field]));
    const now = values.size === 1 ? [...values][0] : 3;
    const next = now === 0 ? 1 : now === 1 ? 2 : 0;
    order(op, [0, 0], { kind: String(next) });
    say((field === "fire" ? FIRE_STATES : MOVE_STATES)[next]);
  }
  function menuOf(u) {
    // A campaign mission's builders build only the types it allows.
    return u && u.done && u.t.builder
      ? u.t.menu
          .map((m) => (sim.buildable ? m.filter(sim.buildable) : m))
          .filter((m) => m.length)
      : [];
  }
  function showPage(n) {
    const pages = menuOf(lead()).length;
    if (!pages || selected().length !== 1) return;
    page = ((n % pages) + pages) % pages;
    tab = "build";
    lastMenu = null;
    refresh();
  }
  // The in-game interface's view of the battle (hud.js).
  match.hud = {
    sim,
    army: () => i,
    own,
    selected,
    lead,
    menuOf,
    showPage,
    stepStanding,
    arm,
    tab: () => tab,
    page: () => page,
    armed: () => armed,
    placing: () => placing,
    setTab(next) {
      tab = next;
      lastMenu = null;
      refresh();
    },
    disarm() {
      armed = "";
      refresh();
    },
    stop: () => order("stop"),
    build: (name, e) => buildPick(lead(), name, e),
    unbuild: (name, e) => buildDrop(lead(), name, e),
    queued: (name) => lead()?.builds?.filter((k) => k === name).length || 0,
    full: () => own().length >= c.limit,
    bank: () => sim.banks[i],
    colour: (army) =>
      taHud.colours[
        sim.colorOf?.(army) ??
          TEAM_FRAMES[c.mode === "campaign" ? (army ? 2 : 0) : army] ??
          0
      ],
    pointed: () => (hovered ? unitAt(hovered.at, hovered.scale) : null),
  };
  // A build picture's click: a factory queues one, five with Shift; a
  // builder starts placing. Its right click takes one off a factory's queue.
  function buildPick(u, name, e) {
    if (!u) return;
    if (!u.speed) order("build", [0, 0], { kind: name, queue: e.shiftKey });
    else {
      placing = name;
      refused = "";
      armed = "";
      refresh();
    }
  }
  function buildDrop(u, name, e) {
    if (u && !u.speed)
      order("unbuild", [0, 0], { kind: name, queue: e.shiftKey });
  }
  function begin() {
    taHud.begin(match.hud, c, sim.side(i)?.name);
    el("objective").textContent =
      sim.objective +
      " · " +
      (solo
        ? { campaign: "Campaign", skirmish: "Skirmish" }
        : {
            campaign: "Shared army",
            duel: "Deathmatch",
            skirmish: "Allied skirmish",
          })[c.mode];
    el("nextMission").hidden = true;
    const mission = /^(.*?)([0-9]+)$/.exec(p.map);
    const next =
      mission &&
      mission[1] + String(+mission[2] + 1).padStart(mission[2].length, "0");
    if (
      next &&
      c.mode === "campaign" &&
      seat === "host" &&
      Array.from(el("map").options).some((o) => o.value === next)
    ) {
      el("nextMission").onclick = async () => {
        await send("/end", {});
        if (game) return;
        el("map").value = next;
        await chooseMap();
      };
      match.next = true;
    }
    // The campaign's next mission, briefing and saved games (campaign.js).
    if (typeof campaignBegin === "function") campaignBegin(match, c);
    el("home").onclick = home;
    el("army").onclick = () =>
      select(selectable().filter((u) => u.speed && !u.t.commander));
    el("stop").onclick = () => order("stop");
    el("surrender").onclick = () => {
      if (sim.winner !== null) return;
      if (confirm(solo ? "Concede the battle?" : "Concede for your team?"))
        post({ ids: [], op: "surrender", point: [0, 0], kind: "" });
    };
    for (const op of ["move", "attack", "patrol", "guard"])
      el(op).onclick = () => arm(op);
    el("fireState").onclick = () => stepStanding("firestate");
    el("moveState").onclick = () => stepStanding("movestate");
    el("symbols").onclick = () => {
      symbols = !symbols;
      el("symbols").classList.toggle("on", symbols);
      atlas.repaint();
    };
    el("footnote").textContent = sim.fallback
      ? "Browser alpha · No unit files in these archives: a made-up roster drawn as symbols. Simplified rules."
      : sim.kind === "engine"
        ? "Browser alpha · Real units from your archives on the engine's own simulation: pathfinding, weapons, economy and computer player."
        : "Browser alpha · Real units, menus, pictures and models from your archives. Simplified movement, combat and economy. Campaign missions, briefings and saved games need the engine module.";
    // The engine's answer for the ghost's site came: draw it again.
    sim.siteChanged = () => placing && atlas.repaint();
    unitArt.changed = () => {
      lastMenu = null;
      atlas.repaint();
    };
    unitArt.preload();
    field.mount(() => atlas.repaint());
    home();
    const first =
      selectable().find((u) => u.t.commander) ||
      selectable().find((u) => u.speed);
    select(first ? [first] : []);
    poll();
  }
  function fmt(n) {
    return Math.floor(n).toLocaleString("en");
  }
  function refresh() {
    const a = selected(),
      u = lead(),
      b = sim.banks[i];
    for (const [name, value, cap] of [
      ["metal", b.m, b.mCap],
      ["energy", b.e, b.eCap],
      ["population", own().length, c.limit],
    ]) {
      const label = el(name),
        meter = el(name + "Fill");
      label.textContent = fmt(value) + (name === "population" ? "/" + cap : "");
      label.title = cap ? fmt(value) + " / " + fmt(cap) : fmt(value);
      meter.max = cap || Math.max(1, value);
      meter.value = value;
    }
    const making = u?.making
      ? " · building " +
        sim.typeOf(u.making.kind).title +
        " " +
        Math.floor(u.making.progress * 100) +
        "% (" +
        u.builds.length +
        ")"
      : "";
    el("picked").textContent =
      a.length > 1
        ? a.length + " units selected"
        : u
          ? u.title +
            (u.t.description ? " · " + u.t.description : "") +
            " · " +
            Math.ceil(u.hp) +
            "/" +
            u.max +
            (u.t.canAttack ? " · " + FIRE_STATES[u.fire] : "") +
            (u.speed ? " · " + MOVE_STATES[u.move] : "") +
            (u.selfd ? " · self-destruct " + Math.ceil(u.selfd / 10) : "") +
            making
          : "Select a unit";
    el("hint").textContent = placing
      ? (refused ? refused + " · " : "") +
        "Place " +
        sim.typeOf(placing).title +
        " · Shift places more · Right-click cancels"
      : armed
        ? armed.toUpperCase() +
          " · Click a target · Shift queues · Right-click cancels"
        : note;
    for (const op of ["move", "attack", "patrol", "guard"])
      el(op).classList.toggle("on", armed === op);
    const menu = a.length === 1 && tab === "build" ? menuOf(u) : [];
    const key = menu.length ? u.name + ":" + page + ":" + atlas.remastered : "";
    if (lastMenu !== key) {
      lastMenu = key;
      buildMenu(u, menu);
    }
    for (const btn of el("choices").querySelectorAll("[data-product]")) {
      const t = sim.typeOf(btn.dataset.product);
      const queued = u?.builds?.filter((k) => k === t.name).length || 0;
      btn.querySelector("b").textContent = queued ? String(queued) : "";
      btn.classList.toggle("placing", placing === t.name);
      btn.disabled = own().length >= c.limit;
    }
    field.panel(el("unitInfo"), u, a.length);
    taHud.refresh();
  }
  // The builder's menu page: the build pictures of the units it builds,
  // with their names, costs and build times. Left click: a factory queues
  // one, five with Shift; a builder starts placing. Right click takes one
  // (five) off a factory's queue (build.add, build.remove,
  // build.queue-modifier).
  function buildMenu(u, menu) {
    const box = el("choices");
    box.replaceChildren();
    if (!menu.length) return;
    page = Math.min(page, menu.length - 1);
    const pager = document.createElement("div");
    pager.className = "pager";
    const back = document.createElement("button"),
      ahead = document.createElement("button"),
      label = document.createElement("span");
    back.textContent = "◀";
    ahead.textContent = "▶";
    label.textContent = "Build " + (page + 1) + " / " + menu.length;
    back.onclick = () => showPage(page - 1);
    ahead.onclick = () => showPage(page + 1);
    pager.append(back, label, ahead);
    box.append(pager);
    for (const name of menu[page]) {
      const t = sim.typeOf(name);
      const btn = document.createElement("button"),
        cost = document.createElement("small"),
        count = document.createElement("b");
      btn.dataset.product = name;
      btn.title = t.title + (t.description ? " · " + t.description : "");
      const art = unitArt.picture(name, atlas.remastered, t.object);
      if (art) {
        const icon = document.createElement("canvas");
        icon.width = art.canvas.width;
        icon.height = art.canvas.height;
        icon.getContext("2d").drawImage(art.canvas, 0, 0);
        btn.append(icon);
      } else {
        const blank = document.createElement("i");
        blank.textContent = t.title;
        btn.append(blank);
      }
      const seconds = u.t.worker ? Math.ceil(t.buildTime / u.t.worker) : 0;
      cost.textContent = t.title;
      btn.title +=
        "\n" +
        fmt(t.metal) +
        " metal · " +
        fmt(t.energy) +
        " energy" +
        (seconds ? " · " + seconds + " s" : "");
      btn.append(count, cost);
      btn.onmouseenter = () => say(btn.title.replace("\n", " · "));
      btn.onclick = (e) => buildPick(u, name, e);
      btn.oncontextmenu = (e) => {
        e.preventDefault();
        buildDrop(u, name, e);
      };
      box.append(btn);
    }
  }
  async function poll() {
    if (game !== match) return;
    try {
      const r = await link.sync();
      if (!r || game !== match) return;
      if ((sim.settled ?? sim.tick) !== lastTick) {
        lastTick = sim.settled ?? sim.tick;
        if (sim.shots.length) lastShot = [lastTick, sim.shots.slice()];
      }
      // Units that died leave the selection.
      if (ids.some((id) => !sim.live(id)))
        ids = ids.filter((id) => sim.live(id));
      if (sim.winner === team && match.next) el("nextMission").hidden = false;
      paused = r.paused;
      taHud.turn(r);
      el("pause").textContent = paused ? "Resume" : "Pause";
      const drift = r.drift ?? link.lock.late;
      el("resync").hidden = drift === null || seat !== "host";
      el("lockNote").textContent =
        r.refused ||
        (drift !== null
          ? "Out of sync at tick " +
            drift +
            ": the two simulations differ. " +
            (seat === "host"
              ? "Resync replays the battle from its start on both computers."
              : "Waiting for the host to resync.")
          : "");
      const completed = sim.settled ?? sim.tick;
      const catchingUp = link.lock.limit - completed > 50;
      const time = clock(
        completed,
        r.rate ?? c.speed * 10,
        !(
          r.refused ||
          r.waiting ||
          paused ||
          r.held ||
          drift !== null ||
          catchingUp
        ),
        performance.now(),
      );
      el("result").textContent =
        sim.winner !== null
          ? sim.winner === team
            ? "Victory"
            : sim.winner === -1
              ? "Draw"
              : "Defeat"
          : r.refused
            ? "Cannot start"
            : drift !== null
              ? "Out of sync at tick " + drift
              : r.waiting
                ? "Waiting for player"
                : paused
                  ? "Paused"
                  : r.held && r.held !== seat
                    ? "Waiting for " +
                      (lastState?.names?.[r.held] || r.held) +
                      "’s computer"
                    : catchingUp
                      ? "Catching up…"
                      : time;
      refresh();
      atlas.repaint();
    } catch (e) {
      if (game === match) el("result").textContent = "Reconnecting…";
    }
    if (game === match && sim.winner === null) setTimeout(poll, 110);
  }
  // A unit's model, in the heading nearest its last move (the model faces
  // the bottom of the screen at heading 0 and turns clockwise with it), or
  // null when it is to be drawn as a symbol.
  function sprite(u, scale, finish) {
    if (symbols || scale < SYMBOL_SCALE || !u.t.known) return null;
    // On the engine, the model as the unit's script poses it (units.js),
    // the headings below until its first picture comes.
    if (u.engine?.poseWords) {
      const far = scale < POSE_NEAR_SCALE;
      const posed = unitArt.pose(
        u.id,
        u.t.object,
        teamFrame(u),
        u.engine,
        far ? 1 : 2,
        far ? POSE_FAR_EVERY : 0,
        performance.now(),
        finish,
      );
      if (posed) return { posed };
    }
    const art = unitArt.model(u.t.object, teamFrame(u));
    if (!art) return null;
    // The engine's own heading where it gives one: frame k is the model as
    // the engine's projection shows it at heading k (reader/units.cpp).
    const turn =
      u.engine?.heading !== undefined
        ? u.engine.heading * 2 * Math.PI
        : u.speed
          ? Math.atan2(-u.dx, u.dy)
          : 0;
    const heading =
      ((Math.round((turn / (2 * Math.PI)) * unitArt.HEADINGS) %
        unitArt.HEADINGS) +
        unitArt.HEADINGS) %
      unitArt.HEADINGS;
    return { art, heading };
  }
  // Whether the player's team sees each unit, as sim.visible decides, with
  // the team's units sorted into squares of the map so each unit is held
  // only to the viewers near it: the renderer's test for every unit every
  // frame.
  function seen() {
    if (!c.fog) return () => true;
    if (sim.kind === "engine") return (u) => sim.visible(u, i);
    const SQUARE = 256;
    const grid = new Map();
    let reach = 0;
    for (const u of sim.units)
      if (sim.team(u.i) === team) {
        const key = Math.floor(u.x / SQUARE) + ":" + Math.floor(u.y / SQUARE);
        if (!grid.has(key)) grid.set(key, []);
        grid.get(key).push(u);
        reach = Math.max(reach, u.sight);
      }
    const span = Math.ceil(reach / SQUARE);
    return (u) => {
      if (sim.team(u.i) === team) return true;
      const gx = Math.floor(u.x / SQUARE),
        gy = Math.floor(u.y / SQUARE);
      for (let a = gx - span; a <= gx + span; a++)
        for (let b = gy - span; b <= gy + span; b++)
          for (const w of grid.get(a + ":" + b) || [])
            if (sim.dist(u, w) <= w.sight ** 2) return true;
      return false;
    };
  }
  // Reuse one feathered contact patch across ground units. It is painted
  // only after the visibility, camera and sprite checks have passed.
  let contact;
  function shadow(ctx, x, y, radius) {
    if (!contact) {
      contact = document.createElement("canvas");
      contact.width = contact.height = 96;
      const g = contact.getContext("2d");
      const shade = g.createRadialGradient(48, 48, 0, 48, 48, 48);
      shade.addColorStop(0, "rgba(5,9,13,0.56)");
      shade.addColorStop(0.55, "rgba(5,9,13,0.35)");
      shade.addColorStop(1, "rgba(5,9,13,0)");
      g.fillStyle = shade;
      g.fillRect(0, 0, 96, 96);
    }
    ctx.drawImage(
      contact,
      x - radius * 1.1,
      y - radius * 0.36,
      radius * 2.5,
      radius * 1.3,
    );
  }
  function paint(ctx, mini, v) {
    const x = (u) => (u.x - v.x) * v.scale + (v.width ?? ctx.canvas.width) / 2,
      y = (u) => (u.y - v.y) * v.scale + (v.height ?? ctx.canvas.height) / 2;
    const ring = (u, r, color) => {
      ctx.strokeStyle = color;
      ctx.beginPath();
      ctx.arc(x(u), y(u), r, 0, Math.PI * 2);
      ctx.stroke();
    };
    ctx.save();
    ctx.lineWidth = 2;
    // The engine's own fog where it gives its sight grid (hud.js).
    if (c.fog && !taHud.fog(ctx, mini, v, p.world)) {
      ctx.fillStyle = "#06101bb0";
      ctx.fillRect(
        0,
        0,
        v.width ?? ctx.canvas.width,
        v.height ?? ctx.canvas.height,
      );
      ctx.globalCompositeOperation = "destination-out";
      ctx.fillStyle = "black";
      for (const u of sim.units)
        if (sim.team(u.i) === team) {
          ctx.beginPath();
          ctx.arc(x(u), y(u), u.sight * v.scale, 0, Math.PI * 2);
          ctx.fill();
        }
      ctx.globalCompositeOperation = "source-over";
    }
    if (sim.goal && c.mode === "campaign") {
      const beacon = { x: sim.goal[1], y: sim.goal[2] };
      ring(beacon, Math.max(14, sim.goal[3] * v.scale), "#ffcd59");
      mini.fillStyle = "#ffcd59";
      mini.fillRect(beacon.x * v.u - 4, beacon.y * v.v - 4, 8, 8);
    }
    const extractor = placing && hovered && sim.typeOf(placing).extracts;
    field.under(ctx, v, !!extractor);
    match.models = 0;
    match.posed = 0;
    if (sim.kind === "engine")
      unitArt.keepPosesOf(new Set(sim.units.map((u) => u.id)));
    // Buildings first, then units on the ground, then aircraft.
    const shown = seen(),
      chosenIds = new Set(ids);
    // Units off the view are only dotted on the minimap.
    const margin = 96 / v.scale,
      halfW = (v.width ?? ctx.canvas.width) / v.scale / 2 + margin,
      halfH = (v.height ?? ctx.canvas.height) / v.scale / 2 + margin;
    const order = sim.units
      .filter(shown)
      .sort(
        (a, b) =>
          (a.speed ? 1 : 0) +
            (a.t.flies ? 2 : 0) -
            ((b.speed ? 1 : 0) + (b.t.flies ? 2 : 0)) || a.y - b.y,
      );
    const onScreen = (u) =>
      Math.abs(u.x - v.x) <= halfW && Math.abs(u.y - v.y) <= halfH;
    let routeLeader = primary;
    if (chosenIds.size > MAX_ROUTES) {
      const routed = (u) =>
        chosenIds.has(u.id) && onScreen(u) && u.queue[0]?.x !== undefined;
      routeLeader = (
        order.find((u) => u.id === primary && routed(u)) ?? order.find(routed)
      )?.id;
    }
    for (const u of order) {
      const color =
        u.i === i ? "#75ffd6" : sim.team(u.i) === team ? "#80bfff" : "#ff786b";
      mini.fillStyle = color;
      mini.fillRect(u.x * v.u - 2, u.y * v.v - 2, 4, 4);
      if (!onScreen(u)) continue;
      const chosen = chosenIds.has(u.id);
      const finish = v.remastered ? 1 + (u.id % 4) : 0;
      const drawn = sprite(u, v.scale, finish);
      const half = Math.max(
        5,
        ((Math.max(...u.t.footprint) * 16) / 2) * v.scale,
      );
      if (drawn) {
        const { art, heading, posed } = drawn;
        if (!u.done) ctx.globalAlpha = 0.35 + 0.5 * u.progress;
        if (v.remastered && u.done && !u.t.flies) shadow(ctx, x(u), y(u), half);
        if (posed) {
          match.posed++;
          const k = v.scale / posed.samples;
          ctx.drawImage(
            posed.bitmap,
            x(u) - posed.originX * k,
            y(u) - posed.originY * k,
            posed.bitmap.width * k,
            posed.bitmap.height * k,
          );
        } else {
          const fw = art.canvas.width,
            fh = art.canvas.height / unitArt.HEADINGS,
            k = v.scale / unitArt.SAMPLES;
          const detail = finish && unitArt.heading(art, heading, finish);
          ctx.drawImage(
            detail || art.canvas,
            0,
            detail ? 0 : heading * fh,
            fw,
            fh,
            x(u) - art.originX * k,
            y(u) - art.originY * k,
            fw * k,
            fh * k,
          );
        }
        match.models++;
        // A faint ring of the army's colour under the model.
        ctx.globalAlpha = 0.4;
        ctx.lineWidth = 1;
        ring(u, half * 0.9, color);
        ctx.globalAlpha = 1;
        ctx.lineWidth = 2;
      } else
        symbol(
          ctx,
          u,
          x(u),
          y(u),
          Math.max(5, Math.min(18, v.scale * 12)) + (u.t.commander ? 4 : 0),
          color,
        );
      if (chosen) {
        // The game marks a selected unit with the corners of a box.
        const s = half + 3,
          arm = Math.max(3, s / 2.5);
        ctx.strokeStyle = "#fff";
        ctx.beginPath();
        for (const [sx, sy] of [
          [-1, -1],
          [1, -1],
          [1, 1],
          [-1, 1],
        ]) {
          const cx = x(u) + sx * s,
            cy = y(u) + sy * s;
          ctx.moveTo(cx - sx * arm, cy);
          ctx.lineTo(cx, cy);
          ctx.lineTo(cx, cy - sy * arm);
        }
        if (v.remastered) {
          ctx.save();
          ctx.lineWidth += 2;
          ctx.strokeStyle = "#071018cc";
          ctx.stroke();
          ctx.restore();
        }
        ctx.stroke();
        const next = showRoute(chosenIds.size, u.id, routeLeader) && u.queue[0];
        if (next && next.x !== undefined) {
          ctx.strokeStyle = "#acebd595";
          ctx.beginPath();
          ctx.moveTo(x(u), y(u));
          for (const o of u.queue)
            if (o.x !== undefined) ctx.lineTo(x(o), y(o));
          ctx.stroke();
        }
      }
      if (chosen || u.hp < u.max) {
        if (v.remastered) {
          ctx.fillStyle = "#050b11de";
          ctx.fillRect(x(u) - half - 1, y(u) - half - 8, 2 * half + 2, 5);
        }
        ctx.fillStyle = u.done
          ? v.remastered && u.hp < u.max / 4
            ? "#ff745b"
            : u.hp > u.max / 2
              ? "#5fe36b"
              : "#ffcd59"
          : "#9fd0ff";
        ctx.fillRect(
          x(u) - half,
          y(u) - half - 7,
          (2 * half * Math.max(0, u.hp)) / u.max,
          3,
        );
      }
    }
    taHud.paintWorld(ctx, mini, v);
    if (!field.effects && (sim.settled ?? sim.tick) - lastShot[0] < 3)
      for (const [a, b] of lastShot[1])
        if (sim.visible(a, i) && (b.id === undefined || sim.visible(b, i))) {
          ctx.beginPath();
          ctx.moveTo(x(a), y(a));
          ctx.lineTo(x(b), y(b));
          ctx.strokeStyle = "#ffdb74";
          ctx.stroke();
        }
    field.over(
      ctx,
      v,
      extractor
        ? { t: sim.typeOf(placing), extracts: true, at: hovered.at }
        : null,
    );
    // The structure being placed, on its 16-pixel squares: green where it
    // fits, red where it does not, as the game's cursorgrn and cursorred.
    if (placing && hovered) {
      const t = sim.typeOf(placing);
      const s = sim.site(t, hovered.at);
      const u = lead();
      // The engine's own test where it has answered (engine_sim.js
      // placeable): slopes, water and features the script cannot see.
      const fits = sim.blocked(s)
        ? false
        : sim.placeable
          ? sim.placeable(t, s)
          : true;
      ctx.fillStyle =
        fits === undefined ? "#ffcd5955" : fits ? "#3fd46a55" : "#ff505055";
      ctx.strokeStyle =
        fits === undefined ? "#ffcd59" : fits ? "#3fd46a" : "#ff5050";
      const left = (s.left - v.x) * v.scale + (v.width ?? ctx.canvas.width) / 2,
        top = (s.top - v.y) * v.scale + (v.height ?? ctx.canvas.height) / 2;
      ctx.fillRect(
        left,
        top,
        (s.right - s.left) * v.scale,
        (s.bottom - s.top) * v.scale,
      );
      ctx.strokeRect(
        left,
        top,
        (s.right - s.left) * v.scale,
        (s.bottom - s.top) * v.scale,
      );
      const art = !symbols && unitArt.model(t.object, TEAM_FRAMES[i] ?? 0);
      if (art) {
        const fw = art.canvas.width,
          fh = art.canvas.height / unitArt.HEADINGS,
          k = v.scale / unitArt.SAMPLES;
        ctx.globalAlpha = 0.55;
        ctx.drawImage(
          art.canvas,
          0,
          0,
          fw,
          fh,
          x(s) - art.originX * k,
          y(s) - art.originY * k,
          fw * k,
          fh * k,
        );
        ctx.globalAlpha = 1;
      }
      if (u)
        ring(u, (u.t.reach + (t.footprint[0] * 16) / 2) * v.scale, "#ffcd5988");
    }
    ctx.restore();
  }
  // The tactical symbol: a diamond for a commander, a square for a
  // structure, a circle for anything that moves, with a letter of its kind.
  function symbol(ctx, u, sx, sy, r, color) {
    ctx.save();
    ctx.translate(sx, sy);
    if (!u.done) ctx.globalAlpha = 0.5;
    ctx.fillStyle = "#101920";
    ctx.strokeStyle = color;
    ctx.beginPath();
    if (!u.speed) ctx.rect(-r, -r, r * 2, r * 2);
    else if (u.t.commander) {
      ctx.moveTo(0, -r);
      ctx.lineTo(r, 0);
      ctx.lineTo(0, r);
      ctx.lineTo(-r, 0);
      ctx.closePath();
    } else ctx.arc(0, 0, r, 0, Math.PI * 2);
    ctx.fill();
    ctx.stroke();
    ctx.fillStyle = color;
    ctx.font = "bold " + Math.max(9, r) + "px system-ui";
    ctx.textAlign = "center";
    const kind = u.t.fallback;
    ctx.fillText(
      {
        turret: "T",
        tank: "▰",
        airfield: "A",
        artillery: "↗",
        fighter: "✈",
        scout: "›",
        solar: "☼",
      }[kind] ||
        (u.t.commander
          ? "C"
          : u.t.flies
            ? "✈"
            : u.t.builder
              ? "B"
              : u.t.canAttack
                ? u.speed
                  ? "•"
                  : "T"
                : (kind || u.title || "?")[0].toUpperCase()),
      0,
      r * 0.34,
    );
    ctx.restore();
  }
  return match;
}

if (typeof module !== "undefined") module.exports = { battleClock, showRoute };
