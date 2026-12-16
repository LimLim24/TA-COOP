// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The engine's simulation behind a small C interface, for the browser page.
// One match at a time: a skirmish on a map from the player's game folder,
// a campaign mission, or the scripted scene of match.cpp, which needs no
// game data. The page gives orders for units, steps the match a tick at a
// time and reads back each frame what it draws: units, shots, features,
// each player's economy, the outcome and the match-state digest.
//
// The folder holds the player's archives under their own names. In the
// browser they are files the page reads from its origin-private storage;
// under Node they are the game folder itself. Either way the engine mounts
// the folder as the game mounts an installation.
//
// The load follows mission.cpp, and so the game's start in its order: the
// map, features, weapons and units, the players, the mission's units or
// each skirmish player's commander, then the computer players. It leaves
// out what the page does not use: no mod profile, no rule keys, no sound
// and no feature drawing. Every unit stays buildable, except in a mission
// started as the game's campaign start does (campaign.cpp).

#include "bridge.hpp"

namespace oa_web {

Session session;

int32_t fail(const std::string& message) {
    session.error = message;
    return -1;
}

int32_t bits_of(float value) {
    int32_t word;
    std::memcpy(&word, &value, sizeof word);
    return word;
}

sim::ground_orders::Point point_at(int32_t x, int32_t z) {
    return {x * 65536, 0, z * 65536};
}

bool live(const World& world, uint32_t unit) {
    return unit != 0 && unit < world.unit_slot_count &&
           (world.units[unit].flags & OA_UNIT_FLAG_LIVE) != 0 && world.units[unit].type_index != 0;
}

} // namespace oa_web

using namespace oa_web;

/// Names the folder the player's archives are in. Nothing is read yet.
///
/// @param folder the folder, as the module's file system sees it
/// @return 0
OA_WEB_EXPORT int32_t oa_web_open(const char* folder) {
    session.clear();
    session.folder = folder;
    return 0;
}

/// Starts match.cpp's scene, which needs no game data.
///
/// @return 0, or -1 with oa_web_error set
OA_WEB_EXPORT int32_t oa_web_start_scene() {
    session.clear();
    session.error.clear();
    session.scene = std::make_unique<Scene>();
    if (const char* fault = session.scene->match->fault())
        return fail(fault);
    session.types = session.scene->types;
    session.begin(*session.scene->match, session.scene->type_names);
    return 0;
}

/// Creates a unit in match.cpp's scene, as its program does before its first
/// tick.
///
/// @return the unit's slot, or 0
OA_WEB_EXPORT int32_t oa_web_scene_spawn(int32_t player, int32_t type, int32_t x, int32_t z) {
    if (!session.scene)
        return 0;
    auto* slot = session.scene->match->create(
        {static_cast<uint8_t>(player),
         static_cast<uint16_t>(type),
         {static_cast<uint32_t>(x) << 16, 0, static_cast<uint32_t>(z) << 16},
         true,
         1,
         0}
    );
    session.refresh_digest();
    return slot != nullptr && slot->unit != nullptr ? slot->unit_index : 0;
}

/// Starts the animation scene: match.cpp's scene with its tank made the
/// walker of animation_scene.hpp, whose script moves, turns, hides and shows
/// its pieces, and walkers standing for player 0 in rows of
/// animation_row_walkers, animation_walker_spacing map pixels apart.
///
/// @param walkers how many walkers stand, 1 to animation_walker_limit
/// @return 0, or -1 with oa_web_error set
OA_WEB_EXPORT int32_t oa_web_start_animation_scene(int32_t walkers) {
    session.clear();
    session.error.clear();
    session.scene = std::make_unique<Scene>(true);
    if (session.scene->walker == nullptr)
        return fail("the walker's model does not load");
    if (const char* fault = session.scene->match->fault())
        return fail(fault);
    session.types = session.scene->types;
    session.begin(*session.scene->match, session.scene->type_names);
    walkers = std::clamp<int32_t>(walkers, 1, animation_walker_limit);
    for (int32_t walker = 0; walker < walkers; ++walker)
        if (oa_web_scene_spawn(
                0,
                scene_tank_type,
                animation_walker_spacing * (1 + walker % animation_row_walkers),
                animation_walker_spacing * (1 + walker / animation_row_walkers)
            ) == 0)
            return fail("cannot place a walker");
    return 0;
}

/// Starts a campaign mission from the open folder.
///
/// @param campaign the campaign's name as the game lists it ("Arm Campaign"),
///     or empty to find the mission by its map
/// @param mission the mission's name or number, empty for the first; or,
///     with no campaign, the mission's map ("AC02")
/// @param difficulty 0 easy, 1 medium, 2 hard
/// @param seed the match's random seed
/// @param flags start_computer_players and start_as_game
/// @return 0, or -1 with oa_web_error set
OA_WEB_EXPORT int32_t oa_web_start_mission(
    const char* campaign, const char* mission, int32_t difficulty, uint32_t seed, int32_t flags
) {
    next_skirmish_rules.reset();
    return start_loaded([&](Loaded& game) {
        game.select_mission(campaign, mission, difficulty);
        game.load_map();
        game.load_weapons();
        game.load_units();
        game.build_match(
            static_cast<uint16_t>(
                game.campaign.units_per_player > 0 ? game.campaign.units_per_player
                                                   : default_unit_limit
            ),
            seed
        );
        game.match->set_difficulty(difficulty);
        if (flags & start_computer_players)
            game.seat_computer_players(true);
        // The game rebuilds the sight grids before the mission's units stand.
        if (flags & start_as_game)
            game.match->reset_sight_buffers(true);
        game.seat_mission();
        if (flags & start_as_game)
            game.match->finish_load();
    });
}

/// Starts a skirmish on a map from the open folder.
///
/// @param map the map's name, without folder or extension
/// @param seats per player, from player 0: status (0 none, 1 local, 2
///     computer, 3 another person), side, start position and alliance
/// @param seat_count players in `seats`, at most 10
/// @param metal each player's starting metal
/// @param energy each player's starting energy
/// @param unit_limit units each player may have
/// @param difficulty the computer players' difficulty, 0 to 2
/// @param seed the match's random seed
/// @param flags start_computer_players and start_as_game
/// @return 0, or -1 with oa_web_error set
OA_WEB_EXPORT int32_t oa_web_start_skirmish(
    const char* map,
    const int32_t* seats,
    int32_t seat_count,
    int32_t metal,
    int32_t energy,
    int32_t unit_limit,
    int32_t difficulty,
    uint32_t seed,
    int32_t flags
) {
    if (seat_count < 1 || seat_count > OA_PLAYER_COUNT)
        return fail("a skirmish seats 1 to 10 players");
    std::vector<SkirmishSeat> table(static_cast<std::size_t>(seat_count));
    for (std::size_t player = 0; player < table.size(); ++player)
        table[player] = {
            seats[player * 4], seats[player * 4 + 1], seats[player * 4 + 2], seats[player * 4 + 3]
        };
    const int32_t seated = static_cast<int32_t>(std::count_if(
        table.begin(), table.end(), [](const SkirmishSeat& seat) { return seat.status != 0; }
    ));
    return start_loaded([&](Loaded& game) {
        game.select_map(map, seated, difficulty);
        game.load_map();
        game.load_weapons();
        game.load_units();
        const auto limit =
            static_cast<uint16_t>(std::clamp(unit_limit, 1, int32_t{default_unit_limit}));
        game.build_match(limit, seed);
        // The game keeps the skirmish's unit limit in the setting a save
        // writes as "maxunits", so that its load builds the same unit pool.
        game.match->state().game.max_units_setting = limit;
        game.match->set_difficulty(difficulty);
        if (flags & start_computer_players)
            game.seat_computer_players(false);
        game.seat_skirmish(table, metal, energy);
        // The game rebuilds the sight grids once every commander stands.
        if (flags & start_as_game) {
            game.match->reset_sight_buffers(true);
            game.match->finish_load();
        }
        if (flags & start_keep_contacts) {
            const uint8_t viewpoint = game.match->sight().viewpoint_player;
            for (std::size_t player = 0; player < table.size(); ++player)
                if ((table[player].status == OA_PLAYER_STATUS_LOCAL ||
                     table[player].status == OA_PLAYER_STATUS_MIRRORED) &&
                    player != viewpoint)
                    game.match->keep_player_contacts(static_cast<uint8_t>(player), true);
        }
        next_skirmish_rules.reset();
    });
}

/// Sets the rules the next skirmish plays under, as the game's skirmish
/// setup keeps them (skirmish_ui in src/ui/frontend-state): whether the
/// game ends with a commander, mapping, line of sight and its kind (1 for
/// terrain elevations affecting a unit's view). They become the session
/// record the match reads its visibility rules from.
///
/// @param commander_death 1 when a commander's death ends the game
/// @param mapping 1 when terrain is blacked out until explored
/// @param line_of_sight 1 for line of sight, 0 for permanent
/// @param los_type 1 for elevations affecting the view, 0 for circular
OA_WEB_EXPORT void oa_web_skirmish_rules(
    int32_t commander_death, int32_t mapping, int32_t line_of_sight, int32_t los_type
) {
    next_skirmish_rules = std::array<int32_t, session_rule_words>{
        commander_death & 1, mapping & 1, line_of_sight & 1, los_type & 1
    };
}

/// The match's visibility rules: mapping 1, line of sight 2, elevations 4.
OA_WEB_EXPORT int32_t oa_web_visibility() {
    return session.match != nullptr ? session.match->state().game.visibility_flags : 0;
}

/// Writes one player's view of the sight grid, a byte a sight cell row by
/// row: sight_cell_seen where the player's count of the stamps seeing it is
/// not zero, read as the player is shown it, and sight_cell_mapped where
/// its bit of the mapped word is set. The bytes stay valid until the next
/// call.
///
/// @param player the player, 0 to 9
/// @return the bytes, or null with no match or no such player
OA_WEB_EXPORT const uint8_t* oa_web_sight(int32_t player) {
    if (session.match == nullptr || player < 0 || player >= OA_PLAYER_COUNT)
        return nullptr;
    const auto& grid = session.match->sight();
    const auto coverage = session.match->player_coverage(static_cast<uint8_t>(player));
    const std::size_t cells = static_cast<std::size_t>(std::max(0, grid.width)) *
                              static_cast<std::size_t>(std::max(0, grid.height));
    session.sight.assign(cells, 0);
    const auto own = static_cast<uint16_t>(1u << player);
    for (std::size_t cell = 0; cell < cells; ++cell) {
        uint8_t bits = 0;
        if (cell < coverage.size() &&
            sim::visibility_state::count_in_sight(
                coverage[cell], sim::visibility_state::SightReading::player
            ))
            bits |= sight_cell_seen;
        if (cell < grid.player_bits.size() && (grid.player_bits[cell] & own) != 0)
            bits |= sight_cell_mapped;
        session.sight[cell] = bits;
    }
    return session.sight.data();
}

/// The sight grid's width in cells, each two map cells across.
OA_WEB_EXPORT int32_t oa_web_sight_width() {
    return session.match != nullptr ? session.match->sight().width : 0;
}

/// The sight grid's height in cells.
OA_WEB_EXPORT int32_t oa_web_sight_height() {
    return session.match != nullptr ? session.match->sight().height : 0;
}

/// The last failure's sentence, in English, for the log.
OA_WEB_EXPORT const char* oa_web_error() {
    return session.error.c_str();
}

/// Gives one unit an order.
///
/// Refused, and nothing done, when the unit is not a live, finished unit of
/// the player, or a named target is not live.
///
/// @param player the player giving the order
/// @param order an Order
/// @param unit the unit's slot
/// @param target a unit slot, 0 for none
/// @param x the point's x in map pixels
/// @param z the point's z in map pixels
/// @param parameter a type for build orders, a count for a factory, a
///     standing order's value
/// @param queue whether the order follows the unit's others (Shift)
/// @return 1 when the order was given, else 0
OA_WEB_EXPORT int32_t oa_web_order(
    int32_t player,
    int32_t order,
    int32_t unit,
    int32_t target,
    int32_t x,
    int32_t z,
    int32_t parameter,
    int32_t queue
) {
    if (session.match == nullptr)
        return 0;
    auto& match = *session.match;
    const World& world = match.state();
    if (!live(world, static_cast<uint32_t>(unit)))
        return 0;
    const Unit& record = world.units[unit];
    if (record.owner_index != player || record.build_remaining > 0.0F)
        return 0;
    if (target != 0 && !live(world, static_cast<uint32_t>(target)))
        return 0;
    const auto id = static_cast<uint16_t>(unit);
    const auto aim = static_cast<uint16_t>(target);
    const bool queued = queue != 0;
    const auto at = point_at(x, z);
    const bool is_type = parameter > 0 && static_cast<uint32_t>(parameter) < world.unit_def_count;
    switch (order) {
    case order_move:
        if (!match.takes_move_order(id))
            return 0;
        match.issue_ground_move(id, at, queued);
        return 1;
    case order_stop:
        match.issue_stop(id);
        return 1;
    case order_patrol:
        match.issue_patrol(id, at, queued);
        return 1;
    case order_repair_patrol:
        match.issue_repair_patrol(id, at, queued);
        return 1;
    case order_attack:
        if (target == 0 || target == unit)
            return 0;
        return match.issue_attack_command(id, aim, queued, &at) ? 1 : 0;
    case order_attack_ground:
        return match.issue_attack_ground(id, at, queued) != nullptr ? 1 : 0;
    case order_guard:
        if (target == 0 || target == unit)
            return 0;
        match.issue_guard(id, aim, queued);
        return 1;
    case order_build:
        if (!is_type)
            return 0;
        match.issue_mobile_build(id, static_cast<uint16_t>(parameter), at, queued);
        return 1;
    case order_factory_add:
    case order_factory_remove: {
        if (!is_type)
            return 0;
        const int32_t count = std::clamp(queue != 0 ? 5 : 1, 1, 100);
        match.change_queued_count(
            id,
            session.building_build_kind,
            static_cast<uint16_t>(parameter),
            order == order_factory_add ? count : -count
        );
        return 1;
    }
    case order_fire_state:
    case order_move_state:
        if (parameter < 0 || parameter > 2)
            return 0;
        match.issue_state_order(
            id,
            order == order_fire_state ? session.fire_order_kind : session.move_order_kind,
            parameter
        );
        return 1;
    case order_self_destruct:
        match.toggle_self_destruct(std::span<const uint16_t>(&id, 1));
        return 1;
    case order_reclaim:
        if (target == 0 || target == unit)
            return 0;
        match.issue_reclaim(id, aim, queued);
        return 1;
    case order_reclaim_feature:
        match.issue_feature_reclaim(id, at, queued);
        return 1;
    case order_repair:
        if (target == 0 || target == unit)
            return 0;
        if (world.units[target].build_remaining > 0.0F)
            match.issue_help_build(id, aim, queued);
        else
            match.issue_repair(id, aim, queued);
        return 1;
    case order_dgun:
        match.issue_attack_special(id, at, queued, aim);
        return 1;
    case order_capture:
        if (target == 0 || target == unit)
            return 0;
        match.issue_capture(id, aim, queued);
        return 1;
    case order_activate:
        match.toggle_activation(id, static_cast<uint8_t>(parameter != 0 ? parameter : 1));
        return 1;
    default:
        return 0;
    }
}

/// Plays ticks of the match.
///
/// @param ticks ticks to play, at 30 a second
/// @return 0, or -1 when the match faulted (oa_web_error says how)
OA_WEB_EXPORT int32_t oa_web_step(int32_t ticks) {
    if (session.match == nullptr)
        return fail("no match is running");
    auto& match = *session.match;
    for (int32_t step = 0; step < ticks; ++step) {
        match.simulation().tick = session.clock++;
        match.tick();
        if (const char* fault = match.fault()) {
            session.refresh_digest();
            return fail(std::string("the match faulted: ") + fault);
        }
        // A save's resume image that did not fit leaves the match as the
        // save's 3.1c sections restored it, part put back; say so once.
        if (const char* fault = match.resume_fault();
            fault != nullptr && !session.resume_reported) {
            session.resume_reported = true;
            session.refresh_digest();
            return fail(std::string("the save's resume image did not fit: ") + fault);
        }
    }
    session.refresh_digest();
    return 0;
}

/// The match-state digest after the last tick, high and low 32 bits: the
/// digest a saved game carries (src/sim/state-hash), the same in every build.
OA_WEB_EXPORT uint32_t oa_web_digest_high() {
    return static_cast<uint32_t>(session.digest >> 32);
}

OA_WEB_EXPORT uint32_t oa_web_digest_low() {
    return static_cast<uint32_t>(session.digest);
}

/// The match's game tick.
OA_WEB_EXPORT int32_t oa_web_tick() {
    return session.match != nullptr ? static_cast<int32_t>(session.match->state().game.tick) : 0;
}

/// The local player's outcome: 0 the match goes on, 1 victory, 2 defeat,
/// as sim::scenario::Outcome numbers them.
OA_WEB_EXPORT int32_t oa_web_outcome() {
    return session.match != nullptr ? static_cast<int32_t>(session.match->outcome()) : 0;
}

/// The number of unit types, type 0 included, which is none.
OA_WEB_EXPORT int32_t oa_web_type_count() {
    return session.type_names != nullptr ? static_cast<int32_t>(session.type_names->size()) : 0;
}

/// A type's unit name, as its unit file gives it.
OA_WEB_EXPORT const char* oa_web_type_name(int32_t type) {
    if (session.type_names == nullptr || type < 0 ||
        static_cast<std::size_t>(type) >= session.type_names->size())
        return "";
    return (*session.type_names)[static_cast<std::size_t>(type)].c_str();
}

/// A weapon's section name in its weapon file, as a shot names it.
///
/// @param weapon the shot's weapon reference (World's weapon tables)
/// @return the name, or "" for none
OA_WEB_EXPORT const char* oa_web_weapon_key(int32_t weapon) {
    if (session.match == nullptr || weapon <= 0)
        return "";
    const World& world = session.match->state();
    const WeaponDef* def = world_weapon_def(&world, static_cast<oa_ref32>(weapon));
    if (def == nullptr)
        return "";
    session.text.assign(def->key, strnlen(def->key, sizeof def->key));
    return session.text.c_str();
}

/// A feature type's name, as its feature file gives it.
OA_WEB_EXPORT const char* oa_web_feature_name(int32_t feature) {
    if (session.match == nullptr)
        return "";
    const World& world = session.match->state();
    if (feature < 0 || static_cast<uint32_t>(feature) >= world.feature_def_count)
        return "";
    session.text.assign(
        world.feature_defs[feature].name,
        strnlen(world.feature_defs[feature].name, sizeof world.feature_defs[feature].name)
    );
    return session.text.c_str();
}

/// Tells whether a player may place a building of a type centred on a
/// point now, as the build ghost tells it: the yard map against the plots
/// under it, and the units and claimed plots the player can see.
///
/// @param player the placing player, or -1 for the simulation's own test
/// @param type the building's type
/// @param x the point's x in map pixels
/// @param z the point's z in map pixels
/// @return 1 when the site is accepted, else 0
OA_WEB_EXPORT int32_t oa_web_site_clear(int32_t player, int32_t type, int32_t x, int32_t z) {
    if (session.match == nullptr)
        return 0;
    const World& world = session.match->state();
    if (type <= 0 || static_cast<uint32_t>(type) >= world.unit_def_count)
        return 0;
    const UnitDef& def = world.unit_defs[type];
    const int32_t cell_x = (x - def.footprint_x * OA_MAP_CELL_PIXELS / 2 + OA_MAP_CELL_PIXELS / 2) /
                           OA_MAP_CELL_PIXELS;
    const int32_t cell_z = (z - def.footprint_z * OA_MAP_CELL_PIXELS / 2 + OA_MAP_CELL_PIXELS / 2) /
                           OA_MAP_CELL_PIXELS;
    const uint8_t placing = player < 0 || player >= OA_PLAYER_COUNT
                                ? sim::match_runtime::Match::no_placing_player
                                : static_cast<uint8_t>(player);
    return session.match->building_site(static_cast<uint16_t>(type), cell_x, cell_z, 0, placing)
                   .has_value()
               ? 1
               : 0;
}

/// The map's size in pixels, width then height.
OA_WEB_EXPORT int32_t oa_web_map_width() {
    return session.match != nullptr
               ? static_cast<int32_t>(session.match->state().game.map_width) * OA_MAP_CELL_PIXELS
               : 0;
}

OA_WEB_EXPORT int32_t oa_web_map_height() {
    return session.match != nullptr
               ? static_cast<int32_t>(session.match->state().game.map_height) * OA_MAP_CELL_PIXELS
               : 0;
}

/// Writes what the page draws this frame into a buffer of 32-bit words and
/// returns where it is; the words stay valid until the next call. Floats
/// are stored as their bits. Positions are in map pixels unless said.
///
/// Header (header_words): version, game tick, outcome, units, shots,
/// features (0 unless asked for), players (10), pieces, digest high,
/// digest low, unit record words, piece record words.
/// Then per player (player_words): present, status, metal, energy, metal
/// storage, energy storage, metal produced and energy produced in the last
/// second, metal and energy asked for in it.
/// Then per unit (unit_words): slot, type, owner, x, y, z (16.16), heading
/// (65536 a turn, 0 facing down the map), health, maximum health, build
/// remaining (1 a new frame, 0 finished), state bits, standing fire order,
/// standing move order, the factory building it (0 none), its self-destruct
/// count, the head order's kind and target, route points, up to
/// route_points (x, z), factory queue entries, up to queue_entries (type,
/// count), pieces, the first piece's index and their count, the head
/// order's first parameter (the type a builder builds) and phase, the
/// players shown the unit and the players whose radar or sonar holds it (a
/// bit a player), and the unit's bank and pitch (65536 a turn), which with
/// the heading turn its model's root piece (update_model_transforms of
/// src/present/model).
/// Then per shot (projectile_words): x, y, z, velocity x and z (16.16 a
/// tick), owner, target x and z, its weapon (oa_web_weapon_key), where it
/// was fired (x and z) and the game tick it was fired at.
/// Then per feature (feature_words): cell x, cell z, feature type.
/// Then per piece (piece_words): translation x, y, z (16.16), rotations
/// xy, xz and yz (65536 a turn), flags, the model object's index.
///
/// @param flags want_features and want_pieces
/// @return the buffer, or null when no match is running
OA_WEB_EXPORT const int32_t* oa_web_snapshot(int32_t flags) {
    if (session.match == nullptr)
        return nullptr;
    auto& match = *session.match;
    const World& world = match.state();
    auto& out = session.snapshot;
    out.assign(header_words, 0);
    out.reserve(
        header_words + OA_PLAYER_COUNT * player_words + world.unit_slot_count * unit_words +
        world.projectile_capacity * projectile_words + world.feature_def_count * feature_words
    );
    out[0] = snapshot_version;
    out[1] = static_cast<int32_t>(world.game.tick);
    out[2] = static_cast<int32_t>(match.outcome());
    out[6] = OA_PLAYER_COUNT;
    out[8] = static_cast<int32_t>(session.digest >> 32);
    out[9] = static_cast<int32_t>(session.digest);
    out[10] = unit_words;
    out[11] = piece_words;
    for (uint8_t player = 0; player < OA_PLAYER_COUNT; ++player) {
        const Player& record = world.game.players[player];
        const auto& seat = match.simulation().players[player];
        out.push_back(seat.present ? 1 : 0);
        out.push_back(seat.status);
        out.push_back(bits_of(record.metal));
        out.push_back(bits_of(record.energy));
        out.push_back(bits_of(record.metal_storage));
        out.push_back(bits_of(record.energy_storage));
        out.push_back(bits_of(player_metal_produced(&record)));
        out.push_back(bits_of(player_energy_produced(&record)));
        out.push_back(bits_of(player_metal_requested(&record)));
        out.push_back(bits_of(player_energy_requested(&record)));
    }
    // A factory's product: the frame standing in its yard while its head
    // order builds that type.
    std::vector<uint16_t> builder_of(world.unit_slot_count, 0);
    std::array<sim::match_runtime::Match::OrderRecordView, 16> orders{};
    for (uint32_t index = 1; index < world.unit_slot_count; ++index) {
        if (!live(world, index) || world.units[index].build_remaining <= 0.0F)
            continue;
        const Unit& frame = world.units[index];
        for (uint32_t other = 1; other < world.unit_slot_count; ++other) {
            if (other == index || !live(world, other))
                continue;
            const Unit& factory = world.units[other];
            if (factory.owner_index != frame.owner_index || factory.movement != 0)
                continue;
            const int32_t dx = static_cast<int32_t>(factory.position.x - frame.position.x) >> 16;
            const int32_t dz = static_cast<int32_t>(factory.position.z - frame.position.z) >> 16;
            const int32_t reach =
                std::max<int32_t>(factory.footprint_x, factory.footprint_z) * OA_MAP_CELL_PIXELS;
            if (dx * dx + dz * dz > reach * reach)
                continue;
            const std::size_t count =
                match.queue_records(static_cast<uint16_t>(other), false, orders.data(), 1);
            if (count == 1 && orders[0].kind == session.building_build_kind &&
                orders[0].parameter_1 == frame.type_index) {
                builder_of[index] = static_cast<uint16_t>(other);
                break;
            }
        }
    }
    int32_t unit_count = 0;
    int32_t piece_count = 0;
    std::vector<int32_t> pieces;
    for (uint32_t index = 1; index < world.unit_slot_count; ++index) {
        if (!live(world, index))
            continue;
        const Unit& unit = world.units[index];
        const std::size_t base = out.size();
        out.resize(base + unit_words, 0);
        int32_t* word = out.data() + base;
        word[0] = static_cast<int32_t>(index);
        word[1] = unit.type_index;
        word[2] = unit.owner_index;
        word[3] = static_cast<int32_t>(unit.position.x);
        word[4] = static_cast<int32_t>(unit.position.y);
        word[5] = static_cast<int32_t>(unit.position.z);
        word[6] = unit.heading;
        word[7] = unit.health;
        int32_t maximum = unit.type_index < world.unit_def_count
                              ? static_cast<int32_t>(world.unit_defs[unit.type_index].max_damage)
                              : 0;
        if (maximum == 0 && unit.type_index < session.types.size())
            maximum =
                static_cast<int32_t>(session.types[unit.type_index].simulation.maximum_health);
        word[8] = std::max<int32_t>(maximum, unit.health);
        word[9] = bits_of(unit.build_remaining);
        const uint16_t selfd = match.self_destruct_remaining(static_cast<uint16_t>(index));
        word[10] = (unit.build_remaining > 0.0F ? unit_frame : 0) |
                   (unit.movement != 0 ? unit_has_movement : 0) | (selfd != 0 ? unit_selfd : 0) |
                   (builder_of[index] != 0 ? unit_being_built_by : 0);
        word[11] = static_cast<int32_t>(
            (unit.flags & OA_UNIT_FLAG_FIRE_ORDER_MASK) >> OA_UNIT_FLAG_FIRE_ORDER_SHIFT
        );
        word[12] = static_cast<int32_t>(
            (unit.flags & OA_UNIT_FLAG_MOVE_ORDER_MASK) >> OA_UNIT_FLAG_MOVE_ORDER_SHIFT
        );
        word[13] = builder_of[index];
        word[14] = selfd;
        const std::size_t count =
            match.queue_records(static_cast<uint16_t>(index), false, orders.data(), orders.size());
        if (count > 0) {
            word[15] = orders[0].kind;
            word[16] = orders[0].target;
            word[36] = orders[0].parameter_1;
            word[37] = orders[0].phase;
        }
        int32_t points = 0;
        int32_t entries = 0;
        for (std::size_t order = 0; order < count; ++order) {
            const auto& view = orders[order];
            if (view.kind == session.building_build_kind) {
                if (entries < queue_entries) {
                    word[26 + entries * 2] = view.parameter_1;
                    word[27 + entries * 2] = view.parameter_2;
                    ++entries;
                }
                continue;
            }
            if ((view.point[0] != 0 || view.point[2] != 0) && points < route_points) {
                word[18 + points * 2] = view.point[0] >> 16;
                word[19 + points * 2] = view.point[2] >> 16;
                ++points;
            }
        }
        word[unit_bank_word] = unit.bank;
        word[unit_pitch_word] = unit.pitch;
        word[17] = points;
        word[25] = entries;
        word[34] = 0;
        word[35] = 0;
        // Who is shown the unit and whose radar or sonar holds it: the
        // viewpoint's contact marks are on the unit, another player's in
        // the picture the match keeps for it (start_keep_contacts).
        int32_t shown = 0;
        int32_t contacts = 0;
        for (uint8_t player = 0; player < OA_PLAYER_COUNT; ++player) {
            if (!match.simulation().players[player].present)
                continue;
            if (match.unit_shown(player, static_cast<uint16_t>(index)))
                shown |= 1 << player;
            if (player == match.sight().viewpoint_player) {
                if ((unit.flags &
                     (sim::detection::radar_contact | sim::detection::sonar_contact)) != 0)
                    contacts |= 1 << player;
            } else if (
                const auto picture = match.player_contact_bits(player);
                index < picture.size() && (picture[index] & (sim::detection::picture_radar |
                                                             sim::detection::picture_sonar)) != 0
            )
                contacts |= 1 << player;
        }
        word[unit_shown_word] = shown;
        word[unit_contact_word] = contacts;
        if (flags & want_pieces) {
            if (auto* instance = match.instance(static_cast<uint16_t>(index))) {
                const auto states = instance->model().pieces();
                const auto shown = std::min<std::size_t>(states.size(), pieces_per_unit);
                word[34] = piece_count;
                word[35] = static_cast<int32_t>(shown);
                for (std::size_t piece = 0; piece < shown; ++piece) {
                    const auto& state = states[piece];
                    pieces.insert(
                        pieces.end(),
                        {state.translation.x,
                         state.translation.y,
                         state.translation.z,
                         state.rotation.xy,
                         state.rotation.xz,
                         state.rotation.yz,
                         state.flags,
                         static_cast<int32_t>(state.object_index)}
                    );
                }
                piece_count += static_cast<int32_t>(shown);
            }
        }
        ++unit_count;
    }
    int32_t shot_count = 0;
    const int32_t shots = std::clamp<int32_t>(
        world.game.projectile_count, 0, static_cast<int32_t>(world.projectile_capacity)
    );
    for (int32_t index = 0; index < shots && world.projectiles != nullptr; ++index) {
        const Projectile& shot = world.projectiles[index];
        out.insert(
            out.end(),
            {static_cast<int32_t>(shot.position.x) >> 16,
             static_cast<int32_t>(shot.position.y) >> 16,
             static_cast<int32_t>(shot.position.z) >> 16,
             static_cast<int32_t>(shot.velocity.x),
             static_cast<int32_t>(shot.velocity.z),
             shot.owner_index,
             static_cast<int32_t>(shot.target.x) >> 16,
             static_cast<int32_t>(shot.target.z) >> 16,
             static_cast<int32_t>(shot.def),
             static_cast<int32_t>(shot.origin.x) >> 16,
             static_cast<int32_t>(shot.origin.z) >> 16,
             static_cast<int32_t>(shot.created_tick)}
        );
        ++shot_count;
    }
    int32_t feature_count = 0;
    if ((flags & want_features) && world.plots != nullptr) {
        const int32_t width = world.game.map_width;
        const int32_t height = world.game.map_height;
        for (int32_t z = 0; z < height; ++z)
            for (int32_t x = 0; x < width; ++x) {
                const MapPlot& plot = world.plots[z * width + x];
                if (plot.feature >= OA_PLOT_FEATURE_RESERVED ||
                    plot.feature >= world.feature_def_count)
                    continue;
                out.insert(out.end(), {x, z, plot.feature});
                ++feature_count;
            }
    }
    out.insert(out.end(), pieces.begin(), pieces.end());
    out[3] = unit_count;
    out[4] = shot_count;
    out[5] = feature_count;
    out[7] = piece_count;
    return out.data();
}

/// The number of words of the last snapshot.
OA_WEB_EXPORT int32_t oa_web_snapshot_words() {
    return static_cast<int32_t>(session.snapshot.size());
}

/// Ends the match and releases it.
OA_WEB_EXPORT void oa_web_close() {
    session.clear();
}
