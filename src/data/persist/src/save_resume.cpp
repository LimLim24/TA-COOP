// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "oa/data/persist/save_resume.hpp"

#include "oa/data/persist/squash.hpp"

#include <array>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace oa::data::persist {

namespace {

/// Digits of a digest's text.
constexpr std::size_t digest_digits = 16;

} // namespace

bool save_write_resume(Bank* bank, std::span<const uint8_t> image, uint64_t digest) {
    if (bank == nullptr || image.empty() || image.size() > save_resume_most_bytes)
        return false;
    const auto size = static_cast<uint32_t>(image.size());
    uint32_t packed_bytes = squash_bound(static_cast<int32_t>(size), SquashType::zlib);
    std::vector<uint8_t> packed(packed_bytes);
    if (squash_pack(packed.data(), &packed_bytes, image.data(), size, SquashType::zlib, false) !=
        SquashStatus::ok)
        return false;
    // The names are whole string literals, so data() is NUL-terminated.
    std::ignore = bank_open_account(bank, resume_key::account.data());
    std::array<char, digest_digits + 1> text{};
    std::snprintf(text.data(), text.size(), "%016" PRIx64, digest);
    if (!bank_set_int(
            bank, resume_key::format_version.data(), resume_key::current_format_version
        ) ||
        !bank_set_text(bank, resume_key::digest.data(), text.data()))
        return false;
    if (bank_find_blob_name(bank, resume_key::image.data(), true) < 0)
        return false;
    // A new blob holds no bytes yet, which its opening reports.
    std::ignore = bank_open_blob_name(bank, resume_key::image.data());
    bank_blob_seek(bank, 0);
    return bank_blob_write(bank, packed.data(), packed_bytes) == packed_bytes;
}

ResumeRead save_read_resume(Bank* bank, SavedResume& saved) {
    saved = {};
    if (bank == nullptr)
        return ResumeRead::none;
    // Opening an absent account creates an empty one, which reads as none.
    // An empty account is left out of a save's bytes.
    std::ignore = bank_open_account(bank, resume_key::account.data());
    const bool has_format = bank_has_field(bank, resume_key::format_version.data());
    const bool has_image = bank_find_blob_name(bank, resume_key::image.data(), false) >= 0;
    if (!has_format && !has_image)
        return ResumeRead::none;
    if (bank_get_int(bank, resume_key::format_version.data(), 0) !=
            resume_key::current_format_version ||
        !has_image)
        return ResumeRead::unusable;
    const std::string digest = bank_get_text(bank, resume_key::digest.data(), "");
    if (digest.size() != digest_digits ||
        digest.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos ||
        !bank_open_blob_name(bank, resume_key::image.data()))
        return ResumeRead::unusable;
    const int32_t blob_bytes = bank_blob_size(bank);
    if (blob_bytes < static_cast<int32_t>(squash_header_bytes) ||
        static_cast<std::size_t>(blob_bytes) >
            squash_bound(static_cast<int32_t>(save_resume_most_bytes), SquashType::zlib))
        return ResumeRead::unusable;
    std::vector<uint8_t> packed(static_cast<std::size_t>(blob_bytes));
    bank_blob_seek(bank, 0);
    if (bank_blob_read(bank, packed.data(), static_cast<uint32_t>(packed.size())) != packed.size())
        return ResumeRead::unusable;
    const uint32_t size = squash_unpacked_size(packed.data(), packed.size());
    if (size == 0 || size > save_resume_most_bytes)
        return ResumeRead::unusable;
    std::vector<uint8_t> unpacked(size);
    if (squash_unpack(unpacked.data(), unpacked.size(), packed.data(), packed.size()) !=
        SquashStatus::ok)
        return ResumeRead::unusable;
    saved.image = std::move(unpacked);
    saved.digest = std::strtoull(digest.c_str(), nullptr, 16);
    return ResumeRead::read;
}

} // namespace oa::data::persist
