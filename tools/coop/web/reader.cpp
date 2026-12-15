// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
#include "oa/formats/hpi.hpp"
#include <algorithm>

extern "C" __attribute__((import_module("local"), import_name("read"))) uint32_t
local_read(uint32_t offset, uint8_t* dest, uint32_t count);

namespace {
class LocalArchive final : public oa::ArchiveSource {
    uint32_t length_;

  public:

    explicit LocalArchive(uint32_t bytes) : length_(bytes) {}

    uint64_t size() const noexcept override { return length_; }

    std::size_t read_at(uint64_t pos, std::span<uint8_t> out) override {
        if (pos >= length_)
            return 0;
        return local_read(
            static_cast<uint32_t>(pos), out.data(), std::min<uint32_t>(length_ - pos, out.size())
        );
    }
};
} // namespace

extern "C" __attribute__((export_name("inspect"))) int inspect(uint32_t length) {
    auto archive = oa::HpiArchive::open(std::make_unique<LocalArchive>(length));
    if (!archive.ok())
        return -1;
    int files = 0;
    for (const auto& node : archive.value->nodes())
        if (!node.directory())
            ++files;
    return files;
}
