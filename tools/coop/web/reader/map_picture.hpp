// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// One map's description and stored minimap, read from mounted archives
// without reading the map file whole.

#include "mounts.hpp"

#include "oa/base/bytes.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace oa::coop::web {

/// Most bytes of a map's description file that are read.
inline constexpr uint32_t description_byte_limit = 1024 * 1024;
/// The game's palette: 256 colours of four bytes, red, green, blue and one
/// unused.
inline constexpr std::string_view palette_path = "palettes/palette.pal";
inline constexpr uint32_t palette_bytes = 256 * 4;
inline constexpr std::string_view maps_folder = "maps";
inline constexpr std::string_view description_pattern = "*.ota";

/// A map as the room shows it before a mission starts.
struct MapPicture {
    std::string mission_name;     ///< the description's missionname
    std::string planet;           ///< the description's planet
    std::string map_size;         ///< the description's size text
    int32_t squares_wide{};       ///< the map file's width, in 16-pixel squares
    int32_t squares_high{};       ///< the map file's height, in 16-pixel squares
    uint32_t width{};             ///< the stored minimap's width
    uint32_t height{};            ///< the stored minimap's height
    std::vector<uint8_t> indices; ///< width x height palette indices, as stored
    std::vector<uint8_t> rgba;    ///< the same pixels through the game's palette, opaque
};

/// Reads a map's description, the minimap its map file stores and the
/// game's palette, each from the first mount that holds it. Of the map file
/// only its header and its minimap are read.
///
/// @param mounts the mounted archives
/// @param map the map's name: its description file's name without ".ota"
/// @return the picture; not_found when the description, the map file, its
///         minimap or the palette is absent, limit_exceeded for a
///         description over description_byte_limit, malformed for a
///         description the engine's parser refuses, or an archive's error
[[nodiscard]] base::bytes::Decoded<MapPicture>
load_map_picture(const Mounts& mounts, std::string_view map);

} // namespace oa::coop::web
