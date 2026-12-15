// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The main menu's art as the game's own files give it, read from mounted
// archives for the browser's menu: the FrontendX background, MAINMENU.GUI's
// buttons with the frames the game draws them with, the caption font's
// glyphs and the two button sounds. Whatever is absent or cannot be decoded
// is left out and named, so the page can draw its own art in its place.

#include "mounts.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oa::coop::web {

inline constexpr std::string_view menu_background_path = "bitmaps/frontendx.pcx";
inline constexpr std::string_view menu_layout_path = "guis/mainmenu.gui";
inline constexpr std::string_view menu_sprites_path = "anims/mainmenu.gaf";
inline constexpr std::string_view shared_sprites_path = "anims/commongui.gaf";
inline constexpr std::string_view caption_font_path = "anims/hattfont12.gaf";
inline constexpr std::string_view sound_table_path = "gamedata/allsound.tdf";
/// The menu's screen, which FrontendX must fill.
inline constexpr uint32_t menu_width = 640;
inline constexpr uint32_t menu_height = 480;
/// Most bytes of any one menu file that are read.
inline constexpr uint32_t menu_file_byte_limit = 8 * 1024 * 1024;

/// Pixels with their place on the 640x480 screen; four bytes a pixel, red,
/// green, blue and alpha, the alpha 0 where the picture covers nothing.
struct MenuPicture {
    int32_t left{};
    int32_t top{};
    uint32_t width{};
    uint32_t height{};
    std::vector<uint8_t> rgba;
};

/// A MAINMENU.GUI button and the frames the game draws it with.
struct MenuButton {
    std::string name;    ///< the record's name, such as SINGLE
    std::string caption; ///< the record's text
    int32_t x{};
    int32_t y{};
    int32_t width{};  ///< the record's, or its frame's once fitted to it
    int32_t height{}; ///< the record's, or its frame's once fitted to it
    int32_t quick_key{};
    std::optional<MenuPicture> resting; ///< the frame shown while it is up
    std::optional<MenuPicture> pressed; ///< the frame shown while it is held
};

/// One glyph of the caption font; its pixels lie origin_x left of the pen
/// and origin_y above the caption's top row.
struct MenuGlyph {
    int32_t origin_x{};
    int32_t origin_y{};
    MenuPicture picture; ///< left and top are 0
};

struct MenuArt {
    std::optional<MenuPicture> background; ///< FrontendX, 640x480, opaque
    std::vector<MenuButton> buttons;       ///< MAINMENU.GUI's buttons, in file order
    std::array<std::optional<MenuGlyph>, 256> glyphs;
    int32_t line_height{};   ///< the caption font's: glyph 'I''s height and two
    std::string click_sound; ///< BigButton's file, when the archives hold it
    std::string back_sound;  ///< smlButton's file, when the archives hold it
    /// One line for each file absent or undecodable: its path, a tab and why.
    std::vector<std::string> problems;
};

/// Reads the main menu's art from the mounts.
///
/// MAINMENU.GUI is taken from the first mount that also holds FrontendX,
/// else from the first that holds it, as the game takes it with no overlay
/// over the menu. A button takes the sequence of its own name in
/// MAINMENU.GAF, then in COMMONGUI.GAF, else COMMONGUI.GAF's BUTTONS0 group
/// closest to its size, and is fitted to its frame, as the game binds it.
/// Every frame and glyph is coloured through FrontendX's palette; with no
/// FrontendX nothing is coloured and only the layout and sounds are given.
///
/// @param mounts the mounted archives
/// @return the art found; never fails
[[nodiscard]] MenuArt load_menu_art(const Mounts& mounts);

/// Writes the art as the page reads it: one line a part, fields separated
/// by tabs, each picture's pixels appended to `pixels` at the offset its
/// line names.
///
/// @param art the art
/// @param[out] pixels receives every picture's RGBA bytes
/// @return the lines
[[nodiscard]] std::string describe_menu_art(const MenuArt& art, std::vector<uint8_t>& pixels);

} // namespace oa::coop::web
