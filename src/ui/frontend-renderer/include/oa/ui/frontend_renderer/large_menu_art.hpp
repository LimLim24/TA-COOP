// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// A menu's larger art: a picture of a menu several times the size of the
// 640 by 480 the menus are drawn at, shown in its place wherever the menu
// as drawn is the menu the larger picture was made from.
//
// The art is two PNG files among the game's files, the menu as the game
// draws it (the small picture) and the same picture made larger by a whole
// number (the large one). Each frame, the drawn menu is compared with the
// small picture in tiles; a tile that is the same is shown from the large
// picture, and a tile that differs (a pressed button, the pointer, a
// dialog's shadow) is shown as drawn. The main menu's sparks are counted as
// the same and listed, to be drawn over the large picture.
#pragma once

#include "oa/ui/frontend_renderer.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace oa::ui::frontend_renderer {

/// Side of a compared tile, in the small picture's pixels.
inline constexpr uint32_t large_menu_tile = 8;
/// The largest whole number a large picture may be of its small one.
inline constexpr uint32_t large_menu_most_scale = 8;
/// Where the game's files hold the main menu's two pictures.
inline constexpr std::string_view main_menu_small_art = "bitmaps/large/frontendx.png";
inline constexpr std::string_view main_menu_large_art = "bitmaps/large/frontendx-large.png";

/// A menu's small picture and its larger one.
struct LargeMenuArt {
    uint32_t width = 0;             ///< the small picture's width, in pixels
    uint32_t height = 0;            ///< the small picture's height, in pixels
    uint32_t scale = 0;             ///< large pixels to one small pixel, each way
    std::vector<uint8_t> small_rgb; ///< width * height pixels of red, green, blue
    std::vector<uint8_t> large_rgb; ///< (width * scale) * (height * scale) such pixels
};

/// A row of neighbouring tiles that are the same as the small picture.
struct LargeMenuRun {
    uint32_t x = 0;     ///< left edge, in the small picture's pixels
    uint32_t y = 0;     ///< top edge, in the small picture's pixels
    uint32_t width = 0; ///< width in those pixels; the height is large_menu_tile
};

/// One spark inside a tile that is otherwise the same.
struct LargeMenuSpark {
    uint32_t x = 0; ///< its pixel's column in the small picture
    uint32_t y = 0; ///< its pixel's row in the small picture
};

/// Which parts of a drawn menu the large picture stands in for.
struct LargeMenuMatch {
    std::vector<LargeMenuRun> runs;     ///< top row first, each row left to right
    std::vector<LargeMenuSpark> sparks; ///< the sparks inside those runs
};

/// Reads a menu's two pictures.
///
/// Both must be PNG files of 8-bit red, green and blue, not interlaced, the
/// large one a whole number of times the small one each way, from 2 to
/// large_menu_most_scale, and the small one a whole number of tiles.
///
/// @param small_png the small picture's file
/// @param large_png the large picture's file
/// @return the art, or nullopt when either file is refused
std::optional<LargeMenuArt>
read_large_menu_art(std::span<const uint8_t> small_png, std::span<const uint8_t> large_png);

/// Finds the tiles of a drawn menu that are the same as the art's small picture.
///
/// A pixel of the spark colour counts as the same, and is listed when the
/// small picture's pixel there is another colour. A frame of another size
/// than the small picture matches nowhere.
///
/// @param art the menu's art
/// @param frame the menu as drawn
/// @param spark the colour the main menu's sparks are stamped in; nullopt on a menu without sparks
/// @param[out] match receives the runs and sparks; what it held is dropped
void match_large_menu(
    const LargeMenuArt& art,
    const Surface& frame,
    std::optional<std::array<uint8_t, 3>> spark,
    LargeMenuMatch& match
);

/// Returns the colour the main menu's sparks are stamped in.
///
/// @param background FrontendX image whose palette colours the sparks
/// @return red, green and blue
std::array<uint8_t, 3> menu_spark_colour(const Image& background) noexcept;

} // namespace oa::ui::frontend_renderer
