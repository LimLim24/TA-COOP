// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The Resume account of a savegame: the engine's resume image of the match
// (oa::sim::match_runtime::Match::write_resume), what the next tick reads
// that the 3.1c sections leave out or that a load sets otherwise, so that a
// loaded match plays on as the match that was never saved. The image is kept
// as one blob, packed as a SQSH zlib block, and is not read here. A 3.1c save
// has no such account and loads as before.
#pragma once

#include "oa/data/persist/hapibank.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace oa::data::persist {

/// Account, field and blob names of the Resume account.
namespace resume_key {
/// The account a save uses for the resume image.
inline constexpr std::string_view account = "Resume";
/// The account's format; a reader refuses another.
inline constexpr std::string_view format_version = "Format Version";
/// The match-state digest of the match the image was written from, as
/// sixteen hexadecimal digits; a load puts the image back only over a match
/// the 3.1c sections restored to the same digest.
inline constexpr std::string_view digest = "Match Digest";
/// The blob that holds the packed image.
inline constexpr std::string_view image = "Image";
/// The format this build writes and reads.
inline constexpr int32_t current_format_version = 1;
} // namespace resume_key

/// Most bytes an unpacked resume image may hold. A larger image is refused on
/// write and reads as none.
inline constexpr std::size_t save_resume_most_bytes = std::size_t{256} << 20;

/// A Resume account: the image and the digest of the match it was written from.
struct SavedResume {
    std::vector<uint8_t> image{};
    uint64_t digest{};
};

/// Writes the Resume account: its format, the digest and the image packed in
/// one blob.
///
/// An empty image, or one larger than save_resume_most_bytes, is refused.
///
/// @param[in,out] bank the save being written; the account is left open
/// @param image the match's resume image
/// @param digest the match-state digest of the match the image is of
/// @return false when the image is empty or over the limit, or the account
///     cannot be written
bool save_write_resume(Bank* bank, std::span<const uint8_t> image, uint64_t digest);

/// What reading the Resume account found.
enum class ResumeRead : uint8_t {
    none,     ///< the save has no Resume account: a 3.1c save, or one written before it
    read,     ///< the image was read
    unusable, ///< the account is of another format, or its blob does not unpack
};

/// Reads the Resume account.
///
/// The blob's size and the size its block header records are checked
/// against save_resume_most_bytes before anything is allocated. A digest
/// that is not sixteen hexadecimal digits makes the account unusable.
///
/// @param[in,out] bank a save read whole; the account is left open when present
/// @param[out] saved the unpacked image and the digest; emptied unless the
///     account was read
/// @return what was found
[[nodiscard]] ResumeRead save_read_resume(Bank* bank, SavedResume& saved);

} // namespace oa::data::persist
