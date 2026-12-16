// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Writes one made-up archive of battlefield data, Battlefield.ufo, for the
// battlefield checks (tools/coop/web/check_battlefield.py and
// check_visuals.py). It joins reader-units-fixture's folder, whose palette,
// models and units it uses: a map, Field, with tiles, heights, a feature
// table and placed features (an animated tree with its shadow, a rock and a
// wreck drawn as models, a metal patch, and a name no file defines); the
// feature files, one in a folder below features/; the effects archive with
// an explosion, a cannon shell, plasma and a flame; weapons that name them
// and sounds; the fighters and commanders again with a sound category, a
// wreck and a death explosion; the sound categories; and sounds in each
// form the engine's loader reads. It holds no game data: every number,
// text, picture and sound is invented here.
//
//   reader-battlefield-fixture <folder>

#include "oa/base/bytes.hpp"
#include "oa/formats/gaf.hpp"
#include "oa/formats/hpi.hpp"
#include "oa/formats/tnt.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using oa::HpiWriteFile;
namespace tnt = oa::formats::tnt;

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

/// Map cells wide and high: 1024 map pixels a side.
constexpr uint32_t field_cells = 64;

/// One feature placed on the map: its table entry and origin cell.
struct Placement {
    uint16_t kind{};
    uint32_t x{};
    uint32_t z{};
};

/// The feature table of the Field map, in order.
const char* const field_features[] = {
    "FxTree",
    "FxRock",
    "FxMetal",
    "NoSuchFeature",
    "FXBOT_DEAD",
};

const Placement field_placements[] = {
    {0, 10, 10},
    {0, 14, 12},
    {0, 40, 50},
    {1, 20, 30},
    {2, 30, 20},
    {3, 5, 5},
    {4, 50, 10},
};

/// The Field map: two tiles in a checkerboard, heights rising to the
/// south-east, the feature table and placements, and a minimap.
std::vector<uint8_t> field_map() {
    const uint32_t tiles_wide = field_cells / 2;
    std::vector<uint8_t> out(tnt::layout::header_bytes);
    const auto word = [&](std::size_t offset, uint32_t value) {
        oa::base::bytes::store_le32(out.data() + offset, value);
    };
    word(
        offsetof(tnt::Header, id_version), static_cast<uint32_t>(tnt::Version::total_annihilation)
    );
    word(offsetof(tnt::Header, width), field_cells);
    word(offsetof(tnt::Header, height), field_cells);
    word(offsetof(tnt::Header, sea_level), 5);
    word(offsetof(tnt::Header, tile_map_offset), static_cast<uint32_t>(out.size()));
    for (uint32_t z = 0; z < tiles_wide; ++z)
        for (uint32_t x = 0; x < tiles_wide; ++x) {
            out.push_back(static_cast<uint8_t>((x + z) % 2));
            out.push_back(0);
        }
    word(offsetof(tnt::Header, attribute_offset), static_cast<uint32_t>(out.size()));
    std::vector<uint16_t> features(field_cells * field_cells, 0xffff);
    for (const Placement& placed : field_placements)
        features[placed.z * field_cells + placed.x] = placed.kind;
    for (uint32_t z = 0; z < field_cells; ++z)
        for (uint32_t x = 0; x < field_cells; ++x) {
            out.push_back(static_cast<uint8_t>((x + z) % 40));
            const uint16_t feature = features[z * field_cells + x];
            out.push_back(static_cast<uint8_t>(feature & 0xff));
            out.push_back(static_cast<uint8_t>(feature >> 8));
            out.push_back(0);
        }
    word(offsetof(tnt::Header, tile_pixels_offset), static_cast<uint32_t>(out.size()));
    word(offsetof(tnt::Header, tile_count), 2);
    for (uint32_t tile = 0; tile < 2; ++tile)
        for (uint32_t i = 0; i < tnt::layout::tile_bytes; ++i)
            out.push_back(static_cast<uint8_t>(tile == 0 ? 90 + (i % 3) : 120 + (i % 5)));
    word(offsetof(tnt::Header, feature_offset), static_cast<uint32_t>(out.size()));
    word(offsetof(tnt::Header, feature_count), std::size(field_features));
    for (std::size_t kind = 0; kind < std::size(field_features); ++kind) {
        const std::size_t at = out.size();
        out.resize(at + tnt::layout::feature_record_bytes);
        put32(out, at, static_cast<int32_t>(kind));
        const std::string name = field_features[kind];
        std::copy(name.begin(), name.end(), out.begin() + at + tnt::layout::feature_name_offset);
    }
    word(offsetof(tnt::Header, minimap_offset), static_cast<uint32_t>(out.size()));
    word(offsetof(tnt::Header, minimap_presence_flags), tnt::layout::minimap_present_flag);
    const uint32_t mini = 64;
    out.resize(out.size() + tnt::layout::minimap_header_bytes);
    oa::base::bytes::store_le32(out.data() + out.size() - 8, mini);
    oa::base::bytes::store_le32(out.data() + out.size() - 4, mini);
    for (uint32_t i = 0; i < mini * mini; ++i)
        out.push_back(static_cast<uint8_t>(((i % mini) / 8 + (i / mini) / 8) % 2 ? 90 : 120));
    return out;
}

/// A GAF sequence: frames of one size, each shown `duration` ticks.
struct Sequence {
    std::string name;
    std::vector<std::vector<uint8_t>> frames;
    uint16_t width{};
    uint16_t height{};
    int16_t origin_x{};
    int16_t origin_y{};
    int32_t duration{1};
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
            put32(out, item + 4, sequence.duration);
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

/// A disc of colour `colour` and radius `radius` in a square frame, clear
/// (index 0) outside it.
std::vector<uint8_t> disc(uint16_t side, double radius, uint8_t colour) {
    std::vector<uint8_t> out(static_cast<std::size_t>(side) * side, 0);
    const double centre = (side - 1) / 2.0;
    for (uint16_t y = 0; y < side; ++y)
        for (uint16_t x = 0; x < side; ++x)
            if (std::hypot(x - centre, y - centre) <= radius)
                out[static_cast<std::size_t>(y) * side + x] = colour;
    return out;
}

/// A sequence of `count` discs growing from small to the frame's side.
Sequence growing(const std::string& name, uint16_t side, uint32_t count, uint8_t colour) {
    Sequence sequence{
        name, {}, side, side, static_cast<int16_t>(side / 2), static_cast<int16_t>(side / 2), 2
    };
    for (uint32_t i = 0; i < count; ++i)
        sequence.frames.push_back(
            disc(side, side / 2.0 * (i + 1) / count, static_cast<uint8_t>(colour + i * 4))
        );
    return sequence;
}

/// A RIFF wave of a short tone: 8-bit or 16-bit PCM, mono, 11025 Hz.
std::vector<uint8_t> wave(uint32_t samples, uint16_t bits, double pitch) {
    const uint32_t data = samples * (bits / 8);
    std::vector<uint8_t> out = bytes_of("RIFF....WAVEfmt ");
    out.resize(out.size() + 4 + 16);
    put32(out, 16, 16);
    put16(out, 20, 1);
    put16(out, 22, 1);
    put32(out, 24, 11025);
    put32(out, 28, static_cast<int32_t>(11025 * (bits / 8)));
    put16(out, 32, bits / 8);
    put16(out, 34, bits);
    const auto tag = bytes_of("data");
    out.insert(out.end(), tag.begin(), tag.end());
    out.resize(out.size() + 4);
    put32(out, out.size() - 4, static_cast<int32_t>(data));
    for (uint32_t i = 0; i < samples; ++i) {
        const double level = std::sin(i * pitch * 6.283185307179586 / 11025) * 0.6;
        if (bits == 8)
            out.push_back(static_cast<uint8_t>(128 + std::lround(level * 127)));
        else {
            const auto value = static_cast<int16_t>(std::lround(level * 32767));
            out.push_back(static_cast<uint8_t>(value & 0xff));
            out.push_back(static_cast<uint8_t>((value >> 8) & 0xff));
        }
    }
    put32(out, 4, static_cast<int32_t>(out.size() - 8));
    return out;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: reader-battlefield-fixture <folder>\n");
        return 2;
    }
    const std::filesystem::path folder = argv[1];
    std::filesystem::create_directories(folder);
    std::vector<HpiWriteFile> files;
    const auto add = [&](const std::string& path, std::vector<uint8_t> bytes) {
        files.push_back({path, std::move(bytes)});
    };
    add("maps/Field.tnt", field_map());
    add("maps/Field.ota",
        bytes_of(
            "[GlobalHeader]\n{\n\tmissionname=Field;\n\tplanet=Fixture;\n\tsize=2 x 2;\n"
            "\t[Schema 0]\n\t{\n\t\tType=Network 1;\n\t\tSurfaceMetal=3;\n"
            "\t\t[specials]\n\t\t{\n"
            "\t\t\t[special0]\n\t\t\t{\n\t\t\tspecialwhat=StartPos1;\n\t\t\tXPos=120;\n"
            "\t\t\tZPos=900;\n\t\t\t}\n"
            "\t\t\t[special1]\n\t\t\t{\n\t\t\tspecialwhat=StartPos2;\n\t\t\tXPos=900;\n"
            "\t\t\tZPos=120;\n\t\t\t}\n"
            "\t\t}\n\t}\n}\n"
        ));
    // A feature file in a folder below features/, and the wrecks' file.
    add("features/All Worlds/FIXTURE.TDF",
        bytes_of(
            "[FxTree]\n{\n\tworld=fixture;\n\tdescription=Made-up tree;\n\tfootprintx=1;\n"
            "\tfootprintz=1;\n\theight=30;\n\tblocking=1;\n\treclaimable=1;\n\tenergy=250;\n"
            "\tfilename=FXFEAT;\n\tseqname=fxtree;\n\tseqnameshad=fxtreeshad;\n\tanimating=1;\n"
            "\tshadtrans=1;\n}\n"
            "[FxRock]\n{\n\tdescription=Made-up rock;\n\tfootprintx=2;\n\tfootprintz=2;\n"
            "\theight=12;\n\tblocking=1;\n\treclaimable=1;\n\tmetal=40;\n\tobject=FXBOX;\n}\n"
            "[FxMetal]\n{\n\tdescription=Made-up metal patch;\n\tfootprintx=2;\n"
            "\tfootprintz=2;\n\tmetal=200;\n\tindestructible=1;\n\tfilename=FXFEAT;\n"
            "\tseqname=fxmetal;\n}\n"
        ));
    add("features/corpses/FIXTURE.TDF",
        bytes_of(
            "[FXBOT_DEAD]\n{\n\tdescription=Made-up wreck;\n\tfootprintx=2;\n\tfootprintz=2;\n"
            "\theight=10;\n\tblocking=1;\n\treclaimable=1;\n\tmetal=30;\n\tdamage=300;\n"
            "\tobject=FXBOT;\n\tfeaturedead=FXBOT_HEAP;\n}\n"
            "[FXBOT_HEAP]\n{\n\tdescription=Made-up heap;\n\tfootprintx=2;\n\tfootprintz=2;\n"
            "\tmetal=15;\n\treclaimable=1;\n\tfilename=FXFEAT;\n\tseqname=fxmetal;\n}\n"
        ));
    Sequence tree{"fxtree", {disc(24, 11, 60), disc(24, 10, 64)}, 24, 24, 12, 20, 6};
    Sequence shadow{"fxtreeshad", {disc(24, 9, 2)}, 24, 24, 4, 16, 1};
    Sequence patch{"fxmetal", {disc(32, 15, 180)}, 32, 32, 16, 16, 1};
    add("anims/FXFEAT.GAF", gaf({tree, shadow, patch}));
    // The effects archive: sequences the engine's renderer names
    // (cannonshell, plasmasm and flamestream of runtime_world_draw.cpp)
    // and an explosion the weapons name.
    add("anims/FX.GAF",
        gaf(
            {growing("explode1", 40, 5, 200),
             growing("cannonshell", 6, 2, 220),
             growing("plasmasm", 8, 2, 230),
             growing("flamestream", 12, 4, 240)}
        ));
    add("weapons/BATTLEFIELD.TDF",
        bytes_of(
            "[FXLASER]\n{\n\tname=Fixture laser;\n\trange=250;\n\treloadtime=1;\n"
            "\tareaofeffect=8;\n\trendertype=0;\n\tcolor=2;\n\tcolor2=3;\n\tbeamweapon=1;\n"
            "\tsoundstart=FXZAP;\n\tsoundhit=FXBOOM;\n\texplosiongaf=fx;\n"
            "\texplosionart=explode1;\n\t[DAMAGE]\n\t{\n\tdefault=50;\n\t}\n}\n"
            "[FXGUN]\n{\n\tname=Fixture gun;\n\trange=180;\n\treloadtime=0.5;\n"
            "\trendertype=4;\n\tcolor=0;\n\tweaponvelocity=300;\n\tsoundstart=FXSHOT;\n"
            "\tsoundhit=FXBOOM;\n\texplosiongaf=fx;\n\texplosionart=explode1;\n"
            "\t[DAMAGE]\n\t{\n\tdefault=12;\n\t}\n}\n"
            "[FXDEATH]\n{\n\tname=Fixture death;\n\trange=10;\n\tareaofeffect=48;\n"
            "\tsoundhit=FXBOOM;\n\texplosiongaf=fx;\n\texplosionart=explode1;\n"
            "\t[DAMAGE]\n\t{\n\tdefault=20;\n\t}\n}\n"
        ));
    // reader-units-fixture's fighters and commanders, with sounds, a wreck
    // and a death explosion.
    const std::string sounded =
        "\tSoundCategory=FXBOT;\n\tCorpse=FXBOT_DEAD;\n\tExplodeAs=FXDEATH;\n"
        "\tSelfDestructAs=FXDEATH;\n";
    const std::string commander =
        "\tCommander=1;\n\tBuilder=1;\n\tcanmove=1;\n\tcanattack=1;\n\tcanguard=1;\n\tcanpatrol=1;"
        "\n"
        "\tcanstop=1;\n\tMaxDamage=3000;\n\tMaxVelocity=1.2;\n\tWorkerTime=300;\n"
        "\tBuildDistance=60;\n\tWeapon1=FXLASER;\n\tBuildCostMetal=2500;\n"
        "\tBuildCostEnergy=25000;\n\tBuildTime=90000;\n\tSightDistance=300;\n\tEnergyMake=25;\n"
        "\tMetalMake=1;\n\tEnergyStorage=1000;\n\tMetalStorage=1000;\n\tFootprintX=2;\n"
        "\tFootprintZ=2;\n\tObjectName=FXBOT;\n\tStandingFireOrder=2;\n\tStandingMoveOrder=0;\n"
        "\tSoundCategory=FXCOM;\n\tExplodeAs=FXDEATH;\n";
    const std::string fighter =
        "\tcanmove=1;\n\tcanattack=1;\n\tcanguard=1;\n\tcanpatrol=1;\n\tcanstop=1;\n"
        "\tMaxDamage=300;\n\tMaxVelocity=1.8;\n\tWeapon1=FXGUN;\n\tBuildCostMetal=50;\n"
        "\tBuildCostEnergy=700;\n\tBuildTime=1400;\n\tSightDistance=280;\n\tFootprintX=2;\n"
        "\tFootprintZ=2;\n\tObjectName=FXBOT;\n\tStandingFireOrder=2;\n\tStandingMoveOrder=1;\n" +
        sounded;
    for (const auto& [name, side, fields] :
         {std::tuple{"ARMCOM", "ARM", commander},
          std::tuple{"CORCOM", "CORE", commander},
          std::tuple{"ARMPW", "ARM", fighter},
          std::tuple{"CORAK", "CORE", fighter}}) {
        add(std::string("units/") + name + ".FBI",
            bytes_of(
                std::string("[UNITINFO]\n{\n\tUnitName=") + name + ";\n\tSide=" + side +
                ";\n\tName=Fixture " + name + ";\n\tDescription=Made-up " + name + ";\n" + fields +
                "}\n"
            ));
    }
    add("gamedata/SOUND.TDF",
        bytes_of(
            "[FXBOT]\n{\n\tselect1=FXSELECT;\n\tok1=FXOK;\n\tarrived1=FXOK;\n"
            "\tunitcomplete=FXDONE;\n}\n"
            "[FXCOM]\n{\n\tselect1=FXSELECT;\n\tselect2=FXOK;\n\tok1=FXOK;\n\tbuild=FXBUILD;\n"
            "\tunitcomplete=FXDONE;\n}\n"
        ));
    add("sounds/FXSELECT.WAV", wave(1100, 8, 660));
    add("sounds/FXOK.WAV", wave(1100, 16, 880));
    add("sounds/FXZAP.WAV", wave(800, 8, 1320));
    add("sounds/FXSHOT.WAV", wave(600, 16, 220));
    add("sounds/FXBOOM.WAV", wave(2200, 16, 110));
    add("sounds/FXDONE.WAV", wave(1600, 8, 990));
    // A headerless file: 11025 Hz, 8-bit, mono, as the loader reads it.
    std::vector<uint8_t> raw(900);
    for (std::size_t i = 0; i < raw.size(); ++i)
        raw[i] = static_cast<uint8_t>(128 + ((i / 8) % 2 ? 40 : -40));
    add("sounds/FXBUILD.WAV", raw);
    const auto archive = oa::write_hpi(files);
    std::ofstream out(folder / "Battlefield.ufo", std::ios::binary);
    out.write(
        reinterpret_cast<const char*>(archive.data()), static_cast<std::streamsize>(archive.size())
    );
    return 0;
}
