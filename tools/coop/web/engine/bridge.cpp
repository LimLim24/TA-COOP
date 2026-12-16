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
// and no feature drawing. Every unit stays buildable.

#include "oa/core/player.h"
#include "oa/core/side.h"
#include "oa/data/campaign/campaign_assets.hpp"
#include "oa/data/campaign/campaign_file.hpp"
#include "oa/data/defs/asset_files.hpp"
#include "oa/data/defs/gamedata_tables.hpp"
#include "oa/data/defs/layout.hpp"
#include "oa/data/defs/move_classes.hpp"
#include "oa/data/defs/sides.hpp"
#include "oa/data/defs/sound_categories.hpp"
#include "oa/data/defs/unit_catalog.hpp"
#include "oa/data/defs/unit_def_loader.hpp"
#include "oa/data/defs/unit_header.hpp"
#include "oa/data/defs/unit_records.hpp"
#include "oa/data/defs/weapons.hpp"
#include "oa/data/mission_types.hpp"
#include "oa/data/unit_definitions.hpp"
#include "oa/formats/gaf.hpp"
#include "oa/formats/hpi.hpp"
#include "oa/formats/ota.hpp"
#include "oa/formats/tdf.hpp"
#include "oa/formats/tnt.hpp"
#include "oa/sim/ai.hpp"
#include "oa/sim/combat_state.hpp"
#include "oa/sim/detection.hpp"
#include "oa/sim/map_runtime.hpp"
#include "oa/sim/map_runtime/feature_defs.hpp"
#include "oa/sim/match_runtime.hpp"
#include "oa/sim/match_runtime/mission_unit_binding.hpp"
#include "oa/sim/match_runtime/unit.hpp"
#include "oa/sim/state_hash.hpp"
#include "oa/sim/unit_spawn/spawn_runtime.hpp"
#include "oa/sim/visibility_state.hpp"
#include "oa/test/match_services.hpp"
#include "oa/ui/hud/player_records.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define OA_WEB_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define OA_WEB_EXPORT extern "C"
#endif

using namespace oa;
namespace defs = oa::data::defs;
namespace missions = oa::data::campaign;

namespace {

// The memory a player's record says its machine has, as the game's start
// writes it for a machine that does not report one.
constexpr int32_t stand_in_memory = 256 * 0x100000;
// Units a player may have when the session names no limit.
constexpr uint16_t default_unit_limit = 250;
// The view a commander's start centres, in screen pixels; the camera is
// not the simulation's, and these only bound where it is put.
constexpr int32_t view_width = 640;
constexpr int32_t view_height = 480;
constexpr int32_t ticks_per_second = 30;
// Bits of the start flags.
constexpr int32_t start_computer_players = 1; // seat the built-in computer player
// The game's own start: the sight grids rebuilt once the units stand, and
// the players' pass before the first tick. Without it the start is
// mission.cpp's, whose digests oa-web-mission prints.
constexpr int32_t start_as_game = 2;
// Keep each other person's radar picture beside the viewpoint player's, for
// a page that shows a second person's view (oa_web_snapshot's contact word).
constexpr int32_t start_keep_contacts = 4;

// Sizes of the snapshot's records, in 32-bit words (oa_web_snapshot).
constexpr int32_t header_words = 12;
constexpr int32_t player_words = 10;
constexpr int32_t unit_words = 40;
constexpr int32_t projectile_words = 12;
constexpr int32_t feature_words = 3;
constexpr int32_t piece_words = 8;
constexpr int32_t route_points = 4;
constexpr int32_t queue_entries = 4;
constexpr int32_t pieces_per_unit = 64;
constexpr int32_t snapshot_version = 2;
// Bits of a unit record's state word.
constexpr int32_t unit_frame = 1;          // a frame not yet finished
constexpr int32_t unit_has_movement = 2;   // it has a movement object
constexpr int32_t unit_selfd = 4;          // a self-destruct countdown runs
constexpr int32_t unit_being_built_by = 8; // word 13 names the factory building it
// Bits of the snapshot's request flags.
constexpr int32_t want_features = 1;
constexpr int32_t want_pieces = 2;

// Words a skirmish's session record holds: commander death, mapping, line
// of sight and its kind (the skirmish rules of the game's setup screen).
constexpr std::size_t session_rule_words = 4;
// The rules the next skirmish start plays under, set by
// oa_web_skirmish_rules; without them a skirmish plays the session record
// the campaign file gives it.
std::optional<std::array<int32_t, session_rule_words>> next_skirmish_rules;
// Unit record words the in-game interface reads (oa_web_snapshot): the
// players shown the unit and the players whose radar holds it, a bit each.
constexpr int32_t unit_shown_word = 38;
constexpr int32_t unit_contact_word = 39;
// Bits of a sight cell in oa_web_sight.
constexpr uint8_t sight_cell_seen = 1;   // in the player's line of sight
constexpr uint8_t sight_cell_mapped = 2; // the player has mapped it

// The orders oa_web_order takes, by number.
enum Order : int32_t {
    order_move = 1,
    order_stop = 2,
    order_patrol = 3,
    order_attack = 4,        // a unit target
    order_attack_ground = 5, // a point
    order_guard = 6,
    order_build = 7,       // a mobile builder's structure at a point
    order_factory_add = 8, // parameter units of a type to a factory's queue
    order_factory_remove = 9,
    order_fire_state = 10,
    order_move_state = 11,
    order_self_destruct = 12,
    order_reclaim = 13,         // a unit target
    order_reclaim_feature = 14, // the feature under a point
    order_repair = 15,          // a unit target; a frame is helped to build
    order_dgun = 16,            // the special attack at a point or unit
    order_capture = 17,
    order_activate = 18, // turns a unit on or off as the HUD's button
    order_repair_patrol = 19,
};

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// Reads unit models and scripts from the mounted store.
class StoreReader final : public sim::unit_spawn::AssetReader {
  public:

    explicit StoreReader(const AssetStore& store) : store_(store) {}

    std::optional<std::vector<uint8_t>> read(std::string_view path) override {
        return store_.load_file_contents(path);
    }

  private:

    const AssetStore& store_;
};

/// Lists and reads feature documents from the mounted store.
class StoreFeatureReader final : public sim::map_runtime::FeatureAssetReader {
  public:

    explicit StoreFeatureReader(const AssetStore& store) : store_(store) {}

    data::unit_definitions::Result<std::vector<std::string>> list_effective_recursive(
        std::string_view directory, std::string_view extension
    ) const override {
        return {store_.list_effective_recursive(directory, extension), {}};
    }

    data::unit_definitions::Result<std::string> read(std::string_view path) const override {
        const std::optional<std::vector<uint8_t>> bytes = store_.load_file_contents(path);
        if (!bytes)
            return {
                {}, {data::unit_definitions::ErrorCode::io, 0, std::string(path) + " does not load"}
            };
        return {std::string(bytes->begin(), bytes->end()), {}};
    }

  private:

    const AssetStore& store_;
};

/// The OTA's GlobalHeader, which the match reads its scenario keys from.
struct OtaScenario : sim::scenario::DefinitionHost {
    const formats::tdf::Block* header{};

    int32_t integer(std::string_view key, int32_t fallback) override {
        return formats::tdf::get_int(header, std::string(key).c_str(), fallback);
    }

    std::optional<std::string> text(std::string_view key) override {
        const char* value = formats::tdf::find_value(header, std::string(key).c_str());
        if (value == nullptr)
            return std::nullopt;
        return std::string(value);
    }
};

/// Loads a corpse feature while a unit file is read.
struct Corpses {
    sim::map_runtime::FeatureDefTable& features;
    std::vector<formats::tdf::OwnedDocument>& documents;
    std::string failure;

    static int16_t load(void* context, const char* name) {
        auto& self = *static_cast<Corpses*>(context);
        const auto found =
            sim::map_runtime::find_or_load_feature(self.features, self.documents, name, nullptr);
        if (!found.ok()) {
            self.failure = found.error->message;
            return -1;
        }
        return static_cast<int16_t>(found.index);
    }
};

/// Receives gamedata/los.tdf's tables.
struct LosTables {
    std::vector<sim::visibility_state::AltitudeSightPattern>& patterns;
    std::string error;

    static bool resize(void* context, int16_t table_count) {
        static_cast<LosTables*>(context)->patterns.assign(
            static_cast<std::size_t>(table_count), {}
        );
        return true;
    }

    static bool
    table(void* context, int16_t index, const formats::tdf::Block* section, int16_t line_count) {
        auto& self = *static_cast<LosTables*>(context);
        std::vector<std::string> texts;
        for (int16_t line = 0; line < line_count; ++line) {
            char key[32];
            char text[0x200];
            std::snprintf(key, sizeof key, "line%d", line + 1);
            formats::tdf::get_string(section, key, text, sizeof text, "");
            texts.emplace_back(text);
        }
        const std::vector<std::string_view> lines(texts.begin(), texts.end());
        auto pattern = sim::visibility_state::build_altitude_pattern(lines);
        if (pattern.error != nullptr) {
            self.error =
                "gamedata/los.tdf TABLE" + std::to_string(index + 1) + ": " + pattern.error;
            return false;
        }
        self.patterns[static_cast<std::size_t>(index)] = std::move(pattern);
        return true;
    }
};

/// One player of a skirmish, as the page seats it.
struct SkirmishSeat {
    int32_t status{}; // OA_PLAYER_STATUS_*; FREE leaves the player out
    int32_t side{};   // index in the side data: 0 ARM, 1 CORE in the base game
    int32_t start{};  // the map's start position, from 0
    int32_t alliance{};
};

/// A match over the player's game folder: everything the match keeps
/// pointers into, declared before it so that it outlives it.
struct Loaded : sim::unit_spawn::StartHost {
    std::unique_ptr<AssetStore> store;
    defs::Files files{};
    missions::CampaignFiles campaign_files{};
    missions::CampaignFile campaign{};
    std::optional<formats::tdf::OwnedDocument> ota;
    std::optional<formats::tnt::Map> tnt;
    std::optional<formats::ota::MapMetadata> metadata;
    OtaScenario scenario;
    std::vector<formats::tdf::OwnedDocument> feature_documents;
    sim::map_runtime::FeatureDefTable feature_table;
    std::optional<sim::map_runtime::PreparedMap> prepared;
    sim::combat_state::WeaponRegistry weapons;
    defs::MoveClassTable move_classes{};
    defs::SoundCategoryTable sounds{};
    defs::UnitDefTables units{};
    defs::SideTable sides{};
    std::vector<sim::unit_spawn::LoadedType> loaded;
    std::vector<sim::unit_spawn::Type> types;
    std::vector<std::string> type_names;
    std::vector<data::unit_definitions::UnitDefinition> definitions;
    std::vector<data::unit_definitions::RuntimeDefinitionMetadata> metadata_records;
    std::vector<data::unit_definitions::UnitTargetCategoryMasks> masks;
    std::vector<sim::match_runtime::RuntimeTypeFields> fields;
    std::vector<sim::visibility_state::AltitudeCell> altitude_cells;
    std::vector<sim::visibility_state::AltitudeSightPattern> altitude_patterns;
    std::vector<sim::spatial_state::Plot> plots;
    oa::test::QuietServices services;
    std::unique_ptr<sim::match_runtime::Match> match;

    Loaded() {
        missions::campaign_file_init(&campaign);
        defs::unit_def_tables_init(&units);
    }

    ~Loaded() override {
        match.reset();
        missions::campaign_file_free(&campaign);
        defs::sound_category_table_free(&sounds);
        defs::unit_def_tables_free(&units);
    }

    Loaded(const Loaded&) = delete;
    Loaded& operator=(const Loaded&) = delete;

    uint16_t commander_type_for_side(uint8_t side) override {
        if (side >= sides.count)
            return 0;
        return sim::unit_spawn::find_type_index(type_names, defs::side_at(sides, side)->commander);
    }

    void report_missing_start_position(int32_t index) override {
        throw Failure("the map has no start position " + std::to_string(index + 1));
    }

    void set_camera_position(int32_t, int32_t, uint32_t) override {}

    std::vector<uint8_t> read(const std::string& path) const {
        auto bytes = store->load_file_contents(path);
        if (!bytes)
            throw Failure(path + " is not in the game's archives");
        return std::move(*bytes);
    }

    void mount(const std::filesystem::path& folder) {
        store = std::make_unique<AssetStore>(folder);
        // An installation folder serves as its own disc, as the game mounts it.
        DiscoveryPlan plan{};
        plan.folders_as_disc = true;
        store->discover(plan);
        files = defs::asset_store_files(store.get());
        campaign_files = missions::campaign_asset_files(*store);
    }

    /// Selects a campaign mission by the campaign's name and the mission's
    /// name or number ("2" or "2: CORE KBot Base, Destroy It!"); with no
    /// campaign, the first mission of the ARM or CORE campaigns whose map is
    /// the one named ("AC02").
    void select_mission(const char* campaign_name, const char* mission_name, int32_t difficulty) {
        if (campaign_name == nullptr || campaign_name[0] == '\0') {
            select_mission_on_map(mission_name != nullptr ? mission_name : "", difficulty);
            return;
        }
        missions::CampaignEnv env{&campaign_files, nullptr, difficulty, 0};
        missions::campaign_file_construct(&campaign, missions::SessionKind::campaign, &env);
        if (!missions::campaign_load_file(&campaign, &env, campaign_name))
            throw Failure(std::string("campaign ") + campaign_name + " does not load");
        char list[missions::kMaxCampaignMissions][missions::kCampaignNameBytes]{};
        const int32_t count =
            missions::campaign_load_mission_list(&campaign, list, missions::kMaxCampaignMissions);
        if (count <= 0)
            throw Failure(std::string("campaign ") + campaign_name + " has no mission");
        const char* chosen = nullptr;
        const std::string wanted(mission_name != nullptr ? mission_name : "");
        for (int32_t index = 0; index < count && chosen == nullptr; ++index) {
            const std::string name(list[index]);
            // "2" picks "2: ...", the mission's number before its title.
            if (name == wanted || (!wanted.empty() && name.rfind(wanted + ":", 0) == 0))
                chosen = list[index];
        }
        if (wanted.empty())
            chosen = list[0];
        if (chosen == nullptr)
            throw Failure("mission " + wanted + " is not in " + campaign_name);
        if (!missions::campaign_select_mission(&campaign, &env, chosen))
            throw Failure(std::string("mission ") + chosen + " does not load");
        read_map(campaign.paths[static_cast<int>(missions::CampaignPath::mission)]);
    }

    void select_mission_on_map(const std::string& map, int32_t difficulty) {
        const auto stem_of = [](std::string path) {
            if (const auto slash = path.find_last_of("/\\"); slash != std::string::npos)
                path.erase(0, slash + 1);
            if (const auto dot = path.find_last_of('.'); dot != std::string::npos)
                path.resize(dot);
            for (char& c : path)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return path;
        };
        const std::string wanted = stem_of(map);
        missions::CampaignEnv env{&campaign_files, nullptr, difficulty, 0};
        for (const char* side : {"ARM", "CORE"}) {
            std::vector<char> names(64 * 1024);
            const int32_t count =
                missions::campaign_load_names(&campaign_files, side, names.data(), names.size());
            const char* entry = names.data();
            for (int32_t index = 0; index < count; ++index, entry += std::strlen(entry) + 1) {
                missions::campaign_file_free(&campaign);
                missions::campaign_file_init(&campaign);
                missions::campaign_file_construct(&campaign, missions::SessionKind::campaign, &env);
                if (!missions::campaign_load_file(&campaign, &env, entry))
                    continue;
                char list[missions::kMaxCampaignMissions][missions::kCampaignNameBytes]{};
                const int32_t listed = missions::campaign_load_mission_list(
                    &campaign, list, missions::kMaxCampaignMissions
                );
                for (int32_t mission = 0; mission < listed; ++mission) {
                    if (!missions::campaign_select_mission(&campaign, &env, list[mission]))
                        continue;
                    const char* path =
                        campaign.paths[static_cast<int>(missions::CampaignPath::mission)];
                    if (path != nullptr && stem_of(path) == wanted) {
                        read_map(path);
                        return;
                    }
                }
            }
        }
        throw Failure("no campaign mission plays on " + map);
    }

    /// Selects a map for a skirmish of a number of players.
    void select_map(const char* map, int32_t players, int32_t difficulty) {
        missions::CampaignEnv env{&campaign_files, nullptr, difficulty, players};
        missions::campaign_file_construct(&campaign, missions::SessionKind::skirmish, &env);
        if (!missions::campaign_select_mission(&campaign, &env, map))
            throw Failure(std::string("map ") + map + " does not load");
        read_map(std::string("maps/") + map + ".tnt");
    }

    void read_map(const std::string& path) {
        std::string stem = path;
        if (const auto slash = stem.find_last_of("/\\"); slash != std::string::npos)
            stem.erase(0, slash + 1);
        if (const auto dot = stem.find_last_of('.'); dot != std::string::npos)
            stem.resize(dot);
        const auto tnt_bytes = read("maps/" + stem + ".tnt");
        const auto ota_bytes = read("maps/" + stem + ".ota");
        auto terrain = formats::tnt::parse(tnt_bytes);
        if (!terrain.ok())
            throw Failure("cannot parse the map: " + terrain.error->message);
        tnt = std::move(*terrain.map);
        const std::string_view text(
            reinterpret_cast<const char*>(ota_bytes.data()), ota_bytes.size()
        );
        ota.emplace();
        formats::tdf::ParseError error{};
        if (!ota->parse(text, &error))
            throw Failure("cannot parse the scenario: " + formats::tdf::describe(error));
        scenario.header = formats::tdf::find_child(ota->root(), "GlobalHeader");
        auto parsed = formats::ota::parse(text);
        if (parsed.ok())
            metadata = std::move(*parsed.metadata);
    }

    void load_map() {
        const StoreFeatureReader reader(*store);
        auto documents = sim::map_runtime::load_feature_documents(reader);
        if (!documents)
            throw Failure("cannot load feature definitions: " + documents.error.message);
        feature_documents = std::move(documents.value);
        const auto terrain = sim::map_runtime::resolve_feature_terrain(*tnt, feature_documents);
        if (!terrain.ok())
            throw Failure("cannot resolve map features: " + terrain.error->message);
        if (const auto error = sim::map_runtime::init_feature_table(
                feature_table, *tnt, feature_documents, nullptr
            ))
            throw Failure("cannot load the map's feature table: " + error->message);
        const auto mask_bytes = read(std::string(sim::map_runtime::sight_mask_archive));
        const auto masks_archive = formats::gaf::parse(mask_bytes);
        if (!masks_archive.ok())
            throw Failure("cannot parse visibility masks: " + masks_archive.error->message);
        auto made = sim::map_runtime::prepare(
            *tnt, campaign.surface_metal, *terrain.value, *masks_archive.archive
        );
        if (!made.ok())
            throw Failure("cannot prepare the map: " + made.error->message);
        prepared = std::move(*made.value);
    }

    void load_weapons() {
        auto table = std::make_unique<defs::WeaponTable>();
        defs::weapon_table_init(table.get());
        const defs::WeaponLoadOptions options{
            nullptr, nullptr, campaign.lava_world != 0, false, nullptr, OA_WEAPON_DEF_COUNT
        };
        defs::load_weapon_defs(&files, table.get(), &options);
        const std::size_t installed = sim::combat_state::install_weapon_table(weapons, *table);
        defs::weapon_table_free(table.get());
        if (installed == 0)
            throw Failure("no weapon definitions were installed");
    }

    void load_units() {
        if (!defs::load_move_classes(&files, &move_classes, nullptr, nullptr))
            throw Failure("moveinfo.tdf does not load");
        if (!defs::load_sound_categories(&files, &sounds, nullptr))
            throw Failure("sound.tdf does not load");
        defs::WeaponTdfSet weapon_files{};
        defs::weapon_tdf_set_init(&weapon_files);
        if (!defs::load_weapon_tdf_set(&files, nullptr, false, &weapon_files))
            throw Failure("the weapon files do not list");
        const defs::UnitHeaderSources header_sources{
            "",
            &weapon_files,
            defs::data_layout().build_version[0],
            defs::data_layout().build_version[1],
            false,
            false
        };
        std::vector<std::string> unit_files;
        files.list(
            files.context,
            defs::directory_name(defs::DataDirectory::units),
            defs::unit_extension(),
            [](void* user, const char* name) {
                static_cast<std::vector<std::string>*>(user)->emplace_back(name);
            },
            &unit_files
        );
        if (!defs::unit_def_tables_allocate(&units, static_cast<uint32_t>(unit_files.size() + 1)))
            throw Failure("the unit catalogue exceeds the unit table");
        if (!defs::category_registry_set_mask_types(
                &units.categories, data::limits::Limits{}.category_masks.types
            ))
            throw Failure("the category masks cannot hold the game's unit types");
        for (std::size_t index = 0; index < unit_files.size(); ++index) {
            char path[defs::path_capacity];
            defs::build_variant_path(
                &files,
                path,
                sizeof path,
                defs::directory_name(defs::DataDirectory::units),
                unit_files[index].c_str(),
                defs::unit_extension(),
                nullptr
            );
            bool refused = false;
            if (!defs::load_unit_header(
                    &files, path, units.records[index + 1], header_sources, &refused
                ))
                throw Failure(std::string("cannot load unit header ") + path);
        }
        defs::weapon_tdf_set_free(&weapon_files);
        units.count = defs::unit_defs_finalize_catalog(units.records, units.count);
        const std::size_t count = units.count != 0 ? units.count - 1 : 0;

        Corpses corpses{feature_table, feature_documents, {}};
        const defs::UnitDefLoadHost corpse_host{&corpses, Corpses::load};
        const defs::YardMapRules yard_maps{};
        const defs::UnitDefSources unit_sources{
            "",
            &move_classes,
            weapons.records(),
            &sounds,
            &units.categories,
            &units.blocks,
            &corpse_host,
            yard_maps
        };
        const data::unit_definitions::UnitDefinitionSources definition_sources{
            &move_classes, weapons.records(), &sounds, &units.categories
        };
        StoreReader reader(*store);
        loaded.assign(1, {});
        types.assign(1, {});
        type_names.assign(1, {});
        definitions.reserve(count);
        metadata_records.reserve(count);
        for (std::size_t type_id = 1; type_id <= count; ++type_id) {
            UnitDef& record = units.records[type_id];
            char path[defs::path_capacity];
            defs::build_variant_path(
                &files,
                path,
                sizeof path,
                defs::directory_name(defs::DataDirectory::units),
                record.unit_name,
                defs::unit_extension(),
                nullptr
            );
            if (!defs::load_unit_def(&files, path, record, unit_sources))
                throw Failure(std::string("cannot load unit definition ") + path);
            if (!corpses.failure.empty())
                throw Failure(corpses.failure);
            auto definition =
                data::unit_definitions::unit_definition_from(record, definition_sources);
            auto resolved = data::unit_definitions::resolve_runtime_metadata(
                record, move_classes, units.blocks, yard_maps
            );
            if (!resolved)
                throw Failure(
                    "cannot resolve " + definition.unit_name + ": " + resolved.error.message
                );
            sim::unit_spawn::RuntimeBindings bindings;
            bindings.enabled = true;
            bindings.resolved_weapon_present =
                sim::combat_state::bind_unit_weapons(
                    weapons, {definition.weapon1, definition.weapon2, definition.weapon3}
                )
                    .resolved_nondefault_weapon;
            bindings.default_mission = static_cast<uint8_t>(record.default_mission_type);
            bindings.movement_footprint =
                std::array<int16_t, 2>{resolved.value.footprint_x, resolved.value.footprint_z};
            auto runtime = sim::unit_spawn::load_runtime_type(definition, bindings, reader);
            if (!runtime.load_error.empty())
                throw Failure(runtime.load_error);
            record.bounds_min_y = 0;
            const auto height = formats::objects3d::maximum_height_fixed(*runtime.model);
            if (!height.ok())
                throw Failure("cannot measure the model of " + definition.unit_name);
            record.model_height = *height.value;
            record.size_y = record.model_height - record.bounds_min_y;
            record.flags = (record.flags & ~OA_UNIT_DEF_FLAG_BUILD_MENU_DEFAULT) |
                           (runtime.type.simulation.flags & OA_UNIT_DEF_FLAG_BUILD_MENU_DEFAULT);
            record.gui_page_count = runtime.type.gui_page_count;
            types.push_back(runtime.type);
            type_names.push_back(runtime.unit_name);
            loaded.push_back(std::move(runtime));
            definitions.push_back(std::move(definition));
            metadata_records.push_back(std::move(resolved.value));
        }
        if (!defs::load_build_lists(&files, nullptr, &units) ||
            !defs::load_download_menu(&files, nullptr, &units))
            throw Failure("the build lists do not load");
        masks.assign(loaded.size(), {});
        fields.assign(loaded.size(), {});
        for (std::size_t index = 1; index < loaded.size(); ++index) {
            auto& field = fields[index];
            const auto& resolved = metadata_records[index - 1];
            masks[index] = data::unit_definitions::target_category_masks(
                units.records[index], units.categories
            );
            field.definition = &definitions[index - 1];
            field.yard_mask = resolved.yard_cells;
            field.runtime_metadata = &resolved;
            field.target_masks = &masks[index];
            field.movement_class =
                resolved.movement_class_handle
                    ? static_cast<sim::unit_spawn::AssetHandle>(*resolved.movement_class_handle) +
                          1U
                    : sim::unit_spawn::AssetHandle{0};
            field.corpse_feature = units.records[index].corpse;
        }
        if (const auto error =
                sim::map_runtime::load_feature_links(feature_table, feature_documents, nullptr))
            throw Failure("cannot link feature definitions: " + error->message);
        if (!defs::load_side_data(&files, &sides, nullptr, nullptr) || sides.count == 0)
            throw Failure("the side data does not load");
    }

    /// Builds the match over the loaded map and types.
    void build_match(uint16_t unit_limit, uint32_t seed) {
        std::vector<uint8_t> heights;
        heights.reserve(tnt->attributes.size());
        for (const auto& attribute : tnt->attributes)
            heights.push_back(attribute.height);
        altitude_cells = sim::visibility_state::build_altitude_cells(
            heights,
            static_cast<int32_t>(tnt->attribute_width),
            static_cast<int32_t>(tnt->attribute_height),
            static_cast<uint8_t>(tnt->sea_level)
        );
        LosTables los{altitude_patterns, {}};
        if (!defs::load_gamedata_tables(
                &files, nullptr, {&los, LosTables::resize, LosTables::table}
            ))
            throw Failure(
                los.error.empty() ? std::string("cannot load gamedata/los.tdf") : los.error
            );
        plots.assign(prepared->collision_plots.size(), {});
        for (std::size_t index = 0; index < plots.size(); ++index) {
            const auto& source = prepared->collision_plots[index];
            auto& plot = plots[index];
            plot.high_height = source.high_height;
            plot.low_height = source.low_height;
            plot.blocking_feature = source.blocking_feature;
            plot.metal_feature = source.metal_feature;
            plot.geo_feature = source.geo_feature;
            plot.indestructible_feature = source.indestructible_feature;
            plot.metal = source.metal;
            plot.feature_word = source.feature_word;
            plot.feature_back_x = source.feature_back_x;
            plot.feature_back_z = source.feature_back_z;
            plot.feature_height = source.feature_height;
            plot.feature_footprint_x = source.feature_footprint_x;
            plot.feature_footprint_z = source.feature_footprint_z;
        }
        int32_t session_record[4]{};
        missions::campaign_session_record(&campaign, session_record);
        if (next_skirmish_rules)
            std::copy(next_skirmish_rules->begin(), next_skirmish_rules->end(), session_record);
        const auto visibility_flags = static_cast<uint16_t>(
            (session_record[1] & 1) | ((session_record[2] & 1) << 1) |
            ((session_record[3] & 1) << 2)
        );
        sim::match_runtime::OfflineInputs inputs{
            *tnt,
            loaded,
            types,
            fields,
            weapons,
            prepared->terrain_values,
            prepared->sight_masks,
            prepared->sight_width,
            prepared->sight_height,
            unit_limit,
            visibility_flags,
            0,
            ticks_per_second,
            seed,
            &scenario,
            [] { return 1000u; },
            plots,
            sim::visibility_state::AltitudeSightData{
                prepared->sight_width, prepared->sight_height, altitude_cells, altitude_patterns
            },
            scenario.integer("MinWindSpeed", 0),
            scenario.integer("MaxWindSpeed", 0),
            static_cast<float>(scenario.integer("TidalStrength", 0)),
            feature_table.defs
        };
        inputs.unit_defs = {units.records, units.count};
        if (const char* refused = sim::match_runtime::Match::input_error(inputs))
            throw Failure(std::string("cannot start the match: ") + refused);
        match = std::make_unique<sim::match_runtime::Match>(inputs, services);
        if (const char* fault = match->fault())
            throw Failure(std::string("the match is not usable: ") + fault);
        World& world = match->state();
        for (std::size_t type = 1; type < world.unit_def_count && type < type_names.size(); ++type)
            std::snprintf(
                world.unit_defs[type].unit_name,
                sizeof world.unit_defs[type].unit_name,
                "%s",
                type_names[type].c_str()
            );
        world.game.unit_def_count = static_cast<int32_t>(world.unit_def_count);
        std::memcpy(world.game.session_record, session_record, sizeof session_record);
        const std::vector<Side> side_list = defs::side_records(sides);
        match->bind_sides(side_list, sides.count);
    }

    /// Seats the mission's two players and places its units, as mission.cpp
    /// does: the player on ARM, the computer on CORE.
    void seat_mission() {
        World& world = match->state();
        for (uint32_t slot = 0; slot < OA_PLAYER_RECORD_COUNT; ++slot) {
            PlayerSetupInfo& info = world.player_info[slot];
            info = {};
            info.color = static_cast<uint8_t>(slot);
            world_player_record(&world, slot)->info = oa_ref_from_index(slot);
            if (slot < 2) {
                info.side = static_cast<uint8_t>(slot);
                info.state = static_cast<uint8_t>(
                    slot == 0 ? OA_PLAYER_STATUS_LOCAL : OA_PLAYER_STATUS_COMPUTER
                );
            }
        }
        world.player_info[0].options |= OA_SETUP_OPTION_STARTED;
        ui::hud::init_player_slot(
            world, 0, OA_PLAYER_STATUS_LOCAL, missions::SessionKind::campaign, stand_in_memory
        );
        ui::hud::init_player_slot(
            world, 1, OA_PLAYER_STATUS_COMPUTER, missions::SessionKind::campaign, stand_in_memory
        );
        world.game.player_count = 2;
        for (uint8_t player = 0; player < 2; ++player) {
            match->simulation().players[player].present = true;
            match->simulation().players[player].status =
                player == 0 ? OA_PLAYER_STATUS_LOCAL : OA_PLAYER_STATUS_COMPUTER;
            std::array<uint8_t, 10> allies{};
            allies[player] = 1;
            match->configure_player_alliances(player, allies);
            match->world().players[player].setup_side = player;
        }
        std::array<uint8_t, 10> local_allies{};
        local_allies[0] = 1;
        match->configure_outcomes(0, local_allies, false);
        if (!sim::match_runtime::create_mission_units(*match, campaign.units, campaign.unit_count))
            throw Failure("the mission's units were not created");
        // A mission grants its resources as start storage and stores.
        ui::hud::MissionResources resources{};
        std::memcpy(resources.metal, campaign.metal, sizeof resources.metal);
        std::memcpy(resources.energy, campaign.energy, sizeof resources.energy);
        ui::hud::set_starting_resources(
            world, missions::SessionKind::campaign, &resources, nullptr
        );
    }

    /// Seats a skirmish's players and places each one's commander at its
    /// start position, as the game's skirmish start does with fixed
    /// positions. The first seated player is the local one.
    void seat_skirmish(std::span<const SkirmishSeat> seats, int32_t metal, int32_t energy) {
        World& world = match->state();
        std::vector<sim::unit_spawn::StartMarker> markers;
        const formats::ota::Schema* schema =
            metadata ? formats::ota::select_multiplayer_schema(
                           *metadata,
                           static_cast<int32_t>(std::count_if(
                               seats.begin(),
                               seats.end(),
                               [](const SkirmishSeat& seat) { return seat.status != 0; }
                           ))
                       )
                     : nullptr;
        if (schema != nullptr)
            for (const auto& position : schema->start_positions)
                markers.push_back({1, position.index, position.x, position.z});
        if (markers.empty())
            throw Failure("the map has no start positions");
        int32_t local = -1;
        for (std::size_t player = 0; player < seats.size(); ++player)
            if (seats[player].status == OA_PLAYER_STATUS_LOCAL && local < 0)
                local = static_cast<int32_t>(player);
        if (local < 0)
            throw Failure("a skirmish needs a local player");
        int32_t seated = 0;
        for (uint32_t slot = 0; slot < OA_PLAYER_RECORD_COUNT; ++slot) {
            PlayerSetupInfo& info = world.player_info[slot];
            info = {};
            info.color = static_cast<uint8_t>(slot);
            world_player_record(&world, slot)->info = oa_ref_from_index(slot);
            if (slot < seats.size() && seats[slot].status != 0) {
                info.side = static_cast<uint8_t>(seats[slot].side);
                info.state = static_cast<uint8_t>(seats[slot].status);
            }
        }
        world.player_info[local].options |= OA_SETUP_OPTION_STARTED;
        std::array<ui::hud::SkirmishSlot, OA_PLAYER_COUNT> seeds{};
        for (std::size_t player = 0; player < seats.size(); ++player) {
            if (seats[player].status == 0)
                continue;
            ui::hud::init_player_slot(
                world,
                static_cast<uint8_t>(player),
                static_cast<uint8_t>(seats[player].status),
                missions::SessionKind::skirmish,
                stand_in_memory
            );
            seeds[player].controller = seats[player].status;
            seeds[player].side = seats[player].side;
            seeds[player].alliance = seats[player].alliance;
            seeds[player].metal = metal;
            seeds[player].energy = energy;
            seeds[player].color = static_cast<int32_t>(player);
            ++seated;
        }
        world.game.player_count = seated;
        for (std::size_t player = 0; player < seats.size(); ++player) {
            auto& simulation_player = match->simulation().players[player];
            simulation_player.present = seats[player].status != 0;
            simulation_player.status = static_cast<uint8_t>(seats[player].status);
            if (seats[player].status == 0)
                continue;
            std::array<uint8_t, 10> allies{};
            for (std::size_t other = 0; other < seats.size(); ++other)
                allies[other] = static_cast<uint8_t>(
                    other == player ||
                    (seats[other].status != 0 && seats[other].alliance == seats[player].alliance)
                );
            match->configure_player_alliances(static_cast<uint8_t>(player), allies);
            std::copy(allies.begin(), allies.end(), world.game.players[player].alliance);
            match->world().players[player].setup_side = static_cast<uint8_t>(seats[player].side);
        }
        std::array<uint8_t, 10> local_allies{};
        for (std::size_t other = 0; other < seats.size(); ++other)
            local_allies[other] = static_cast<uint8_t>(
                static_cast<int32_t>(other) == local ||
                (seats[other].status != 0 && seats[other].alliance == seats[local].alliance)
            );
        match->configure_outcomes(static_cast<uint8_t>(local), local_allies, true);
        for (std::size_t player = 0; player < seats.size(); ++player) {
            if (seats[player].status == 0)
                continue;
            const sim::unit_spawn::PlayerSetup setup{
                static_cast<uint8_t>(seats[player].side),
                static_cast<uint8_t>(player),
                metal,
                energy
            };
            const auto started = match->start_player(
                static_cast<uint8_t>(player),
                setup,
                markers,
                seats[player].start,
                view_width,
                view_height,
                *this
            );
            if (!started.position_found || started.unit == nullptr)
                throw Failure(
                    "player " + std::to_string(player + 1) + "'s commander was not placed"
                );
        }
        ui::hud::set_starting_resources(
            world, missions::SessionKind::skirmish, nullptr, seeds.data()
        );
    }

    /// Gives the computer players their profile and every type's build list,
    /// as the game does as the match starts.
    void seat_computer_players(bool campaign_session) {
        std::vector<uint16_t> lists;
        for (uint32_t type = 0; type < units.count; ++type) {
            const auto& unit = units.records[type];
            const uint16_t* ids = defs::unit_def_build_ids(&units, unit);
            const uint32_t count = ids != nullptr ? unit.build_id_count : 0;
            lists.push_back(static_cast<uint16_t>(count));
            lists.insert(lists.end(), ids, ids + count);
        }
        std::string profile;
        const char* named = missions::campaign_path(&campaign, missions::CampaignPath::ai_profile);
        for (const std::string& path :
             {std::string(named != nullptr ? named : ""),
              defs::data_path(defs::DataDirectory::ai, "default.txt")}) {
            if (path.empty())
                continue;
            if (auto bytes = store->load_file_contents(path)) {
                profile.assign(bytes->begin(), bytes->end());
                break;
            }
        }
        if (!sim::ai::configure_match_computer_players(*match, profile, lists, campaign_session))
            throw Failure("cannot store the computer players' profile and build lists");
        if (units.build_menu_runs != nullptr &&
            !sim::ai::set_match_build_menus(
                *match,
                std::span<const uint16_t>(units.build_menu_runs, units.build_menu_run_length)
            ))
            throw Failure("cannot store the players' build menus");
    }
};

constexpr int32_t map_cells = 32;
constexpr uint16_t scene_builder_type = 1; // mobile builder
constexpr uint16_t scene_factory_type = 2; // 2x2 structure that builds tanks
constexpr uint16_t scene_tank_type = 3;    // mobile unit
constexpr std::size_t scene_type_count = 4;
constexpr uint32_t scene_first_tick = 100;

/// match.cpp's scene, field for field: a builder, a tank and a factory type
/// on a flat 32 by 32 cell map with no game data. Its digests are the ones
/// oa-web-match prints for the same orders on the same ticks.
struct Scene {
    formats::tnt::Map map;
    std::vector<sim::visibility_state::TerrainCell> terrain =
        std::vector<sim::visibility_state::TerrainCell>(map_cells * map_cells);
    std::array<sim::visibility_state::SightMask, 1> masks{};
    std::shared_ptr<formats::objects3d::Model> model =
        std::make_shared<formats::objects3d::Model>();
    std::shared_ptr<formats::cob::CobProgram> script = std::make_shared<formats::cob::CobProgram>();
    std::shared_ptr<formats::cob::CobProgram> factory_script =
        std::make_shared<formats::cob::CobProgram>();
    std::array<sim::unit_spawn::LoadedType, scene_type_count> loaded;
    std::array<sim::unit_spawn::Type, scene_type_count> types;
    std::array<data::unit_definitions::UnitDefinition, scene_type_count> defs;
    data::unit_definitions::UnitTargetCategoryMasks target_masks;
    data::unit_definitions::RuntimeDefinitionMetadata metadata;
    std::array<sim::match_runtime::RuntimeTypeFields, scene_type_count> fields{};
    std::array<uint8_t, 4> yard{4, 4, 4, 4};
    // Open-yard cells, free for a product once the yard opens.
    std::array<uint8_t, 4> factory_yard{0x35, 0x35, 0x35, 0x35};
    std::vector<sim::spatial_state::Plot> plots =
        std::vector<sim::spatial_state::Plot>(map_cells * map_cells);
    sim::combat_state::WeaponRegistry weapons;
    oa::test::QuietServices services;
    oa::test::EmptyScenario scenario;
    std::vector<std::string> type_names{"", "BUILDER", "FACTORY", "TANK"};
    std::unique_ptr<sim::match_runtime::Match> match;

    Scene() {
        map.attribute_width = map.attribute_height = map_cells;
        map.attributes.resize(map_cells * map_cells);
        masks[0].width = masks[0].height = 1;
        masks[0].pixels.assign(1, 1);
        model->objects.resize(1);
        model->objects[0].name = "root";
        model->objects[0].vertices = {{0, 0, 0}, {0, 20 << 16, 0}};
        script->code = {sim::script_vm::opcode::return_};
        script->scripts = {{"Create", 0}};
        script->entry_points = {0};
        script->piece_names = {"root"};
        // Activate opens the yard (YARD_OPEN) and enters the build stance.
        using namespace sim::script_vm;
        factory_script->code = {
            opcode::return_,
            opcode::push_constant,
            18,
            opcode::push_constant,
            1,
            opcode::set_unit_value,
            opcode::push_constant,
            5,
            opcode::push_constant,
            1,
            opcode::set_unit_value,
            opcode::return_
        };
        factory_script->scripts = {{"Create", 0}, {"Activate", 1}};
        factory_script->entry_points = {0, 1};
        factory_script->piece_names = {"root"};
        for (std::size_t i = 1; i < scene_type_count; ++i) {
            loaded[i].model = model;
            loaded[i].script = script;
            types[i].simulation.flags = OA_UNIT_DEF_FLAG_AVAILABLE;
            types[i].simulation.maximum_health = 100;
            types[i].footprint_x = types[i].footprint_z = 1;
            types[i].bm_code = 1;
            types[i].model = reinterpret_cast<uintptr_t>(model.get());
            types[i].cob = reinterpret_cast<uintptr_t>(script.get());
            defs[i].sight_distance = 200;
            defs[i].acceleration_fixed = 65536;
            defs[i].brake_rate_fixed = 65536;
            defs[i].max_velocity_fixed = 2 * 65536;
            defs[i].turn_rate = 1024;
            defs[i].worker_time = 60;
            defs[i].build_distance = 64;
            defs[i].build_time = 100;
            defs[i].build_cost_energy = 200;
            defs[i].build_cost_metal = 50;
            defs[i].energy_storage = 1000.0F;
            defs[i].metal_storage = 1000.0F;
            fields[i].definition = &defs[i];
            fields[i].yard_mask = yard;
            fields[i].runtime_metadata = &metadata;
            fields[i].target_masks = &target_masks;
        }
        types[scene_builder_type].simulation.flags |= OA_UNIT_DEF_FLAG_BUILDER;
        types[scene_builder_type].simulation.abilities =
            OA_UNIT_DEF_ABILITY_CAN_MOVE | OA_UNIT_DEF_ABILITY_CAN_REPAIR |
            OA_UNIT_DEF_ABILITY_CAN_RECLAMATE | OA_UNIT_DEF_ABILITY_CAN_PATROL |
            OA_UNIT_DEF_ABILITY_CAN_GUARD;
        types[scene_factory_type].simulation.flags |= OA_UNIT_DEF_FLAG_BUILDER;
        types[scene_factory_type].simulation.maximum_health = 1000;
        types[scene_factory_type].bm_code = 0;
        types[scene_factory_type].footprint_x = types[scene_factory_type].footprint_z = 2;
        loaded[scene_factory_type].script = factory_script;
        types[scene_factory_type].cob = reinterpret_cast<uintptr_t>(factory_script.get());
        fields[scene_factory_type].yard_mask = factory_yard;
        types[scene_tank_type].simulation.abilities =
            OA_UNIT_DEF_ABILITY_CAN_MOVE | OA_UNIT_DEF_ABILITY_CAN_PATROL;
        for (const auto mobile : {scene_builder_type, scene_tank_type})
            defs[mobile].can_move = defs[mobile].can_patrol = true;
        for (std::size_t i = 1; i < scene_type_count; ++i) {
            loaded[i].type = types[i];
            if (i != scene_factory_type)
                fields[i].movement_class = 0;
        }
        loaded[scene_tank_type].unit_name = "TANK";
        sim::match_runtime::OfflineInputs input{
            map,
            loaded,
            types,
            fields,
            weapons,
            terrain,
            masks,
            16,
            16,
            12,
            2,
            0,
            30,
            1,
            &scenario,
            {},
            plots,
            {}
        };
        match = std::make_unique<sim::match_runtime::Match>(input, services);
        match->configure_strategic_environment({0, 0.5F, 0});
        for (uint8_t p = 0; p < 2; ++p) {
            match->simulation().players[p].present = true;
            match->simulation().players[p].status = p == 0 ? 1 : 2;
            std::array<uint8_t, 10> allies{};
            allies[p] = 1;
            match->configure_player_alliances(p, allies);
            auto& player = match->state().game.players[p];
            player.energy = player.energy_storage = 1000.0F;
            player.metal = player.metal_storage = 1000.0F;
        }
        std::array<uint8_t, 10> local_allies{};
        local_allies[0] = 1;
        match->configure_outcomes(0, local_allies, true);
        match->state().game.tick = scene_first_tick;
    }
};

/// The bridge's one session: the match, the tables the page reads its types
/// from, the clock and the snapshot buffer.
struct Session {
    std::filesystem::path folder;
    std::unique_ptr<Loaded> game;
    std::unique_ptr<Scene> scene;
    sim::match_runtime::Match* match{};
    const std::vector<std::string>* type_names{};
    std::span<const sim::unit_spawn::Type> types;
    uint32_t clock{};
    uint64_t digest{};
    std::string error;
    std::string text;
    std::vector<int32_t> snapshot;
    std::vector<uint8_t> sight;
    uint8_t building_build_kind{};
    uint8_t fire_order_kind{};
    uint8_t move_order_kind{};

    void clear() {
        match = nullptr;
        type_names = nullptr;
        types = {};
        game.reset();
        scene.reset();
        digest = 0;
        clock = 0;
    }

    void begin(sim::match_runtime::Match& started, const std::vector<std::string>& names) {
        match = &started;
        type_names = &names;
        clock = started.state().game.tick;
        building_build_kind = data::mission_types::index_for_name("BUILDINGBUILD");
        fire_order_kind = data::mission_types::index_for_name("STANDING_FIREORDER");
        move_order_kind = data::mission_types::index_for_name("STANDING_MOVEORDER");
        refresh_digest();
    }

    void refresh_digest() {
        base::game_loop::Timing timing;
        timing.tick = match->state().game.tick;
        digest = sim::trace::match_state_hash(*match, timing, 0, 0, nullptr);
    }
};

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

/// Starts a session on a loaded game, catching the loaders' failures.
template <typename Start>
int32_t start_loaded(Start start) {
    session.clear();
    session.error.clear();
    if (session.folder.empty())
        return fail("no game folder is open");
    try {
        auto game = std::make_unique<Loaded>();
        game->mount(session.folder);
        start(*game);
        session.game = std::move(game);
        session.types = session.game->types;
        session.begin(*session.game->match, session.game->type_names);
        return 0;
    } catch (const std::exception& failure) {
        session.clear();
        return fail(failure.what());
    }
}

} // namespace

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
        game.build_match(
            static_cast<uint16_t>(std::clamp(unit_limit, 1, int32_t{default_unit_limit})), seed
        );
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
/// count), pieces, the first piece's index and their count, and the head
/// order's first parameter (the type a builder builds) and phase.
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
