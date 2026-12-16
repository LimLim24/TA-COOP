// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The engine's own answer for a folder: its AssetStore discovers and mounts
// the folder's archives and reads the paths asked for. It writes the mounted
// names and the files as reader-native does, so tools/coop/web/check_reader.py
// can hold the browser's reader to the engine's order and bytes.
//
//   reader-engine <archive folder> <output folder> [path in the archives ...]

#include "oa/formats/hpi.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: reader-engine <archive folder> <output folder> [path ...]\n");
        return 2;
    }
    const std::filesystem::path out = argv[2];
    std::filesystem::create_directories(out);
    oa::AssetStore store{std::filesystem::path(argv[1])};
    // The plan the game discovers a game folder with (discovery_plan_of in
    // src/app/mod_folder.cpp): an install without discs keeps the disc
    // archives in its folder.
    oa::DiscoveryPlan plan{};
    plan.folders_as_disc = true;
    store.discover(plan);

    uint32_t records = 0;
    std::ofstream mounted(out / "mounts.txt", std::ios::binary);
    for (std::size_t i = 0; i < store.mount_paths().size(); ++i) {
        const auto name = store.mount_paths()[i].filename().u8string();
        mounted << std::string(name.begin(), name.end()) << "\n";
        for (const auto& node : store.mounted(i).nodes())
            if (!node.directory())
                ++records;
    }
    mounted << "records " << records << "\n";

    for (int i = 3; i < argc; ++i) {
        const std::string stem = "file-" + std::to_string(i - 3);
        const auto data = store.read_if_present(argv[i]);
        if (!data) {
            std::ofstream(out / (stem + ".missing"), std::ios::binary) << argv[i] << "\n";
            continue;
        }
        std::ofstream file(out / (stem + ".bin"), std::ios::binary);
        file.write(
            reinterpret_cast<const char*>(data->bytes.data()),
            static_cast<std::streamsize>(data->bytes.size())
        );
    }
    return 0;
}
