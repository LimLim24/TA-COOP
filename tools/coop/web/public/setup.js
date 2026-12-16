// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
"use strict";
// The skirmish setup screen, as the game's (SKIRMISH.GUI, run by
// skirmish_ui in src/ui/frontend-state/src/skirmish_ui.cpp): the map list
// with the map's picture and description, the players with their sides,
// colours and teams, the computer players, the starting metal and energy,
// whether the game ends with a commander, mapping, line of sight and the
// computer's difficulty. The page's own controls for sides, difficulty,
// stock, unit cap, speed, victory and fog join the screen while it shows,
// so they keep working as before. Start gives the room the settings with
// the screen's skirmish block (battle.py, hud_room.py), and the engine's
// simulation seats each player from it (engine_sim.js skirmishLineup,
// bridge.cpp oa_web_start_skirmish). The page's globals (el, solo, seat,
// mapData, chooseMap) come from app.js; app.js calls extend.

const skirmishSetup = (() => {
  // The game's starting resources: 200 to 10000 a player, stepped by 500
  // (resource_minimum, resource_step, resource_maximum in
  // src/ui/frontend-state/include/oa/ui/frontend_state/skirmish_ui.hpp).
  const RESOURCES = [200, 500];
  for (let v = 1000; v <= 10000; v += 500) RESOURCES.push(v);
  // The most players a game seats, and the teams the screen offers.
  const MOST_PLAYERS = 10,
    TEAMS = 5;
  const SIDES = ["ARM", "CORE"];
  const COLOUR_NAMES = [
    "Blue",
    "Red",
    "White",
    "Green",
    "Navy",
    "Purple",
    "Yellow",
    "Black",
    "Sky",
    "Tan",
  ];
  // The rules' words, as the screen's buttons tell them (boolean_tooltip
  // and los_tooltip in skirmish_ui.cpp). The page's Victory control holds
  // whether the game ends with a commander.
  const RULES = {
    mapping: [
      [1, "Terrain is blacked out until explored."],
      [0, "Terrain is visible."],
    ],
    los: [
      [2, "Terrain elevations affect a unit's view."],
      [1, "Terrain elevations do not affect a unit's view."],
      [0, "All mapped terrain is visible."],
    ],
  };
  // The page's controls the screen takes in, by their select's id.
  const TAKEN = [
    "sideA",
    "sideB",
    "difficulty",
    "resources",
    "limit",
    "speed",
    "victory",
    "fog",
  ];

  // The people's colours and teams, and the computers' sides, colours and
  // teams; the people's sides are the page's sideA and sideB.
  const people = [
      [0, 0],
      [1, 0],
    ],
    computers = [["CORE", 2, 1]];
  const styles = ["Adaptive", "Blitz", "Fortress", "Industrialist", "Admiral"];
  const personalities = new WeakMap();
  const styleOf = (p) => personalities.get(p) || styles[0];
  const chosen = { adaptive: 1, metal: 1000, energy: 1000, mapping: 1, los: 1 };
  let node = null,
    home = null,
    drawnFor = "";

  const make = (tag, props = {}, ...children) => {
    const out = Object.assign(document.createElement(tag), props);
    out.append(...children);
    return out;
  };
  const select = (values, current, change, label) => {
    const box = make("select");
    box.setAttribute("aria-label", label);
    for (const [value, text] of values)
      box.append(make("option", { value: String(value), textContent: text }));
    box.value = String(current);
    box.onchange = () => change(box.value);
    return box;
  };

  // The most players the selected map seats: the largest of the counts
  // its numplayers names, held to the start positions its schemas give
  // (base_map_players in src/ui/map-browser/src/model.cpp; the engine seats
  // each player on a start of the schema chosen for the count). With no
  // map read yet, two.
  function seats() {
    const scenario = mapData?.scenario;
    if (!scenario) return 2;
    const starts = Math.max(0, ...scenario.schemas.map((s) => s.starts.length));
    const named = String(scenario.header.numplayers || "")
      .split(",")
      .map((v) => parseInt(v, 10))
      .filter((v) => v >= 2 && v <= MOST_PLAYERS);
    const most = named.length ? Math.max(...named) : starts;
    // A map that names neither leaves the count to the players.
    if (!starts && !most) return MOST_PLAYERS;
    return Math.max(2, Math.min(MOST_PLAYERS, starts || most, most || starts));
  }

  const humans = () => (solo ? 1 : 2);
  const sideOf = (at) => el(at ? "sideB" : "sideA").value;
  const lineup = () => [
    ...people.slice(0, humans()).map((p, at) => [sideOf(at), p[0], p[1]]),
    ...computers.map((p) => p.slice()),
  ];
  function freeColour() {
    const taken = lineup().map((p) => p[1]);
    for (let c = 0; c < MOST_PLAYERS; c++) if (!taken.includes(c)) return c;
    return 0;
  }
  const fogOn = () => el("fog").value === "on";
  const shows = () => el("mode").value === "skirmish" && seat === "host";

  // Why the players cannot start as they stand, or "".
  function problem() {
    const all = lineup();
    if (all.length < 2) return "Add a computer player.";
    if (new Set(all.map((p) => p[1])).size !== all.length)
      return "Each player needs a colour of its own.";
    if (new Set(all.map((p) => p[2])).size < 2)
      return "Put the players on at least two teams.";
    if (all.length > seats()) return "This map seats " + seats() + " players.";
    return "";
  }

  // Adds the screen's skirmish block to the settings app.js sends, or
  // throws why the players cannot start. Without fog every mapped cell is
  // in sight and the map is visible: line of sight permanent, no mapping.
  function extend(settings) {
    if (!shows() || settings.mode !== "skirmish") return settings;
    const why = problem();
    if (why) throw Error(why);
    const all = lineup();
    settings.skirmish = {
      players: all.slice(0, humans()),
      ai: all.slice(humans()),
      adaptive: !!chosen.adaptive,
      metal: chosen.metal,
      energy: chosen.energy,
      los: fogOn() ? chosen.los : 0,
      mapping: fogOn() ? chosen.mapping : 0,
    };
    if (chosen.adaptive && settings.difficulty === "Hard")
      settings.skirmish.styles = computers.map(styleOf);
    return settings;
  }

  function playerRow(label, side, colour, team, change, remove) {
    const row = make("tr");
    const swatch = make("i", { className: "swatch" });
    swatch.style.background = taHud.colours[colour];
    row.append(
      make("th", { scope: "row", textContent: label }),
      make("td", {}, side),
      make(
        "td",
        {},
        swatch,
        select(
          COLOUR_NAMES.map((name, c) => [c, name]),
          colour,
          (v) => change(1, +v),
          label + " colour",
        ),
      ),
      make(
        "td",
        {},
        select(
          Array.from({ length: TEAMS }, (_, t) => [t, "Team " + (t + 1)]),
          team,
          (v) => change(2, +v),
          label + " team",
        ),
      ),
    );
    const cell = make("td");
    if (remove)
      cell.append(
        make("button", {
          type: "button",
          className: "remove",
          textContent: "×",
          title: "Remove " + label,
          onclick: remove,
        }),
      );
    row.append(cell);
    return row;
  }

  function mapInfo() {
    const box = make("div", { className: "mapinfo" });
    const preview = make("canvas", { id: "setupPreview" });
    const source = el("minimap");
    if (source && !source.hidden && source.width) {
      preview.width = source.width;
      preview.height = source.height;
      preview.getContext("2d").drawImage(source, 0, 0);
    }
    const lines = make("dl");
    const h =
      mapData?.map === el("map").value ? mapData.scenario?.header : null;
    const add = (term, value) =>
      value &&
      lines.append(
        make("dt", { textContent: term }),
        make("dd", { textContent: value }),
      );
    add("Map", mapData?.missionName || el("map").value);
    add("Description", h?.missiondescription);
    add("Planet", mapData?.planet);
    add("Size", mapData?.mapSize);
    add("Players", h?.numplayers);
    add("Seats", String(seats()));
    if (h?.minwindspeed || h?.maxwindspeed)
      add("Wind", (h.minwindspeed || 0) + "–" + (h.maxwindspeed || 0));
    add("Tidal", h?.tidalstrength);
    add("Gravity", h?.gravity);
    box.append(preview, lines);
    return box;
  }

  // The page's controls go into the screen while it shows, and back to
  // their place when it does not.
  function takeControls(into) {
    for (const id of TAKEN) {
      const label = el(id).closest("label");
      if (into) into.append(label);
      else if (label.parentElement !== home) home.append(label);
    }
  }

  // Redraws when something it shows changed: the room's state comes every
  // second or two, and a redraw would close a list the player has open.
  function render() {
    if (!node) return;
    const on = shows();
    const key = JSON.stringify([
      on,
      solo,
      el("map").value,
      el("map").options.length,
      el("minimap").dataset.map,
      mapData?.map,
      el("sideA").value,
      el("sideB").value,
      el("fog").value,
      el("difficulty").value,
      people,
      computers,
      chosen,
    ]);
    if (key === drawnFor) return;
    drawnFor = key;
    node.hidden = !on;
    if (!on) {
      takeControls(null);
      return;
    }
    computers.splice(Math.max(1, seats() - humans()));

    const maps = make("select", { id: "setupMaps", size: 8 });
    maps.setAttribute("aria-label", "Maps");
    // A mission map has no multiplayer schema, so the engine cannot start
    // a skirmish on it (worker.js skirmishMaps): it is named as such.
    const marked = Array.from(el("map").options).some(
      (o) => o.dataset.skirmish,
    );
    for (const option of el("map").options)
      if (!option.dataset.missing)
        maps.append(
          make("option", {
            value: option.value,
            textContent:
              marked && !option.dataset.skirmish
                ? option.value + "  (mission map)"
                : option.value,
          }),
        );
    maps.value = el("map").value;
    maps.onchange = async () => {
      el("map").value = maps.value;
      await chooseMap();
    };

    const table = make("table", { className: "players" });
    table.append(
      make(
        "tr",
        {},
        ...["Player", "Side", "Colour", "Team", ""].map((t) =>
          make("th", { textContent: t }),
        ),
      ),
    );
    for (let at = 0; at < humans(); at++) {
      const label = at ? "Guest" : solo ? "You" : "Host";
      const side = select(
        SIDES.map((s) => [s, s]),
        sideOf(at),
        (v) => {
          el(at ? "sideB" : "sideA").value = v;
          render();
        },
        label + " side",
      );
      table.append(
        playerRow(label, side, people[at][0], people[at][1], (k, v) => {
          people[at][k - 1] = v;
          render();
        }),
      );
    }
    computers.forEach((p, at) => {
      const label = "Computer " + (at + 1);
      const side = select(
        SIDES.map((s) => [s, s]),
        p[0],
        (v) => {
          p[0] = v;
          render();
        },
        label + " side",
      );
      table.append(
        playerRow(
          label,
          chosen.adaptive && el("difficulty").value === "Hard"
            ? make(
                "span",
                {},
                side,
                " ",
                select(
                  styles.map((s) => [s, s]),
                  styleOf(p),
                  (v) => personalities.set(p, v),
                  label + " tactics",
                ),
              )
            : side,
          p[1],
          p[2],
          (k, v) => {
            p[k] = v;
            render();
          },
          computers.length > 1
            ? () => {
                computers.splice(at, 1);
                render();
              }
            : null,
        ),
      );
    });
    const add = make("button", {
      type: "button",
      id: "setupAdd",
      textContent: "Add computer",
      disabled: humans() + computers.length >= seats(),
      onclick: () => {
        computers.push([
          sideOf(0) === "ARM" ? "CORE" : "ARM",
          freeColour(),
          1 + (computers.length % (TEAMS - 1)),
        ]);
        render();
      },
    });

    const rule = (id, label, list, key, disabled = false) => {
      const box = select(
        list,
        chosen[key],
        (v) => {
          chosen[key] = +v;
          render();
        },
        label,
      );
      box.id = id;
      box.disabled = disabled;
      return make("label", {}, label, box);
    };
    const amounts = RESOURCES.map((v) => [v, String(v)]);
    // Everything read from the page's controls is read before they move.
    const fog = fogOn(),
      info = mapInfo(),
      why = problem();
    const controls = make("div", { className: "rules" });
    controls.append(
      rule(
        "setupAI",
        "Computer style",
        [
          [1, "Adaptive"],
          [0, "Classic"],
        ],
        "adaptive",
        !computers.length,
      ),
      rule("setupMetal", "Metal", amounts, "metal"),
      rule("setupEnergy", "Energy", amounts, "energy"),
      rule("setupMapping", "Mapping", RULES.mapping, "mapping", !fog),
      rule("setupLos", "Line of sight", RULES.los, "los", !fog),
    );
    // The page's controls join the screen's, in their own order first.
    const taken = make("div", { className: "rules" });
    takeControls(taken);
    node.replaceChildren(
      make("h3", { textContent: "Skirmish" }),
      make("div", { className: "maps" }, maps, info),
      table,
      add,
      taken,
      controls,
      make("p", { className: "why", textContent: why }),
    );
  }

  return {
    // Called once the page's scripts have run.
    init() {
      const options = el("setup").querySelector(".options");
      home = options;
      node = make("section", { id: "skirmishSetup", hidden: true });
      el("setup").insertBefore(node, options);
      for (const id of ["map", "minimap"])
        new MutationObserver(() => render()).observe(el(id), {
          attributes: true,
          childList: true,
        });
      for (const id of ["mode", "sideA", "sideB", "fog", "difficulty"])
        el(id).addEventListener("change", () => render());
      // The page's resources set both amounts, as before the screen.
      el("resources").addEventListener("change", () => {
        chosen.metal = chosen.energy = +el("resources").value;
        render();
      });
      // The room's state settles who is host and whether it is single
      // player; the start button follows it.
      new MutationObserver(() => render()).observe(el("start"), {
        attributes: true,
        attributeFilter: ["disabled"],
      });
      render();
    },
    extend,
    render,
    problem,
    seats,
    people,
    computers,
    chosen,
  };
})();
skirmishSetup.init();
