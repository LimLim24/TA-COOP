// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Writes one made-up archive, Fixture.ufo, that the bridge starts a
// campaign from with no game data (check_campaign.py, check_campaign.cjs):
// a campaign of two missions for ARM, each with its map, its briefing text,
// a narrated briefing (a short tone), a use-only file and victory
// conditions; and the side data, movement classes, sounds, sight tables,
// sight masks, weapons, units, models, scripts and build menus the engine's
// loaders read. Every number, text, model, picture and sound is invented
// here.
//
// Mission 1 is won by bringing an ARMPW within reach of a point
// (MoveUnitToRadius); mission 2 by building a Solar Collector
// (BuildUnitType). ARMLAB has a unit file and a menu but no use-only entry,
// so neither mission has it.
//
//   oa-web-campaign-fixture <folder>

#include "oa/base/bytes.hpp"
#include "oa/formats/gaf.hpp"
#include "oa/formats/hpi.hpp"
#include "oa/sim/script_vm.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>
#include <vector>

namespace {

using oa::HpiWriteFile;

// The made-up maps: 64 by 64 attribute cells, 1024 pixels a side.
constexpr uint32_t map_cells = 64;
constexpr uint8_t ground_height = 40;
// The sight masks: one disc a radius, from 5 cells, as many as a unit's
// sight here needs.
constexpr int32_t sight_mask_count = 12;
constexpr int32_t first_mask_radius = 5;
constexpr uint8_t mask_seen = 255;
constexpr uint8_t mask_clear = 9;
// The line-of-sight tables, one a radius.
constexpr int32_t sight_table_count = 9;
// The narration: a tone of this many samples a second, this long.
constexpr int32_t narration_rate = 22050;
constexpr int32_t narration_samples = narration_rate / 2;

std::vector<uint8_t> bytes_of(const std::string& text) {
    return {text.begin(), text.end()};
}

void put32(std::vector<uint8_t>& out, std::size_t at, int32_t value) {
    oa::base::bytes::store_le32(out.data() + at, static_cast<uint32_t>(value));
}

void put16(std::vector<uint8_t>& out, std::size_t at, int32_t value) {
    out[at] = static_cast<uint8_t>(value & 0xff);
    out[at + 1] = static_cast<uint8_t>((value >> 8) & 0xff);
}

void append32(std::vector<uint8_t>& out, int32_t value) {
    out.resize(out.size() + 4);
    put32(out, out.size() - 4, value);
}

std::vector<uint8_t> palette() {
    std::vector<uint8_t> out;
    for (uint32_t i = 0; i < 256; ++i) {
        out.push_back(static_cast<uint8_t>(i));
        out.push_back(static_cast<uint8_t>(255 - i));
        out.push_back(static_cast<uint8_t>(i * 7));
        out.push_back(0);
    }
    return out;
}

/// A TNT map of one flat tile with a minimap.
std::vector<uint8_t> map(uint8_t shade) {
    constexpr std::size_t header = 64;
    const uint32_t tiles_across = map_cells / 2;
    const std::size_t tile_map_at = header;
    const std::size_t attributes_at = tile_map_at + tiles_across * tiles_across * 2;
    const std::size_t pixels_at = attributes_at + map_cells * map_cells * 4;
    const std::size_t minimap_at = pixels_at + 32 * 32;
    constexpr int32_t minimap_side = 64;
    std::vector<uint8_t> out(minimap_at + 8 + minimap_side * minimap_side, 0);
    put32(out, 0, 0x2000);
    put32(out, 4, map_cells);
    put32(out, 8, map_cells);
    put32(out, 12, static_cast<int32_t>(tile_map_at));
    put32(out, 16, static_cast<int32_t>(attributes_at));
    put32(out, 20, static_cast<int32_t>(pixels_at));
    put32(out, 24, 1);
    put32(out, 28, 0);
    put32(out, 32, static_cast<int32_t>(minimap_at));
    put32(out, 36, 0);
    put32(out, 40, static_cast<int32_t>(minimap_at));
    put32(out, 44, 1);
    for (std::size_t cell = 0; cell < map_cells * map_cells; ++cell) {
        out[attributes_at + cell * 4] = ground_height;
        put16(out, attributes_at + cell * 4 + 1, 0xffff);
    }
    for (std::size_t pixel = 0; pixel < 32 * 32; ++pixel)
        out[pixels_at + pixel] = static_cast<uint8_t>(shade + (pixel / 64) % 2 * 8);
    put32(out, minimap_at, minimap_side);
    put32(out, minimap_at + 4, minimap_side);
    for (std::size_t pixel = 0; pixel < minimap_side * minimap_side; ++pixel)
        out[minimap_at + 8 + pixel] = shade;
    return out;
}

struct Unit {
    std::string name;
    std::string side;
    std::string fields;
};

std::string fbi(const Unit& unit) {
    return "[UNITINFO]\n{\n\tUnitName=" + unit.name + ";\n\tSide=" + unit.side +
           ";\n\tName=Fixture " + unit.name + ";\n\tDescription=Made-up " + unit.name + ";\n" +
           unit.fields + "}\n";
}

/// A GUI page: the root, a font, the page controls, then one button a name.
std::string gui(const std::string& prefix, const std::vector<std::string>& buttons) {
    std::string out;
    int index = 0;
    const auto gadget = [&](int id, const std::string& name, int size, const std::string& extra) {
        out += "[GADGET" + std::to_string(index++) +
               "]\n{\n\t[COMMON]\n\t\t{\n\t\tid=" + std::to_string(id) + ";\n\t\tname=" + name +
               ";\n\t\twidth=" + std::to_string(size) + ";\n\t\theight=" + std::to_string(size) +
               ";\n\t\tactive=1;\n\t\t}\n" + extra + "}\n";
    };
    gadget(0, "HEADER", 128, "\ttotalgadgets=" + std::to_string(3 + buttons.size()) + ";\n");
    gadget(7, "FONT", 0, "");
    gadget(1, prefix + "PREV", 16, "");
    gadget(1, prefix + "NEXT", 16, "");
    for (const std::string& button : buttons)
        gadget(1, button, 64, "");
    return out;
}

/// A 3DO of one box piece `half` pixels across and `high` tall.
std::vector<uint8_t> box_model(int32_t half, int32_t high) {
    constexpr std::size_t object_bytes = 52;
    std::vector<uint8_t> out(object_bytes);
    const auto name_at = out.size();
    for (const char c : std::string("base"))
        out.push_back(static_cast<uint8_t>(c));
    out.push_back(0);
    const auto vertices_at = out.size();
    for (const int32_t y : {0, high})
        for (const auto& [x, z] : std::vector<std::pair<int32_t, int32_t>>{
                 {-half, -half}, {half, -half}, {half, half}, {-half, half}
             }) {
            append32(out, x * 65536);
            append32(out, y * 65536);
            append32(out, z * 65536);
        }
    const std::array<std::array<uint16_t, 4>, 5> faces{
        {{4, 5, 6, 7}, {4, 5, 1, 0}, {5, 6, 2, 1}, {6, 7, 3, 2}, {7, 4, 0, 3}}
    };
    std::vector<std::size_t> indices_at;
    for (const auto& face : faces) {
        indices_at.push_back(out.size());
        for (const uint16_t corner : face) {
            out.resize(out.size() + 2);
            put16(out, out.size() - 2, corner);
        }
    }
    const auto primitives_at = out.size();
    for (std::size_t f = 0; f < faces.size(); ++f) {
        out.resize(out.size() + 32);
        const std::size_t r = out.size() - 32;
        put32(out, r, 30 + static_cast<int32_t>(f));
        put32(out, r + 4, 4);
        put32(out, r + 12, static_cast<int32_t>(indices_at[f]));
        put32(out, r + 28, 1);
    }
    put32(out, 0, 1);
    put32(out, 4, 8);
    put32(out, 8, static_cast<int32_t>(faces.size()));
    put32(out, 12, -1);
    put32(out, 28, static_cast<int32_t>(name_at));
    put32(out, 36, static_cast<int32_t>(vertices_at));
    put32(out, 40, static_cast<int32_t>(primitives_at));
    return out;
}

/// A COB script of one piece: the aim scripts answer that the weapon is
/// aimed, and every other script returns at once.
std::vector<uint8_t> script(const std::vector<std::string>& scripts) {
    namespace opcode = oa::sim::script_vm::opcode;
    constexpr std::size_t header = 44;
    constexpr int32_t aimed_entry = 1;
    std::vector<uint8_t> out(header);
    const std::size_t code_at = out.size();
    for (const uint32_t word : {opcode::return_, opcode::push_constant, 1U, opcode::return_})
        append32(out, static_cast<int32_t>(word));
    const std::size_t entries_at = out.size();
    for (const std::string& name : scripts)
        append32(out, name.rfind("Aim", 0) == 0 ? aimed_entry : 0);
    const std::size_t names_at = out.size();
    out.resize(out.size() + 4 * scripts.size());
    const std::size_t pieces_at = out.size();
    out.resize(out.size() + 4);
    const std::size_t pool_at = out.size();
    const auto name = [&](const std::string& text) {
        const auto at = static_cast<int32_t>(out.size());
        out.insert(out.end(), text.begin(), text.end());
        out.push_back(0);
        return at;
    };
    for (std::size_t s = 0; s < scripts.size(); ++s)
        put32(out, names_at + 4 * s, name(scripts[s]));
    put32(out, pieces_at, name("base"));
    put32(out, 0, 4);
    put32(out, 4, static_cast<int32_t>(scripts.size()));
    put32(out, 8, 1);
    put32(out, 12, 4);
    put32(out, 16, 0);
    put32(out, 20, 0);
    put32(out, 24, static_cast<int32_t>(entries_at));
    put32(out, 28, static_cast<int32_t>(names_at));
    put32(out, 32, static_cast<int32_t>(pieces_at));
    put32(out, 36, static_cast<int32_t>(code_at));
    put32(out, 40, static_cast<int32_t>(pool_at));
    return out;
}

/// The sight masks: a disc a frame, uncompressed.
std::vector<uint8_t> sight_masks() {
    namespace layout = oa::formats::gaf::layout;
    std::vector<uint8_t> out(layout::header_bytes + 4);
    put32(out, 0, static_cast<int32_t>(oa::formats::gaf::version_ta));
    put32(out, 4, 1);
    const std::size_t sequence = out.size();
    put32(out, layout::header_bytes, static_cast<int32_t>(sequence));
    out.resize(
        sequence + layout::sequence_header_bytes + layout::frame_list_item_bytes * sight_mask_count
    );
    put16(out, sequence, sight_mask_count);
    const std::string name = "vismask";
    for (std::size_t c = 0; c < name.size(); ++c)
        out[sequence + 8 + c] = static_cast<uint8_t>(name[c]);
    for (int32_t frame = 0; frame < sight_mask_count; ++frame) {
        const int32_t radius = first_mask_radius + frame;
        const int32_t side = radius * 2 + 1;
        const std::size_t info = out.size();
        out.resize(info + layout::frame_record_bytes);
        const std::size_t pixels = out.size();
        for (int32_t y = -radius; y <= radius; ++y)
            for (int32_t x = -radius; x <= radius; ++x)
                out.push_back(x * x + y * y <= radius * radius ? mask_seen : mask_clear);
        const std::size_t item = sequence + layout::sequence_header_bytes +
                                 layout::frame_list_item_bytes * static_cast<std::size_t>(frame);
        put32(out, item, static_cast<int32_t>(info));
        put32(out, item + 4, 1);
        put16(out, info, side);
        put16(out, info + 2, side);
        put16(out, info + 4, radius);
        put16(out, info + 6, radius);
        out[info + 8] = mask_clear;
        put32(out, info + 16, static_cast<int32_t>(pixels));
    }
    return out;
}

/// The line-of-sight tables: for each radius, rays from the centre to each
/// cell of one eighth of its edge, each a count of steps and their cells.
std::string sight_tables() {
    std::string out = "[TABLEINFO]\n{\n\tnumtables=" + std::to_string(sight_table_count) + ";\n}\n";
    for (int32_t radius = 1; radius <= sight_table_count; ++radius) {
        std::vector<std::string> lines;
        for (int32_t across = 0; across <= radius; ++across) {
            std::string line = std::to_string(radius);
            for (int32_t step = 1; step <= radius; ++step) {
                const int32_t x = (across * step + radius / 2) / radius;
                line += ", " + std::to_string(x) + ", " + std::to_string(step);
            }
            lines.push_back(line);
        }
        out += "[TABLE" + std::to_string(radius) +
               "]\n{\n\tnumlines=" + std::to_string(lines.size()) + ";\n";
        for (std::size_t l = 0; l < lines.size(); ++l)
            out += "\tline" + std::to_string(l + 1) + "= " + lines[l] + ";\n";
        out += "}\n";
    }
    return out;
}

/// The two sides, each with the panel rectangles every side names.
std::string side_data() {
    std::string out;
    int side = 0;
    for (const auto& [name, prefix] : {std::pair{"ARM", "ARM"}, std::pair{"CORE", "COR"}}) {
        out += "[SIDE" + std::to_string(side++) + "]\n{\n\tname=" + name +
               ";\n\tnameprefix=" + prefix + ";\n\tcommander=" + prefix + "COM;\n";
        int row = 0;
        for (const char* rect :
             {"LOGO",           "ENERGYBAR",     "ENERGYNUM",     "METALBAR",
              "METALNUM",       "TOTALUNITS",    "TOTALTIME",     "ENERGY0",
              "METAL0",         "ENERGYMAX",     "METALMAX",      "ENERGYPRODUCED",
              "ENERGYCONSUMED", "METALPRODUCED", "METALCONSUMED", "LOGO2",
              "UNITNAME",       "DAMAGEBAR",     "UNITMETALMAKE", "UNITMETALUSE",
              "UNITENERGYMAKE", "UNITENERGYUSE", "MISSIONTEXT",   "UNITNAME2",
              "DAMAGEBAR2",     "NAME",          "DESCRIPTION",   "RELOAD1",
              "RELOAD2",        "RELOAD3"}) {
            out += std::string("\t[") + rect + "]\n\t{\n\tx1=0;\n\ty1=" + std::to_string(row * 10) +
                   ";\n\tx2=100;\n\ty2=" + std::to_string(row * 10 + 8) + ";\n\t}\n";
            ++row;
        }
        out += "}\n";
    }
    return out;
}

/// A mono 16-bit PCM WAV: a falling tone.
std::vector<uint8_t> narration(int32_t pitch) {
    std::vector<uint8_t> out(44 + narration_samples * 2);
    const auto text = [&](std::size_t at, const char* four) {
        for (int i = 0; i < 4; ++i)
            out[at + i] = static_cast<uint8_t>(four[i]);
    };
    text(0, "RIFF");
    put32(out, 4, static_cast<int32_t>(out.size() - 8));
    text(8, "WAVE");
    text(12, "fmt ");
    put32(out, 16, 16);
    put16(out, 20, 1);
    put16(out, 22, 1);
    put32(out, 24, narration_rate);
    put32(out, 28, narration_rate * 2);
    put16(out, 32, 2);
    put16(out, 34, 16);
    text(36, "data");
    put32(out, 40, narration_samples * 2);
    double phase = 0;
    for (int32_t n = 0; n < narration_samples; ++n) {
        phase += 2 * 3.141592653589793 * (pitch - n / 40.0) / narration_rate;
        put16(out, 44 + n * 2, static_cast<int32_t>(std::sin(phase) * 6000));
    }
    return out;
}

/// A mission's OTA: its header, briefing, use-only file and conditions, and
/// three schemas with the same units.
std::string mission(
    int32_t number,
    const std::string& title,
    const std::string& conditions,
    const std::string& units
) {
    std::string out =
        "[GlobalHeader]\n{\n\tmissionname=" + title + ";\n\tmissiondescription=Made-up mission " +
        std::to_string(number) + ";\n\tplanet=Green planet;\n\tbrief=FXBRIEF" +
        std::to_string(number) + ";\n\tnarration=FXVOICE" + std::to_string(number) +
        ";\n\tlineofsight=1;\n\tmapping=1;\n\ttidalstrength=0;\n\tsolarstrength=100;\n"
        "\tlavaworld=0;\n\tkillmul=50;\n\ttimemul=0;\n\tminwindspeed=100;\n"
        "\tmaxwindspeed=900;\n\tgravity=100;\n\tnumplayers=2;\n\tsize=2 x 2;\n"
        "\tuseonlyunits=FX0" +
        std::to_string(number) + ".tdf;\n" + conditions + "\tSCHEMACOUNT=3;\n";
    int schema = 0;
    for (const char* level : {"Easy", "Medium", "Hard"}) {
        out += "\t[Schema " + std::to_string(schema++) + "]\n\t{\n\tType=" + level +
               ";\n\tSurfaceMetal=3;\n\tHumanMetal=" + std::to_string(800 + 100 * number) +
               ";\n\tComputerMetal=300;\n\tHumanEnergy=" + std::to_string(1500 + 100 * number) +
               ";\n\tComputerEnergy=300;\n\t[units]\n\t{\n" + units + "\t}\n\t}\n";
    }
    return out + "}\n";
}

std::string
unit_entry(int index, const char* name, int x, int z, int player, const char* initial = nullptr) {
    std::string out = "\t\t[unit" + std::to_string(index) + "]\n\t\t{\n\t\tUnitname=" + name +
                      ";\n\t\tXPos=" + std::to_string(x) + ";\n\t\tZPos=" + std::to_string(z) +
                      ";\n\t\tPlayer=" + std::to_string(player) + ";\n\t\tHealthPercentage=100;\n";
    if (initial != nullptr)
        out += std::string("\t\tInitialMission=") + initial + ";\n";
    return out + "\t\t}\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: oa-web-campaign-fixture <folder>\n");
        return 2;
    }
    const std::filesystem::path folder = argv[1];
    std::filesystem::create_directories(folder);
    std::vector<HpiWriteFile> files;
    const auto add = [&](const std::string& path, std::vector<uint8_t> bytes) {
        files.push_back({path, std::move(bytes)});
    };
    add("palettes/PALETTE.PAL", palette());
    add("gamedata/SIDEDATA.TDF", bytes_of(side_data()));
    add("gamedata/MOVEINFO.TDF",
        bytes_of(
            "[CLASS0]\n{\n\tName=FXWALK2;\n\tFootprintX=2;\n\tFootprintZ=2;\n"
            "\tMaxWaterDepth=20;\n\tMaxSlope=30;\n}\n"
        ));
    add("gamedata/SOUND.TDF", bytes_of("[FX_UNIT]\n{\n\tselect1=fxselect;\n}\n"));
    add("gamedata/LOS.TDF", bytes_of(sight_tables()));
    add("anims/VISMASKS.GAF", sight_masks());
    add("weapons/FIXTURE.TDF",
        bytes_of(
            "[FXLASER]\n{\n\tID=1;\n\tname=Fixture laser;\n\trange=250;\n\treloadtime=1;\n"
            "\tweaponvelocity=400;\n\tareaofeffect=8;\n\t[DAMAGE]\n\t{\n\tdefault=50;\n\t}\n}\n"
            "[FXGUN]\n{\n\tID=2;\n\tname=Fixture gun;\n\trange=180;\n\treloadtime=0.5;\n"
            "\tweaponvelocity=300;\n\t[DAMAGE]\n\t{\n\tdefault=12;\n\t}\n}\n"
        ));
    const std::string mobile = "\tcanmove=1;\n\tcanguard=1;\n\tcanpatrol=1;\n\tcanstop=1;\n"
                               "\tMovementClass=FXWALK2;\n\tFootprintX=2;\n\tFootprintZ=2;\n"
                               "\tObjectName=FXBOT;\n\tAcceleration=0.2;\n\tBrakeRate=0.5;\n"
                               "\tTurnRate=900;\n\tSoundCategory=FX_UNIT;\n\tBMcode=1;\n";
    const std::string commander = mobile +
                                  "\tCommander=1;\n\tBuilder=1;\n\tcanattack=1;\n"
                                  "\tMaxDamage=3000;\n\tMaxVelocity=1.2;\n\tWorkerTime=300;\n"
                                  "\tBuildDistance=60;\n\tWeapon1=FXLASER;\n"
                                  "\tBuildCostMetal=2500;\n\tBuildCostEnergy=25000;\n"
                                  "\tBuildTime=90000;\n\tSightDistance=200;\n\tEnergyMake=25;\n"
                                  "\tMetalMake=1;\n\tEnergyStorage=1000;\n\tMetalStorage=1000;\n";
    const std::string fighter = mobile +
                                "\tcanattack=1;\n\tMaxDamage=300;\n\tMaxVelocity=1.8;\n"
                                "\tWeapon1=FXGUN;\n\tBuildCostMetal=50;\n\tBuildCostEnergy=700;\n"
                                "\tBuildTime=1400;\n\tSightDistance=180;\n";
    const std::string structure =
        "\tFootprintX=2;\n\tFootprintZ=2;\n\tObjectName=FXBOX;\n\tYardMap=oooo;\n"
        "\tSoundCategory=FX_UNIT;\n\tBMcode=0;\n";
    const std::string solar = structure +
                              "\tEnergyMake=20;\n\tBuildCostMetal=140;\n\tBuildCostEnergy=0;\n"
                              "\tBuildTime=2600;\n\tMaxDamage=500;\n\tSightDistance=100;\n";
    const std::string lab = structure +
                            "\tBuilder=1;\n\tWorkerTime=100;\n\tBuildCostMetal=600;\n"
                            "\tBuildCostEnergy=1000;\n\tBuildTime=6000;\n\tMaxDamage=2000;\n"
                            "\tSightDistance=100;\n";
    const std::string turret = structure +
                               "\tcanattack=1;\n\tMaxDamage=700;\n\tWeapon1=FXLASER;\n"
                               "\tBuildCostMetal=90;\n\tBuildCostEnergy=900;\n\tBuildTime=2500;\n"
                               "\tSightDistance=200;\n";
    const std::vector<std::tuple<std::string, std::string, std::string>> units{
        {"ARMCOM", "ARM", commander},
        {"ARMPW", "ARM", fighter},
        {"ARMSOLAR", "ARM", solar},
        {"ARMLAB", "ARM", lab},
        {"CORCOM", "CORE", commander},
        {"CORAK", "CORE", fighter},
        {"CORLLT", "CORE", turret},
    };
    for (const auto& [name, side, fields] : units) {
        add("units/" + name + ".FBI", bytes_of(fbi({name, side, fields})));
        add("scripts/" + name + ".COB",
            script(
                {"Create",
                 "Activate",
                 "Deactivate",
                 "Killed",
                 "AimPrimary",
                 "AimFromPrimary",
                 "QueryPrimary",
                 "FirePrimary"}
            ));
    }
    add("guis/ARMCOM1.GUI", bytes_of(gui("ARM", {"ARMSOLAR", "ARMLAB"})));
    add("guis/ARMLAB1.GUI", bytes_of(gui("ARM", {"ARMPW"})));
    add("guis/CORCOM1.GUI", bytes_of(gui("COR", {"CORLLT"})));
    add("objects3d/FXBOT.3DO", box_model(8, 14));
    add("objects3d/FXBOX.3DO", box_model(16, 10));
    add("maps/FX01.tnt", map(60));
    add("maps/FX02.tnt", map(90));
    add("maps/FX01.ota",
        bytes_of(mission(
            1,
            "1: Fixture Landing",
            "\tMoveUnitToRadius=ARMPW, 800, 800, 64;\n\tAllUnitsKilled=1;\n",
            unit_entry(0, "ARMCOM", 200, 820, 1) + unit_entry(1, "ARMPW", 260, 860, 1) +
                unit_entry(2, "ARMPW", 300, 860, 1) + unit_entry(3, "CORAK", 900, 150, 2) +
                unit_entry(4, "CORLLT", 900, 100, 2)
        )));
    add("maps/FX02.ota",
        bytes_of(mission(
            2,
            "2: Fixture Power",
            "\tBuildUnitType=ARMSOLAR;\n\tCommanderKilled=1;\n",
            unit_entry(0, "ARMCOM", 150, 850, 1) + unit_entry(1, "ARMPW", 200, 880, 1) +
                unit_entry(2, "CORLLT", 850, 200, 2) + unit_entry(3, "CORAK", 820, 250, 2)
        )));
    add("camps/Fixture Campaign.tdf",
        bytes_of(
            "[HEADER]\n{\n\tcampaignside=ARM;\n}\n"
            "[MISSION0]\n{\n\tmissionfile=FX01.ota;\n\tmissionname=1: Fixture Landing;\n}\n"
            "[MISSION1]\n{\n\tmissionfile=FX02.ota;\n\tmissionname=2: Fixture Power;\n}\n"
        ));
    add("camps/briefs/FXBRIEF1.TXT",
        bytes_of(
            "MISSION 1\r\nBring a &YPeewee& to the marked ground.\r\n\r\n"
            "&RThe enemy holds the north.&\r\nEND"
        ));
    add("camps/briefs/FXBRIEF2.TXT", bytes_of("MISSION 2\r\nBuild a &GSolar Collector&.\r\nEND"));
    add("camps/briefs/FXVOICE1.WAV", narration(660));
    add("camps/briefs/FXVOICE2.WAV", narration(440));
    for (const char* name : {"FX01", "FX02"})
        add(std::string("camps/useonly/") + name + ".TDF",
            bytes_of(
                "[ARMCOM]\n{\n}\n[ARMPW]\n{\n}\n[ARMSOLAR]\n{\n}\n[CORAK]\n{\n}\n"
                "[CORLLT]\n{\n}\n"
            ));
    const auto archive = oa::write_hpi(files);
    std::ofstream out(folder / "Fixture.ufo", std::ios::binary);
    out.write(
        reinterpret_cast<const char*>(archive.data()), static_cast<std::streamsize>(archive.size())
    );
    return out ? 0 : 1;
}
