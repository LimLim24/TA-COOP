// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// A larger frame: drawing noted in a list, the list drawn at the menu's own
// size and larger, larger pictures read from PNG files, keys, and the tiles
// of two frames compared, all with made-up pictures.

#include "oa/ui/frontend_renderer/large_frame.hpp"
#include "oa/ui/frontend_renderer/large_widgets.hpp"

#include "oa/formats/png.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <source_location>
#include <string_view>
#include <vector>

namespace renderer = oa::ui::frontend_renderer;
namespace png = oa::formats::png;

namespace {

int failures = 0;

void expect(
    bool value,
    std::string_view what,
    const std::source_location where = std::source_location::current()
) {
    if (value)
        return;
    ++failures;
    std::cerr << where.file_name() << ':' << where.line() << ": " << what << '\n';
}

using Colour = std::array<uint8_t, 3>;

/// Returns a picture of red, green and blue whose every pixel is told from its neighbours.
std::vector<uint8_t> made_picture(uint32_t width, uint32_t height) {
    std::vector<uint8_t> rgb(static_cast<std::size_t>(width) * height * 3U);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            uint8_t* pixel = rgb.data() + (static_cast<std::size_t>(y) * width + x) * 3U;
            pixel[0] = static_cast<uint8_t>(x * 7U);
            pixel[1] = static_cast<uint8_t>(y * 5U);
            pixel[2] = static_cast<uint8_t>(x + y);
        }
    }
    return rgb;
}

/// Returns the colour of a frame's pixel.
Colour at(const renderer::Surface& frame, uint32_t x, uint32_t y) {
    const uint8_t* pixel = frame.rgb.data() + (static_cast<std::size_t>(y) * frame.width + x) * 3U;
    return {pixel[0], pixel[1], pixel[2]};
}

/// Sets one pixel of a frame.
void put(renderer::Surface& frame, uint32_t x, uint32_t y, Colour colour) {
    uint8_t* pixel = frame.rgb.data() + (static_cast<std::size_t>(y) * frame.width + x) * 3U;
    pixel[0] = colour[0];
    pixel[1] = colour[1];
    pixel[2] = colour[2];
}

/// Returns a palette whose entry n is the colour (n, n + 1, n + 2).
oa::PaletteBytes made_palette() {
    oa::PaletteBytes palette{};
    for (std::size_t entry = 0; entry < 256; ++entry) {
        palette[entry * 4U] = static_cast<uint8_t>(entry);
        palette[entry * 4U + 1U] = static_cast<uint8_t>(entry + 1U);
        palette[entry * 4U + 2U] = static_cast<uint8_t>(entry + 2U);
    }
    return palette;
}

constexpr uint32_t menu_width = 32;
constexpr uint32_t menu_height = 16;
constexpr Colour spark{0, 252, 0};

/// Notes a made-up menu: a background, a fill, a sprite of two drawn pixels
/// and two not, and lettering of one pixel.
renderer::DrawList made_list() {
    renderer::DrawList list;
    const renderer::DrawNotes notes(list);
    renderer::note_size(menu_width, menu_height);
    const auto background = made_picture(menu_width, menu_height);
    renderer::note_picture(0, 0, menu_width, menu_height, background);
    renderer::note_fill(4, 2, 3, 2, {200, 100, 50});
    const std::array<uint8_t, 4> indices{10, 20, 30, 40};
    const std::array<uint8_t, 4> coverage{1, 0, 0, 1};
    renderer::note_indexed(
        renderer::DrawKind::sprite, 16, 8, 2, 2, indices, coverage, made_palette(), nullptr
    );
    const std::array<uint8_t, 1> letter{90};
    const std::array<uint8_t, 1> drawn{1};
    renderer::note_indexed(
        renderer::DrawKind::text, 30, 15, 1, 1, letter, drawn, made_palette(), nullptr
    );
    return list;
}

void notes_drawing() {
    expect(!renderer::drawing_noted(), "nothing is noted without notes");
    renderer::note_fill(0, 0, 1, 1, {1, 2, 3});
    renderer::DrawList list = made_list();
    expect(!renderer::drawing_noted(), "noting ends with the notes");
    expect(list.width == menu_width && list.height == menu_height, "the size is noted");
    expect(list.ops.size() == 4, "four pieces are noted");
    if (list.ops.size() != 4)
        return;
    expect(list.ops[0].kind == renderer::DrawKind::picture, "the background is a picture");
    expect(list.ops[1].kind == renderer::DrawKind::fill && list.ops[1].width == 3, "the fill");
    const auto& sprite = list.ops[2];
    expect(sprite.pixels.size() == 16, "a sprite has four bytes a pixel");
    expect(sprite.pixels[0] == 10 && sprite.pixels[1] == 11 && sprite.pixels[3] == 255, "drawn");
    expect(sprite.pixels[4] == 0 && sprite.pixels[7] == 0, "a pixel not drawn is clear");

    // A table the indices are looked up in first changes the colours noted.
    std::array<uint8_t, 256> through{};
    through[10] = 77;
    renderer::DrawList lit;
    {
        const renderer::DrawNotes notes(lit);
        const std::array<uint8_t, 1> index{10};
        const std::array<uint8_t, 1> drawn{1};
        renderer::note_indexed(
            renderer::DrawKind::sprite, 0, 0, 1, 1, index, drawn, made_palette(), through.data()
        );
        // Held fills are not noted; empty ones never are.
        {
            const renderer::DrawNotesHeld held;
            renderer::note_fill(0, 0, 4, 4, {1, 1, 1});
        }
        renderer::note_fill(0, 0, 0, 4, {1, 1, 1});
    }
    expect(lit.ops.size() == 1 && lit.ops[0].pixels[0] == 77, "the table's colour is noted");

    // Notes inside notes go to the inner list, then to the outer again.
    renderer::DrawList outer;
    renderer::DrawList inner;
    {
        const renderer::DrawNotes outer_notes(outer);
        {
            const renderer::DrawNotes inner_notes(inner);
            renderer::note_fill(0, 0, 1, 1, {1, 1, 1});
        }
        renderer::note_fill(0, 0, 2, 2, {1, 1, 1});
    }
    expect(inner.ops.size() == 1 && outer.ops.size() == 1, "each list has its own");
    expect(outer.ops.size() == 1 && outer.ops[0].width == 2, "the outer takes the later one");
}

void keys_tell_art_apart() {
    const renderer::DrawList list = made_list();
    renderer::DrawOp moved = list.ops[2];
    moved.x += 5;
    expect(
        renderer::art_key(moved) == renderer::art_key(list.ops[2]), "the place is not in the key"
    );
    renderer::DrawOp changed = list.ops[2];
    changed.pixels[0] ^= 1U;
    expect(renderer::art_key(changed) != renderer::art_key(list.ops[2]), "the pixels are");
    renderer::DrawOp reshaped = list.ops[2];
    reshaped.width = 4;
    reshaped.height = 1;
    expect(renderer::art_key(reshaped) != renderer::art_key(list.ops[2]), "the size is");
    expect(
        renderer::art_file(0x0123456789abcdefULL) == "bitmaps/large/0123456789abcdef.png",
        "a key's file name"
    );
    expect(renderer::art_file(5) == "bitmaps/large/0000000000000005.png", "short keys are padded");

    expect(renderer::draw_list_mark(list) == renderer::draw_list_mark(made_list()), "same lists");
    renderer::DrawList other = made_list();
    other.ops[1].x += 1;
    expect(renderer::draw_list_mark(other) != renderer::draw_list_mark(list), "a moved fill");
}

void draws_at_its_own_size() {
    const renderer::DrawList list = made_list();
    renderer::Surface frame;
    renderer::replay_small(list, frame);
    expect(
        frame.width == menu_width && frame.height == menu_height, "the frame is the menu's size"
    );
    const auto background = made_picture(menu_width, menu_height);
    expect(at(frame, 0, 0) == Colour{background[0], background[1], background[2]}, "background");
    expect(
        at(frame, 4, 2) == Colour{200, 100, 50} && at(frame, 6, 3) == Colour{200, 100, 50}, "fill"
    );
    expect(at(frame, 7, 3) != Colour{200, 100, 50}, "the fill ends at its edge");
    expect(at(frame, 16, 8) == Colour{10, 11, 12}, "the sprite's first pixel");
    expect(at(frame, 17, 9) == Colour{40, 41, 42}, "the sprite's last pixel");
    const std::size_t under = (static_cast<std::size_t>(8) * menu_width + 17) * 3U;
    expect(
        at(frame, 17, 8) == Colour{background[under], background[under + 1], background[under + 2]},
        "a pixel the sprite leaves shows the background"
    );
    expect(at(frame, 30, 15) == Colour{90, 91, 92}, "lettering");

    // Drawing that crosses the menu's edges is cut there.
    renderer::DrawList crossing;
    {
        const renderer::DrawNotes notes(crossing);
        renderer::note_size(8, 8);
        renderer::note_fill(-2, -2, 4, 4, {9, 9, 9});
        renderer::note_fill(6, 6, 40, 40, {8, 8, 8});
        const std::array<uint8_t, 4> indices{50, 50, 50, 50};
        const std::array<uint8_t, 4> coverage{1, 1, 1, 1};
        renderer::note_indexed(
            renderer::DrawKind::sprite, 7, -1, 2, 2, indices, coverage, made_palette(), nullptr
        );
    }
    renderer::replay_small(crossing, frame);
    expect(at(frame, 1, 1) == Colour{9, 9, 9} && at(frame, 2, 2) == Colour{0, 0, 0}, "top left");
    expect(at(frame, 7, 7) == Colour{8, 8, 8}, "bottom right");
    expect(at(frame, 7, 0) == Colour{50, 51, 52}, "the sprite's one pixel inside");
    renderer::Surface large;
    renderer::replay_large(crossing, 4, {}, large);
    expect(large.width == 32 && at(large, 7, 7) == Colour{9, 9, 9}, "larger, cut the same");
    expect(at(large, 8, 8) == Colour{0, 0, 0} && at(large, 31, 3) == Colour{50, 51, 52}, "larger");
}

void draws_larger() {
    const renderer::DrawList list = made_list();
    renderer::Surface frame;

    // Without larger pictures: every pixel repeated, a fill the same
    // rectangle larger.
    renderer::replay_large(list, 4, {}, frame);
    expect(frame.width == menu_width * 4 && frame.height == menu_height * 4, "four times the size");
    const auto background = made_picture(menu_width, menu_height);
    const std::size_t pixel = (static_cast<std::size_t>(5) * menu_width + 9) * 3U;
    const Colour repeated{background[pixel], background[pixel + 1], background[pixel + 2]};
    expect(at(frame, 36, 20) == repeated && at(frame, 39, 23) == repeated, "a pixel is repeated");
    expect(
        at(frame, 16, 8) == Colour{200, 100, 50} && at(frame, 27, 15) == Colour{200, 100, 50},
        "fill"
    );
    expect(at(frame, 28, 15) != Colour{200, 100, 50}, "the fill's larger edge");
    expect(at(frame, 64, 32) == Colour{10, 11, 12}, "the sprite's first pixel, larger");
    expect(at(frame, 71, 39) == Colour{40, 41, 42}, "the sprite's last pixel, larger");
    expect(at(frame, 120, 60) == Colour{90, 91, 92}, "lettering, larger");

    // With larger pictures: the background's of red, green and blue, the
    // sprite's with alpha, half drawn where its alpha is half.
    renderer::LargeArt large_background;
    large_background.width = menu_width * 4;
    large_background.height = menu_height * 4;
    large_background.channels = 3;
    large_background.pixels.assign(static_cast<std::size_t>(menu_width) * menu_height * 48U, 100);
    renderer::LargeArt large_sprite;
    large_sprite.width = 8;
    large_sprite.height = 8;
    large_sprite.channels = 4;
    large_sprite.pixels.assign(8U * 8U * 4U, 0);
    for (std::size_t corner : {std::size_t{0}, std::size_t{1}}) {
        large_sprite.pixels[corner * 4U] = 200;
        large_sprite.pixels[corner * 4U + 3U] = corner == 0 ? 255 : 128;
    }
    uint32_t asked = 0;
    const auto art = [&](const renderer::DrawOp& op) -> const renderer::LargeArt* {
        ++asked;
        return op.kind == renderer::DrawKind::picture ? &large_background : &large_sprite;
    };
    renderer::replay_large(list, 4, art, frame);
    expect(asked == 3, "a fill asks for no larger picture");
    expect(at(frame, 0, 0) == Colour{100, 100, 100}, "the larger background");
    expect(at(frame, 64, 32) == Colour{200, 0, 0}, "the larger sprite's drawn pixel");
    expect(at(frame, 65, 32) == Colour{150, 50, 50}, "its half-drawn pixel is mixed");
    expect(at(frame, 66, 32) == Colour{100, 100, 100}, "its clear pixel shows what is under");

    // A larger picture of another size, or a sprite's without alpha, is not used.
    large_sprite.width = 4;
    large_background.channels = 4;
    renderer::replay_large(list, 4, art, frame);
    expect(at(frame, 64, 32) == Colour{10, 11, 12}, "the sprite is made larger here instead");
    expect(at(frame, 36, 20) == repeated, "and the background");
}

void rounds_slanted_steps() {
    // A slanted edge: made larger, each step's inner corner is filled and
    // its outer corner cut, and the far corners stay clear.
    renderer::DrawList list;
    {
        const renderer::DrawNotes notes(list);
        renderer::note_size(4, 4);
        const std::array<uint8_t, 16> indices{5, 0, 0, 0, 5, 5, 0, 0, 5, 5, 5, 0, 5, 5, 5, 5};
        std::array<uint8_t, 16> coverage{};
        for (std::size_t at_pixel = 0; at_pixel < 16; ++at_pixel)
            coverage[at_pixel] = indices[at_pixel] != 0 ? 1 : 0;
        renderer::note_indexed(
            renderer::DrawKind::text, 0, 0, 4, 4, indices, coverage, made_palette(), nullptr
        );
    }
    renderer::Surface frame;
    renderer::replay_large(list, 2, {}, frame);
    const Colour ink{5, 6, 7};
    expect(at(frame, 0, 0) == ink && at(frame, 1, 1) == ink, "the drawn pixel stays drawn");
    expect(at(frame, 2, 2) == ink && at(frame, 3, 3) == ink, "the next one down the slant");
    expect(at(frame, 2, 0) == Colour{0, 0, 0} && at(frame, 3, 0) == Colour{0, 0, 0}, "far corner");
    expect(at(frame, 2, 1) == ink, "the step's inner corner is filled");
    expect(at(frame, 3, 2) == Colour{0, 0, 0}, "the step's outer corner is cut");
    expect(at(frame, 7, 0) == Colour{0, 0, 0}, "the clear side stays clear");
}

/// Returns a PNG file of rows.
std::vector<uint8_t> png_of(
    uint32_t width,
    uint32_t height,
    const std::vector<uint8_t>& rows,
    png::ColorType type,
    std::span<const png::Rgb> palette = {}
) {
    png::Image image;
    image.header.width = width;
    image.header.height = height;
    image.header.bit_depth = 8;
    image.header.color_type = type;
    image.palette = palette;
    image.rows = rows;
    std::vector<uint8_t> file;
    expect(png::write(image, &file), "the made picture is written");
    return file;
}

void reads_larger_pictures() {
    const auto rgb = made_picture(8, 4);
    const auto plain = renderer::read_large_art(png_of(8, 4, rgb, png::ColorType::rgb));
    expect(plain.has_value(), "red, green and blue is read");
    if (plain)
        expect(plain->width == 8 && plain->channels == 3 && plain->pixels == rgb, "its pixels");

    const std::vector<uint8_t> rgba{1, 2, 3, 4, 5, 6, 7, 8};
    const auto clear = renderer::read_large_art(png_of(2, 1, rgba, png::ColorType::rgb_alpha));
    expect(clear && clear->channels == 4 && clear->pixels == rgba, "with alpha is read");

    const std::array<png::Rgb, 2> palette{png::Rgb{10, 20, 30}, png::Rgb{40, 50, 60}};
    const auto indexed =
        renderer::read_large_art(png_of(2, 1, {1, 0}, png::ColorType::palette, palette));
    expect(indexed.has_value(), "a palette's picture is read");
    if (indexed)
        expect(
            indexed->channels == 3 &&
                indexed->pixels == std::vector<uint8_t>{40, 50, 60, 10, 20, 30},
            "as red, green and blue"
        );

    const std::vector<uint8_t> grey(8, 9);
    expect(!renderer::read_large_art(png_of(4, 2, grey, png::ColorType::grey)), "grey is refused");
    const std::vector<uint8_t> noise(64, 3);
    expect(!renderer::read_large_art(noise), "bytes that are no PNG are refused");
    expect(!renderer::read_large_art({}), "and no bytes");
}

void compares_tiles() {
    renderer::Surface check;
    check.width = menu_width;
    check.height = menu_height;
    check.rgb = made_picture(menu_width, menu_height);
    renderer::Surface shown = check;
    renderer::SameTiles same;
    same.runs.push_back({1, 2, 3});

    // The same frame: one run a row of tiles, no sparks.
    renderer::same_tiles(check, shown, spark, same);
    expect(same.runs.size() == 2, "each row of tiles is one run");
    if (same.runs.size() == 2) {
        expect(same.runs[0].x == 0 && same.runs[0].y == 0, "the first run starts the frame");
        expect(same.runs[0].width == menu_width, "a run takes the whole row");
        expect(same.runs[1].y == renderer::large_frame_tile, "the second run is the next row");
    }
    expect(same.sparks.empty(), "no sparks in the same frame");

    // A spark is the same, and listed; a pixel of another colour is not, and
    // breaks the run around its tile; a spark in that tile is not listed.
    put(shown, 3, 2, spark);
    put(shown, 18, 9, {9, 9, 9});
    put(shown, 17, 10, spark);
    renderer::same_tiles(check, shown, spark, same);
    expect(same.runs.size() == 3, "the changed tile splits its row");
    if (same.runs.size() == 3) {
        expect(same.runs[0].width == menu_width, "the row with the spark is whole");
        expect(same.runs[1].x == 0 && same.runs[1].width == 16, "the run before the tile");
        expect(same.runs[2].x == 24 && same.runs[2].width == 8, "the run after the tile");
    }
    expect(same.sparks.size() == 1, "one spark is listed");
    if (same.sparks.size() == 1)
        expect(same.sparks[0].x == 3 && same.sparks[0].y == 2, "the spark's place");

    // On a menu without sparks that colour is a change like any other.
    renderer::same_tiles(check, shown, std::nullopt, same);
    expect(same.runs.size() == 3 && same.sparks.empty(), "no spark colour, no sparks");
    if (same.runs.size() == 3)
        expect(same.runs[0].x == 8, "the first tile is then changed");

    // Frames of different sizes are the same nowhere.
    shown.width = menu_width - 8;
    renderer::same_tiles(check, shown, spark, same);
    expect(same.runs.empty() && same.sparks.empty(), "another size is the same nowhere");
}

/// Drawing the changed parts again gives the frames the whole drawing gives.
void draws_changed_parts() {
    constexpr uint32_t width = 64;
    constexpr uint32_t height = 48;
    const auto lettering = [](int32_t x, int32_t y, uint8_t tone) {
        renderer::DrawOp op;
        op.kind = renderer::DrawKind::text;
        op.x = x;
        op.y = y;
        op.width = 9;
        op.height = 5;
        for (uint32_t pixel = 0; pixel < op.width * op.height; ++pixel)
            op.pixels.insert(
                op.pixels.end(), {tone, 40, 90, static_cast<uint8_t>(pixel % 3 != 0 ? 255 : 0)}
            );
        return op;
    };
    renderer::DrawList before;
    before.width = width;
    before.height = height;
    renderer::DrawOp panel;
    panel.kind = renderer::DrawKind::picture;
    panel.width = width;
    panel.height = height;
    panel.pixels = made_picture(width, height);
    before.ops = {panel, lettering(4, 3, 200), lettering(40, 30, 100), lettering(-3, 44, 150)};
    // A glow over a changed part lights what is drawn again under it once.
    renderer::DrawOp glow;
    glow.kind = renderer::DrawKind::glow;
    glow.x = 2;
    glow.y = 2;
    glow.width = 20;
    glow.height = 20;
    for (uint32_t pixel = 0; pixel < glow.width * glow.height; ++pixel)
        glow.pixels.insert(glow.pixels.end(), {90, 80, 70, 100});
    before.ops.push_back(glow);
    expect(renderer::changed_parts(before, before).empty(), "the same drawing has no changed part");

    renderer::DrawList after = before;
    after.ops[1] = lettering(6, 4, 210);
    after.ops[3] = lettering(-3, 44, 151);
    const std::vector<renderer::DrawPart> parts = renderer::changed_parts(before, after);
    expect(parts.size() == 2, "each changed op has a part, its old and new places joined");
    if (parts.size() == 2) {
        expect(
            parts[0].x == 4 && parts[0].y == 3 && parts[0].width == 11 && parts[0].height == 6,
            "a moved op's part holds both places"
        );
        expect(
            parts[1].x == 0 && parts[1].width == 6 && parts[1].height == 4,
            "a part is cut off at the drawing's edges"
        );
    }

    uint32_t asked = 0;
    const renderer::LargeArtSource art = [&](const renderer::DrawOp&) {
        ++asked;
        return static_cast<const renderer::LargeArt*>(nullptr);
    };
    renderer::Surface small;
    renderer::Surface large;
    renderer::replay_small(before, small);
    renderer::replay_large(before, 3, {}, large);
    for (const renderer::DrawPart& part : parts) {
        renderer::replay_small(after, part, small);
        renderer::replay_large(after, part, 3, art, large);
    }
    renderer::Surface whole_small;
    renderer::Surface whole_large;
    renderer::replay_small(after, whole_small);
    renderer::replay_large(after, 3, {}, whole_large);
    expect(small.rgb == whole_small.rgb, "the parts drawn again give the whole drawing");
    expect(large.rgb == whole_large.rgb, "the parts drawn again larger give the whole drawing");
    expect(asked == 4, "larger pictures are asked for only where an op reaches a part");

    // Draws the changed parts over the frames made from one drawing, and
    // compares them with another drawing drawn whole.
    renderer::LargeArt plate;
    plate.width = width * 3;
    plate.height = height * 3;
    plate.channels = 3;
    plate.pixels = made_picture(plate.width, plate.height);
    const renderer::LargeArtSource plated = [&](const renderer::DrawOp& op) {
        return op.kind == renderer::DrawKind::picture ? &plate : nullptr;
    };
    const auto follows = [&](const renderer::DrawList& from,
                             const renderer::DrawList& to,
                             const renderer::LargeArtSource& larger) {
        renderer::Surface part_small;
        renderer::Surface part_large;
        renderer::replay_small(from, part_small);
        renderer::replay_large(from, 3, larger, part_large);
        uint32_t area = 0;
        for (const renderer::DrawPart& part : renderer::changed_parts(from, to, larger)) {
            renderer::replay_small(to, part, part_small);
            renderer::replay_large(to, part, 3, larger, part_large);
            area += part.width * part.height;
        }
        renderer::replay_small(to, whole_small);
        renderer::replay_large(to, 3, larger, whole_large);
        expect(part_small.rgb == whole_small.rgb, "the parts give the whole of another drawing");
        expect(part_large.rgb == whole_large.rgb, "and the whole of it larger");
        return area;
    };
    constexpr uint32_t whole_area = width * height;
    renderer::DrawList fewer = before;
    fewer.ops.erase(fewer.ops.begin() + 1);
    expect(follows(before, fewer, {}) == 9 * 5, "an op taken out changes its place alone");
    expect(follows(fewer, before, {}) == 9 * 5, "and so does an op put in");
    renderer::DrawList another = before;
    another.ops.insert(another.ops.begin() + 2, {lettering(20, 20, 12), lettering(50, 2, 90)});
    another.ops[1] = lettering(6, 4, 210);
    expect(
        follows(before, another, {}) < whole_area, "a panel with more on it is no whole drawing"
    );

    // The picture under it all, with a few of its pixels another colour.
    renderer::DrawList repainted = another;
    for (uint32_t y = 12; y < 15; ++y)
        for (uint32_t x = 30; x < 34; ++x)
            repainted.ops[0].pixels[(y * width + x) * 3U] ^= 0x55U;
    expect(
        follows(another, repainted, {}) == whole_area,
        "a changed picture changes its whole place without its larger picture"
    );
    expect(
        follows(another, repainted, plated) == 4 * 3,
        "and where it differs alone with the same larger picture"
    );
    expect(
        renderer::quick_art_key(another.ops[0]) != renderer::quick_art_key(repainted.ops[0]) &&
            renderer::quick_art_key(before.ops[0]) == renderer::quick_art_key(another.ops[0]),
        "the quick key follows the pixels"
    );
}

void spark_colour_is_the_palettes() {
    oa::Image background;
    expect(
        renderer::menu_spark_colour(background) == Colour{0xff, 0xff, 0xff},
        "white without a palette"
    );
    background.palette.emplace();
    const std::size_t entry = renderer::menu_spark_pixel * 4U;
    (*background.palette)[entry] = 1;
    (*background.palette)[entry + 1] = 2;
    (*background.palette)[entry + 2] = 3;
    expect(renderer::menu_spark_colour(background) == Colour{1, 2, 3}, "the palette's spark entry");
}

void lettering_keeps_its_gaps() {
    // An 'e' as the menu font draws it: bright strokes round darker yellow.
    constexpr uint32_t side = 8;
    std::vector<uint8_t> letter(side * side * 4U, 0);
    for (uint32_t y = 1; y < 7; ++y)
        for (uint32_t x = 1; x < 7; ++x) {
            const bool gap = x >= 3 && x <= 4 && y >= 3 && y <= 4;
            uint8_t* pixel = letter.data() + (y * side + x) * 4U;
            pixel[0] = pixel[1] = gap ? 83 : 195;
            pixel[2] = gap ? 51 : 155;
            pixel[3] = 255;
        }
    const renderer::LargeArt art = renderer::golden_lettering(letter, side, side, 2);
    expect(art.width == 16 && art.height == 16 && art.channels == 4, "twice the size");
    const auto at = [&](uint32_t x, uint32_t y) { return art.pixels.data() + (y * 16 + x) * 4U; };
    expect(at(3, 3)[0] > 220 && at(3, 3)[2] < at(3, 3)[0], "a stroke is bright gold");
    expect(at(7, 7)[0] < 90, "the gap inside the letter stays dark");
    expect(at(0, 0)[3] == 0, "nothing is drawn beside the letter");
}

void grey_buttons_become_steel() {
    renderer::DrawOp button;
    button.kind = renderer::DrawKind::sprite;
    button.width = 44;
    button.height = 20;
    for (uint32_t at = 0; at < button.width * button.height; ++at) {
        const auto grain = static_cast<uint8_t>(130 + at * 7 % 30);
        button.pixels.insert(button.pixels.end(), {grain, grain, grain, 255});
    }
    const auto made = renderer::steel_button(button, 2);
    expect(made && made->width == 88 && made->height == 40, "a grey button is made larger");
    if (made) {
        // The grain is gone: a row of the face is one colour.
        const uint8_t* row = made->pixels.data() + (20U * 88U) * 4U;
        expect(std::equal(row + 10 * 4, row + 11 * 4, row + 60 * 4), "the face is smooth");
    }
    // A colour swatch is no button.
    for (std::size_t at = 0; at < button.pixels.size(); at += 4)
        button.pixels[at] = 10;
    expect(!renderer::steel_button(button, 2), "a coloured sprite is left alone");
}

void glows_light_what_is_under_them() {
    renderer::DrawList list;
    {
        const renderer::DrawNotes notes(list);
        renderer::note_size(2, 1);
        renderer::note_fill(0, 0, 2, 1, {100, 100, 100});
        const std::vector<uint8_t> glow{180, 170, 160, 128, 0, 0, 0, 0};
        renderer::note_glow(0, 0, 2, 1, glow);
    }
    renderer::Surface frame;
    renderer::replay_small(list, frame);
    expect(
        frame.rgb == std::vector<uint8_t>({180, 170, 160, 100, 100, 100}),
        "the menu's size has the noted colours"
    );
    renderer::replay_large(list, 2, {}, frame);
    expect(frame.rgb[0] == 177 && frame.rgb[6] == 100, "larger, what is under it is lit");
}

/// Returns a shown slider of 100 columns with an arrow at each end.
oa::ui::gui_input::ScrollBar lying_slider() {
    oa::ui::gui_input::ScrollBar bar;
    bar.rect.x = 20;
    bar.rect.y = 10;
    bar.rect.width = 100;
    bar.rect.height = 16;
    bar.back_arrow.x = 10;
    bar.back_arrow.y = 10;
    bar.back_arrow.width = 9;
    bar.back_arrow.height = 16;
    bar.forward_arrow = bar.back_arrow;
    bar.forward_arrow.x = 121;
    bar.active = true;
    bar.knob = 40;
    return bar;
}

void sliders_are_drawn_larger() {
    renderer::Surface shown;
    shown.width = 140;
    shown.height = 40;
    shown.rgb.assign(static_cast<std::size_t>(shown.width) * shown.height * 3U, 7);
    auto bar = lying_slider();
    const auto slider = renderer::large_slider(shown, bar, 2);
    expect(slider.has_value(), "a slider on its side is drawn");
    if (!slider)
        return;
    expect(
        slider->op.x == 10 && slider->op.width == 120 && slider->op.height == 16, "with its arrows"
    );
    expect(
        slider->art.width == 240 && slider->art.height == 32 &&
            slider->art.pixels.size() == std::size_t{240} * 32 * 4,
        "twice as large"
    );
    const auto pixel = [&](uint32_t x, uint32_t y) {
        return slider->art.pixels.data() + (static_cast<std::size_t>(y) * 240U + x) * 4U;
    };
    expect(pixel(0, 0)[3] == 0, "the corner beside an arrow is clear");
    const uint8_t* arrow = pixel(12, 16);
    expect(arrow[3] == 255 && arrow[1] > arrow[0] + 40, "an arrow is green");
    // The knob's left edge is 3 columns past its position in the bar.
    expect(pixel((20 - 10 + 43) * 2 + 1, 8)[0] > 180, "the knob is where the game puts it");
    bar.active = false;
    expect(!renderer::large_slider(shown, bar, 2), "a hidden slider is not drawn");
    bar = lying_slider();
    std::swap(bar.rect.width, bar.rect.height);
    expect(!renderer::large_slider(shown, bar, 2), "nor an upright bar");
    bar = lying_slider();
    bar.forward_arrow.x = 135;
    expect(!renderer::large_slider(shown, bar, 2), "nor one that leaves the frame");
}

void lamps_light_from_the_left() {
    const auto lit = [](uint32_t percent) {
        const renderer::LargeArt row = renderer::lamp_row(702, 42, percent, {20, 200, 20});
        std::size_t green = 0;
        const std::size_t line = std::size_t{21} * 702 * 3;
        for (std::size_t x = 0; x < 702 && line + x * 3 + 2 < row.pixels.size(); ++x)
            green += row.pixels[line + x * 3 + 1] > 100 && row.pixels[line + x * 3] < 100 ? 1U : 0U;
        return green;
    };
    expect(lit(0) == 0, "no lamp is lit at the start");
    expect(lit(50) > 0 && lit(100) >= lit(50) * 2 - 28, "half of them half way");
    expect(renderer::lamp_row(10, 10, 50, {1, 2, 3}).pixels.empty(), "too small a row is none");
}

void side_plates_face_the_menu() {
    renderer::LargeArt plate;
    plate.width = 8;
    plate.height = 4;
    plate.channels = 3;
    plate.pixels.assign(std::size_t{8} * 4 * 3, 100);
    const renderer::LargeArt sides = renderer::side_plates(plate, 60, 9);
    expect(sides.width == 120 && sides.height == 9, "both sides, one after the other");
    bool alike = true;
    for (std::size_t out = 0; out < 60; ++out)
        alike = alike && sides.pixels[(59 - out) * 3] == sides.pixels[(60 + out) * 3];
    expect(alike, "the right side mirrors the left");
    expect(sides.pixels[59 * 3] < 20, "a joint lies against the menu");
    expect(sides.pixels[0] < sides.pixels[30 * 3], "they darken outwards");
    expect(renderer::side_plates({}, 60, 9).pixels.empty(), "no plate gives no sides");
}

} // namespace

int main() {
    notes_drawing();
    keys_tell_art_apart();
    draws_at_its_own_size();
    draws_larger();
    rounds_slanted_steps();
    reads_larger_pictures();
    compares_tiles();
    draws_changed_parts();
    spark_colour_is_the_palettes();
    lettering_keeps_its_gaps();
    grey_buttons_become_steel();
    glows_light_what_is_under_them();
    sliders_are_drawn_larger();
    lamps_light_from_the_left();
    side_plates_face_the_menu();
    return failures == 0 ? 0 : 1;
}
