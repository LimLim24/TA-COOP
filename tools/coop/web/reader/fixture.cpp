// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Writes a folder of small made-up archives with the engine's own archive
// writer, for tools/coop/web/check_reader.py: every group of the mount
// order, files one archive holds over another's, the three ways an archive
// stores a file, maps with and without each part of a picture, and a main
// menu's art drawn here. It holds no game data.
//
//   reader-fixture <folder> [--browser] [--no-menu-art]
//
// --browser leaves out the file that is not an archive; --no-menu-art
// leaves out every menu file, for the page's own art.

#include "oa/base/bytes.hpp"
#include "oa/formats/gaf.hpp"
#include "oa/formats/hpi.hpp"
#include "oa/formats/tnt.hpp"
#include "oa/present/pcx.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using oa::HpiWriteFile;
namespace hpi = oa::formats::hpi;
namespace tnt = oa::formats::tnt;

std::vector<uint8_t> bytes_of(const std::string& text) {
    return {text.begin(), text.end()};
}

std::vector<uint8_t> description(const std::string& mission) {
    return bytes_of(
        "[GlobalHeader]\n{\n\tmissionname=" + mission +
        ";\n\tplanet=Fixture;\n\tsize=4 x 3;\n\t[Schema 0]\n\t{\n\t\tType=Network 1;\n\t}\n}\n"
    );
}

/// A map file holding a header and, when asked, a minimap: all a picture
/// reads of one.
std::vector<uint8_t>
map_file(uint32_t squares_wide, uint32_t squares_high, bool minimap, uint8_t seed) {
    const uint32_t wide = 13;
    const uint32_t high = 7;
    std::vector<uint8_t> out(tnt::layout::header_bytes);
    const auto word = [&](std::size_t offset, uint32_t value) {
        oa::base::bytes::store_le32(out.data() + offset, value);
    };
    word(
        offsetof(tnt::Header, id_version), static_cast<uint32_t>(tnt::Version::total_annihilation)
    );
    word(offsetof(tnt::Header, width), squares_wide);
    word(offsetof(tnt::Header, height), squares_high);
    if (!minimap)
        return out;
    // The Base map has one solid tile, palette index 42. Its grid and
    // pixels straddle a compression block boundary to exercise range reads.
    if (seed == 5) {
        out.resize(65536 - 512);
        word(offsetof(tnt::Header, tile_map_offset), tnt::layout::header_bytes);
        word(offsetof(tnt::Header, tile_count), 1);
        word(offsetof(tnt::Header, tile_pixels_offset), static_cast<uint32_t>(out.size()));
        out.resize(out.size() + tnt::layout::tile_bytes, 42);
    }
    // Padding before the minimap, so its offset is not the header's end.
    out.resize(out.size() + 40, 0xee);
    word(offsetof(tnt::Header, minimap_offset), static_cast<uint32_t>(out.size()));
    word(offsetof(tnt::Header, minimap_presence_flags), tnt::layout::minimap_present_flag);
    out.resize(out.size() + tnt::layout::minimap_header_bytes);
    oa::base::bytes::store_le32(out.data() + out.size() - 8, wide);
    oa::base::bytes::store_le32(out.data() + out.size() - 4, high);
    for (uint32_t i = 0; i < wide * high; ++i)
        out.push_back(static_cast<uint8_t>(seed + i * 3));
    return out;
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

/// Bytes that repeat too little to shrink into one block.
std::vector<uint8_t> noise(std::size_t count, uint32_t state) {
    std::vector<uint8_t> out(count);
    for (auto& byte : out) {
        state = state * 1664525U + 1013904223U;
        byte = static_cast<uint8_t>((state >> 24U) & ((state >> 9U) | 0x0fU));
    }
    return out;
}

/// One frame of a made-up GAF: raw palette indices, `transparent` clear.
struct GafFrame {
    uint16_t width{};
    uint16_t height{};
    int16_t origin_x{};
    int16_t origin_y{};
    uint8_t transparent{};
    std::vector<uint8_t> pixels;
};

struct GafSequence {
    std::string name;
    std::vector<GafFrame> frames;
};

/// A GAF of raw frames laid out as the engine's parser reads one: the
/// header, the sequence pointers, then each sequence's header, frame list,
/// frame records and pixels.
std::vector<uint8_t> gaf_file(const std::vector<GafSequence>& sequences) {
    namespace layout = oa::formats::gaf::layout;
    std::vector<uint8_t> out(layout::header_bytes + sequences.size() * 4U);
    const auto word = [&](std::size_t at, uint32_t value) {
        oa::base::bytes::store_le32(out.data() + at, value);
    };
    const auto half = [&](std::size_t at, uint16_t value) {
        oa::base::bytes::store_le16(out.data() + at, value);
    };
    word(0, oa::formats::gaf::version_ta);
    word(4, static_cast<uint32_t>(sequences.size()));
    for (std::size_t index = 0; index < sequences.size(); ++index) {
        const auto& sequence = sequences[index];
        const std::size_t head = out.size();
        word(layout::header_bytes + index * 4U, static_cast<uint32_t>(head));
        out.resize(
            head + layout::sequence_header_bytes +
            sequence.frames.size() * layout::frame_list_item_bytes
        );
        half(head, static_cast<uint16_t>(sequence.frames.size()));
        std::memcpy(
            out.data() + head + 8,
            sequence.name.data(),
            std::min<std::size_t>(31, sequence.name.size())
        );
        for (std::size_t frame = 0; frame < sequence.frames.size(); ++frame) {
            const auto& f = sequence.frames[frame];
            const std::size_t record = out.size();
            word(
                head + layout::sequence_header_bytes + frame * layout::frame_list_item_bytes,
                static_cast<uint32_t>(record)
            );
            out.resize(record + layout::frame_record_bytes);
            half(record, f.width);
            half(record + 2, f.height);
            half(record + 4, static_cast<uint16_t>(f.origin_x));
            half(record + 6, static_cast<uint16_t>(f.origin_y));
            out[record + 8] = f.transparent;
            word(record + 16, static_cast<uint32_t>(out.size()));
            out.insert(out.end(), f.pixels.begin(), f.pixels.end());
        }
    }
    return out;
}

/// A frame filled with one index, ringed with another, `transparent` 0
/// covering its corners.
GafFrame plate(uint16_t width, uint16_t height, uint8_t fill, uint8_t ring) {
    GafFrame frame{width, height, 0, 0, 0, std::vector<uint8_t>(std::size_t{width} * height, fill)};
    for (uint16_t y = 0; y < height; ++y)
        for (uint16_t x = 0; x < width; ++x)
            if (x < 2 || y < 2 || x + 2 >= width || y + 2 >= height)
                frame.pixels[std::size_t{y} * width + x] = ring;
    frame.pixels[0] = frame.pixels[width - 1U] = 0;
    frame.pixels[frame.pixels.size() - 1U] = frame.pixels[frame.pixels.size() - width] = 0;
    return frame;
}

/// A caption font of 256 glyphs, each seven pixels wide and nine high: a
/// border with the character's low bits as a column of dots, so that each
/// differs, and the space blank. Each stands on its baseline, as the
/// game's glyphs do: its origin is its bottom row.
GafSequence caption_font() {
    GafSequence font{"hattfont12", {}};
    for (uint32_t code = 0; code < 256; ++code) {
        GafFrame glyph{7, 9, 0, 9, 0, std::vector<uint8_t>(63, 0)};
        if (code != ' ')
            for (uint32_t y = 0; y < 9; ++y)
                for (uint32_t x = 0; x < 6; ++x)
                    if (x == 0 || y == 0 || x == 5 || y == 8 ||
                        (x == 3 && ((code >> (y % 8)) & 1U)))
                        glyph.pixels[y * 7 + x] = 250;
        font.frames.push_back(std::move(glyph));
    }
    return font;
}

/// A 640x480 background: palette index 16 + 4 a row band, with a lattice.
std::vector<uint8_t> background() {
    constexpr int32_t wide = 640;
    constexpr int32_t high = 480;
    std::vector<uint8_t> pixels(wide * high);
    for (int32_t y = 0; y < high; ++y)
        for (int32_t x = 0; x < wide; ++x)
            pixels[y * wide + x] = static_cast<uint8_t>(
                (x % 64 == 0 || y % 64 == 0) ? 200 : 16 + (y / 16) % 32 + (x / 160)
            );
    uint8_t colours[oa::present::pcx_color_map_size];
    for (uint32_t i = 0; i < 256; ++i) {
        colours[i * 3] = static_cast<uint8_t>(i / 4);
        colours[i * 3 + 1] = static_cast<uint8_t>(i / 2);
        colours[i * 3 + 2] = static_cast<uint8_t>(i);
    }
    colours[250 * 3] = 255; // the caption ink, a yellow
    colours[250 * 3 + 1] = 230;
    colours[250 * 3 + 2] = 90;
    oa::present::MemoryWriter writer;
    auto stream = oa::present::memory_writer_stream(writer);
    if (oa::present::write_pcx_image(stream, pixels.data(), wide, high, colours) !=
        oa::present::PcxStatus::ok)
        std::abort();
    return writer.bytes;
}

std::string
gui_button(int index, const std::string& name, int x, int y, int width, int height, int key) {
    return "[GADGET" + std::to_string(index) + "]\n{\n[COMMON]\n{\nid=1;\nname=" + name +
           ";\nxpos=" + std::to_string(x) + ";\nypos=" + std::to_string(y) +
           ";\nwidth=" + std::to_string(width) + ";\nheight=" + std::to_string(height) +
           ";\nattribs=2;\n}\ntext=" + name + ";\nquickkey=" + std::to_string(key) + ";\n}\n";
}

/// A tenth of a second of an 8-bit square wave as a WAV file.
std::vector<uint8_t> click_sound() {
    const uint32_t samples = 1102;
    std::vector<uint8_t> out(44);
    std::memcpy(out.data(), "RIFF", 4);
    oa::base::bytes::store_le32(out.data() + 4, 36 + samples);
    std::memcpy(out.data() + 8, "WAVEfmt ", 8);
    oa::base::bytes::store_le32(out.data() + 16, 16);
    oa::base::bytes::store_le16(out.data() + 20, 1);
    oa::base::bytes::store_le16(out.data() + 22, 1);
    oa::base::bytes::store_le32(out.data() + 24, 11025);
    oa::base::bytes::store_le32(out.data() + 28, 11025);
    oa::base::bytes::store_le16(out.data() + 32, 1);
    oa::base::bytes::store_le16(out.data() + 34, 8);
    std::memcpy(out.data() + 36, "data", 4);
    oa::base::bytes::store_le32(out.data() + 40, samples);
    for (uint32_t i = 0; i < samples; ++i)
        out.push_back((i / 20) % 2 ? 160 : 96);
    return out;
}

/// The main menu's files, drawn here: buttons at their own places, one
/// with its own sequence, the others on the shared BUTTONS0 group nearest
/// their size, a decoration, a caption font, and a sound table whose back
/// sound is absent.
std::vector<HpiWriteFile> menu_files() {
    const std::string layout =
        "[GADGET0]\n{\n[COMMON]\n{\nid=0;\nname=Mainmenu.GUI;\nwidth=640;\nheight=480;\n}\n}\n" +
        gui_button(1, "SINGLE", 96, 372, 100, 30, 83) +
        gui_button(2, "MULTI", 96, 420, 100, 30, 77) +
        gui_button(3, "INTRO", 444, 372, 100, 30, 73) +
        gui_button(4, "EXIT", 444, 420, 100, 30, 69) +
        gui_button(5, "Credits", 280, 430, 80, 40, 0);
    GafSequence shared{"BUTTONS0", {}};
    for (uint8_t fill : {60, 70, 80, 90})
        shared.frames.push_back(plate(60, 16, fill, 200));
    for (uint8_t fill : {120, 40, 110, 100})
        shared.frames.push_back(plate(110, 28, fill, 200));
    GafSequence exit{"EXIT", {plate(110, 28, 180, 250), plate(110, 28, 30, 250)}};
    GafSequence credits{"Credits", {plate(80, 40, 140, 250)}};
    return {
        {"bitmaps/FRONTENDX.PCX", background()},
        {"guis/MAINMENU.GUI", bytes_of(layout)},
        {"anims/MAINMENU.GAF", gaf_file({exit, credits})},
        {"anims/COMMONGUI.GAF", gaf_file({shared})},
        {"anims/hattfont12.GAF", gaf_file({caption_font()})},
        {"gamedata/ALLSOUND.TDF",
         bytes_of("[BIGBUTTON]\n{\nsound=fixclick;\n}\n[SMLBUTTON]\n{\nsound=fixback.wav;\n}\n")},
        {"sounds/FIXCLICK.WAV", click_sound()},
    };
}

void save(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(
        reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())
    );
}

void archive(const std::filesystem::path& path, const std::vector<HpiWriteFile>& files) {
    save(path, oa::write_hpi(files));
}

} // namespace

int main(int argc, char** argv) {
    bool browser = false;
    bool menu_art = true;
    for (int i = 2; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--browser")
            browser = true;
        else if (option == "--no-menu-art")
            menu_art = false;
        else
            argc = 0;
    }
    if (argc < 2) {
        std::fprintf(stderr, "usage: reader-fixture <folder> [--browser] [--no-menu-art]\n");
        return 2;
    }
    const std::filesystem::path folder = argv[1];
    std::filesystem::create_directories(folder);

    // The revision archive is mounted first, so its Shared wins.
    archive(
        folder / "rev31.gp3",
        {{"maps/Shared.ota", description("Shared, from the revision archive")},
         {"maps/Shared.tnt", map_file(64, 48, true, 1)}}
    );
    std::vector<HpiWriteFile> expansion{
        {"maps/Shared.ota", description("Shared, from alpha.ccx")},
        {"maps/Shared.tnt", map_file(8, 8, true, 2)},
        {"maps/Second.ota", description("Second, from alpha.ccx")},
        {"maps/Second.tnt", map_file(32, 32, true, 3)}
    };
    // A layout for an overlay over the menu, in an archive without
    // FrontendX: the menu with no overlay passes over it.
    if (menu_art)
        expansion.push_back(
            {"guis/mainmenu.gui", bytes_of(gui_button(0, "OVERLAY", 0, 0, 640, 480, 0))}
        );
    archive(folder / "alpha.ccx", expansion);
    archive(
        folder / "Beta.UFO",
        {{"maps/SECOND.OTA", description("Second, from Beta.UFO")},
         {"maps/Third.ota", description("Third, from Beta.UFO")},
         {"maps/Third.tnt", map_file(16, 96, true, 4)}}
    );
    std::vector<HpiWriteFile> game{
        {"palettes/PALETTE.PAL", palette()},
        {"maps/Third.ota", description("Third, from totala1.hpi")},
        {"maps/Base.ota", description("Base, from totala1.hpi")},
        {"maps/Base.tnt", map_file(128, 128, true, 5), hpi::CompressionZLib},
        {"maps/NoMinimap.ota", description("No minimap")},
        {"maps/NoMinimap.tnt", map_file(8, 8, false, 0)},
        {"maps/NoMapFile.ota", description("No map file")},
        {"maps/Broken.ota", bytes_of("[GlobalHeader]{missionname=unclosed;")},
        {"maps/Broken.tnt", map_file(8, 8, true, 6)},
        {"data/stored.bin", noise(70000, 7), hpi::CompressionNone},
        {"data/lz77.bin", noise(200000, 8), hpi::CompressionLZ77},
        {"data/zlib.bin", noise(300000, 9), hpi::CompressionZLib}
    };
    if (menu_art)
        for (auto& file : menu_files())
            game.push_back(std::move(file));
    archive(folder / "totala1.hpi", game);
    // Eleven more plain archives: the plan mounts ten plain archives, so
    // with totala1.hpi the last two stay out.
    for (int i = 1; i <= 11; ++i) {
        const std::string name = std::string("zz-plain-") + (i < 10 ? "0" : "") + std::to_string(i);
        archive(
            folder / (name + ".hpi"),
            {{"order/winner.txt", bytes_of(name)}, {"order/" + name + ".txt", bytes_of(name)}}
        );
    }
    // Named by the plain group and not an archive: it is passed over and
    // does not count toward the limit.
    if (!browser)
        save(folder / "aaa-broken.hpi", bytes_of("not an archive"));
    save(folder / "notes.txt", bytes_of("named by no group"));
    return 0;
}
