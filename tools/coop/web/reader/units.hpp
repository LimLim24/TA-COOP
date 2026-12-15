// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The units of the mounted archives, as the browser battle uses them: each
// unit's definition and weapons, the build menu a player sees for each
// builder, its build picture, its model drawn from above, and the game's
// pointer pictures. Every file is read with the engine's own parsers (TDF,
// 3DO, GAF and PCX); nothing here touches a file system or a thread.

#include "mounts.hpp"

#include "oa/base/bytes.hpp"
#include "oa/formats/gaf.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace oa::coop::web {

/// Most bytes of one text file (a unit, weapon, menu or side file) read.
inline constexpr uint32_t text_byte_limit = 2 * 1024 * 1024;
/// Most bytes of one model, texture archive, picture or pointer archive read.
inline constexpr uint32_t binary_byte_limit = 16 * 1024 * 1024;
/// Most units listed.
inline constexpr uint32_t unit_limit = 2048;
/// Most build pages a builder is read with, as the engine's page probe stops.
inline constexpr uint32_t page_limit = 64;
/// Most headings one model is drawn in.
inline constexpr uint32_t heading_limit = 32;
/// Most samples a map pixel a model is drawn with.
inline constexpr uint32_t sample_limit = 4;

/// An image in RGBA, with the point that stands over its place on the map.
struct Rgba {
    uint32_t width{};
    uint32_t height{};
    int32_t origin_x{};        ///< column of the anchor point
    int32_t origin_y{};        ///< row of the anchor point
    std::vector<uint8_t> rgba; ///< width x height x 4 bytes; alpha 0 is clear
};

/// Whether a name may stand for a unit, weapon or model in a path: 1 to 32
/// ASCII letters, digits, underscores or hyphens.
///
/// @param name the name
/// @return true when it may
[[nodiscard]] bool plain_name(std::string_view name) noexcept;

/// Reads every units/*.fbi, the weapons/*.tdf weapons, gamedata/sidedata.tdf's
/// sides, and the build menu a player sees for each builder, and writes them
/// as one JSON object:
///
///   {"sides":[{"name","prefix","commander"}...],
///    "units":{"<unitname lower-case>":{"<field>":"<value as written>"...}},
///    "weapons":{"<weapon lower-case>":{"<field>":"<value>"...}},
///    "menus":{"<builder lower-case>":[["<unit>",...],...]}}
///
/// A unit's fields are the [UNITINFO] keys the battle reads, lower-cased, as
/// the engine's FBI loader (src/data/defs/src/unit_def_loader.cpp) names
/// them; a weapon's are its keys and its [DAMAGE] default. A menu is the
/// pages src/data/defs/src/unit_catalog.cpp load_build_menus gathers: GUI
/// pages 1 to the page count less one (the single page when the count is
/// one), the count being the pages guis/<unit><n>.gui probed from 1 and
/// raised by the download menus; a missing page is the side's DL page; a
/// download entry renames gadget BUTTON + 4 of the page MENU - 1; a gadget
/// is kept when build_page_unit_gadget would take it and it names a unit,
/// each unit once.
///
/// @param mounts the mounted archives
/// @return the JSON text
[[nodiscard]] std::string unit_catalog(const Mounts& mounts);

/// Decodes a unit's build picture, unitpics/<unit>.pcx, with the engine's
/// PCX loader and the picture's own colour map.
///
/// @param mounts the mounted archives
/// @param unit the unit's name
/// @return the picture, opaque; not_found when there is none
[[nodiscard]] base::bytes::Decoded<Rgba> unit_picture(const Mounts& mounts, std::string_view unit);

/// Draws the first frame of one of anims/cursors.gaf's sequences through the
/// game's palette, with the frame's origin as the anchor (the pointer's hot
/// spot).
///
/// @param mounts the mounted archives
/// @param sequence the sequence's name, such as cursormove
/// @return the picture; not_found when the archive or sequence is absent
[[nodiscard]] base::bytes::Decoded<Rgba>
cursor_picture(const Mounts& mounts, std::string_view sequence);

/// Draws 3DO models from above, as the game's view sees them (a model point
/// x, y, z lies at column x and row z - y / 2), with their GAF textures
/// under the game's palette. Pieces stand where the model file puts them:
/// no unit script runs, so the pieces a script hides at once (muzzle flashes:
/// a name holding flare, flash, flsh or fire; a builder's spray) are left
/// out and nothing is animated. Faces are lit flatly from the upper left.
class ModelPainter {
  public:

    /// Draws a model in `headings` evenly spaced headings, turned clockwise
    /// from the heading the model file faces, stacked top to bottom in one
    /// image, each `samples` image pixels to a map pixel. The textures are
    /// read once, on the first call after a mount.
    ///
    /// @param mounts the mounted archives
    /// @param object the model's name, objects3d/<object>.3do
    /// @param team the frame of the ten-frame team textures, 0 to 9
    /// @param headings frames: a divisor of heading_limit
    /// @param samples image pixels a map pixel, 1 to sample_limit
    /// @return the frames, anchored at the model's origin in the first
    ///         frame; not_found for a missing model, malformed for one the
    ///         engine's loader refuses
    [[nodiscard]] base::bytes::Decoded<Rgba> paint(
        const Mounts& mounts,
        std::string_view object,
        uint8_t team,
        uint32_t headings,
        uint32_t samples
    );

    /// Forgets the textures, for the next mount.
    void forget() noexcept;

  private:

    struct Texture {
        uint16_t width{};
        uint16_t height{};
        std::vector<uint8_t> pixels; ///< width x height palette indices
        uint8_t transparency{};
    };

    struct Sequence {
        std::vector<Texture> frames;
        bool team{}; ///< ten frames in logos.gaf, one for each team colour
    };

    /// Reads the palette and every texture sequence of textures/*.gaf, the
    /// first archive holding a name winning, with logos.gaf last.
    ///
    /// @param mounts the mounted archives
    void load(const Mounts& mounts);

    bool loaded_{};
    std::array<uint8_t, 1024> palette_{};
    std::unordered_map<std::string, Sequence> sequences_; ///< by lower-case name
};

} // namespace oa::coop::web
