// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Saved games behind the bridge's C interface (bridge.cpp), in the engine's
// own save format (src/data/persist), the HAPIBANK file 3.1c writes. The
// bridge writes and reads them as the game does in
// src/app/runtime_saveload.cpp: the same Summary, the same sections in the
// same order, the same restore of each unit, its orders, script, movement
// and economy, and the same restore of a campaign mission's victory and
// defeat conditions. The page keeps the bytes in the browser; nothing here
// touches a file.
//
// What the game's save holds that this match has none of is left as the
// game leaves it with the same options off: no mod profile, mutators or
// brains are written, Enhanced Mode is off (its account is not written),
// the radar picture is left out, and the meteor storm, which the bridge
// never starts, is written disabled.
//
// Beside the 3.1c sections each save holds the engine's Resume account, the
// match's resume image, as the game's saves do, so that a loaded match
// plays on as the one never saved; a save without it loads from its 3.1c
// sections alone.

#include "bridge.hpp"

#include "oa/base/bytes.hpp"
#include "oa/data/persist/hapibank.hpp"
#include "oa/data/persist/save_enhanced_mode.hpp"
#include "oa/data/persist/save_resume.hpp"
#include "oa/data/persist/save_sections.hpp"
#include "oa/formats/cob.hpp"
#include "oa/sim/feature_runtime.hpp"
#include "oa/sim/ground_orders/ground_runtime.hpp"
#include "oa/sim/scenario/condition_persist.hpp"
#include "oa/sim/script_state.hpp"
#include "oa/sim/session.hpp"
#include "oa/sim/world_environment/meteor.hpp"

#include <bit>

namespace oa_web {

namespace {

namespace persist = oa::data::persist;
namespace save_key = oa::data::persist::save_key;
using base::bytes::load_le16;
using base::bytes::load_le32;

// The 3.1c build stamp, which fills two Summary keys.
constexpr const char* game_build_date = "Nov 17 1999";
constexpr const char* game_build_time = "11:45:48";
constexpr std::size_t sight_word_bytes = sizeof(uint16_t);
// The movement image the mobility writer reads: the block the ground
// runtime saves at the movement object's saved offset, its last byte in
// the flags byte.
constexpr std::size_t movement_image_bytes = persist::movement_flags + 1;
static_assert(persist::movement_saved_bytes + 1 == sim::ground_orders::mobility_record_size);
// Game.sim_run_flags' pause bit (ui/console's kSimRunPaused).
constexpr uint16_t sim_run_paused = 0x0001;
// Skirmish rules a bridge skirmish plays: fixed start positions.
constexpr int32_t fixed_locations = 1;
// The path a save is written to and read from; only the memory sink sees it.
constexpr const char* save_path = "savegame/browser.sav";

void store_le32(uint8_t* out, uint32_t value) noexcept {
    for (int byte = 0; byte < 4; ++byte)
        out[byte] = static_cast<uint8_t>(value >> (8 * byte));
}

void store_le16(uint8_t* out, uint16_t value) noexcept {
    out[0] = static_cast<uint8_t>(value);
    out[1] = static_cast<uint8_t>(value >> 8);
}

float load_le_float(const uint8_t* in) noexcept {
    return std::bit_cast<float>(load_le32(in));
}

/// A bank emptied on construction and freed on destruction.
struct BankGuard {
    persist::Bank bank{};

    BankGuard() { persist::bank_init(&bank); }

    ~BankGuard() { persist::bank_destroy(&bank); }

    BankGuard(const BankGuard&) = delete;
    BankGuard& operator=(const BankGuard&) = delete;
};

/// What one save or load works with beside the match: the sight words, the
/// skirmish rule words the Summary reads, the movement image of the unit
/// being written, each unit id's record and the counts of what failed.
struct SaveState {
    Loaded* game{};
    sim::world_environment::MeteorState meteor{};
    std::array<uint8_t, sim::session::kSkirmishInfoBytes> skirmish_info{};
    std::vector<uint8_t> mapping;
    bool mapping_valid{};
    std::array<uint8_t, movement_image_bytes> movement_image{};
    uint16_t current_unit{};
    std::vector<int32_t> unit_records;
    std::vector<formats::tdf::OwnedDocument> feature_documents;
    std::size_t save_failures{};
    std::size_t restore_failures{};
    persist::Bank* bank{};
};

/// The digest a resume image is checked against: the match-state digest
/// without the clock, the camera and the meteor storm, which the load sets
/// apart.
uint64_t resume_digest(sim::match_runtime::Match& match) {
    return sim::trace::match_state_hash(match, base::game_loop::Timing{}, 0, 0, nullptr);
}

/// The Game block fields the sections read that the bridge keeps elsewhere:
/// the map size, the camera, the player count and the in-match mode, put
/// back after one save or load, as the game's GameBinding does.
class GameBinding {
  public:

    GameBinding(Game& game, const formats::tnt::Map& map)
        : game_(game), map_width_(game.map_width), map_height_(game.map_height),
          camera_x_(game.camera_x), camera_y_(game.camera_y), mode_(game.mode) {
        game.map_width = static_cast<int32_t>(map.attribute_width);
        game.map_height = static_cast<int32_t>(map.attribute_height);
        game.camera_x = 0;
        game.camera_y = 0;
        game.mode = persist::game_mode_in_match;
    }

    ~GameBinding() {
        game_.map_width = map_width_;
        game_.map_height = map_height_;
        game_.camera_x = camera_x_;
        game_.camera_y = camera_y_;
        game_.mode = mode_;
    }

    GameBinding(const GameBinding&) = delete;
    GameBinding& operator=(const GameBinding&) = delete;

  private:

    Game& game_;
    int32_t map_width_;
    int32_t map_height_;
    uint32_t camera_x_;
    uint32_t camera_y_;
    int32_t mode_;
};

void stage_sight(SaveState& state) {
    const formats::tnt::Map& map = *state.game->tnt;
    const auto cells = static_cast<std::size_t>(map.attribute_width) * map.attribute_height;
    const auto& sight = state.game->match->sight();
    // One sight word per two cells.
    state.mapping.assign(cells / 2, 0);
    state.mapping_valid = sight.player_bits.size() * sight_word_bytes == state.mapping.size();
    if (state.mapping_valid)
        for (std::size_t i = 0; i < sight.player_bits.size(); ++i)
            store_le16(state.mapping.data() + i * sight_word_bytes, sight.player_bits[i]);
}

void stage_rules(SaveState& state) {
    namespace rules = persist::skirmish_rules;
    const Game& game = state.game->match->state().game;
    uint8_t* info = state.skirmish_info.data();
    state.skirmish_info.fill(0);
    store_le32(info + rules::commander_death, static_cast<uint32_t>(game.session_record[0]));
    store_le32(info + rules::mapping, static_cast<uint32_t>(game.session_record[1]));
    store_le32(info + rules::line_of_sight, static_cast<uint32_t>(game.session_record[2]));
    store_le32(info + rules::line_of_sight_type, static_cast<uint32_t>(game.session_record[3]));
    store_le32(info + rules::location, fixed_locations);
}

// Takes the metal and placing-player bits a load restored into the
// canonical plots, and the restored sight words, into the match.
void apply_plots(SaveState& state) {
    auto& match = *state.game->match;
    match.adopt_plot_metal();
    const World& world = match.state();
    auto& plots = match.spatial().plots;
    const auto cells = static_cast<std::size_t>(std::max(world.game.map_width, 0)) *
                       static_cast<std::size_t>(std::max(world.game.map_height, 0));
    for (std::size_t i = 0; i < cells && i < plots.size(); ++i) {
        const MapPlot& plot = world.plots[i];
        plots[i].flags = static_cast<uint8_t>(
            (plots[i].flags & ~persist::plot_flags_player_features) |
            (plot.flags & persist::plot_flags_player_features)
        );
    }
    if (!state.mapping_valid)
        return;
    auto& sight = match.sight_mutable();
    for (std::size_t i = 0; i < sight.player_bits.size(); ++i)
        sight.player_bits[i] = load_le16(state.mapping.data() + i * sight_word_bytes);
}

Unit* restore_saved_unit(SaveState& state, uint16_t id, persist::Bank* bank);

void restore_saved_orders(
    SaveState& state, const Unit& unit, uint32_t order_count, persist::Bank* bank
) {
    auto& match = *state.game->match;
    const persist::BankAccounts* accounts = bank->accounts;
    const int32_t stored =
        accounts != nullptr && accounts->open >= 0 && accounts->open < accounts->count
            ? accounts->items[accounts->open].blob_count
            : 0;
    const uint32_t count = std::min(order_count, static_cast<uint32_t>(std::max(stored, 0)));
    auto tails = match.saved_order_tails(unit.id);
    const auto restored = [&](uint16_t id) -> uint16_t {
        return id != 0 && restore_saved_unit(state, id, bank) != nullptr ? id : uint16_t{0};
    };
    for (uint32_t index = 0; index < count; ++index) {
        char blob[persist::save_name_bytes];
        std::snprintf(
            blob, sizeof blob, save_key::order_format, static_cast<unsigned>(unit.id), index
        );
        persist::SavedOrder order;
        persist::SavedGoal goal;
        if (persist::bank_find_blob_name(bank, blob, false) < 0 ||
            !persist::save_read_order(&match.state(), &unit, bank, blob, &order, &goal)) {
            ++state.restore_failures;
            continue;
        }
        order.target_id = restored(order.target_id);
        goal.air_target.unit_id = restored(goal.air_target.unit_id);
        goal.air_target.target_id = restored(goal.air_target.target_id);
        goal.air_seek.unit_id = restored(goal.air_seek.unit_id);
        match.restore_saved_order(unit.id, order, goal, tails);
    }
    match.install_head_goal(unit.id);
}

/// Restores one saved unit, with the units its record links to, as the
/// game's restore_saved_unit does.
Unit* restore_saved_unit(SaveState& state, uint16_t id, persist::Bank* bank) {
    namespace r = persist::unit_record;
    namespace f = persist::unit_record_flags;
    auto& match = *state.game->match;
    auto& slots = match.world().slots;
    if (id == 0 || id >= slots.size())
        return nullptr;
    if (auto& existing = slots[id];
        existing.unit != nullptr && (existing.record.flags & OA_UNIT_FLAG_LIVE) != 0)
        return &existing.record;
    const int32_t index = state.unit_records.size() > id ? state.unit_records[id] : -1;
    if (index < 0)
        return nullptr;
    if (!persist::bank_open_blob_id(bank, index))
        return nullptr;
    persist::bank_blob_seek(bank, 0);
    uint8_t record[persist::unit_record_bytes];
    if (persist::bank_blob_read(bank, record, persist::unit_record_bytes) !=
        persist::unit_record_bytes)
        return nullptr;
    char type_name[r::type_name_bytes + 1] = {};
    std::memcpy(type_name, record + r::type_name, r::type_name_bytes);
    const uint32_t flags = load_le32(record + r::flags);
    const uint32_t creation_state = (flags >> f::low_shift) & f::state;
    sim::unit_spawn::Request request;
    request.player = record[r::owner];
    request.type = sim::unit_spawn::find_type_index(state.game->type_names, type_name);
    request.position = {
        load_le32(record + r::position + offsetof(FixedVec3, x)),
        load_le32(record + r::position + offsetof(FixedVec3, y)),
        load_le32(record + r::position + offsetof(FixedVec3, z))
    };
    request.finished = true;
    request.state = creation_state;
    request.requested_slot = id;
    // A building is placed facing as its saved heading turns it.
    request.facing = match.build_facing_of_heading(request.type, load_le16(record + r::heading));
    sim::unit_spawn::Slot* slot = nullptr;
    try {
        slot = match.create(request);
    } catch (const std::exception&) {
        slot = nullptr;
    }
    if (slot == nullptr || slot->unit == nullptr) {
        ++state.restore_failures;
        return nullptr;
    }
    Unit& unit = slot->record;
    unit.bank = static_cast<int16_t>(load_le16(record + r::bank));
    unit.heading = load_le16(record + r::heading);
    unit.pitch = static_cast<int16_t>(load_le16(record + r::pitch));
    unit.health = static_cast<int16_t>(load_le16(record + r::health));
    unit.veteran_level = load_le16(record + r::veteran_level);
    unit.position.y =
        static_cast<oa_fixed>(load_le32(record + r::position + offsetof(FixedVec3, y)));
    if (const uint16_t carrier = load_le16(record + r::carrier_id);
        carrier != 0 && restore_saved_unit(state, carrier, bank) != nullptr)
        match.set_carry_link(
            id,
            carrier,
            static_cast<int8_t>(record[r::carrier_slot]),
            static_cast<uint8_t>(creation_state)
        );
    const Unit* linked = restore_saved_unit(state, load_le16(record + r::linked_id), bank);
    unit.last_attacker_id = linked != nullptr ? linked->id : 0u;
    unit.attach_piece = record[r::carrier_slot];
    unit.last_attacker_owner = record[r::last_attacker_owner];
    unit.extracted_metal = load_le_float(record + r::extracted_metal);
    unit.cell_x = static_cast<int16_t>(load_le16(record + r::cell_x));
    unit.cell_z = static_cast<int16_t>(load_le16(record + r::cell_z));
    unit.sight_center_x = load_le16(record + r::sight_center_x);
    unit.sight_center_z = load_le16(record + r::sight_center_z);
    unit.footprint_x = static_cast<int16_t>(load_le16(record + r::footprint_x));
    unit.footprint_z = static_cast<int16_t>(load_le16(record + r::footprint_z));
    unit.squad = static_cast<int32_t>(load_le32(record + r::squad));
    match.set_unit_squad(id, static_cast<uint32_t>(unit.squad));
    unit.build_remaining = load_le_float(record + r::build_remaining);
    unit.damage_kind = record[r::damage_kind];
    unit.health_percent = record[r::health_percent];
    unit.previous_health_percent = record[r::previous_health_percent];
    unit.events = load_le16(record + r::events);
    unit.sight_band = record[r::sight_band];
    unit.damage_countdown = record[r::damage_countdown];
    unit.state_flags = record[r::state_flags];
    unit.build_flags =
        static_cast<uint8_t>((unit.build_flags & ~f::build_nibble) | (flags & f::build_nibble));
    const uint32_t restored = ((flags >> f::low_shift) & (f::low & ~f::state)) |
                              ((flags >> f::construction_dirty_shift) & f::construction_dirty) |
                              ((flags >> f::high_shift) & f::high_kept);
    unit.flags = (unit.flags & ~f::restored) | restored;
    unit.decloak_until_tick = load_le32(record + r::decloak_until_tick);
    // Only mobile units have the movement object the record's flag and
    // mobility blob describe.
    const bool has_movement = load_le32(record + r::has_movement) != 0;
    char blob[persist::save_name_bytes];
    if (!persist::save_read_unit_economy(&unit, bank))
        ++state.restore_failures;
    const auto read_blob = [bank](const char* name, void* out, uint32_t bytes) {
        if (!persist::bank_open_blob_name(bank, name))
            return false;
        persist::bank_blob_seek(bank, 0);
        return persist::bank_blob_read(bank, out, bytes) == bytes;
    };
    if (has_movement) {
        std::snprintf(blob, sizeof blob, save_key::mobility_format, static_cast<unsigned>(id));
        std::array<uint8_t, sim::ground_orders::mobility_record_size> saved{};
        if (match.ground_runtime(id) == nullptr ||
            !read_blob(blob, saved.data(), static_cast<uint32_t>(saved.size())) ||
            !match.restore_mobility(id, saved))
            ++state.restore_failures;
    }
    restore_saved_orders(state, unit, load_le32(record + r::order_count), bank);
    if (auto* instance = match.instance(id); instance != nullptr && instance->script() != nullptr) {
        std::snprintf(blob, sizeof blob, save_key::script_format, static_cast<int>(index));
        bool imported = false;
        if (persist::bank_open_blob_name(bank, blob)) {
            std::vector<uint8_t> bytes(static_cast<std::size_t>(persist::bank_blob_size(bank)));
            persist::bank_blob_seek(bank, 0);
            const auto& header = instance->script()->program().header;
            if (persist::bank_blob_read(bank, bytes.data(), static_cast<uint32_t>(bytes.size())) ==
                bytes.size()) {
                const auto decoded = sim::script_state::decode(
                    bytes,
                    formats::cob::script_identity(instance->script()->program()),
                    header.static_variable_count,
                    header.piece_count
                );
                imported = decoded.ok() &&
                           !instance->script()->vm().import_state(*decoded.state).has_value();
            }
        }
        if (!imported)
            ++state.restore_failures;
    }
    // The base game's weapon ids fit a byte.
    for (std::size_t w = 0; w < OA_UNIT_WEAPON_COUNT; ++w)
        persist::save_restore_unit_weapon(
            &match.state(),
            record + r::weapons + w * r::weapon_bytes,
            unit.weapons[w],
            persist::WeaponIdWidth::byte
        );
    // An open yard (build flags bit 2) settles its footprint and its
    // neighbours' through the footprint clear.
    constexpr uint8_t yard_open_flag = 0x04;
    if ((unit.build_flags & yard_open_flag) != 0)
        match.refresh_restored_footprint(id);
    return &unit;
}

persist::SaveHooks make_hooks(SaveState* state) {
    persist::SaveHooks hooks{};
    hooks.context = state;
    hooks.resolve = [](void* context, persist::SaveRef kind, oa_ref32 ref) -> void* {
        auto* s = static_cast<SaveState*>(context);
        World& world = s->game->match->state();
        switch (kind) {
        case persist::SaveRef::player_info:
            return ref != 0 && ref <= OA_PLAYER_COUNT ? &world.player_info[ref - 1] : nullptr;
        case persist::SaveRef::mission_rules:
            return s->skirmish_info.data();
        case persist::SaveRef::movement: {
            // The unit is the one whose script the writer stored just before.
            auto* ground = s->game->match->ground_runtime(s->current_unit);
            if (ground == nullptr)
                return nullptr;
            const auto saved = ground->save_mobility();
            auto& image = s->movement_image;
            image.fill(0);
            std::copy_n(
                saved.begin(),
                persist::movement_saved_bytes,
                image.begin() + persist::movement_saved_offset
            );
            image[persist::movement_flags] = saved[persist::movement_saved_bytes];
            return image.data();
        }
        }
        return nullptr;
    };
    hooks.write_script = [](void* context, Unit* unit, persist::Bank* bank) {
        auto* s = static_cast<SaveState*>(context);
        s->current_unit = unit->id;
        auto* instance = s->game->match->instance(unit->id);
        if (instance == nullptr || instance->script() == nullptr)
            return;
        const auto exported = instance->script()->vm().export_state(
            formats::cob::script_identity(instance->script()->program())
        );
        std::vector<uint8_t> bytes;
        try {
            if (exported.ok())
                bytes = sim::script_state::encode(*exported.state);
        } catch (const std::exception&) {
            bytes.clear();
        }
        if (bytes.empty()) {
            ++s->save_failures;
            return;
        }
        persist::bank_blob_seek(bank, 0);
        persist::bank_blob_write(bank, bytes.data(), static_cast<uint32_t>(bytes.size()));
    };
    hooks.visit_orders = [](void* context,
                            const Unit* unit,
                            persist::SavedOrderVisit visit,
                            void* walk) {
        static_cast<SaveState*>(context)->game->match->visit_saved_orders(unit->id, visit, walk);
    };
    hooks.restore_unit = [](void* context, uint16_t id, persist::Bank* bank) {
        std::ignore = restore_saved_unit(*static_cast<SaveState*>(context), id, bank);
    };
    hooks.load_feature_set = [](void* context) {
        auto* s = static_cast<SaveState*>(context);
        const StoreFeatureReader reader(*s->game->store);
        auto documents = sim::map_runtime::load_feature_documents(reader);
        if (!documents) {
            ++s->restore_failures;
            s->feature_documents.clear();
            return;
        }
        s->feature_documents = std::move(documents.value);
    };
    hooks.find_or_load_feature = [](void* context, const char* name) -> int16_t {
        auto* s = static_cast<SaveState*>(context);
        Loaded& game = *s->game;
        const auto loaded = sim::map_runtime::find_or_load_feature(
            game.feature_table, s->feature_documents, name, nullptr
        );
        game.match->adopt_feature_defs(game.feature_table.defs);
        if (!loaded.ok()) {
            ++s->restore_failures;
            return static_cast<int16_t>(sim::feature_runtime::no_feature);
        }
        return static_cast<int16_t>(loaded.index);
    };
    hooks.link_feature_set = [](void* context) {
        auto* s = static_cast<SaveState*>(context);
        Loaded& game = *s->game;
        if (sim::map_runtime::load_feature_links(game.feature_table, s->feature_documents, nullptr))
            ++s->restore_failures;
        game.match->adopt_feature_defs(game.feature_table.defs);
        s->feature_documents.clear();
    };
    hooks.place_feature = [](void* context,
                             uint8_t* plot,
                             uint16_t type,
                             const uint8_t* position,
                             const uint8_t* orientation) {
        static_cast<SaveState*>(context)->game->match->place_saved_feature(
            plot, type, position, orientation
        );
    };
    hooks.burn_feature = [](void* context, uint16_t x, uint16_t z) {
        static_cast<SaveState*>(context)->game->match->ignite_saved_feature(x, z);
    };
    hooks.queue_feature_event = [](void* context, uint16_t x, uint16_t z, int32_t kind) {
        static_cast<SaveState*>(context)->game->match->restart_saved_feature_sequence(x, z, kind);
    };
    return hooks;
}

persist::SaveContext match_context(SaveState& state, const persist::SaveHooks& hooks) {
    World& world = state.game->match->state();
    return {
        &world,
        reinterpret_cast<uint8_t*>(world.plots),
        state.mapping_valid ? state.mapping.data() : nullptr,
        world.placed_features,
        &state.meteor,
        &hooks,
        world.placed_features != nullptr ? world.placed_feature_count : 0u
    };
}

/// Restores a saved session into a match built for it, as the game's
/// restore_saved_session does, and ends its load as finish_saved_game_start
/// does: the alliances the save holds, unpaused, then the players' pass.
void restore_session(SaveState& state, persist::Bank* bank) {
    Loaded& game = *state.game;
    auto& match = *game.match;
    World& world = match.state();
    state.restore_failures = 0;
    {
        const GameBinding binding(world.game, *game.tnt);
        stage_sight(state);
        const persist::SaveHooks hooks = make_hooks(&state);
        persist::SaveContext save = match_context(state, hooks);
        persist::bank_open_account(bank, save_key::summary);
        if (persist::bank_has_field(bank, save_key::max_units))
            world.game.max_units_setting =
                static_cast<uint16_t>(persist::bank_get_int(bank, save_key::max_units, 0));
        ui::hud::load_players_section(world, *bank);
        persist::save_read_camera(&save, bank);
        persist::save_read_features(&save, bank);
        persist::save_read_metal_plotmap(&save, bank);
        persist::save_read_player_features(&save, bank);
        persist::save_read_terrain_mapping(&save, bank);
        state.unit_records.assign(match.world().slots.size(), -1);
        persist::save_find_unit_records(bank, state.unit_records);
        persist::save_read_units(&save, bank);
        state.unit_records.clear();
        persist::save_read_meteor(&state.meteor, bank);
        if (!sim::scenario::load_conditions(match.scenario_controller(), bank, game.map_kind))
            throw Failure("the campaign map's victory conditions cannot be restored");
        apply_plots(state);
    }
    for (std::size_t player = 0; player < OA_PLAYER_COUNT; ++player)
        if (match.simulation().players[player].present)
            match.world().players[player].setup_side = world.player_info[player].side;
    world.game.sim_run_flags = static_cast<uint16_t>(world.game.sim_run_flags & ~sim_run_paused);
    for (std::size_t player = 0; player < OA_PLAYER_COUNT; ++player) {
        if (!match.simulation().players[player].present)
            continue;
        std::array<uint8_t, OA_PLAYER_COUNT> allies{};
        std::copy_n(world.game.players[player].alliance, allies.size(), allies.begin());
        match.configure_player_alliances(static_cast<uint8_t>(player), allies);
    }
    // The engine's resume image, which a save written before it or by 3.1c
    // lacks: the match then plays on from what the 3.1c sections hold. It is
    // put back only over the match it was written from.
    persist::SavedResume resume;
    if (persist::save_read_resume(bank, resume) == persist::ResumeRead::read &&
        resume.digest == resume_digest(match) && !match.adopt_resume(resume.image))
        ++state.restore_failures;
    match.finish_load();
}

/// The Summary of a save, as its loader reads it.
struct Summary {
    int32_t game_type{};
    std::string campaign;
    std::string mission;
    std::string map;
    std::string description;
    int32_t difficulty{};
    int32_t side{};
    int32_t players{};
    int32_t tick{};
    int32_t max_units{};
    bool between_missions{};
};

Summary read_summary(persist::Bank* bank) {
    Summary summary;
    persist::bank_open_account(bank, save_key::summary);
    summary.game_type = persist::bank_get_int(bank, save_key::game_type, 0);
    summary.campaign = persist::bank_get_text(bank, save_key::campaign, "");
    summary.mission = persist::bank_get_text(bank, save_key::mission, "");
    summary.map = persist::bank_get_text(bank, save_key::map, "");
    summary.description = persist::bank_get_text(bank, save_key::description, "");
    summary.difficulty = persist::bank_get_int(bank, save_key::difficulty, 1);
    summary.side = persist::bank_get_int(bank, save_key::side, 0);
    summary.players = persist::bank_get_int(bank, save_key::players, 0);
    summary.tick = persist::bank_get_int(bank, save_key::game_time, 0);
    summary.max_units = persist::bank_get_int(bank, save_key::max_units, 0);
    summary.between_missions = persist::bank_get_int(bank, save_key::between_missions, 0) != 0;
    return summary;
}

bool read_bank(BankGuard& guard, const uint8_t* bytes, int32_t size, std::string& why) {
    persist::BankError error{};
    if (bytes == nullptr || size <= 0 ||
        !persist::bank_read_image(
            &guard.bank,
            bytes,
            static_cast<uint32_t>(size),
            persist::savegame_description,
            nullptr,
            &error
        )) {
        why = std::string("not a saved game: ") + error.message;
        return false;
    }
    return true;
}

std::vector<uint8_t> written_save;
std::vector<uint8_t> state_image;
std::string summary_text;
// The campaign and mission the running match was started from, which a
// campaign save names.
std::string running_campaign;

} // namespace

/// Notes the campaign the running match's mission comes from, for its saves.
void note_running_campaign(const char* campaign) {
    running_campaign = campaign != nullptr ? campaign : "";
}

} // namespace oa_web

using namespace oa_web;

/// Saves the running match in the game's save format.
///
/// @param description the Summary's description, as the save dialog names it
/// @param game_id the Summary's "Game ID"
/// @return the save's size in bytes, its bytes at oa_web_save_data until the
///     next save; or -1 with oa_web_error set
OA_WEB_EXPORT int32_t oa_web_save(const char* description, int32_t game_id) {
    if (session.match == nullptr || !session.game)
        return fail("there is no match to save");
    Loaded& game = *session.game;
    auto& match = *game.match;
    World& world = match.state();
    SaveState state;
    state.game = &game;
    // The local player and the mission as the frontend keeps them, bound
    // into the Game block for the save.
    const uint8_t local_player = world.game.local_player_index;
    const int32_t mission_index = world.game.mission_index;
    world.game.local_player_index = 0;
    world.game.mission_index = game.campaign_rules ? game.campaign.mission_index : 0;
    const GameBinding binding(world.game, *game.tnt);
    stage_sight(state);
    stage_rules(state);
    const persist::SaveHooks hooks = make_hooks(&state);
    persist::SaveContext save = match_context(state, hooks);

    struct Summaries {
        Loaded* game{};
    } summaries{&game};

    persist::SummaryHooks summary{};
    summary.context = &summaries;
    summary.build_date = game_build_date;
    summary.build_time = game_build_time;
    summary.campaign_name = [](void* context) -> const char* {
        auto* game = static_cast<Summaries*>(context)->game;
        return game->campaign_rules ? running_campaign.c_str() : nullptr;
    };
    summary.advance_next_mission = [](void*) {};
    summary.mission_name = [](void* context) -> const char* {
        auto* game = static_cast<Summaries*>(context)->game;
        return game->campaign_rules ? missions::campaign_mission_name(&game->campaign)
                                    : game->campaign.mission_name;
    };
    summary.game_type = [](void* context) -> int32_t {
        return static_cast<Summaries*>(context)->game->campaign_rules ? persist::game_type_campaign
                                                                      : persist::game_type_skirmish;
    };
    summary.bind_mission_info = [](void*) {};
    summary.radar_image = [](void*) -> const persist::ImageRows* { return nullptr; };
    summary.write_stats_panel = [](void* context, persist::Bank* bank) {
        ui::hud::save_players_section(
            static_cast<Summaries*>(context)->game->match->state(), *bank
        );
    };
    summary.save_profile = [](void* context, persist::Bank* bank) {
        auto* game = static_cast<Summaries*>(context)->game;
        sim::match_runtime::keyframe::Buffer image;
        if (const char* why = game->match->write_resume(&image))
            throw Failure(std::string("the match cannot be saved to resume: ") + why);
        if (!persist::save_write_resume(bank, image.bytes(), resume_digest(*game->match)))
            throw Failure("the match's resume image cannot be saved");
    };
    summary.save_conditions = [](void* context, persist::Bank* bank) {
        auto* game = static_cast<Summaries*>(context)->game;
        if (!sim::scenario::save_conditions(
                game->match->scenario_controller(), bank, game->map_kind
            ))
            throw Failure("the campaign map's victory conditions cannot be saved");
    };

    struct Sink {
        std::vector<uint8_t>* out{};
    } sink_target{&written_save};

    persist::FileSink sink{};
    sink.context = &sink_target;
    sink.write_file = [](void* context, const char*, const uint8_t* data, std::size_t size) {
        static_cast<Sink*>(context)->out->assign(data, data + size);
        return true;
    };
    written_save.clear();
    bool written = false;
    try {
        written = persist::save_write_game(&save, &summary, save_path, description, game_id, &sink);
    } catch (const std::exception& failure) {
        session.error = failure.what();
    }
    world.game.local_player_index = local_player;
    world.game.mission_index = mission_index;
    if (!written)
        return fail(session.error.empty() ? "the game could not be saved" : session.error);
    if (state.save_failures != 0)
        session.error = std::to_string(state.save_failures) + " unit scripts were not saved";
    return static_cast<int32_t>(written_save.size());
}

/// The bytes the last oa_web_save wrote.
OA_WEB_EXPORT const uint8_t* oa_web_save_data() {
    return written_save.data();
}

/// Reads a save's Summary, as the load dialog shows it, as JSON: { type
/// ("campaign" or "skirmish"), campaign, mission, map, description,
/// difficulty, side, players, tick, maxUnits, betweenMissions }.
///
/// @return the text, valid until the next call; "" with oa_web_error set
///     when the bytes are not a save
OA_WEB_EXPORT const char* oa_web_save_summary(const uint8_t* bytes, int32_t size) {
    BankGuard guard;
    std::string why;
    if (!read_bank(guard, bytes, size, why)) {
        fail(why);
        return "";
    }
    const Summary s = read_summary(&guard.bank);
    const auto quoted = [](const std::string& text) {
        std::string out = "\"";
        for (const char c : text) {
            if (c == '"' || c == '\\')
                out += '\\';
            if (static_cast<unsigned char>(c) >= 0x20)
                out += c;
        }
        return out + "\"";
    };
    summary_text = "{\"type\":";
    summary_text += s.game_type == persist::game_type_campaign ? "\"campaign\"" : "\"skirmish\"";
    summary_text +=
        ",\"campaign\":" + quoted(s.campaign) + ",\"mission\":" + quoted(s.mission) +
        ",\"map\":" + quoted(s.map) + ",\"description\":" + quoted(s.description) +
        ",\"difficulty\":" + std::to_string(s.difficulty) + ",\"side\":" + std::to_string(s.side) +
        ",\"players\":" + std::to_string(s.players) + ",\"tick\":" + std::to_string(s.tick) +
        ",\"maxUnits\":" + std::to_string(s.max_units) +
        ",\"betweenMissions\":" + (s.between_missions ? "true" : "false") + "}";
    return summary_text.c_str();
}

/// Starts a match from a save, as the game's load does: a campaign mission
/// is bound by the save's campaign and mission names and started as the
/// game's campaign start does, a skirmish on the save's map with the save's
/// players; then the save's units, orders, features, map and conditions
/// take the place of the start's units.
///
/// @param bytes the save's bytes
/// @param size their count
/// @param seed the match's random seed
/// @param flags start_computer_players
/// @return 0, or -1 with oa_web_error set
OA_WEB_EXPORT int32_t
oa_web_load(const uint8_t* bytes, int32_t size, uint32_t seed, int32_t flags) {
    auto guard = std::make_shared<BankGuard>();
    std::string why;
    if (!read_bank(*guard, bytes, size, why))
        return fail(why);
    persist::Bank* bank = &guard->bank;
    persist::SavedEnhancedMode enhanced;
    if (!persist::save_read_enhanced_mode(bank, enhanced) || enhanced.revision != 0)
        return fail("the save plays Enhanced Mode, which the browser does not play");
    const Summary summary = read_summary(bank);
    if (summary.between_missions)
        return fail("the save was made between missions; start the next mission instead");
    // A save carries its own rules; none from the setup screen apply.
    next_skirmish_rules.reset();
    std::size_t failures = 0;
    const auto resume = [&](Loaded& game) {
        SaveState state;
        state.game = &game;
        restore_session(state, bank);
        failures = state.restore_failures;
    };
    int32_t status = 0;
    if (summary.game_type == persist::game_type_campaign) {
        // The mission's index in its campaign, found by the name the save
        // gives it.
        std::string campaign = summary.campaign;
        status = start_loaded([&](Loaded& game) {
            missions::CampaignEnv env{&game.campaign_files, nullptr, summary.difficulty, 0};
            missions::campaign_file_construct(
                &game.campaign, missions::SessionKind::campaign, &env
            );
            if (!missions::campaign_load_file(&game.campaign, &env, campaign.c_str()))
                throw Failure("the save's campaign " + campaign + " is not in the archives");
            if (!missions::campaign_select_mission(&game.campaign, &env, summary.mission.c_str()))
                throw Failure("the save's mission " + summary.mission + " is not in " + campaign);
            const int32_t mission = game.campaign.mission_index;
            missions::campaign_file_free(&game.campaign);
            missions::campaign_file_init(&game.campaign);
            game.resuming = true;
            start_campaign_in(
                game,
                campaign.c_str(),
                mission,
                summary.side,
                summary.difficulty,
                seed,
                flags,
                resume
            );
        });
        if (status == 0)
            note_running_campaign(campaign.c_str());
    } else if (summary.game_type == persist::game_type_skirmish) {
        status = start_loaded([&](Loaded& game) {
            std::array<ui::hud::SkirmishSlot, OA_PLAYER_COUNT> controllers{};
            {
                const auto scratch = std::make_unique<World>();
                ui::hud::load_player_controllers(*scratch, *bank, controllers.data());
            }
            persist::bank_open_account(bank, save_key::players);
            const int32_t human =
                persist::bank_get_int(bank, save_key::human_player, persist::no_human_player);
            if (human < 0 || human >= persist::no_human_player)
                throw Failure("the save has no human player");
            int32_t seated = 0;
            for (const auto& slot : controllers)
                seated += slot.controller == OA_PLAYER_STATUS_LOCAL ||
                                  slot.controller == OA_PLAYER_STATUS_COMPUTER
                              ? 1
                              : 0;
            game.resuming = true;
            game.select_map(summary.map.c_str(), seated, summary.difficulty);
            game.load_map();
            game.load_weapons();
            game.load_units();
            const int32_t limit = summary.max_units > 0 ? summary.max_units : default_unit_limit;
            game.build_match(static_cast<uint16_t>(std::clamp(limit, 1, 0xffff)), seed);
            game.match->set_difficulty(summary.difficulty);
            World& world = game.match->state();
            int32_t active = 0;
            for (std::size_t i = 0; i < controllers.size(); ++i) {
                auto& slot = controllers[i];
                if (slot.controller != OA_PLAYER_STATUS_LOCAL &&
                    slot.controller != OA_PLAYER_STATUS_COMPUTER)
                    slot.controller = 0;
                else
                    active = static_cast<int32_t>(i) + 1;
                slot.alliance = ui::hud::kNoRosterAlliance;
            }
            ui::hud::init_player_slots_from_roster(
                world, controllers.data(), active, missions::SessionKind::skirmish, stand_in_memory
            );
            world.game.player_count = static_cast<uint16_t>(summary.players);
            for (std::size_t player = 0; player < controllers.size(); ++player) {
                auto& simulation_player = game.match->simulation().players[player];
                simulation_player.present = controllers[player].controller != 0;
                simulation_player.status = static_cast<uint8_t>(controllers[player].controller);
            }
            std::array<uint8_t, 10> local_allies{};
            local_allies[static_cast<std::size_t>(human)] = 1;
            game.match->configure_outcomes(static_cast<uint8_t>(human), local_allies, true);
            if (flags & start_computer_players)
                game.seat_computer_players(false);
            game.match->reset_sight_buffers(true);
            resume(game);
        });
    } else
        return fail("the save is neither a campaign mission nor a skirmish");
    // The save holds the match after its tick; the next tick is the one after.
    if (status == 0)
        session.clock = session.match->state().game.tick + 1;
    if (status == 0 && failures != 0)
        session.error = std::to_string(failures) + " parts of the save were not restored";
    return status;
}

/// Writes the running match's state image (Match::write_state_image), for a
/// check that compares a loaded match with the one never saved: each section
/// as its name's length (one byte), its name, its size (four bytes, little
/// endian) and its bytes, in the order the match writes them.
///
/// @return the image's size in bytes, its bytes at oa_web_state_image_data
///     until the next call; or -1 with oa_web_error set
OA_WEB_EXPORT int32_t oa_web_state_image() {
    if (session.match == nullptr)
        return fail("there is no match to compare");
    sim::match_runtime::keyframe::Writer writer;
    if (const char* why = session.match->write_state_image(&writer))
        return fail(std::string("the match's state cannot be written: ") + why);
    writer.finish();
    // The varying region marks every section: the name's length and bytes,
    // whether it holds bytes, whether they are in the fixed region, and
    // their count; a varying section's bytes follow its mark.
    constexpr std::size_t mark_tail = 1 + 1 + 4;
    const auto fixed = writer.fixed();
    const auto varying = writer.varying();
    state_image.clear();
    std::size_t fixed_at = 0;
    std::size_t at = 0;
    while (at < varying.size()) {
        const std::size_t length = varying[at];
        const std::size_t mark = at + 1 + length;
        if (mark + mark_tail > varying.size())
            return fail("the state image is cut short");
        const bool held = varying[mark] != 0;
        const bool in_fixed = varying[mark + 1] != 0;
        const uint32_t size = held ? load_le32(varying.data() + mark + 2) : 0;
        const uint8_t* data = varying.data() + mark + mark_tail;
        if (in_fixed) {
            data = fixed.data() + fixed_at;
            fixed_at += size;
        }
        state_image.insert(state_image.end(), varying.begin() + at, varying.begin() + mark);
        uint8_t count[4];
        store_le32(count, size);
        state_image.insert(state_image.end(), count, count + sizeof count);
        state_image.insert(state_image.end(), data, data + size);
        at = mark + mark_tail + (in_fixed ? 0 : size);
    }
    return static_cast<int32_t>(state_image.size());
}

/// The bytes the last oa_web_state_image wrote.
OA_WEB_EXPORT const uint8_t* oa_web_state_image_data() {
    return state_image.data();
}
