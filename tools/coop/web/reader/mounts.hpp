// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The archives of one flat folder, mounted in the order the engine's
// AssetStore::discover mounts a game folder's, and bounded reads of the
// files they hold. Nothing here touches a file system or a thread: every
// byte comes through the ArchiveSource each archive was opened on, so the
// same code runs in a browser worker and in a native program.

#include "oa/formats/hpi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oa::coop::web {

/// One file offered for mounting.
struct Candidate {
    std::string name;                      ///< file name, no folder
    std::unique_ptr<ArchiveSource> source; ///< its bytes
};

/// What became of a candidate.
enum class Outcome : uint8_t {
    mounted,    ///< opened and mounted
    not_named,  ///< no group of the plan names it
    rejected,   ///< named, and not an archive the engine opens
    over_limit, ///< a plain archive past the plan's limit
};

/// The mount order of a folder's file names under a discovery plan: the
/// revision archive, then the plan's first pattern's files, its second's and
/// its plain archives', each group in the order Windows lists a folder,
/// names compared after ASCII upper-casing. A name no group names is left
/// out. The plan's installation archives, discs and listed folders are not
/// read: the folder is one flat list.
///
/// @param names the folder's file names
/// @param plan the patterns and the revision archive's name
/// @return indices into `names`, first mount first
[[nodiscard]] std::vector<std::size_t>
mount_order(std::span<const std::string> names, const DiscoveryPlan& plan = {});

/// A file found in the mounts.
struct Found {
    uint32_t mount{}; ///< index into Mounts::names()
    uint32_t node{};  ///< the archive's node
    uint32_t size{};  ///< decoded bytes
};

/// A folder's archives in mount order. A path resolves in the first mount
/// that holds it as a file, as an AssetStore lookup resolves it among its
/// archives.
class Mounts {
  public:

    /// Opens and mounts the candidates the plan names, in mount order. A
    /// plain archive past the plan's limit of mounted plain archives is not
    /// opened.
    ///
    /// @param candidates the folder's files; each source is taken
    /// @param plan the patterns, the revision archive's name and the limit
    /// @return the mounts
    [[nodiscard]] static Mounts
    open(std::vector<Candidate> candidates, const DiscoveryPlan& plan = {});

    /// @return the mounted archives' names, first mount first
    [[nodiscard]] std::span<const std::string> names() const noexcept { return names_; }

    /// @return each candidate's outcome, in the order they were given
    [[nodiscard]] std::span<const Outcome> outcomes() const noexcept { return outcomes_; }

    /// @return the file records of every mount, shadowed ones included
    [[nodiscard]] uint32_t file_records() const noexcept;

    /// Resolves a path to the file the first mount holding it has.
    ///
    /// @param path '\\'- or '/'-separated path
    /// @return the file, or nullopt when no mount holds one there
    [[nodiscard]] std::optional<Found> find(std::string_view path) const noexcept;

    /// Reads part of a found file's decoded bytes.
    ///
    /// @param file a result of find() on these mounts
    /// @param position first decoded byte wanted
    /// @param[out] output receives at most its size in bytes
    /// @return bytes written, fewer than asked only at the file's end, or
    ///         the archive's error
    [[nodiscard]] base::bytes::Decoded<uint32_t>
    read(const Found& file, uint32_t position, std::span<uint8_t> output) const;

    /// Lists the files of one folder across the mounts, each name once.
    ///
    /// @param folder '\\'- or '/'-separated folder path
    /// @param pattern the engine's wildcard pattern for the file name
    /// @return names as the first mount holding each spells it, in the
    ///         order Windows lists a folder
    [[nodiscard]] std::vector<std::string>
    list(std::string_view folder, std::string_view pattern) const;

  private:

    std::vector<std::string> names_;
    std::vector<HpiArchive> archives_;
    std::vector<Outcome> outcomes_;
};

} // namespace oa::coop::web
