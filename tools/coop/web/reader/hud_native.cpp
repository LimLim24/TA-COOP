// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The in-game interface's art read on this machine: mounts a folder's
// archives as the browser worker does and writes each side's HUD art
// (hud_art.hpp) as two files, hud-<side>.txt and hud-<side>.pixels, which
// tools/coop/web/check_hud.py compares with the WebAssembly module's.
//
//   reader-hud <archive folder> <output folder> <side> ...

#include "hud_art.hpp"
#include "mounts.hpp"

#include <algorithm>
#include <cctype>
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

void write(const std::filesystem::path& path, const char* bytes, std::size_t count) {
    std::ofstream out(path, std::ios::binary);
    out.write(bytes, static_cast<std::streamsize>(count));
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: reader-hud <archive folder> <output folder> <side> ...\n");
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
    for (int at = 3; at < argc; ++at) {
        std::string side = argv[at];
        std::vector<uint8_t> pixels;
        const std::string lines =
            oa::coop::web::describe_hud_art(oa::coop::web::load_hud_art(mounts, side), pixels);
        for (auto& c : side)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        write(out / ("hud-" + side + ".txt"), lines.data(), lines.size());
        write(
            out / ("hud-" + side + ".pixels"),
            reinterpret_cast<const char*>(pixels.data()),
            pixels.size()
        );
    }
    return 0;
}
