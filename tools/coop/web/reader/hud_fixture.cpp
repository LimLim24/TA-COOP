// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Writes one made-up archive of in-game interface art, Hud.ufo, for the HUD
// checks (tools/coop/web/check_hud.py): a side table naming two sides, the
// ARM side's interface GAF (PANELTOP, PANELBOT, PANELSIDE), the shared GUI
// art with the order buttons in their frames and stages and the page art,
// its order page, commander build page and idle page, the GUI palette and
// two FNT fonts. CORE's interface GAF and pages are left out on purpose:
// that side shows the page's own panel. It holds no game data: every
// number, text and picture is invented here. Hud.ufo mounts before
// Units.ufo, so its side table and ARMCOM1.GUI are the ones read; they name
// the same sides, commanders and units as Units.ufo's.
//
//   reader-hud-fixture <folder>

#include "oa/base/bytes.hpp"
#include "oa/formats/hpi.hpp"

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

// GAF layout: the file header, a sequence header, a frame-list item and a
// frame record (src/formats/gaf).
constexpr std::size_t gaf_header_bytes = 12;
constexpr std::size_t sequence_header_bytes = 40;
constexpr std::size_t frame_item_bytes = 8;
constexpr std::size_t frame_record_bytes = 24;
constexpr int32_t gaf_version = 0x00010100;

struct Sequence {
    std::string name;
    uint16_t width{};
    uint16_t height{};
    std::vector<std::vector<uint8_t>> frames; ///< width x height indices each
};

std::vector<uint8_t> gaf(const std::vector<Sequence>& sequences) {
    std::vector<uint8_t> out(gaf_header_bytes + 4 * sequences.size());
    put32(out, 0, gaf_version);
    put32(out, 4, static_cast<int32_t>(sequences.size()));
    for (std::size_t s = 0; s < sequences.size(); ++s) {
        const Sequence& sequence = sequences[s];
        const std::size_t header = out.size();
        put32(out, gaf_header_bytes + 4 * s, static_cast<int32_t>(header));
        out.resize(header + sequence_header_bytes + frame_item_bytes * sequence.frames.size());
        put16(out, header, static_cast<int32_t>(sequence.frames.size()));
        for (std::size_t c = 0; c < sequence.name.size() && c < 31; ++c)
            out[header + 8 + c] = static_cast<uint8_t>(sequence.name[c]);
        for (std::size_t f = 0; f < sequence.frames.size(); ++f) {
            const std::size_t info = out.size();
            out.resize(info + frame_record_bytes);
            const std::size_t pixels = out.size();
            out.insert(out.end(), sequence.frames[f].begin(), sequence.frames[f].end());
            const std::size_t item = header + sequence_header_bytes + frame_item_bytes * f;
            put32(out, item, static_cast<int32_t>(info));
            put32(out, item + 4, 1);
            put16(out, info, sequence.width);
            put16(out, info + 2, sequence.height);
            out[info + 8] = 0; // transparency index
            put32(out, info + 16, static_cast<int32_t>(pixels));
        }
    }
    return out;
}

/// A framed block: a border of `edge` round a fill of `fill`, with a mark
/// of `mark` whose place depends on `seed`, so frames of one button differ.
std::vector<uint8_t> block(uint16_t width, uint16_t height, uint8_t edge, uint8_t fill, int seed) {
    std::vector<uint8_t> out(static_cast<std::size_t>(width) * height, fill);
    for (uint16_t y = 0; y < height; ++y)
        for (uint16_t x = 0; x < width; ++x) {
            uint8_t& at = out[static_cast<std::size_t>(y) * width + x];
            if (x == 0 || y == 0 || x + 1 == width || y + 1 == height)
                at = edge;
            else if (x > 2 && x < 3 + 3 * (seed + 1) && y > 2 && y < 6)
                at = static_cast<uint8_t>(edge + 1);
        }
    return out;
}

Sequence
button(const std::string& name, uint16_t width, uint16_t height, int frames, uint8_t fill) {
    Sequence sequence{name, width, height, {}};
    for (int frame = 0; frame < frames; ++frame)
        sequence.frames.push_back(
            block(width, height, 200, static_cast<uint8_t>(fill + frame * 10), frame)
        );
    return sequence;
}

/// A GUI record with its [COMMON] block and further lines.
std::string record(
    int index,
    int id,
    const std::string& name,
    int x,
    int y,
    int width,
    int height,
    int attributes,
    int common_attributes,
    const std::string& extra
) {
    return "[GADGET" + std::to_string(index) +
           "]\n{\n\t[COMMON]\n\t\t{\n\t\tid=" + std::to_string(id) + ";\n\t\tname=" + name +
           ";\n\t\txpos=" + std::to_string(x) + ";\n\t\typos=" + std::to_string(y) +
           ";\n\t\twidth=" + std::to_string(width) + ";\n\t\theight=" + std::to_string(height) +
           ";\n\t\tattribs=" + std::to_string(attributes) +
           ";\n\t\tcommonattribs=" + std::to_string(common_attributes) +
           ";\n\t\tactive=1;\n\t\t}\n" + extra + "}\n";
}

/// The command buttons every unit page of the made-up side carries.
struct Command {
    const char* name{};
    int x{};
    int y{};
    char key{};
};

constexpr Command commands[] = {
    {"ARMMOVE", 5, 247, 'm'},
    {"ARMSTOP", 64, 247, 's'},
    {"ARMDEFEND", 5, 282, 'g'},
    {"ARMPATROL", 64, 282, 'p'},
    {"ARMATTACK", 5, 317, 'a'},
    {"ARMBLAST", 64, 317, 'd'},
};

std::string page(const std::string& panel, const std::vector<std::string>& middle, bool build) {
    std::string out;
    int index = 0;
    out += record(index++, 0, "HEADER", 0, 128, 128, 352, 0, 0, "\tpanel=" + panel + ";\n");
    out += record(index++, 7, "ARMFONT", 0, 0, 0, 0, 0, 0, "\tfilename=fxbutt;\n");
    out += record(index++, 1, "ARMORDERS", 3, 4, 59, 19, 16, 0, "\tquickkey=111;\n");
    out += record(index++, 1, "ARMBUILD", 65, 4, 59, 19, 16, 0, "\tquickkey=98;\n");
    if (build) {
        out += record(index++, 1, "ARMPREV", 8, 222, 44, 16, 2, 0, "");
        out += record(index++, 1, "ARMNEXT", 72, 222, 44, 16, 2, 0, "");
        for (std::size_t at = 0; at < middle.size(); ++at)
            out += record(
                index++,
                1,
                middle[at],
                static_cast<int>(at % 2) * 64,
                27 + static_cast<int>(at / 2) * 64,
                64,
                64,
                32,
                4,
                ""
            );
    } else {
        out += record(index++, 1, "ARMFIREORD", 6, 35, 113, 20, 256, 0, "\tquickkey=102;\n");
        out += record(index++, 1, "ARMMOVEORD", 6, 59, 113, 20, 256, 0, "\tquickkey=118;\n");
        out += record(index++, 1, "ARMONOFF", 6, 92, 113, 20, 256, 0, "\tquickkey=120;\n");
    }
    for (const Command& command : commands)
        out += record(
            index++,
            1,
            command.name,
            command.x,
            command.y,
            55,
            31,
            64,
            0,
            "\tquickkey=" + std::to_string(static_cast<int>(command.key)) + ";\n"
        );
    return out;
}

/// A 1-bit FNT font of `height` rows: every printable character a box
/// whose inner rows mark its code, so each glyph differs.
std::vector<uint8_t> font(uint16_t height, uint8_t lift) {
    std::vector<uint8_t> out(516, 0);
    put16(out, 0, height);
    put16(out, 2, lift);
    for (int code = 32; code < 127; ++code) {
        const int width = code == 32 ? 3 : 5;
        put16(out, 4 + 2 * static_cast<std::size_t>(code), static_cast<int32_t>(out.size()));
        out.push_back(static_cast<uint8_t>(width));
        std::vector<uint8_t> bits(static_cast<std::size_t>(width) * height, 0);
        if (code != 32)
            for (int y = 1; y + 1 < height; ++y)
                for (int x = 0; x < width - 1; ++x)
                    bits[static_cast<std::size_t>(y) * width + x] =
                        (x == 0 || y == 1 || y + 2 == height || ((code >> (y % 7)) & 1) != 0) ? 1
                                                                                              : 0;
        for (std::size_t at = 0; at < bits.size(); at += 8) {
            uint8_t packed = 0;
            for (std::size_t bit = 0; bit < 8; ++bit)
                if (at + bit < bits.size() && bits[at + bit] != 0)
                    packed = static_cast<uint8_t>(packed | (0x80U >> bit));
            out.push_back(packed);
        }
    }
    return out;
}

/// The GUI palette: grey steps, with slot 10 green, 12 red and 15 white,
/// the readouts' colours.
std::vector<uint8_t> gui_palette() {
    std::vector<uint8_t> out;
    for (uint32_t i = 0; i < 256; ++i) {
        uint8_t r = static_cast<uint8_t>(i), g = static_cast<uint8_t>(i),
                b = static_cast<uint8_t>(i);
        if (i == 10)
            r = 40, g = 220, b = 60;
        if (i == 12)
            r = 230, g = 50, b = 40;
        if (i == 15)
            r = g = b = 255;
        out.insert(out.end(), {r, g, b, 0});
    }
    return out;
}

constexpr const char* side_table = R"([SIDE0]
{
name=ARM;
nameprefix=ARM;
commander=ARMCOM;
intgaf=ARMINT;
font=fxconsole;
energycolor=208;
metalcolor=224;
[LOGO] { x1=132; y1=5; x2=152; y2=25; }
[ENERGYBAR] { x1=471; y1=12; x2=598; y2=14; }
[ENERGYNUM] { x1=529; y1=18; x2=529; y2=18; }
[ENERGYMAX] { x1=595; y1=1; x2=595; y2=1; }
[ENERGY0] { x1=468; y1=1; x2=468; y2=1; }
[METALBAR] { x1=218; y1=12; x2=345; y2=14; }
[METALNUM] { x1=278; y1=18; x2=278; y2=18; }
[METALMAX] { x1=341; y1=1; x2=341; y2=1; }
[METAL0] { x1=215; y1=1; x2=215; y2=1; }
[ENERGYPRODUCED] { x1=609; y1=5; x2=609; y2=5; }
[ENERGYCONSUMED] { x1=609; y1=17; x2=609; y2=17; }
[METALPRODUCED] { x1=358; y1=5; x2=358; y2=5; }
[METALCONSUMED] { x1=358; y1=17; x2=358; y2=17; }
[LOGO2] { x1=132; y1=455; x2=152; y2=475; }
[UNITNAME] { x1=245; y1=452; x2=245; y2=460; }
[DAMAGEBAR] { x1=200; y1=463; x2=290; y2=465; }
[UNITMETALMAKE] { x1=350; y1=458; x2=170; y2=478; }
[UNITMETALUSE] { x1=350; y1=468; x2=170; y2=478; }
[UNITENERGYMAKE] { x1=400; y1=458; x2=170; y2=468; }
[UNITENERGYUSE] { x1=400; y1=468; x2=170; y2=468; }
[NAME] { x1=132; y1=452; x2=142; y2=460; }
[DESCRIPTION] { x1=132; y1=465; x2=142; y2=472; }
}
[SIDE1]
{
name=CORE;
nameprefix=COR;
commander=CORCOM;
intgaf=CORINT;
font=fxconsole;
energycolor=208;
metalcolor=224;
[METALBAR] { x1=218; y1=12; x2=345; y2=14; }
}
[CANBUILD]
{
[ARMCOM]
{
canbuild1=ARMSOLAR;
}
}
)";

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: reader-hud-fixture <folder>\n");
        return 2;
    }
    const std::filesystem::path folder = argv[1];
    std::filesystem::create_directories(folder);
    std::vector<HpiWriteFile> files;
    const auto add = [&](const std::string& path, std::vector<uint8_t> bytes) {
        files.push_back({path, std::move(bytes)});
    };
    add("gamedata/SIDEDATA.TDF", bytes_of(side_table));
    add("palettes/GUIPAL.PAL", gui_palette());
    add("fonts/FXCONSOLE.FNT", font(8, 1));
    add("fonts/FXBUTT.FNT", font(10, 2));
    add("anims/ARMINT.GAF",
        gaf({
            {"PANELTOP", 513, 32, {block(513, 32, 90, 60, 0)}},
            {"PANELBOT", 512, 33, {block(512, 33, 90, 70, 1)}},
            {"PANELSIDE", 129, 480, {block(129, 480, 90, 50, 2)}},
        }));
    std::vector<Sequence> shared{
        {"ARMPAN", 128, 352, {block(128, 352, 110, 40, 3)}},
        {"ARMPAN2", 128, 352, {block(128, 352, 110, 45, 4)}},
        button("ARMORDERS", 58, 18, 3, 120),
        button("ARMBUILD", 58, 18, 3, 120),
        button("ARMPREV", 45, 17, 3, 130),
        button("ARMNEXT", 45, 17, 3, 130),
        button("ARMFIREORD", 113, 21, 6, 140),
        button("ARMMOVEORD", 113, 21, 6, 140),
        button("ARMONOFF", 113, 21, 5, 140),
    };
    for (const Command& command : commands)
        shared.push_back(button(command.name, 54, 30, 3, 150));
    add("anims/COMMONGUI.GAF", gaf(shared));
    add("guis/ARMGEN.GUI", bytes_of(page("ARMPAN", {}, false)));
    add("guis/ARMCOM1.GUI",
        bytes_of(page("ARMPAN", {"ARMSOLAR", "ARMMEX", "ARMLAB", "ARMLLT"}, true)));
    add("guis/ARMMAIN2.GUI",
        bytes_of(
            record(0, 0, "HEADER", 0, 128, 128, 352, 0, 0, "\tpanel=ARMPAN2;\n") +
            record(1, 5, "KILLS", 14, 13, 92, 16, 2, 54, "\ttext=Kills;\n") +
            record(2, 5, "LOSSES", 14, 34, 82, 12, 2, 0, "\ttext=Losses;\n")
        ));
    const auto archive = oa::write_hpi(files);
    std::ofstream out(folder / "Hud.ufo", std::ios::binary);
    out.write(
        reinterpret_cast<const char*>(archive.data()), static_cast<std::streamsize>(archive.size())
    );
    return 0;
}
