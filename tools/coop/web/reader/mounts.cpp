// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "mounts.hpp"

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace oa::coop::web {
namespace {

char ascii_upper(char value) noexcept {
    return value >= 'a' && value <= 'z' ? static_cast<char>(value - ('a' - 'A')) : value;
}

/// Compares two names as an NTFS folder orders them: after ASCII
/// upper-casing, byte by byte.
bool listed_before(std::string_view a, std::string_view b) noexcept {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) {
        return static_cast<unsigned char>(ascii_upper(x)) <
               static_cast<unsigned char>(ascii_upper(y));
    });
}

bool same_name(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return ascii_upper(x) == ascii_upper(y);
           });
}

/// One candidate's place in the mount order.
struct Placed {
    std::size_t candidate{};
    bool plain{}; ///< of the plain-archive group the limit counts
    bool disc{};  ///< of the last scan, which takes what the limit left out
};

std::vector<Placed> placed_order(std::span<const std::string> names, const DiscoveryPlan& plan) {
    std::vector<std::size_t> listing(names.size());
    for (std::size_t i = 0; i < listing.size(); ++i)
        listing[i] = i;
    std::stable_sort(listing.begin(), listing.end(), [&](std::size_t a, std::size_t b) {
        return listed_before(names[a], names[b]);
    });
    std::vector<Placed> order;
    std::vector<bool> taken(names.size(), false);
    const auto scan = [&](std::string_view pattern, bool plain) {
        for (const std::size_t at : listing) {
            if (taken[at] || !match_wildcard(names[at], pattern))
                continue;
            taken[at] = true;
            order.push_back({at, plain, false});
        }
    };
    for (const std::size_t at : listing)
        if (!taken[at] && same_name(names[at], plan.revision_archive)) {
            taken[at] = true;
            order.push_back({at, false, false});
        }
    scan(plan.ccx_pattern, false);
    scan(plan.ufo_pattern, false);
    scan(plan.hpi_pattern, true);
    // An install without discs keeps the disc archives in its folder: the
    // folder is scanned once more for them, with no limit. The scan passes
    // over what is mounted, so it adds the plain archives the limit left out
    // and any file only the disc pattern names.
    if (plan.folders_as_disc)
        for (const std::size_t at : listing)
            if (match_wildcard(names[at], plan.disc_pattern))
                order.push_back({at, false, true});
    return order;
}

} // namespace

DiscoveryPlan game_folder_plan() {
    DiscoveryPlan plan{};
    plan.folders_as_disc = true;
    return plan;
}

std::vector<std::size_t>
mount_order(std::span<const std::string> names, const DiscoveryPlan& plan) {
    // As Mounts::open mounts them when every one opens.
    std::vector<std::size_t> order;
    std::vector<bool> mounted(names.size(), false);
    int plain_left = plan.hpi_limit;
    for (const auto& placed : placed_order(names, plan)) {
        if (mounted[placed.candidate] || (placed.plain && plain_left == 0))
            continue;
        mounted[placed.candidate] = true;
        order.push_back(placed.candidate);
        if (placed.plain)
            --plain_left;
    }
    return order;
}

Mounts Mounts::open(std::vector<Candidate> candidates, const DiscoveryPlan& plan) {
    Mounts mounts;
    mounts.outcomes_.assign(candidates.size(), Outcome::not_named);
    std::vector<std::string> names;
    names.reserve(candidates.size());
    for (const auto& candidate : candidates)
        names.push_back(candidate.name);
    int plain_left = plan.hpi_limit;
    for (const auto& placed : placed_order(names, plan)) {
        auto& candidate = candidates[placed.candidate];
        auto& outcome = mounts.outcomes_[placed.candidate];
        // The disc scan passes over what an earlier scan mounted or refused.
        if (placed.disc && outcome != Outcome::not_named && outcome != Outcome::over_limit)
            continue;
        if (placed.plain && plain_left == 0) {
            mounts.outcomes_[placed.candidate] = Outcome::over_limit;
            continue;
        }
        auto archive = candidate.source != nullptr
                           ? HpiArchive::open(std::move(candidate.source))
                           : base::bytes::Decoded<HpiArchive>(base::bytes::DecodeError{
                                 base::bytes::DecodeCode::truncated, 0, "the archive has no bytes"
                             });
        if (!archive.ok()) {
            mounts.outcomes_[placed.candidate] = Outcome::rejected;
            continue;
        }
        mounts.outcomes_[placed.candidate] = Outcome::mounted;
        mounts.names_.push_back(std::move(candidate.name));
        mounts.archives_.push_back(std::move(*archive.value));
        if (placed.plain)
            --plain_left;
    }
    return mounts;
}

uint32_t Mounts::file_records() const noexcept {
    uint32_t files = 0;
    for (const auto& archive : archives_)
        for (const auto& node : archive.nodes())
            if (!node.directory())
                ++files;
    return files;
}

std::optional<Found> Mounts::find(std::string_view path, uint32_t first) const noexcept {
    for (std::size_t mount = first; mount < archives_.size(); ++mount) {
        const auto node = archives_[mount].lookup(path);
        if (!node)
            continue;
        const auto& record = archives_[mount].nodes()[*node];
        if (record.directory())
            continue;
        return Found{static_cast<uint32_t>(mount), *node, record.size};
    }
    return std::nullopt;
}

base::bytes::Decoded<uint32_t>
Mounts::read(const Found& file, uint32_t position, std::span<uint8_t> output) const {
    if (file.mount >= archives_.size())
        return base::bytes::DecodeError{
            base::bytes::DecodeCode::out_of_range, file.mount, "no such mount"
        };
    return archives_[file.mount].read_node_range(file.node, position, output);
}

std::vector<std::string> Mounts::list(std::string_view folder, std::string_view pattern) const {
    std::vector<std::string> found;
    for (const auto& archive : archives_) {
        const auto directory = archive.lookup(folder);
        const auto nodes = archive.nodes();
        if (!directory || !nodes[*directory].directory())
            continue;
        const auto& parent = nodes[*directory];
        for (uint32_t i = 0; i < parent.child_count; ++i) {
            const auto& child = nodes[parent.first_child + i];
            if (child.directory() || !match_wildcard(child.name, pattern))
                continue;
            const bool listed = std::any_of(found.begin(), found.end(), [&](const auto& name) {
                return same_name(name, child.name);
            });
            if (!listed)
                found.push_back(child.name);
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return listed_before(a, b);
    });
    return found;
}

std::vector<std::string>
Mounts::list_recursive(std::string_view folder, std::string_view extension) const {
    const auto lower = [](std::string_view text) {
        std::string out(text);
        for (char& c : out)
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        return out;
    };
    const std::string suffix = lower(extension);
    std::vector<std::string> found;
    std::unordered_set<std::string> listed;
    for (const auto& archive : archives_) {
        const auto directory = archive.lookup(folder);
        const auto nodes = archive.nodes();
        if (!directory || !nodes[*directory].directory())
            continue;
        const auto visit = [&](const auto& self, uint32_t at, const std::string& key) -> void {
            const auto& parent = nodes[at];
            for (uint32_t i = 0; i < parent.child_count; ++i) {
                const auto index = parent.first_child + i;
                const auto& child = nodes[index];
                std::string path = key + "/" + lower(child.name);
                if (child.directory())
                    self(self, index, path);
                else if (path.ends_with(suffix) && listed.insert(path).second)
                    found.push_back(std::move(path));
            }
        };
        visit(visit, *directory, lower(folder));
    }
    return found;
}

} // namespace oa::coop::web
