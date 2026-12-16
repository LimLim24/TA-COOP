// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The campaigns of the player's archives and the start of their missions,
// behind the bridge's C interface (bridge.cpp). The campaigns are listed and
// their missions bound by the engine's own campaign loader
// (src/data/campaign), as the game's campaign screens list and bind them
// (src/app/runtime_campaign.cpp). A mission then starts as the game's
// campaign start does (start_campaign_mission and bootstrap_match): the
// mission's use-only file decides which unit types exist, the local player
// plays the campaign's side in slot 0 against the computer in slot 1, the
// mission's GlobalHeader conditions decide victory and defeat, and its
// header's resources fund both players.
//
// The page reads a mission's briefing, its narration and anything else it
// needs from the archives through oa_web_read, so that it sees what the
// engine's loader sees.

#include "bridge.hpp"

#include "oa/sim/scenario/state.hpp"
#include "oa/sim/session.hpp"
#include "oa/ui/campaign/campaign.hpp"

#include <cstdio>

namespace oa_web {

namespace {

// The map kinds of the game's map list (ui/frontend_state's map_list_kind):
// the conditions of a map are kept in a save only on a campaign mission's.
constexpr int32_t campaign_map_kind = 1;
// Mission lists hold at most this many names (kMaxCampaignMissions).
constexpr std::size_t campaign_list_bytes = 64 * 1024;
// Bits of the start flags beyond bridge.cpp's.
constexpr int32_t start_campaign_rules = 4; // the game's campaign start; always set here

/// The archives mounted for listing campaigns and reading files, kept from
/// one call to the next while the folder stays the same.
struct Catalogue {
    std::filesystem::path folder;
    std::unique_ptr<AssetStore> store;
    missions::CampaignFiles files{};
    std::vector<uint8_t> file;
    std::string text;
};

Catalogue catalogue;

Catalogue* open_catalogue() {
    if (session.folder.empty())
        return nullptr;
    if (!catalogue.store || catalogue.folder != session.folder) {
        catalogue.store = std::make_unique<AssetStore>(session.folder);
        DiscoveryPlan plan{};
        plan.folders_as_disc = true;
        catalogue.store->discover(plan);
        catalogue.files = missions::campaign_asset_files(*catalogue.store);
        catalogue.folder = session.folder;
    }
    return &catalogue;
}

/// Appends text to a JSON document as a quoted string.
void quote(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (byte < 0x20) {
            char escaped[8];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", byte);
            out += escaped;
        } else if (byte >= 0x80) {
            // The game's text is its one-byte code page (Windows-1252); the
            // page reads Latin-1, which matches it for letters.
            out += static_cast<char>(0xc0 | (byte >> 6));
            out += static_cast<char>(0x80 | (byte & 0x3f));
        } else
            out += c;
    }
    out += '"';
}

void field(std::string& out, const char* name, std::string_view text) {
    if (out.back() != '{')
        out += ',';
    quote(out, name);
    out += ':';
    quote(out, text);
}

void field(std::string& out, const char* name, double value) {
    if (out.back() != '{')
        out += ',';
    quote(out, name);
    char number[32];
    std::snprintf(number, sizeof number, ":%.9g", value);
    out += number;
}

std::string text_of(const char* text) {
    return text != nullptr ? std::string(text) : std::string();
}

/// The campaign names one side lists, in the game's order.
std::vector<std::string> campaign_names(const missions::CampaignFiles& files, const char* side) {
    std::vector<char> names(campaign_list_bytes);
    const int32_t count = missions::campaign_load_names(&files, side, names.data(), names.size());
    std::vector<std::string> found;
    const char* entry = names.data();
    for (int32_t index = 0; index < count; ++index, entry += std::strlen(entry) + 1)
        found.emplace_back(entry);
    return found;
}

/// A campaign object, freed as it leaves scope.
struct Bound {
    missions::CampaignFile file{};

    Bound() { missions::campaign_file_init(&file); }

    ~Bound() { missions::campaign_file_free(&file); }

    Bound(const Bound&) = delete;
    Bound& operator=(const Bound&) = delete;
};

/// Writes one victory or defeat condition as the page reads it.
void condition_json(std::string& out, const sim::scenario::Condition& condition) {
    out += '{';
    const auto* described = sim::scenario::descriptor(condition.kind);
    field(out, "key", described != nullptr ? described->key : std::string_view());
    field(out, "type", condition.type_name);
    field(out, "satisfied", condition.satisfied != 0 ? 1 : 0);
    field(out, "count", condition.units_counted);
    field(out, "left", condition.kills_left);
    field(out, "line", condition.line);
    field(out, "deadline", condition.deadline);
    // The point is in map pixels as the header gives it, and 16.16 once the
    // controller has placed it on the ground; the radius is 16.16.
    const bool placed = condition.point.y != sim::scenario::unplaced_point_height;
    field(out, "x", placed ? condition.point.x / 65536.0 : condition.point.x);
    field(out, "z", placed ? condition.point.z / 65536.0 : condition.point.z);
    field(out, "radius", condition.radius / 65536.0);
    out += '}';
}

} // namespace

void Loaded::select_campaign_mission(const char* campaign_name, int32_t index, int32_t difficulty) {
    missions::CampaignEnv env{&campaign_files, nullptr, difficulty, 0};
    missions::campaign_file_construct(&campaign, missions::SessionKind::campaign, &env);
    if (!missions::campaign_load_file(
            &campaign, &env, campaign_name != nullptr ? campaign_name : ""
        ))
        throw Failure(std::string("campaign ") + text_of(campaign_name) + " does not load");
    char mission_file[missions::kCampaignNameBytes]{};
    if (!missions::campaign_mission_file(&campaign, index, mission_file, sizeof mission_file))
        throw Failure(
            "mission " + std::to_string(index + 1) + " is not in " + text_of(campaign_name)
        );
    if (!missions::campaign_bind_mission(&campaign, &env, index))
        throw Failure("mission " + std::to_string(index + 1) + " does not load");
    read_map(std::string("maps/") + mission_file);
    map_kind = campaign_map_kind;
}

void Loaded::restrict_to_mission_units() {
    if (ui::campaign::load_unit_availability(
            units.records, units.count, &campaign, &campaign_files
        ))
        return;
    // Without a use-only file every unit stays buildable, as in the game.
}

void Loaded::seat_campaign_players(int32_t difficulty) {
    World& world = match->state();
    match->set_difficulty(difficulty);
    // The mission's rules block stays in Game.session_record, where its
    // loader wrote it (build_match), with its no-movie flag.
    world.game.no_movie = campaign.no_movie;
    sim::session::apply_session_flags(&world.game, world.game.session_record);
    const uint8_t sides[2] = {player_side, static_cast<uint8_t>(player_side == 0 ? 1 : 0)};
    for (uint32_t slot = 0; slot < OA_PLAYER_RECORD_COUNT; ++slot) {
        PlayerSetupInfo& info = world.player_info[slot];
        info = {};
        info.color = static_cast<uint8_t>(slot);
        world_player_record(&world, slot)->info = oa_ref_from_index(slot);
        if (slot < 2) {
            info.side = sides[slot];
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
    if (auto* info = world_player_info(&world, &world.game.players[1]))
        info->color = 1;
    world.game.player_count = 2;
    // A campaign plays at its mission's limit and keeps the run's in the
    // setting, which a save writes as "maxunits".
    world.game.max_units_setting = default_unit_limit;
    for (uint8_t player = 0; player < 2; ++player) {
        match->simulation().players[player].present = true;
        match->simulation().players[player].status =
            player == 0 ? OA_PLAYER_STATUS_LOCAL : OA_PLAYER_STATUS_COMPUTER;
    }
    std::array<uint8_t, 10> local_allies{};
    local_allies[0] = 1;
    match->configure_outcomes(0, local_allies, true, true, false);
    for (uint8_t player = 0; player < 2; ++player) {
        std::array<uint8_t, 10> allies{};
        allies[player] = 1;
        match->configure_player_alliances(player, allies);
        std::copy(allies.begin(), allies.end(), world.game.players[player].alliance);
    }
}

void Loaded::place_campaign_units() {
    World& world = match->state();
    if (campaign.units == nullptr && campaign.unit_count != 0)
        throw Failure("the mission's schema has no unit list");
    if (!sim::match_runtime::create_mission_units(*match, campaign.units, campaign.unit_count))
        throw Failure("the mission's units were not created");
    const uint8_t sides[2] = {player_side, static_cast<uint8_t>(player_side == 0 ? 1 : 0)};
    for (uint8_t player = 0; player < 2; ++player)
        match->world().players[player].setup_side = sides[player];
    // A mission grants its resources as start storage and stores.
    ui::hud::MissionResources resources{};
    std::memcpy(resources.metal, campaign.metal, sizeof resources.metal);
    std::memcpy(resources.energy, campaign.energy, sizeof resources.energy);
    ui::hud::set_starting_resources(world, missions::SessionKind::campaign, &resources, nullptr);
}

/// Starts a campaign's mission in the given game as the game's campaign
/// start does, and lets `resume` take the place of placing its units (a
/// saved game, saves.cpp).
void start_campaign_in(
    Loaded& game,
    const char* campaign,
    int32_t mission,
    int32_t side,
    int32_t difficulty,
    uint32_t seed,
    int32_t flags,
    const std::function<void(Loaded&)>& resume
) {
    game.campaign_rules = true;
    game.player_side = static_cast<uint8_t>(side == 0 ? 0 : 1);
    game.select_campaign_mission(campaign, mission, difficulty);
    game.load_map();
    game.load_weapons();
    game.load_units();
    game.build_match(
        static_cast<uint16_t>(
            game.campaign.units_per_player > 0 ? game.campaign.units_per_player : default_unit_limit
        ),
        seed
    );
    game.seat_campaign_players(difficulty);
    if (flags & start_computer_players)
        game.seat_computer_players(true);
    // Mission start rebuilds the sight grids before the mission's units stand.
    game.match->reset_sight_buffers(true);
    if (resume)
        resume(game);
    else {
        game.place_campaign_units();
        game.match->finish_load();
    }
}

} // namespace oa_web

using namespace oa_web;

/// Starts a campaign's mission as the game's campaign start does.
///
/// @param campaign the campaign's name, as oa_web_campaigns lists it
/// @param mission the mission's index in the campaign, from 0
/// @param side the side the player plays: 0 ARM, 1 CORE
/// @param difficulty 0 easy, 1 medium, 2 hard
/// @param seed the match's random seed
/// @param flags start_computer_players
/// @return 0, or -1 with oa_web_error set
OA_WEB_EXPORT int32_t oa_web_start_campaign(
    const char* campaign,
    int32_t mission,
    int32_t side,
    int32_t difficulty,
    uint32_t seed,
    int32_t flags
) {
    next_skirmish_rules.reset();
    const int32_t status = start_loaded([&](Loaded& game) {
        start_campaign_in(
            game, campaign, mission, side, difficulty, seed, flags | start_campaign_rules, {}
        );
    });
    note_running_campaign(status == 0 ? campaign : nullptr);
    return status;
}

/// Lists the campaigns of the open folder and their missions, as JSON: an
/// array of { name, sides: ["ARM", "CORE"], missions: [{ title, file }] },
/// in the order the game lists them for ARM and then CORE. A campaign whose
/// file names "ALL" lists both sides.
///
/// @return the text, valid until the next call; "[]" with oa_web_error set
///     when no folder is open
OA_WEB_EXPORT const char* oa_web_campaigns() {
    Catalogue* open = open_catalogue();
    if (open == nullptr) {
        fail("no game folder is open");
        return "[]";
    }
    std::vector<std::pair<std::string, std::vector<std::string>>> listed;
    for (const char* side : {"ARM", "CORE"})
        for (const std::string& name : campaign_names(open->files, side)) {
            auto known = std::find_if(listed.begin(), listed.end(), [&](const auto& entry) {
                return formats::tdf::compare_nocase(entry.first.c_str(), name.c_str()) == 0;
            });
            if (known == listed.end()) {
                listed.push_back({name, {}});
                known = listed.end() - 1;
            }
            known->second.emplace_back(side);
        }
    std::string& out = open->text;
    out = "[";
    for (const auto& [name, sides] : listed) {
        Bound bound;
        missions::CampaignEnv env{&open->files, nullptr, 1, 0};
        missions::campaign_file_construct(&bound.file, missions::SessionKind::campaign, &env);
        if (!missions::campaign_load_file(&bound.file, &env, name.c_str()))
            continue;
        auto titles =
            std::make_unique<char[][missions::kCampaignNameBytes]>(missions::kMaxCampaignMissions);
        const int32_t count = missions::campaign_load_mission_titles(
            &bound.file, nullptr, titles.get(), missions::kMaxCampaignMissions
        );
        if (out.size() > 1)
            out += ',';
        out += '{';
        field(out, "name", name);
        out += ",\"sides\":[";
        for (std::size_t at = 0; at < sides.size(); ++at) {
            if (at != 0)
                out += ',';
            quote(out, sides[at]);
        }
        out += "],\"missions\":[";
        for (int32_t index = 0; index < count && index < missions::kMaxCampaignMissions; ++index) {
            char file[missions::kCampaignNameBytes]{};
            missions::campaign_mission_file(&bound.file, index, file, sizeof file);
            if (index != 0)
                out += ',';
            out += '{';
            field(out, "title", titles[index]);
            field(out, "file", file);
            out += '}';
        }
        out += "]}";
    }
    out += ']';
    return out.c_str();
}

/// Describes one mission of a campaign as the game's loader binds it for a
/// difficulty, as JSON: its name and title, map, planet, description, the
/// briefing's text and the paths of its narration, hint and use-only file
/// as the loader resolved them, each player's start resources, its unit
/// limit and the units its use-only file lists.
///
/// @param campaign the campaign's name
/// @param mission the mission's index, from 0
/// @param difficulty 0 easy, 1 medium, 2 hard
/// @return the text, valid until the next call; "" with oa_web_error set
///     when the mission does not load
OA_WEB_EXPORT const char*
oa_web_mission_info(const char* campaign, int32_t mission, int32_t difficulty) {
    Catalogue* open = open_catalogue();
    if (open == nullptr) {
        fail("no game folder is open");
        return "";
    }
    Bound bound;
    missions::CampaignEnv env{&open->files, nullptr, difficulty, 0};
    missions::campaign_file_construct(&bound.file, missions::SessionKind::campaign, &env);
    char file[missions::kCampaignNameBytes]{};
    if (campaign == nullptr || !missions::campaign_load_file(&bound.file, &env, campaign) ||
        !missions::campaign_mission_file(&bound.file, mission, file, sizeof file) ||
        !missions::campaign_bind_mission(&bound.file, &env, mission)) {
        fail("the mission does not load");
        return "";
    }
    char title[missions::kCampaignNameBytes]{};
    missions::campaign_mission_title(&bound.file, mission, nullptr, title, sizeof title);
    const auto path = [&](missions::CampaignPath which) {
        return text_of(missions::campaign_path(&bound.file, which));
    };
    std::string& out = open->text;
    out = "{";
    field(out, "name", missions::campaign_mission_name(&bound.file));
    field(out, "title", title);
    field(out, "index", mission);
    field(out, "map", file);
    field(out, "planet", bound.file.planet);
    field(out, "description", bound.file.description);
    field(out, "briefing", text_of(missions::campaign_briefing_text(&bound.file)));
    field(out, "briefingPath", path(missions::CampaignPath::briefing));
    field(out, "narration", path(missions::CampaignPath::narration));
    field(out, "hint", path(missions::CampaignPath::hint));
    field(out, "useOnly", path(missions::CampaignPath::use_only));
    field(out, "schema", bound.file.schema);
    field(out, "unitLimit", bound.file.units_per_player);
    field(out, "humanMetal", bound.file.metal[0]);
    field(out, "humanEnergy", bound.file.energy[0]);
    field(out, "computerMetal", bound.file.metal[1]);
    field(out, "computerEnergy", bound.file.energy[1]);
    field(out, "minWind", bound.file.min_wind);
    field(out, "maxWind", bound.file.max_wind);
    field(out, "gravity", bound.file.gravity);
    field(out, "placedUnits", bound.file.unit_count);
    out += '}';
    return out.c_str();
}

/// Reads one file of the open folder's archives, by its path inside them.
///
/// @param path the file's path, such as "camps/briefs/ac01.wav"
/// @return the file's size in bytes, or -1 when it is not there; the bytes
///     are at oa_web_read_data until the next read
OA_WEB_EXPORT int32_t oa_web_read(const char* path) {
    Catalogue* open = open_catalogue();
    if (open == nullptr || path == nullptr)
        return fail("no game folder is open");
    auto bytes = open->store->load_file_contents(path);
    if (!bytes)
        return fail(std::string(path) + " is not in the game's archives");
    open->file = std::move(*bytes);
    return static_cast<int32_t>(open->file.size());
}

/// The bytes the last oa_web_read read.
OA_WEB_EXPORT const uint8_t* oa_web_read_data() {
    return catalogue.file.data();
}

/// The running match's victory and defeat conditions, as JSON: { victory:
/// [...], defeat: [...] }, each { key, type, satisfied, count, left, line,
/// deadline, x, z (map pixels), radius } as the scenario controller holds
/// it.
///
/// @return the text, valid until the next call
OA_WEB_EXPORT const char* oa_web_conditions() {
    static std::string out;
    out = "{\"victory\":[";
    if (session.match != nullptr) {
        const auto& controller = session.match->scenario_controller();
        bool first = true;
        for (const auto& condition : controller.victory)
            if (condition) {
                if (!first)
                    out += ',';
                first = false;
                condition_json(out, *condition);
            }
        out += "],\"defeat\":[";
        first = true;
        for (const auto& condition : controller.defeat)
            if (condition) {
                if (!first)
                    out += ',';
                first = false;
                condition_json(out, *condition);
            }
    } else
        out += "],\"defeat\":[";
    out += "]}";
    return out.c_str();
}
