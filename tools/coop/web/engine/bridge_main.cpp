// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Plays a scripted run through the bridge's C interface (bridge.cpp) and
// prints the match-state digest after every tick, so that the browser's
// build of the bridge can be held to this machine's. The page itself never
// runs it; in the browser the module is called through the interface alone.
//
//   oa-web-bridge <game folder or -> <script>
//
// The script is one command a line, or commands separated by ';':
//
//   scene                         match.cpp's scene, no game data
//   spawn PLAYER TYPE X Z         a unit in the scene
//   mission CAMPAIGN MISSION DIFFICULTY SEED FLAGS
//   skirmish MAP METAL ENERGY LIMIT DIFFICULTY SEED FLAGS STATUS SIDE START ALLIANCE...
//   order TICK PLAYER ORDER UNIT TARGET X Z PARAMETER QUEUE
//   run TICKS
//   campaign CAMPAIGN INDEX SIDE DIFFICULTY SEED FLAGS
//   campaigns                     the campaigns and their missions
//   info CAMPAIGN INDEX DIFFICULTY  a mission's briefing and start
//   conditions                    the running mission's conditions
//   types                         the match's unit types
//   read PATH FILE                writes a file of the archives to FILE
//   save [FILE]                   saves the match, and writes it to FILE
//   load SEED FLAGS [FILE]        starts from the last save, or FILE's
//   image FILE                    writes the match's state image to FILE
//
// A unit is a slot number, or @PLAYER.N for the player's Nth live unit in
// slot order (from 0), or @PLAYER:NAME for its first unit of a type, or
// @PLAYER+ for its first unit that moves. Points of an order may be +DX and
// +DZ from where the unit stands when the order is given, or ^DX and ^DZ
// from where it stood before the first tick. A mission's or
// map's name may hold no space; '_' stands for one. Orders are given before
// the tick they name, counted from 0, as oa-web-match and oa-web-mission
// count them.

#include <array>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

extern "C" {
int32_t oa_web_open(const char* folder);
int32_t oa_web_start_scene();
int32_t oa_web_scene_spawn(int32_t player, int32_t type, int32_t x, int32_t z);
int32_t oa_web_start_mission(
    const char* campaign, const char* mission, int32_t difficulty, uint32_t seed, int32_t flags
);
int32_t oa_web_start_skirmish(
    const char* map,
    const int32_t* seats,
    int32_t seat_count,
    int32_t metal,
    int32_t energy,
    int32_t unit_limit,
    int32_t difficulty,
    uint32_t seed,
    int32_t flags
);
const char* oa_web_error();
int32_t oa_web_order(
    int32_t player,
    int32_t order,
    int32_t unit,
    int32_t target,
    int32_t x,
    int32_t z,
    int32_t parameter,
    int32_t queue
);
int32_t oa_web_step(int32_t ticks);
uint32_t oa_web_digest_high();
uint32_t oa_web_digest_low();
int32_t oa_web_type_count();
const char* oa_web_type_name(int32_t type);
const int32_t* oa_web_snapshot(int32_t flags);
int32_t oa_web_start_campaign(
    const char* campaign,
    int32_t mission,
    int32_t side,
    int32_t difficulty,
    uint32_t seed,
    int32_t flags
);
const char* oa_web_campaigns();
const char* oa_web_mission_info(const char* campaign, int32_t mission, int32_t difficulty);
const char* oa_web_conditions();
int32_t oa_web_save(const char* description, int32_t game_id);
const uint8_t* oa_web_save_data();
const char* oa_web_save_summary(const uint8_t* bytes, int32_t size);
int32_t oa_web_load(const uint8_t* bytes, int32_t size, uint32_t seed, int32_t flags);
int32_t oa_web_read(const char* path);
int32_t oa_web_outcome();
const uint8_t* oa_web_read_data();
int32_t oa_web_state_image();
const uint8_t* oa_web_state_image_data();
}

namespace {

// Word offsets of the snapshot (oa_web_snapshot in bridge.cpp).
constexpr int32_t header_words = 12;
constexpr int32_t player_words = 10;
constexpr int32_t players = 10;
constexpr int32_t unit_has_movement = 2;

struct Unit {
    int32_t slot{};
    int32_t type{};
    int32_t owner{};
    int32_t x{};
    int32_t z{};
    int32_t state{};
    int32_t order{};
    int32_t parameter{};
    int32_t phase{};
    int32_t route_x{};
    int32_t route_z{};
};

std::vector<Unit> units_now() {
    std::vector<Unit> found;
    const int32_t* words = oa_web_snapshot(0);
    if (words == nullptr)
        return found;
    const int32_t count = words[3];
    const int32_t stride = words[10];
    const int32_t* unit = words + header_words + players * player_words;
    for (int32_t index = 0; index < count; ++index, unit += stride)
        found.push_back(
            {unit[0],
             unit[1],
             unit[2],
             unit[3] >> 16,
             unit[5] >> 16,
             unit[10],
             unit[15],
             unit[36],
             unit[37],
             unit[18],
             unit[19]}
        );
    return found;
}

int32_t type_named(const std::string& name) {
    for (int32_t type = 1; type < oa_web_type_count(); ++type)
        if (name == oa_web_type_name(type))
            return type;
    return -1;
}

/// The unit a word names, and where it stands; slot 0 when none.
Unit unit_named(const std::string& word) {
    if (word.empty() || word[0] != '@')
        return {std::atoi(word.c_str()), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const int32_t player = std::atoi(word.c_str() + 1);
    const std::size_t mark = word.find_first_of(".:+");
    int32_t seen = 0;
    for (const Unit& unit : units_now()) {
        if (unit.owner != player || mark == std::string::npos)
            continue;
        if (word[mark] == '.' && seen++ == std::atoi(word.c_str() + mark + 1))
            return unit;
        if (word[mark] == ':' && unit.type == type_named(word.substr(mark + 1)))
            return unit;
        if (word[mark] == '+' && (unit.state & unit_has_movement) != 0)
            return unit;
    }
    return {};
}

// Where each unit stood before the first tick, by slot.
std::vector<std::array<int32_t, 2>> first_places;

int32_t coordinate(const std::string& word, int32_t from, int32_t slot, int32_t axis) {
    if (word.size() > 1 && word[0] == '+')
        return from + std::atoi(word.c_str() + 1);
    if (word.size() > 1 && word[0] == '^' && slot > 0 &&
        static_cast<std::size_t>(slot) < first_places.size())
        return first_places[static_cast<std::size_t>(slot)][static_cast<std::size_t>(axis)] +
               std::atoi(word.c_str() + 1);
    return std::atoi(word.c_str());
}

std::string spaced(std::string word) {
    for (char& c : word)
        if (c == '_')
            c = ' ';
    return word == "-" ? std::string() : word;
}

struct Pending {
    int32_t tick{};
    std::vector<std::string> words;
};

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: oa-web-bridge <game folder or -> <script>\n");
        return 2;
    }
    oa_web_open(argv[1]);
    std::string script(argv[2]);
    for (char& c : script)
        if (c == ';')
            c = '\n';
    std::istringstream lines(script);
    std::string line;
    std::vector<Pending> orders;
    std::vector<uint8_t> saved;
    int32_t played = 0;
    while (std::getline(lines, line)) {
        std::istringstream in(line);
        std::vector<std::string> words;
        for (std::string word; in >> word;)
            words.push_back(word);
        if (words.empty())
            continue;
        const std::string& command = words[0];
        int32_t status = 0;
        if (command == "scene")
            status = oa_web_start_scene();
        else if (command == "spawn" && words.size() == 5)
            status = oa_web_scene_spawn(
                         std::atoi(words[1].c_str()),
                         std::atoi(words[2].c_str()),
                         std::atoi(words[3].c_str()),
                         std::atoi(words[4].c_str())
                     ) != 0
                         ? 0
                         : -1;
        else if (command == "mission" && words.size() == 6)
            status = oa_web_start_mission(
                spaced(words[1]).c_str(),
                spaced(words[2]).c_str(),
                std::atoi(words[3].c_str()),
                static_cast<uint32_t>(std::strtoul(words[4].c_str(), nullptr, 10)),
                std::atoi(words[5].c_str())
            );
        else if (command == "skirmish" && words.size() >= 12 && (words.size() - 8) % 4 == 0) {
            std::vector<int32_t> seats;
            for (std::size_t index = 8; index < words.size(); ++index)
                seats.push_back(std::atoi(words[index].c_str()));
            status = oa_web_start_skirmish(
                spaced(words[1]).c_str(),
                seats.data(),
                static_cast<int32_t>(seats.size() / 4),
                std::atoi(words[2].c_str()),
                std::atoi(words[3].c_str()),
                std::atoi(words[4].c_str()),
                std::atoi(words[5].c_str()),
                static_cast<uint32_t>(std::strtoul(words[6].c_str(), nullptr, 10)),
                std::atoi(words[7].c_str())
            );
        } else if (command == "campaign" && words.size() == 7)
            status = oa_web_start_campaign(
                spaced(words[1]).c_str(),
                std::atoi(words[2].c_str()),
                std::atoi(words[3].c_str()),
                std::atoi(words[4].c_str()),
                static_cast<uint32_t>(std::strtoul(words[5].c_str(), nullptr, 10)),
                std::atoi(words[6].c_str())
            );
        else if (command == "campaigns" && words.size() == 1)
            std::printf("campaigns %s\n", oa_web_campaigns());
        else if (command == "info" && words.size() == 4) {
            const char* info = oa_web_mission_info(
                spaced(words[1]).c_str(), std::atoi(words[2].c_str()), std::atoi(words[3].c_str())
            );
            status = info[0] != '\0' ? 0 : -1;
            std::printf("info %s\n", info);
        } else if (command == "types" && words.size() == 1) {
            std::printf("types");
            for (int32_t type = 1; type < oa_web_type_count(); ++type)
                std::printf(" %s", oa_web_type_name(type));
            std::printf("\n");
        } else if (command == "read" && words.size() == 3) {
            const int32_t size = oa_web_read(spaced(words[1]).c_str());
            status = size >= 0 ? 0 : -1;
            if (size >= 0) {
                std::FILE* file = std::fopen(words[2].c_str(), "wb");
                if (file == nullptr ||
                    std::fwrite(oa_web_read_data(), 1, static_cast<std::size_t>(size), file) !=
                        static_cast<std::size_t>(size))
                    status = -1;
                if (file != nullptr)
                    std::fclose(file);
                std::printf("read %s %" PRId32 " bytes\n", words[1].c_str(), size);
            }
        } else if (command == "conditions" && words.size() == 1)
            std::printf("conditions %s\n", oa_web_conditions());
        else if (command == "save" && (words.size() == 1 || words.size() == 2)) {
            const int32_t size = oa_web_save("Generic Game Description", 0x29a);
            status = size > 0 ? 0 : -1;
            if (size > 0) {
                saved.assign(oa_web_save_data(), oa_web_save_data() + size);
                if (words.size() == 2) {
                    std::FILE* file = std::fopen(words[1].c_str(), "wb");
                    status = file != nullptr && std::fwrite(saved.data(), 1, saved.size(), file) ==
                                                    saved.size()
                                 ? 0
                                 : -1;
                    if (file != nullptr)
                        std::fclose(file);
                }
                std::printf(
                    "saved %" PRId32 " bytes at %" PRId32 " %08" PRIx32 "%08" PRIx32 " %s\n",
                    size,
                    played,
                    oa_web_digest_high(),
                    oa_web_digest_low(),
                    oa_web_save_summary(saved.data(), size)
                );
            }
        } else if (command == "image" && words.size() == 2) {
            const int32_t size = oa_web_state_image();
            std::FILE* file = size > 0 ? std::fopen(words[1].c_str(), "wb") : nullptr;
            status = file != nullptr &&
                             std::fwrite(
                                 oa_web_state_image_data(), 1, static_cast<std::size_t>(size), file
                             ) == static_cast<std::size_t>(size)
                         ? 0
                         : -1;
            if (file != nullptr)
                std::fclose(file);
            std::printf("image %" PRId32 " bytes at %" PRId32 "\n", size, played);
        } else if (command == "load" && (words.size() == 3 || words.size() == 4)) {
            if (words.size() == 4) {
                saved.clear();
                if (std::FILE* file = std::fopen(words[3].c_str(), "rb")) {
                    uint8_t chunk[65536];
                    for (std::size_t got; (got = std::fread(chunk, 1, sizeof chunk, file)) > 0;)
                        saved.insert(saved.end(), chunk, chunk + got);
                    std::fclose(file);
                }
            }
            status = oa_web_load(
                saved.data(),
                static_cast<int32_t>(saved.size()),
                static_cast<uint32_t>(std::strtoul(words[1].c_str(), nullptr, 10)),
                std::atoi(words[2].c_str())
            );
            if (status == 0)
                std::printf(
                    "loaded at %" PRId32 " %08" PRIx32 "%08" PRIx32 "%s%s\n",
                    played,
                    oa_web_digest_high(),
                    oa_web_digest_low(),
                    oa_web_error()[0] != '\0' ? "; " : "",
                    oa_web_error()
                );
        } else if (command == "order" && words.size() == 10)
            orders.push_back({std::atoi(words[1].c_str()), words});
        else if (command == "run" && words.size() == 2) {
            const int32_t ticks = std::atoi(words[1].c_str());
            if (played == 0)
                for (const Unit& unit : units_now()) {
                    if (first_places.size() <= static_cast<std::size_t>(unit.slot))
                        first_places.resize(static_cast<std::size_t>(unit.slot) + 1);
                    first_places[static_cast<std::size_t>(unit.slot)] = {unit.x, unit.z};
                }
            for (int32_t step = 0; step < ticks && status == 0; ++step, ++played) {
                for (const Pending& order : orders) {
                    if (order.tick != played)
                        continue;
                    const auto& w = order.words;
                    const Unit unit = unit_named(w[4]);
                    const Unit target = unit_named(w[5]);
                    const int32_t given = oa_web_order(
                        std::atoi(w[2].c_str()),
                        std::atoi(w[3].c_str()),
                        unit.slot,
                        target.slot,
                        coordinate(w[6], unit.x, unit.slot, 0),
                        coordinate(w[7], unit.z, unit.slot, 1),
                        w[8][0] == '$' ? type_named(w[8].substr(1)) : std::atoi(w[8].c_str()),
                        std::atoi(w[9].c_str())
                    );
                    std::printf(
                        "order %" PRId32 " unit %" PRId32 " given %" PRId32 "\n",
                        played,
                        unit.slot,
                        given
                    );
                }
                status = oa_web_step(1);
                std::printf(
                    "tick %" PRId32 " %08" PRIx32 "%08" PRIx32 "\n",
                    played,
                    oa_web_digest_high(),
                    oa_web_digest_low()
                );
            }
            if (const int32_t* words = oa_web_snapshot(0))
                for (int32_t player = 0; player < players; ++player) {
                    const int32_t* record = words + header_words + player * player_words;
                    float stock[4];
                    std::memcpy(stock, record + 2, sizeof stock);
                    if (record[0] != 0)
                        std::printf(
                            "player %" PRId32 " metal %.0f/%.0f energy %.0f/%.0f\n",
                            player,
                            static_cast<double>(stock[0]),
                            static_cast<double>(stock[2]),
                            static_cast<double>(stock[1]),
                            static_cast<double>(stock[3])
                        );
                }
            const std::vector<Unit> standing = units_now();
            std::printf("outcome %" PRId32 "\n", oa_web_outcome());
            std::printf("units %zu\n", standing.size());
            for (const Unit& unit : standing)
                std::printf(
                    "unit %" PRId32 " %s owner=%" PRId32 " x=%" PRId32 " z=%" PRId32
                    " order=%" PRId32 ":%" PRId32 ":%" PRId32 "@%" PRId32 ",%" PRId32 "%s\n",
                    unit.slot,
                    oa_web_type_name(unit.type),
                    unit.owner,
                    unit.x,
                    unit.z,
                    unit.order,
                    unit.parameter,
                    unit.phase,
                    unit.route_x,
                    unit.route_z,
                    (unit.state & 1) != 0 ? " frame" : ""
                );
        } else {
            std::printf("failed: cannot read the line \"%s\"\n", line.c_str());
            return 1;
        }
        if (status != 0) {
            std::printf("failed: %s\n", oa_web_error());
            return 1;
        }
    }
    return 0;
}
