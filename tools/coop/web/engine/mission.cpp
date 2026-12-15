// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// A campaign mission from the player's own game folder, loaded by the
// engine's data and simulation libraries and played for a number of ticks
// with scripted orders, the same program built for the browser and for this
// machine. The folder's archives mount as the game mounts an installation;
// the mission's map, features, weapons, units and placed units load from
// them; the first unit of the local player is sent to a point, stopped,
// and told to build a structure; each tick prints the tick and the
// match-state digest. check.py compares the lines of the two builds.
//
// The load follows the game's mission start in its order, but leaves out
// what the browser cannot use yet or what changes no result here: no mod
// profile, no rule keys, no build menus, no sound, no feature drawing, no
// campaign unit availability (every unit stays buildable) and no computer
// player. Its digests are this program's on each build, not the game's.
//
//   oa-web-mission <game folder> [campaign file] [mission name] [ticks] [structure]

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
#include "oa/data/unit_definitions.hpp"
#include "oa/formats/gaf.hpp"
#include "oa/formats/hpi.hpp"
#include "oa/formats/tdf.hpp"
#include "oa/formats/tnt.hpp"
#include "oa/sim/combat_state.hpp"
#include "oa/sim/map_runtime.hpp"
#include "oa/sim/map_runtime/feature_defs.hpp"
#include "oa/sim/match_runtime.hpp"
#include "oa/sim/match_runtime/mission_unit_binding.hpp"
#include "oa/sim/state_hash.hpp"
#include "oa/sim/unit_spawn/spawn_runtime.hpp"
#include "oa/sim/visibility_state.hpp"
#include "oa/test/match_services.hpp"
#include "oa/ui/hud/player_records.hpp"

#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

using namespace oa;
namespace defs = oa::data::defs;
namespace missions = oa::data::campaign;

namespace {

constexpr uint32_t default_ticks = 360;
constexpr const char* default_structure = "ARMSOLAR";
// The match's seed: the one the native co-op check plays.
constexpr uint32_t random_seed = 73517;
// The memory a player's record says its machine has, as the game's start
// writes it for a machine that does not report one.
constexpr int32_t stand_in_memory = 256 * 0x100000;

// The orders, by the tick counted from the start of the run, and where they
// send the unit, in world units from where it starts.
constexpr uint32_t move_tick = 4;
constexpr uint32_t stop_tick = 60;
constexpr uint32_t build_tick = 90;
constexpr int32_t move_x = 120;
constexpr int32_t move_z = -90;
constexpr int32_t build_x = 160;
constexpr int32_t build_z = 0;
constexpr std::array<uint32_t, 6> report_ticks{0, 59, 60, 89, 200, 359};

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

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

/// Everything the match keeps pointers into, declared before it so that it
/// outlives it.
struct Mission {
    std::unique_ptr<AssetStore> store;
    defs::Files files{};
    missions::CampaignFiles campaign_files{};
    missions::CampaignFile campaign{};
    std::optional<formats::tdf::OwnedDocument> ota;
    std::optional<formats::tnt::Map> tnt;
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
    std::vector<data::unit_definitions::RuntimeDefinitionMetadata> metadata;
    std::vector<data::unit_definitions::UnitTargetCategoryMasks> masks;
    std::vector<sim::match_runtime::RuntimeTypeFields> fields;
    std::vector<sim::visibility_state::AltitudeCell> altitude_cells;
    std::vector<sim::visibility_state::AltitudeSightPattern> altitude_patterns;
    std::vector<sim::spatial_state::Plot> plots;
    oa::test::QuietServices services;
    std::unique_ptr<sim::match_runtime::Match> match;

    Mission() {
        missions::campaign_file_init(&campaign);
        defs::unit_def_tables_init(&units);
    }

    ~Mission() {
        match.reset();
        missions::campaign_file_free(&campaign);
        defs::sound_category_table_free(&sounds);
        defs::unit_def_tables_free(&units);
    }

    Mission(const Mission&) = delete;
    Mission& operator=(const Mission&) = delete;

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
        std::printf("mounted %zu archives\n", store->mount_paths().size());
    }

    void select(const char* campaign_name, const char* mission_name) {
        missions::CampaignEnv env{&campaign_files, nullptr, 1, 0};
        missions::campaign_file_construct(&campaign, data::campaign::SessionKind::campaign, &env);
        // The ARM campaigns the game offers, in its order; the first unless
        // one is named.
        std::vector<char> names(64 * 1024);
        const int32_t count =
            missions::campaign_load_names(&campaign_files, "ARM", names.data(), names.size());
        std::string first;
        const char* entry = names.data();
        for (int32_t index = 0; index < count; ++index) {
            std::printf("campaign %s\n", entry);
            if (first.empty())
                first = entry;
            entry += std::strlen(entry) + 1;
        }
        if (campaign_name == nullptr)
            campaign_name = first.c_str();
        if (!missions::campaign_load_file(&campaign, &env, campaign_name))
            throw Failure(std::string("campaign ") + campaign_name + " does not load");
        char missions_list[missions::kMaxCampaignMissions][missions::kCampaignNameBytes]{};
        const int32_t mission_count = missions::campaign_load_mission_list(
            &campaign, missions_list, missions::kMaxCampaignMissions
        );
        if (mission_count <= 0)
            throw Failure(std::string("campaign ") + campaign_name + " has no mission");
        for (int32_t index = 0; index < mission_count; ++index)
            std::printf("listed %s\n", missions_list[index]);
        if (mission_name == nullptr)
            mission_name = missions_list[0];
        if (!missions::campaign_select_mission(&campaign, &env, mission_name))
            throw Failure(std::string("mission ") + mission_name + " is not in " + campaign_name);
        const std::string map = campaign.paths[static_cast<int>(missions::CampaignPath::mission)];
        std::printf(
            "mission %s map %s units %" PRId32 " features %" PRId32 "\n",
            campaign.mission_name,
            map.c_str(),
            campaign.unit_count,
            campaign.feature_count
        );
        std::string stem = map;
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
        ota.emplace();
        formats::tdf::ParseError error{};
        if (!ota->parse(
                std::string_view(reinterpret_cast<const char*>(ota_bytes.data()), ota_bytes.size()),
                &error
            ))
            throw Failure("cannot parse the scenario: " + formats::tdf::describe(error));
        scenario.header = formats::tdf::find_child(ota->root(), "GlobalHeader");
        std::printf(
            "map %s %" PRIu32 "x%" PRIu32 " plots\n",
            stem.c_str(),
            tnt->attribute_width,
            tnt->attribute_height
        );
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
        std::printf("weapons %zu\n", installed);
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
        metadata.reserve(count);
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
            metadata.push_back(std::move(resolved.value));
        }
        if (!defs::load_build_lists(&files, nullptr, &units) ||
            !defs::load_download_menu(&files, nullptr, &units))
            throw Failure("the build lists do not load");
        masks.assign(loaded.size(), {});
        fields.assign(loaded.size(), {});
        for (std::size_t index = 1; index < loaded.size(); ++index) {
            auto& field = fields[index];
            const auto& resolved = metadata[index - 1];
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
        std::printf("unit types %zu\n", count);
    }

    void start() {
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
            static_cast<uint16_t>(campaign.units_per_player > 0 ? campaign.units_per_player : 250),
            visibility_flags,
            0,
            30,
            random_seed,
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
        // The mission seats the player on ARM and the computer on CORE, as
        // the game's campaign start does.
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
        std::printf(
            "resources metal %.0f energy %.0f\n",
            static_cast<double>(campaign.metal[0]),
            static_cast<double>(campaign.energy[0])
        );
    }
};

/// The local player's first unit that can move, and its first that can
/// build a type, in slot order; null when it has none.
const sim::unit_spawn::Slot* first_mover(const Mission& mission) {
    for (const auto& slot : mission.match->world().slots)
        if (slot.unit && slot.record.type_index != 0 && slot.record.owner_index == 0 &&
            mission.definitions[static_cast<std::size_t>(slot.record.type_index) - 1].can_move)
            return &slot;
    return nullptr;
}

const sim::unit_spawn::Slot* first_builder_of(const Mission& mission, uint16_t product) {
    for (const auto& slot : mission.match->world().slots) {
        if (!slot.unit || slot.record.type_index == 0 || slot.record.owner_index != 0)
            continue;
        const UnitDef& record = mission.units.records[slot.record.type_index];
        const uint16_t* ids = defs::unit_def_build_ids(&mission.units, record);
        for (uint32_t index = 0; ids != nullptr && index < record.build_id_count; ++index)
            if (ids[index] == product)
                return &slot;
    }
    return nullptr;
}

const std::vector<std::string>* shown_names{};

void report(uint32_t step, const char* name, const sim::unit_spawn::Slot* slot) {
    if (slot == nullptr) {
        std::printf("unit %" PRIu32 " %s none\n", step, name);
        return;
    }
    std::printf(
        "unit %" PRIu32 " %s %" PRIu16 " %s owner=%d x=%" PRId32 " z=%" PRId32
        " build_remaining=%.6f\n",
        step,
        name,
        slot->unit_index,
        shown_names->at(static_cast<std::size_t>(slot->record.type_index)).c_str(),
        static_cast<int>(slot->record.owner_index),
        static_cast<int32_t>(slot->record.position.x),
        static_cast<int32_t>(slot->record.position.z),
        static_cast<double>(slot->record.build_remaining)
    );
}

int run(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(
            stderr,
            "usage: oa-web-mission <game folder> [campaign file] [mission name] [ticks] "
            "[structure]\n"
        );
        return 2;
    }
    const char* campaign_name = argc > 2 && argv[2][0] != '\0' ? argv[2] : nullptr;
    const char* mission_name = argc > 3 && argv[3][0] != '\0' ? argv[3] : nullptr;
    const uint32_t ticks =
        argc > 4 ? static_cast<uint32_t>(std::strtoul(argv[4], nullptr, 10)) : default_ticks;
    const char* structure = argc > 5 ? argv[5] : default_structure;
    const auto started = std::chrono::steady_clock::now();
    Mission mission;
    mission.mount(std::filesystem::path(argv[1]));
    mission.select(campaign_name, mission_name);
    mission.load_map();
    mission.load_weapons();
    mission.load_units();
    mission.start();
    auto& match = *mission.match;
    shown_names = &mission.type_names;
    for (const auto& slot : match.world().slots)
        if (slot.unit && slot.record.type_index != 0)
            report(0, "placed", &slot);
    const uint16_t structure_type = sim::unit_spawn::find_type_index(mission.type_names, structure);
    if (structure_type == 0)
        throw Failure(std::string(structure) + " is not a unit of this game");
    const auto* unit = first_mover(mission);
    const auto* builder = first_builder_of(mission, structure_type);
    if (unit == nullptr)
        throw Failure("the local player has no unit that moves");
    // A mission whose units cannot build the structure plays without the
    // build order.
    const uint16_t unit_id = unit->unit_index;
    const uint16_t builder_id = builder != nullptr ? builder->unit_index : 0;
    const int32_t start_x = static_cast<int32_t>(unit->record.position.x);
    const int32_t start_z = static_cast<int32_t>(unit->record.position.z);
    const int32_t site_x =
        builder != nullptr ? static_cast<int32_t>(builder->record.position.x) + (build_x << 16) : 0;
    const int32_t site_z =
        builder != nullptr ? static_cast<int32_t>(builder->record.position.z) + (build_z << 16) : 0;
    std::fprintf(stderr, "load seconds %.3f\n", seconds_since(started));
    const auto played = std::chrono::steady_clock::now();
    base::game_loop::Timing timing;
    uint32_t clock = match.state().game.tick;
    for (uint32_t step = 0; step < ticks; ++step) {
        if (step == move_tick)
            (void)match.issue_ground_move(
                unit_id, {start_x + (move_x << 16), 0, start_z + (move_z << 16)}, false
            );
        if (step == stop_tick)
            (void)match.issue_stop(unit_id);
        if (step == build_tick && builder_id != 0)
            (void)match.issue_mobile_build(builder_id, structure_type, {site_x, 0, site_z}, false);
        match.simulation().tick = clock++;
        match.tick();
        if (const char* fault = match.fault()) {
            std::printf("fault at %" PRIu32 ": %s\n", step, fault);
            return 1;
        }
        timing.tick = match.state().game.tick;
        const uint64_t digest = sim::trace::match_state_hash(match, timing, 0, 0, nullptr);
        std::printf("tick %" PRIu32 " %016" PRIx64 "\n", step, digest);
        for (const uint32_t wanted : report_ticks)
            if (step == wanted) {
                report(step, "mover", &match.world().slots[unit_id]);
                report(
                    step, "builder", builder_id != 0 ? &match.world().slots[builder_id] : nullptr
                );
                const sim::unit_spawn::Slot* built = nullptr;
                for (const auto& slot : match.world().slots)
                    if (slot.unit && slot.record.type_index == structure_type)
                        built = &slot;
                report(step, structure, built);
            }
    }
    std::fprintf(stderr, "tick seconds %.3f\n", seconds_since(played));
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::printf("failed: %s\n", error.what());
        return 1;
    }
}
