// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The units reader on this machine: mounts a folder's archives as the
// browser worker does and writes the unit catalog, build pictures, drawn
// models and pointer pictures to files, which tools/coop/web/check_units.py
// compares with the WebAssembly module's.
//
//   reader-units <archive folder> <output folder> [unit[:team] ...]
//
// For each unit it writes picture-<unit>.rgba and model-<unit>-<team>.rgba,
// each after a text line of width, height and anchor; and the pointers
// cursormove, cursorattack and cursorselect the same way.

#include "mounts.hpp"
#include "units.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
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

void write(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

/// Writes an image as a header line and its bytes, or its error.
void write_image(
    const std::filesystem::path& path, const oa::base::bytes::Decoded<oa::coop::web::Rgba>& image
) {
    if (!image.ok()) {
        // The page learns only that there is none, so the reason is not
        // compared.
        write(path, "error\n");
        return;
    }
    const auto& p = *image.value;
    std::string text = std::to_string(p.width) + " " + std::to_string(p.height) + " " +
                       std::to_string(p.origin_x) + " " + std::to_string(p.origin_y) + "\n";
    text.append(p.rgba.begin(), p.rgba.end());
    write(path, text);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: reader-units <archive folder> <output folder> [unit ...]\n");
        return 2;
    }
    const std::filesystem::path folder = argv[1];
    const std::filesystem::path out = argv[2];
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
    write(out / "catalog.json", oa::coop::web::unit_catalog(mounts));
    oa::coop::web::ModelPainter painter;
    for (int i = 3; i < argc; ++i) {
        std::string unit = argv[i];
        uint8_t team = 0;
        if (const auto colon = unit.find(':'); colon != std::string::npos) {
            team = static_cast<uint8_t>(std::stoi(unit.substr(colon + 1)));
            unit = unit.substr(0, colon);
        }
        write_image(out / ("picture-" + unit + ".rgba"), oa::coop::web::unit_picture(mounts, unit));
        write_image(
            out / ("model-" + unit + "-" + std::to_string(team) + ".rgba"),
            painter.paint(mounts, unit, team, 16, 2)
        );
    }
    for (const char* pointer : {"cursormove", "cursorattack", "cursorselect"})
        write_image(
            out / (std::string("pointer-") + pointer + ".rgba"),
            oa::coop::web::cursor_picture(mounts, pointer)
        );
    return 0;
}
