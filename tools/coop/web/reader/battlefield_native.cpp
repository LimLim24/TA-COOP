// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The battlefield reader on this machine: mounts a folder's archives as the
// browser worker does and writes the effects catalog, maps' features and
// metal, GAF sequences' frames and sounds' samples to files, which
// tools/coop/web/check_battlefield.py compares with the WebAssembly
// module's.
//
//   reader-battlefield <archive folder> <output folder> [item ...]
//
// An item is map:<name>, sheet:<archive>:<sequence> or sound:<name>. It
// writes effects.json; map-<name>.json; and sheet-<archive>-<sequence>.bin
// and sound-<name>.bin, each a JSON line describing it and its bytes, or
// "error" and a newline.

#include "battlefield.hpp"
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

/// The file name an item's text is kept under: letters and digits, the
/// rest as '_'.
std::string file_part(std::string text) {
    for (char& c : text)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
            c = '_';
    return text;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(
            stderr, "usage: reader-battlefield <archive folder> <output folder> [item ...]\n"
        );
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
    write(out / "effects.json", oa::coop::web::effects_catalog(mounts));
    oa::coop::web::SheetPainter sheets;
    for (int i = 3; i < argc; ++i) {
        const std::string item = argv[i];
        if (item.starts_with("map:")) {
            const std::string map = item.substr(4);
            write(
                out / ("map-" + file_part(map) + ".json"),
                oa::coop::web::battlefield_map(mounts, map)
            );
        } else if (item.starts_with("sheet:")) {
            const std::string rest = item.substr(6);
            const auto colon = rest.find(':');
            const std::string archive = rest.substr(0, colon);
            const std::string sequence = colon == std::string::npos ? "" : rest.substr(colon + 1);
            const auto sheet = sheets.paint(mounts, archive, sequence);
            const auto path =
                out / ("sheet-" + file_part(archive) + "-" + file_part(sequence) + ".bin");
            if (!sheet.ok()) {
                write(path, "error\n");
                continue;
            }
            const auto& image = sheet.value->image;
            std::string text = "{\"width\":" + std::to_string(image.width) +
                               ",\"height\":" + std::to_string(image.height) +
                               ",\"originX\":" + std::to_string(image.origin_x) +
                               ",\"originY\":" + std::to_string(image.origin_y) +
                               ",\"frames\":" + std::to_string(sheet.value->frames) +
                               ",\"duration\":[";
            for (std::size_t d = 0; d < sheet.value->duration.size(); ++d)
                text += (d ? "," : "") + std::to_string(sheet.value->duration[d]);
            text += "]}\n";
            text.append(image.rgba.begin(), image.rgba.end());
            write(path, text);
        } else if (item.starts_with("sound:")) {
            const std::string name = item.substr(6);
            const auto sound = oa::coop::web::sound(mounts, name);
            const auto path = out / ("sound-" + file_part(name) + ".bin");
            if (!sound.ok()) {
                write(path, "error\n");
                continue;
            }
            std::string text = "{\"rate\":" + std::to_string(sound.value->rate) +
                               ",\"bits\":" + std::to_string(sound.value->bits) +
                               ",\"channels\":" + std::to_string(sound.value->channels) + "}\n";
            text.append(sound.value->samples.begin(), sound.value->samples.end());
            write(path, text);
        }
    }
    return 0;
}
