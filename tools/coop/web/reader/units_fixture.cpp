// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Writes one made-up archive of units, Units.ufo, for the units checks
// (tools/coop/web/check_units.py) and the browser battle checks: two sides,
// each with a commander, a factory, a builder, a fighter, a turret and
// economy buildings; their weapons; build menus with a download entry;
// build pictures; two models with textures and a team texture, and the
// animation checks' walker (animation_fixture.hpp); and the pointer pictures. It holds no game data: every number, text, model and
// picture is invented here, and the PCX pictures are written with the
// engine's own PCX writer. The palette is reader-fixture's, so the archive
// can join its folder without changing a colour.
//
//   reader-units-fixture <folder>

#include "animation_fixture.hpp"
#include "oa/base/bytes.hpp"
#include "oa/formats/gaf.hpp"
#include "oa/formats/hpi.hpp"
#include "oa/present/pcx.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using oa::HpiWriteFile;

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

/// reader-fixture's palette: red is the index, green its complement.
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

struct Unit {
    std::string name;
    std::string side;
    std::string fields; ///< further [UNITINFO] lines
};

std::string fbi(const Unit& unit) {
    return "[UNITINFO]\n{\n\tUnitName=" + unit.name + ";\n\tSide=" + unit.side +
           ";\n\tName=Fixture " + unit.name + ";\n\tDescription=Made-up " + unit.name + ";\n" +
           unit.fields + "}\n";
}

/// A GUI page: the root, a font, the page controls, then one button a name.
/// A name starting with '-' is a greyed button.
std::string gui(const std::string& prefix, const std::vector<std::string>& buttons) {
    std::string out;
    int index = 0;
    const auto gadget = [&](int id, const std::string& name, int size, const std::string& extra) {
        out += "[GADGET" + std::to_string(index++) +
               "]\n{\n\t[COMMON]\n\t\t{\n\t\tid=" + std::to_string(id) + ";\n\t\tname=" + name +
               ";\n\t\twidth=" + std::to_string(size) + ";\n\t\theight=" + std::to_string(size) +
               ";\n\t\tactive=1;\n\t\t}\n" + extra + "}\n";
    };
    gadget(0, "HEADER", 128, "\ttotalgadgets=8;\n");
    gadget(7, "FONT", 0, "");
    gadget(1, prefix + "PREV", 16, "");
    gadget(1, prefix + "NEXT", 16, "");
    for (const std::string& button : buttons)
        if (button[0] == '-')
            gadget(1, button.substr(1), 64, "\tgrayedout=1;\n");
        else
            gadget(1, button, 64, "");
    return out;
}

/// One primitive of a model: a colour or a texture over its vertices.
struct Face {
    std::vector<uint16_t> corners;
    std::string texture; ///< empty for a coloured face
    int32_t colour{};
};

struct Piece {
    std::string name;
    std::vector<std::array<int32_t, 3>> vertices; ///< map pixels
    std::vector<Face> faces;
};

/// A 3DO file of a root piece and its children, laid out as the format's
/// 52-byte objects, 12-byte vertices and 32-byte primitives.
std::vector<uint8_t> model(const std::vector<Piece>& pieces) {
    constexpr std::size_t object_bytes = 52;
    std::vector<uint8_t> out(pieces.size() * object_bytes);
    std::vector<std::size_t> starts;
    for (std::size_t p = 0; p < pieces.size(); ++p) {
        const Piece& piece = pieces[p];
        const std::size_t at = p * object_bytes;
        const auto name_at = out.size();
        out.insert(out.end(), piece.name.begin(), piece.name.end());
        out.push_back(0);
        const auto vertices_at = out.size();
        for (const auto& v : piece.vertices)
            for (const int32_t c : v) {
                out.resize(out.size() + 4);
                put32(out, out.size() - 4, c * 65536);
            }
        std::vector<std::size_t> indices_at;
        std::vector<std::size_t> names_at;
        for (const Face& face : piece.faces) {
            indices_at.push_back(out.size());
            for (const uint16_t corner : face.corners) {
                out.resize(out.size() + 2);
                put16(out, out.size() - 2, corner);
            }
            names_at.push_back(out.size());
            out.insert(out.end(), face.texture.begin(), face.texture.end());
            out.push_back(0);
        }
        const auto primitives_at = out.size();
        for (std::size_t f = 0; f < piece.faces.size(); ++f) {
            const Face& face = piece.faces[f];
            out.resize(out.size() + 32);
            const std::size_t r = out.size() - 32;
            put32(out, r, face.colour);
            put32(out, r + 4, static_cast<int32_t>(face.corners.size()));
            put32(out, r + 12, static_cast<int32_t>(indices_at[f]));
            put32(out, r + 16, face.texture.empty() ? 0 : static_cast<int32_t>(names_at[f]));
            put32(out, r + 28, face.texture.empty() ? 1 : 0);
        }
        put32(out, at, 1);
        put32(out, at + 4, static_cast<int32_t>(piece.vertices.size()));
        put32(out, at + 8, static_cast<int32_t>(piece.faces.size()));
        put32(out, at + 12, -1);
        put32(out, at + 28, static_cast<int32_t>(name_at));
        put32(out, at + 36, static_cast<int32_t>(vertices_at));
        put32(out, at + 40, static_cast<int32_t>(primitives_at));
        // The root's children follow it, linked as siblings.
        if (p == 0 && pieces.size() > 1)
            put32(out, at + 48, static_cast<int32_t>(object_bytes));
        if (p > 0 && p + 1 < pieces.size())
            put32(out, at + 44, static_cast<int32_t>((p + 1) * object_bytes));
    }
    return out;
}

/// A box `half` pixels across and `high` tall, its top `top`, its sides
/// `side` (a texture name, or empty for colour 30).
Piece box(
    const std::string& name,
    int32_t half,
    int32_t high,
    const std::string& top,
    const std::string& side
) {
    Piece piece{name, {}, {}};
    for (const int32_t y : {0, high})
        for (const auto& [x, z] : std::vector<std::pair<int32_t, int32_t>>{
                 {-half, -half}, {half, -half}, {half, half}, {-half, half}
             })
            piece.vertices.push_back({x, y, z});
    piece.faces.push_back({{4, 5, 6, 7}, top, 40});
    const auto wall = [&](uint16_t a, uint16_t b) {
        piece.faces.push_back(
            {{static_cast<uint16_t>(a + 4), static_cast<uint16_t>(b + 4), b, a}, side, 30}
        );
    };
    wall(0, 1);
    wall(1, 2);
    wall(2, 3);
    wall(3, 0);
    return piece;
}

/// A GAF of sequences, each of frames of one size, uncompressed.
struct Sequence {
    std::string name;
    std::vector<std::vector<uint8_t>> frames;
    uint16_t width{};
    uint16_t height{};
    int16_t origin_x{};
    int16_t origin_y{};
};

std::vector<uint8_t> gaf(const std::vector<Sequence>& sequences) {
    namespace layout = oa::formats::gaf::layout;
    std::vector<uint8_t> out(layout::header_bytes + 4 * sequences.size());
    put32(out, 0, static_cast<int32_t>(oa::formats::gaf::version_ta));
    put32(out, 4, static_cast<int32_t>(sequences.size()));
    for (std::size_t s = 0; s < sequences.size(); ++s) {
        const Sequence& sequence = sequences[s];
        const std::size_t header = out.size();
        put32(out, layout::header_bytes + 4 * s, static_cast<int32_t>(header));
        out.resize(
            header + layout::sequence_header_bytes +
            layout::frame_list_item_bytes * sequence.frames.size()
        );
        put16(out, header, static_cast<int32_t>(sequence.frames.size()));
        for (std::size_t c = 0; c < sequence.name.size() && c < 31; ++c)
            out[header + 8 + c] = static_cast<uint8_t>(sequence.name[c]);
        for (std::size_t f = 0; f < sequence.frames.size(); ++f) {
            const std::size_t info = out.size();
            out.resize(info + layout::frame_record_bytes);
            const std::size_t pixels = out.size();
            out.insert(out.end(), sequence.frames[f].begin(), sequence.frames[f].end());
            const std::size_t item =
                header + layout::sequence_header_bytes + layout::frame_list_item_bytes * f;
            put32(out, item, static_cast<int32_t>(info));
            put32(out, item + 4, 1);
            put16(out, info, sequence.width);
            put16(out, info + 2, sequence.height);
            put16(out, info + 4, sequence.origin_x);
            put16(out, info + 6, sequence.origin_y);
            out[info + 8] = 0; // transparency index
            put32(out, info + 16, static_cast<int32_t>(pixels));
        }
    }
    return out;
}

std::vector<uint8_t> pattern(uint16_t width, uint16_t height, uint8_t seed) {
    std::vector<uint8_t> out(static_cast<std::size_t>(width) * height);
    for (uint16_t y = 0; y < height; ++y)
        for (uint16_t x = 0; x < width; ++x)
            out[static_cast<std::size_t>(y) * width + x] =
                static_cast<uint8_t>(seed + ((x / 4 + y / 4) % 2) * 20);
    return out;
}

/// A 96-square build picture, written with the engine's PCX writer.
std::vector<uint8_t> picture(uint8_t seed) {
    std::vector<uint8_t> pixels = pattern(96, 96, seed);
    for (int i = 0; i < 96; ++i)
        pixels[static_cast<std::size_t>(i) * 96 + i] = 255;
    uint8_t colours[oa::present::pcx_color_map_size];
    const std::vector<uint8_t> four = palette();
    for (int i = 0; i < 256; ++i)
        for (int c = 0; c < 3; ++c)
            colours[i * 3 + c] = four[static_cast<std::size_t>(i) * 4 + c];
    oa::present::MemoryWriter writer;
    oa::present::ByteStream stream = oa::present::memory_writer_stream(writer);
    if (oa::present::write_pcx_image(stream, pixels.data(), 96, 96, colours) !=
        oa::present::PcxStatus::ok)
        std::fprintf(stderr, "the PCX writer failed\n");
    return writer.bytes;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: reader-units-fixture <folder>\n");
        return 2;
    }
    const std::filesystem::path folder = argv[1];
    std::filesystem::create_directories(folder);
    std::vector<HpiWriteFile> files;
    const auto add = [&](const std::string& path, std::vector<uint8_t> bytes) {
        files.push_back({path, std::move(bytes)});
    };
    add("palettes/PALETTE.PAL", palette());
    add("gamedata/SIDEDATA.TDF",
        bytes_of(
            "[SIDE0]\n{\n\tname=ARM;\n\tnameprefix=ARM;\n\tcommander=ARMCOM;\n}\n"
            "[SIDE1]\n{\n\tname=CORE;\n\tnameprefix=COR;\n\tcommander=CORCOM;\n}\n"
            "[CANBUILD]\n{\n\t[ARMCOM]\n\t{\n\tcanbuild1=ARMSOLAR;\n\t}\n}\n"
        ));
    const std::string commander =
        "\tCommander=1;\n\tBuilder=1;\n\tcanmove=1;\n\tcanattack=1;\n\tcanguard=1;\n\tcanpatrol=1;"
        "\n"
        "\tcanstop=1;\n\tMaxDamage=3000;\n\tMaxVelocity=1.2;\n\tWorkerTime=300;\n"
        "\tBuildDistance=60;\n\tWeapon1=FXLASER;\n\tBuildCostMetal=2500;\n"
        "\tBuildCostEnergy=25000;\n\tBuildTime=90000;\n\tSightDistance=300;\n\tEnergyMake=25;\n"
        "\tMetalMake=1;\n\tEnergyStorage=1000;\n\tMetalStorage=1000;\n\tFootprintX=2;\n"
        "\tFootprintZ=2;\n\tObjectName=FXBOT;\n\tStandingFireOrder=2;\n\tStandingMoveOrder=0;\n";
    const std::string solar =
        "\tEnergyMake=20;\n\tBuildCostMetal=140;\n\tBuildCostEnergy=0;\n\tBuildTime=2600;\n"
        "\tMaxDamage=500;\n\tFootprintX=3;\n\tFootprintZ=3;\n\tObjectName=FXBOX;\n";
    const std::string mex =
        "\tExtractsMetal=0.001;\n\tBuildCostMetal=50;\n\tBuildCostEnergy=500;\n\tBuildTime=1800;\n"
        "\tMaxDamage=400;\n\tFootprintX=2;\n\tFootprintZ=2;\n\tObjectName=FXBOX;\n";
    const std::string lab =
        "\tBuilder=1;\n\tWorkerTime=100;\n\tBuildCostMetal=600;\n\tBuildCostEnergy=1000;\n"
        "\tBuildTime=6000;\n\tMaxDamage=2000;\n\tFootprintX=4;\n\tFootprintZ=4;\n"
        "\tObjectName=FXBOX;\n";
    const std::string fighter =
        "\tcanmove=1;\n\tcanattack=1;\n\tcanguard=1;\n\tcanpatrol=1;\n\tcanstop=1;\n"
        "\tMaxDamage=300;\n\tMaxVelocity=1.8;\n\tWeapon1=FXGUN;\n\tBuildCostMetal=50;\n"
        "\tBuildCostEnergy=700;\n\tBuildTime=1400;\n\tSightDistance=280;\n\tFootprintX=2;\n"
        "\tFootprintZ=2;\n\tObjectName=FXBOT;\n\tStandingFireOrder=2;\n\tStandingMoveOrder=1;\n";
    const std::string constructor =
        "\tBuilder=1;\n\tcanmove=1;\n\tcanguard=1;\n\tcanpatrol=1;\n\tcanstop=1;\n"
        "\tWorkerTime=100;\n\tBuildDistance=60;\n\tMaxDamage=500;\n\tMaxVelocity=1.2;\n"
        "\tBuildCostMetal=120;\n\tBuildCostEnergy=1200;\n\tBuildTime=3000;\n\tFootprintX=2;\n"
        "\tFootprintZ=2;\n\tObjectName=FXBOT;\n";
    const std::string turret =
        "\tcanattack=1;\n\tMaxDamage=700;\n\tWeapon1=FXLASER;\n\tBuildCostMetal=90;\n"
        "\tBuildCostEnergy=900;\n\tBuildTime=2500;\n\tSightDistance=330;\n\tFootprintX=2;\n"
        "\tFootprintZ=2;\n\tObjectName=FXBOX;\n";
    const std::string radar =
        "\tMaxDamage=300;\n\tBuildCostMetal=50;\n\tBuildCostEnergy=600;\n\tBuildTime=1200;\n"
        "\tSightDistance=600;\n\tRadarDistance=1500;\n\tFootprintX=2;\n\tFootprintZ=2;\n"
        "\tObjectName=FXBOX;\n";
    for (const auto& [side, prefix, factory, bot] :
         {std::tuple{
              std::string("ARM"), std::string("ARM"), std::string("ARMLAB"), std::string("ARMPW")
          },
          std::tuple{
              std::string("CORE"), std::string("COR"), std::string("CORLAB"), std::string("CORAK")
          }}) {
        const std::string fbis[][2] = {
            {prefix + "COM", commander},
            {prefix + "SOLAR", solar},
            {prefix + "MEX", mex},
            {factory, lab},
            {bot, fighter},
            {prefix + "CK", constructor},
            {prefix + "LLT", turret},
            {prefix + "RAD", radar},
        };
        uint8_t seed = side == "ARM" ? 60 : 120;
        for (const auto& [name, fields] : fbis) {
            add("units/" + name + ".FBI", bytes_of(fbi({name, side, fields})));
            add("unitpics/" + name + ".PCX", picture(seed));
            seed = static_cast<uint8_t>(seed + 7);
        }
        add("guis/" + prefix + "COM1.GUI",
            bytes_of(gui(prefix, {prefix + "SOLAR", prefix + "MEX", factory, prefix + "LLT"})));
        add("guis/" + factory + "1.GUI", bytes_of(gui(prefix, {bot, prefix + "CK"})));
        add("guis/" + prefix + "CK1.GUI",
            bytes_of(gui(prefix, {prefix + "SOLAR", prefix + "MEX", prefix + "LLT"})));
    }
    // ARM's commander has a second page: a greyed button, and a blank that
    // the download menu names as the radar.
    add("guis/ARMCOM2.GUI", bytes_of(gui("ARM", {"-ARMSOLAR", "BLANK"})));
    add("download/FIXTURE.TDF",
        bytes_of(
            "[MENUENTRY1]\n{\n\tUNITMENU=ARMCOM;\n\tMENU=3;\n\tBUTTON=1;\n"
            "\tUNITNAME=ARMRAD;\n}\n"
        ));
    add("weapons/FIXTURE.TDF",
        bytes_of(
            "[FXLASER]\n{\n\tname=Fixture laser;\n\trange=250;\n\treloadtime=1;\n"
            "\tareaofeffect=8;\n\t[DAMAGE]\n\t{\n\tdefault=50;\n\t}\n}\n"
            "[FXGUN]\n{\n\tname=Fixture gun;\n\trange=180;\n\treloadtime=0.5;\n"
            "\t[DAMAGE]\n\t{\n\tdefault=12;\n\t}\n}\n"
        ));
    // A walker: a textured body with a flash the script would hide; a box
    // with a team-coloured roof.
    Piece flash = box("rflare", 3, 30, "", "");
    for (auto& v : flash.vertices)
        v[2] += 12;
    add("objects3d/FXBOT.3DO", model({box("base", 8, 14, "fxplate", "fxside"), flash}));
    add("objects3d/FXBOX.3DO", model({box("base", 20, 10, "fxteam", "fxplate")}));
    add(std::string("objects3d/") + oa::coop::web::animation_fixture::walker_object + ".3DO",
        oa::coop::web::animation_fixture::walker_model());
    add("textures/FIXTURE.GAF",
        gaf(
            {{"fxplate", {pattern(16, 16, 70)}, 16, 16, 0, 0},
             {"fxside", {pattern(16, 16, 150)}, 16, 16, 0, 0}}
        ));
    std::vector<std::vector<uint8_t>> team;
    for (uint8_t colour = 0; colour < 10; ++colour)
        team.push_back(pattern(8, 8, static_cast<uint8_t>(200 + colour * 5)));
    add("textures/LOGOS.GAF", gaf({{"fxteam", team, 8, 8, 0, 0}}));
    std::vector<Sequence> pointers;
    uint8_t seed = 10;
    for (const char* name :
         {"cursornormal",
          "cursorselect",
          "cursormove",
          "cursorattack",
          "cursordefend",
          "cursorpatrol",
          "cursorfindsite",
          "cursorred",
          "cursorgrn",
          "cursortoofar"}) {
        pointers.push_back({name, {pattern(12, 12, seed)}, 12, 12, 6, 6});
        seed = static_cast<uint8_t>(seed + 9);
    }
    add("anims/CURSORS.GAF", gaf(pointers));
    const auto archive = oa::write_hpi(files);
    std::ofstream out(folder / "Units.ufo", std::ios::binary);
    out.write(
        reinterpret_cast<const char*>(archive.data()), static_cast<std::streamsize>(archive.size())
    );
    return 0;
}
