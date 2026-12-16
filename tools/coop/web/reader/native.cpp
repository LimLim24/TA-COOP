// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The reader on this machine: mounts a folder's archives as the browser
// worker does and writes what it reads to files, which
// tools/coop/web/check_reader.py compares with the WebAssembly module's.
//
//   reader-native <archive folder> <output folder> [path in the archives ...]

#include "map_picture.hpp"
#include "menu_art.hpp"
#include "mounts.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using oa::coop::web::Candidate;
using oa::coop::web::Mounts;

/// An archive file on this machine.
class FileSource final : public oa::ArchiveSource {
  public:

    FileSource(const std::filesystem::path& path, uint64_t bytes)
        : file_(path, std::ios::binary), length_(bytes) {}

    uint64_t size() const noexcept override { return length_; }

    std::size_t read_at(uint64_t offset, std::span<uint8_t> output) override {
        if (offset >= length_)
            return 0;
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(offset));
        file_.read(
            reinterpret_cast<char*>(output.data()), static_cast<std::streamsize>(output.size())
        );
        return static_cast<std::size_t>(file_.gcount());
    }

  private:

    std::ifstream file_;
    uint64_t length_;
};

void write(const std::filesystem::path& path, std::span<const uint8_t> bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(
        reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())
    );
}

void write(const std::filesystem::path& path, const std::string& text) {
    write(path, std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: reader-native <archive folder> <output folder> [path ...]\n");
        return 2;
    }
    const std::filesystem::path folder = argv[1];
    const std::filesystem::path out = argv[2];
    std::filesystem::create_directories(out);

    // The worker offers the manifest's files, which the server lists by
    // lower-cased name; the mount order does not depend on the offer's.
    std::vector<std::filesystem::path> files;
    for (const auto& item : std::filesystem::directory_iterator(folder))
        if (item.is_regular_file())
            files.push_back(item.path());
    std::sort(files.begin(), files.end());
    std::vector<Candidate> candidates;
    for (const auto& file : files) {
        const auto name = file.filename().u8string();
        candidates.push_back(
            {std::string(name.begin(), name.end()),
             std::make_unique<FileSource>(file, std::filesystem::file_size(file))}
        );
    }
    std::vector<std::string> offered;
    for (const auto& candidate : candidates)
        offered.push_back(candidate.name);
    const Mounts mounts = Mounts::open(std::move(candidates));

    static constexpr const char* outcome_names[] = {
        "mounted", "not named", "rejected", "over limit"
    };
    std::string outcomes;
    for (std::size_t i = 0; i < offered.size(); ++i)
        outcomes += offered[i] + ": " +
                    outcome_names[static_cast<std::size_t>(mounts.outcomes()[i])] + "\n";
    write(out / "outcomes.txt", outcomes);

    std::string mounted;
    for (const auto& name : mounts.names())
        mounted += name + "\n";
    mounted += "records " + std::to_string(mounts.file_records()) + "\n";
    write(out / "mounts.txt", mounted);

    const auto maps = mounts.list(oa::coop::web::maps_folder, oa::coop::web::description_pattern);
    std::string listing;
    for (const auto& name : maps)
        listing += name + "\n";
    write(out / "maps.txt", listing);

    for (std::size_t i = 0; i < maps.size(); ++i) {
        const std::string stem = "map-" + std::to_string(i);
        const std::string map = maps[i].substr(0, maps[i].size() - 4);
        const auto picture = oa::coop::web::load_map_picture(mounts, map);
        if (!picture.ok()) {
            write(out / (stem + ".txt"), map + "\nerror: " + picture.error.message + "\n");
            continue;
        }
        const auto& p = *picture.value;
        write(
            out / (stem + ".txt"),
            map + "\n" + p.mission_name + "\n" + p.planet + "\n" + p.map_size + "\nsquares " +
                std::to_string(p.squares_wide) + "x" + std::to_string(p.squares_high) +
                "\nminimap " + std::to_string(p.width) + "x" + std::to_string(p.height) + "\n"
        );
        write(out / (stem + ".rgba"), p.rgba);
        write(out / (stem + ".idx"), p.indices);
    }

    std::vector<uint8_t> menu_pixels;
    write(
        out / "menu.txt",
        oa::coop::web::describe_menu_art(oa::coop::web::load_menu_art(mounts), menu_pixels)
    );
    write(out / "menu.rgba", menu_pixels);

    for (int i = 3; i < argc; ++i) {
        const std::string stem = "file-" + std::to_string(i - 3);
        const auto found = mounts.find(argv[i]);
        if (!found) {
            write(out / (stem + ".missing"), std::string(argv[i]) + "\n");
            continue;
        }
        // Read in pieces that straddle the archives' 64 KiB blocks.
        std::vector<uint8_t> bytes(found->size);
        const uint32_t piece = 100000;
        for (uint32_t at = 0; at < found->size; at += piece) {
            const uint32_t want = std::min(piece, found->size - at);
            const auto read = mounts.read(*found, at, std::span(bytes).subspan(at, want));
            if (!read.ok() || *read.value != want) {
                std::fprintf(stderr, "reading %s failed at %u\n", argv[i], at);
                return 1;
            }
        }
        write(out / (stem + ".bin"), bytes);
    }
    return 0;
}
