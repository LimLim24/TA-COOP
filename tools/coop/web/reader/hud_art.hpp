// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The in-game interface's art for one side, as the game's own files give
// it, read from mounted archives for the browser battle: the side's
// SIDEDATA section (its HUD rectangles, colours and fonts), the bars and
// the side column from its interface GAF (PANELTOP, PANELBOT, PANELSIDE),
// the order page, a build page and the idle page with each button's frames,
// the page art (ARMPAN and the like), the side's FNT fonts and the two
// palettes the HUD is coloured with. Whatever is absent or cannot be
// decoded is left out and named, so the page keeps its own panel in its
// place.

#include "mounts.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oa::coop::web {

inline constexpr std::string_view hud_side_table_path = "gamedata/sidedata.tdf";
inline constexpr std::string_view hud_game_palette_path = "palettes/palette.pal";
inline constexpr std::string_view hud_gui_palette_path = "palettes/guipal.pal";
inline constexpr std::string_view hud_shared_sprites_path = "anims/commongui.gaf";
/// Most bytes of any one HUD file that are read.
inline constexpr uint32_t hud_file_byte_limit = 8 * 1024 * 1024;
/// Most gadgets read from one page, as a 3.1c panel holds.
inline constexpr uint32_t hud_gadget_limit = 200;
/// Bytes of a palette file: 256 entries of red, green, blue and a fourth byte.
inline constexpr uint32_t hud_palette_bytes = 1024;

/// Pixels in RGBA, four bytes a pixel; alpha 0 where the art covers nothing.
struct HudPicture {
    uint32_t width{};
    uint32_t height{};
    std::vector<uint8_t> rgba;
};

/// A SIDEDATA rectangle as the file writes it: x1, y1, x2, y2.
struct HudRect {
    std::string name; ///< its section, lower-case, such as metalbar
    int32_t x1{};
    int32_t y1{};
    int32_t x2{};
    int32_t y2{};
};

/// One gadget of a page, placed on the 640x480 screen as the game's GUI
/// loader places it: every record but the root adds the root's origin.
struct HudGadget {
    std::string name;
    int32_t type{}; ///< 0 panel, 1 button, 5 label, 7 font, ...
    int32_t x{};
    int32_t y{};
    int32_t width{};
    int32_t height{};
    int32_t attributes{};
    int32_t common_attributes{};
    int32_t quick_key{};
    int32_t active{};
    std::string text;            ///< text= of the record
    std::vector<HudPicture> art; ///< a button's frames, in sequence order
};

/// A page of the side column.
struct HudPage {
    std::string role;  ///< orders, build or idle
    std::string file;  ///< its GUI file
    std::string panel; ///< the root's panel art, such as ARMPAN
    std::optional<HudPicture> panel_art;
    std::vector<HudGadget> gadgets; ///< in file order, the root first
};

/// One glyph of an FNT font; its pixels lie origin_x left of the pen and
/// origin_y plus the font's lift above the pen row.
struct HudGlyph {
    int32_t origin_x{};
    int32_t origin_y{};
    HudPicture picture; ///< white where the glyph is set
};

struct HudFont {
    std::string role; ///< side (SIDEDATA font) or page (the page's FONT record)
    std::string file;
    int32_t line_height{}; ///< as the engine's FNT reader measures it
    int32_t lift{};        ///< rows a glyph starts above its pen row
    std::array<std::optional<HudGlyph>, 256> glyphs;
};

struct HudArt {
    std::string side;      ///< SIDEDATA name, such as ARM
    std::string prefix;    ///< its nameprefix
    std::string commander; ///< its commander
    std::string panel_gaf; ///< its intgaf
    int32_t energy_color{};
    int32_t metal_color{};
    std::vector<HudRect> rects;
    std::optional<std::array<uint8_t, hud_palette_bytes>> game_palette;
    std::optional<std::array<uint8_t, hud_palette_bytes>> gui_palette;
    std::optional<HudPicture> panel_top;
    std::optional<HudPicture> panel_bottom;
    std::optional<HudPicture> panel_side;
    std::vector<HudPage> pages;
    std::vector<HudFont> fonts;
    /// One line for each file absent or undecodable: its path, a tab and why.
    std::vector<std::string> problems;
};

/// Reads one side's in-game interface art from the mounts.
///
/// The side is the SIDEDATA section whose name is `side`, ignoring case;
/// with none, the first section. Its intgaf names anims/<intgaf>.GAF, its
/// font fonts/<font>.FNT; the pages are <prefix>GEN.GUI (orders),
/// <commander>1.GUI (build) and <prefix>MAIN2.GUI (idle), as the order
/// panel names them. A button takes the sequence of its own name in the
/// page's GAF (anims/<page>.GAF), then COMMONGUI.GAF, then the side's GAF,
/// as the match HUD binds it; the page art likewise. Every GAF frame is
/// coloured through PALETTE.PAL, as the in-game art is authored against it.
///
/// @param mounts the mounted archives
/// @param side the side's name
/// @return the art found; never fails
[[nodiscard]] HudArt load_hud_art(const Mounts& mounts, std::string_view side);

/// Writes the art as the page reads it: one line a part, fields separated
/// by tabs, each picture's pixels appended to `pixels` at the offset its
/// line names.
///
/// @param art the art
/// @param[out] pixels receives every picture's bytes
/// @return the lines
[[nodiscard]] std::string describe_hud_art(const HudArt& art, std::vector<uint8_t>& pixels);

} // namespace oa::coop::web
