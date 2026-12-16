// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Posed models on this machine: mounts a folder's archives as the browser
// worker does and draws one model in each pose of a list
// (ModelPainter::paint_posed), writing each picture to a file, which
// tools/coop/web/check_animation.py compares with the WebAssembly module's
// (check_animation.cjs).
//
//   reader-poses <archive folder> <object> <team> <samples> <output folder> < poses
//
// The poses are oa-web-animation's lines: "tick T", then for each unit
// "u SLOT HEADING BANK PITCH" and for each of its pieces "p" and its
// pose_piece_words words. Each unit's picture is written to
// pose-<T>-<SLOT>.rgba as a text line of width, height and anchor and the
// picture's bytes, or "error".

#include "mounts.hpp"
#include "units.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using oa::coop::web::Candidate;
using oa::coop::web::Mounts;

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

/// Writes a picture as a header line and its bytes, or "error".
void write_image(
    const std::filesystem::path& path, const oa::base::bytes::Decoded<oa::coop::web::Rgba>& image
) {
    std::ofstream out(path, std::ios::binary);
    if (!image.ok()) {
        out << "error\n";
        return;
    }
    const auto& p = *image.value;
    out << p.width << ' ' << p.height << ' ' << p.origin_x << ' ' << p.origin_y << '\n';
    out.write(
        reinterpret_cast<const char*>(p.rgba.data()), static_cast<std::streamsize>(p.rgba.size())
    );
}

/// One unit of a pose line.
struct Unit {
    int32_t slot{};
    std::array<int16_t, 3> root{}; ///< bank, heading, pitch
    std::vector<int32_t> pieces;
};

} // namespace

int main(int argc, char** argv) {
    if (argc != 6) {
        std::fprintf(
            stderr,
            "usage: reader-poses <archive folder> <object> <team> <samples> <output folder>\n"
        );
        return 2;
    }
    const std::filesystem::path folder = argv[1];
    const std::string object = argv[2];
    const auto team = static_cast<uint8_t>(std::stoi(argv[3]));
    const auto samples = static_cast<uint32_t>(std::stoi(argv[4]));
    const std::filesystem::path out = argv[5];
    std::filesystem::create_directories(out);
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
    const Mounts mounts = Mounts::open(std::move(candidates));
    oa::coop::web::ModelPainter painter;
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream words(line);
        std::string word;
        int32_t tick = 0;
        if (!(words >> word >> tick) || word != "tick")
            continue;
        std::vector<Unit> units;
        while (words >> word) {
            if (word == "u") {
                int32_t heading = 0, bank = 0, pitch = 0;
                units.emplace_back();
                words >> units.back().slot >> heading >> bank >> pitch;
                units.back().root = {
                    static_cast<int16_t>(bank),
                    static_cast<int16_t>(heading),
                    static_cast<int16_t>(pitch)
                };
            } else if (word == "p" && !units.empty()) {
                for (uint32_t w = 0; w < oa::coop::web::pose_piece_words; ++w) {
                    int32_t value = 0;
                    words >> value;
                    units.back().pieces.push_back(value);
                }
            }
        }
        for (const Unit& unit : units)
            write_image(
                out / ("pose-" + std::to_string(tick) + "-" + std::to_string(unit.slot) + ".rgba"),
                painter.paint_posed(mounts, object, team, samples, unit.root, unit.pieces)
            );
    }
    return 0;
}
