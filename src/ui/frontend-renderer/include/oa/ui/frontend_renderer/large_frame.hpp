// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// A larger frame: a menu drawn again several times the size of the 640 by
// 480 the menus are drawn at, from larger pictures of the game's art.
//
// While a menu is drawn, its drawing can be noted in a list: the
// background, each fill, each sprite and each line of lettering, with
// where it went. The list is drawn twice more. Once at the menu's own
// size, into a check frame, which shows what the list alone accounts for.
// And once several times larger, into the larger frame: a background or a
// sprite from its larger picture where the game's files hold one, and
// otherwise made larger here; a fill as the same rectangle; lettering made
// larger here.
//
// The frame the game shows is then compared with the check frame in
// tiles. A tile that is the same in both is shown from the larger frame.
// A tile that differs holds something the list does not (drawing that is
// not noted, or something stamped over the menu afterwards) and is shown
// as drawn. So the larger frame never shows a menu other than the one
// drawn.
//
// A larger picture is a PNG file among the game's files, named by a key
// reckoned from the pixels of the art it is of (art_file). It is made from
// the game's own art with any tool that enlarges a picture; none is part
// of Open Annihilation.

#pragma once

#include "oa/ui/frontend_renderer.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace oa::ui::frontend_renderer {

/// The side of a compared tile, in the menu's pixels.
inline constexpr uint32_t large_frame_tile = 8;
/// The most a larger frame is of the menu, each way.
inline constexpr uint32_t large_frame_most_scale = 4;
/// The folder of the game's files the larger pictures are in.
inline constexpr std::string_view large_art_folder = "bitmaps/large/";

/// What one noted piece of drawing is.
enum class DrawKind : uint8_t {
    picture, ///< every pixel of a rectangle, such as the background
    fill,    ///< a rectangle of one colour
    sprite,  ///< a picture some of whose pixels are left as they were
    text,    ///< lettering: a sprite that has no larger picture
    glow,    ///< pixels lit where they stand, such as the focus marker's outline
};

/// One noted piece of drawing.
struct DrawOp {
    DrawKind kind = DrawKind::fill;
    int32_t x = 0;                   ///< left edge in the menu, in its pixels
    int32_t y = 0;                   ///< top edge in the menu, in its pixels
    uint32_t width = 0;              ///< in the menu's pixels
    uint32_t height = 0;             ///< in the menu's pixels
    std::array<uint8_t, 3> colour{}; ///< a fill's colour
    /// A picture's width * height pixels of red, green, blue; a sprite's or
    /// lettering's of red, green, blue and 255 where drawn, 0 where not. A
    /// glow's of the lit red, green and blue and how strongly it is lit, 0
    /// where it is not.
    std::vector<uint8_t> pixels;
};

/// A menu's noted drawing, in the order it was drawn.
struct DrawList {
    uint32_t width = 0;  ///< the menu's width, in pixels
    uint32_t height = 0; ///< the menu's height, in pixels
    std::vector<DrawOp> ops;
};

/// Notes this thread's menu drawing in a list while it lives.
///
/// One is made around a call that draws a menu (render_screen_into); the
/// drawing functions then add to its list. Making a second inside the life
/// of a first notes into the second until it ends.
class DrawNotes {
  public:

    /// @param[out] list receives the drawing; what it held is dropped
    explicit DrawNotes(DrawList& list) noexcept;
    /// Ends the noting; drawing is noted where it was before, if anywhere.
    ~DrawNotes();
    DrawNotes(const DrawNotes&) = delete;
    DrawNotes& operator=(const DrawNotes&) = delete;

  private:

    DrawList* before_;
};

/// Tells whether this thread's drawing is being noted.
[[nodiscard]] bool drawing_noted() noexcept;

/// Notes the menu's size. Nothing happens when drawing is not noted.
void note_size(uint32_t width, uint32_t height);

/// Notes a rectangle whose every pixel was set from a picture.
///
/// @param x left edge in the menu
/// @param y top edge in the menu
/// @param width the picture's width
/// @param height the picture's height
/// @param rgb width * height pixels of red, green, blue; fewer notes nothing
void note_picture(
    int32_t x, int32_t y, uint32_t width, uint32_t height, std::span<const uint8_t> rgb
);

/// Notes a filled rectangle. An empty one notes nothing.
void note_fill(
    int32_t x, int32_t y, uint32_t width, uint32_t height, std::array<uint8_t, 3> colour
);

/// Notes a sprite or lettering drawn through a palette.
///
/// @param kind DrawKind::sprite or DrawKind::text
/// @param x left edge in the menu, which may be outside it
/// @param y top edge in the menu, which may be outside it
/// @param width the sprite's width
/// @param height the sprite's height
/// @param indices width * height palette indices
/// @param coverage width * height bytes, nonzero where the pixel is drawn
/// @param palette 256 entries of four bytes: red, green, blue and one unused
/// @param through a table of 256 indices each index is looked up in first, or null
void note_indexed(
    DrawKind kind,
    int32_t x,
    int32_t y,
    uint32_t width,
    uint32_t height,
    std::span<const uint8_t> indices,
    std::span<const uint8_t> coverage,
    const PaletteBytes& palette,
    const uint8_t* through
);

/// Notes pixels lit where they stand. At the menu's own size they are the
/// colours given; larger, what is under them is lit by as much.
///
/// @param x left edge in the menu
/// @param y top edge in the menu
/// @param width the lit rectangle's width
/// @param height the lit rectangle's height
/// @param rgba width * height pixels: the lit red, green and blue, and how
///     strongly the pixel is lit, 0 where it is not and 255 for white
void note_glow(
    int32_t x, int32_t y, uint32_t width, uint32_t height, std::span<const uint8_t> rgba
);

/// Holds back the notes of fills while it lives, for drawing that fills as
/// part of something that is noted whole or not at all.
class DrawNotesHeld {
  public:

    /// Starts holding back the notes of fills.
    DrawNotesHeld() noexcept;
    /// Ends this holding back; fills are noted again once none is left.
    ~DrawNotesHeld();
    DrawNotesHeld(const DrawNotesHeld&) = delete;
    DrawNotesHeld& operator=(const DrawNotesHeld&) = delete;
};

/// Reckons the key of a picture's or a sprite's art: the same for the same
/// kind, size and pixels, whatever the place.
///
/// @param op a picture or a sprite
/// @return the key
[[nodiscard]] uint64_t art_key(const DrawOp& op) noexcept;

/// Reckons a number for a picture's or a sprite's art as art_key does, much
/// faster and with another result: only for finding what is kept in memory.
///
/// @param op a picture or a sprite
/// @return the number
[[nodiscard]] uint64_t quick_art_key(const DrawOp& op) noexcept;

/// Names the file a key's larger picture is in: large_art_folder, the key
/// as sixteen hexadecimal digits in lower case, and ".png".
[[nodiscard]] std::string art_file(uint64_t key);

/// Reckons a number that is the same for two lists that draw the same.
[[nodiscard]] uint64_t draw_list_mark(const DrawList& list) noexcept;

/// A rectangle of a drawing, in the menu's pixels, inside it.
struct DrawPart {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

/// A larger picture, read.
struct LargeArt {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t channels = 0;       ///< 3: red, green, blue; 4: and how much of the pixel is drawn
    std::vector<uint8_t> pixels; ///< width * height * channels bytes
};

/// Reads a larger picture: a PNG file of 8-bit samples, not interlaced, of
/// red, green and blue, of those with alpha, or of a palette.
///
/// @param file the file's bytes
/// @return the picture, or nullopt for any other file
[[nodiscard]] std::optional<LargeArt> read_large_art(std::span<const uint8_t> file);

/// How a brushed-steel plate looks.
enum class SteelLook : uint8_t {
    raised,   ///< a button at rest
    pressed,  ///< a button held down: lit, with its bevel turned over
    disabled, ///< a button that does nothing: darker
};

/// Draws the plain brushed-steel plate of the remastered menu buttons.
///
/// @param width its width, in the larger frame's pixels
/// @param height its height, in the larger frame's pixels
/// @param look how it looks
/// @return the plate, opaque, of four channels; empty when it is under 12 pixels a side
[[nodiscard]] LargeArt steel_plate(uint32_t width, uint32_t height, SteelLook look);

/// Draws pixels larger, with the steps of their edges smoothed.
///
/// @param rgba width * height pixels, 255 where drawn and 0 where not
/// @param width their width
/// @param height their height
/// @param scale how many times larger, 2 or more
/// @return the picture, of four channels
[[nodiscard]] LargeArt
enlarged_pixels(std::span<const uint8_t> rgba, uint32_t width, uint32_t height, uint32_t scale);

/// Tells whether a pixel is of the menu lettering's olive yellow.
[[nodiscard]] bool lettering_yellow(uint8_t red, uint8_t green, uint8_t blue) noexcept;

/// Draws menu lettering larger, its olive yellow turned to bright gold.
///
/// Each yellow keeps its share of the lettering's own brightness: the
/// darker yellows that fill the gaps inside small letters stay dark, so
/// that an 'e' is not closed up. Pixels of other colours keep theirs.
///
/// @param rgba width * height pixels, 255 where drawn and 0 where not
/// @param width the lettering's width
/// @param height the lettering's height
/// @param scale how many times larger, 2 or more
/// @return the lettering, of four channels
[[nodiscard]] LargeArt
golden_lettering(std::span<const uint8_t> rgba, uint32_t width, uint32_t height, uint32_t scale);

/// Draws a plain grey button of the game's menus larger, as a brushed-steel
/// plate with its lettering or its symbol on it.
///
/// @param op a sprite
/// @param scale how many times larger, 2 or more
/// @return the button, or nullopt for a sprite that is no such button
[[nodiscard]] std::optional<LargeArt> steel_button(const DrawOp& op, uint32_t scale);

/// Finds an op's larger picture; returns null when there is none. The
/// picture must stay alive until replay_large returns.
using LargeArtSource = std::function<const LargeArt*(const DrawOp& op)>;

/// Finds the parts in which two drawings can differ: the places of the ops
/// that are not the same in both. Ops the two lists begin with alike, and
/// ops they end with alike, are paired; those between them are changed.
///
/// A picture that stays in its place with other pixels changes only where
/// its pixels differ, when `art` says that its larger picture is the same.
///
/// @param before the drawing a frame was made from
/// @param after the drawing it is to show
/// @param art finds larger pictures, two of which are the same when their
///     addresses are; empty makes a changed picture's whole place a part
/// @return no part for the same drawing; the whole of after where the sizes
///     differ; parts never overlap
[[nodiscard]] std::vector<DrawPart>
changed_parts(const DrawList& before, const DrawList& after, const LargeArtSource& art = {});

/// Draws a list at the menu's own size.
///
/// @param list the noted drawing
/// @param[out] frame made list.width by list.height, black where nothing is drawn
void replay_small(const DrawList& list, Surface& frame);

/// Draws a part of a list again over a frame replay_small made.
///
/// @param list the noted drawing, of the frame's size
/// @param part the part drawn
/// @param[in,out] frame the frame; nothing outside the part changes
void replay_small(const DrawList& list, const DrawPart& part, Surface& frame);

/// Draws a list larger.
///
/// A picture or a sprite whose larger picture is found, of exactly the
/// scale and, for a sprite, with alpha, is drawn from it. Any other is made
/// larger here: a picture by repeating its pixels, a sprite or lettering by
/// repeating them and rounding the steps of slanted edges.
///
/// @param list the noted drawing
/// @param scale larger pixels to one of the menu's, each way: 2 to large_frame_most_scale
/// @param art finds larger pictures; may be empty
/// @param[out] frame made list.width * scale by list.height * scale
void replay_large(const DrawList& list, uint32_t scale, const LargeArtSource& art, Surface& frame);

/// Draws a part of a list again over a frame replay_large made at a scale.
///
/// @param list the noted drawing
/// @param part the part drawn, in the menu's own pixels
/// @param scale the scale the frame was made at
/// @param art finds larger pictures, asked only for ops that reach the part
/// @param[in,out] frame the frame; nothing outside the part changes
void replay_large(
    const DrawList& list,
    const DrawPart& part,
    uint32_t scale,
    const LargeArtSource& art,
    Surface& frame
);

/// A row of neighbouring tiles that are the same in two frames.
struct SameRun {
    uint32_t x = 0;     ///< left edge, in the menu's pixels
    uint32_t y = 0;     ///< top edge, in the menu's pixels
    uint32_t width = 0; ///< width in those pixels; the height is large_frame_tile
};

/// One pixel of the spark colour inside a tile that is otherwise the same.
struct SparkPixel {
    uint32_t x = 0;
    uint32_t y = 0;
};

/// Which parts of a shown frame the larger frame stands in for.
struct SameTiles {
    std::vector<SameRun> runs;      ///< top row first, each row left to right
    std::vector<SparkPixel> sparks; ///< the sparks inside those runs
};

/// Finds the tiles of a shown frame that are the same as the check frame's.
///
/// A pixel of the spark colour counts as the same, and is listed when the
/// check frame's pixel there is another colour. Frames of different sizes
/// are the same nowhere. Rows and columns past the last whole tile are in
/// no run.
///
/// @param check the list drawn at the menu's own size
/// @param shown the frame the game shows
/// @param spark the colour the main menu's sparks are stamped in; nullopt on a menu without
/// @param[out] same receives the runs and sparks; what it held is dropped
void same_tiles(
    const Surface& check,
    const Surface& shown,
    std::optional<std::array<uint8_t, 3>> spark,
    SameTiles& same
);

/// Returns the colour the main menu's sparks are stamped in on a background:
/// its palette's entry menu_spark_pixel, or white without a palette.
[[nodiscard]] std::array<uint8_t, 3> menu_spark_colour(const Image& background) noexcept;

} // namespace oa::ui::frontend_renderer
