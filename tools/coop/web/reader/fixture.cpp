// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Writes a folder of small made-up archives with the engine's own archive
// writer, for tools/coop/web/check_reader.py: every group of the mount
// order, files one archive holds over another's, the three ways an archive
// stores a file, and maps with and without each part of a picture. It holds
// no game data.
//
//   reader-fixture <folder>

#include "oa/base/bytes.hpp"
#include "oa/formats/hpi.hpp"
#include "oa/formats/tnt.hpp"

#include <cstdio>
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
    if (argc != 2 && !(argc == 3 && std::string(argv[2]) == "--browser")) {
        std::fprintf(stderr, "usage: reader-fixture <folder>\n");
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
    archive(
        folder / "alpha.ccx",
        {{"maps/Shared.ota", description("Shared, from alpha.ccx")},
         {"maps/Shared.tnt", map_file(8, 8, true, 2)},
         {"maps/Second.ota", description("Second, from alpha.ccx")},
         {"maps/Second.tnt", map_file(32, 32, true, 3)}}
    );
    archive(
        folder / "Beta.UFO",
        {{"maps/SECOND.OTA", description("Second, from Beta.UFO")},
         {"maps/Third.ota", description("Third, from Beta.UFO")},
         {"maps/Third.tnt", map_file(16, 96, true, 4)}}
    );
    archive(
        folder / "totala1.hpi",
        {{"palettes/PALETTE.PAL", palette()},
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
         {"data/zlib.bin", noise(300000, 9), hpi::CompressionZLib}}
    );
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
    if (argc == 2)
        save(folder / "aaa-broken.hpi", bytes_of("not an archive"));
    save(folder / "notes.txt", bytes_of("named by no group"));
    return 0;
}
