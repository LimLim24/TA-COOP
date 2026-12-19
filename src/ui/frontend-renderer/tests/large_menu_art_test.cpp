// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// A menu's larger art: reading its two PNG files, and finding the tiles of
// a drawn menu that the large picture stands in for, with made-up pictures.

#include "oa/ui/frontend_renderer/large_menu_art.hpp"

#include "oa/formats/png.hpp"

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

/// Returns a picture whose every pixel is told from its neighbours.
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

/// Returns a PNG file of a picture.
std::vector<uint8_t>
png_of(uint32_t width, uint32_t height, const std::vector<uint8_t>& rows, png::ColorType type) {
    png::Image image;
    image.header.width = width;
    image.header.height = height;
    image.header.bit_depth = 8;
    image.header.color_type = type;
    image.rows = rows;
    std::vector<uint8_t> file;
    expect(png::write(image, &file), "the made picture is written");
    return file;
}

/// Sets one pixel of a frame.
void put(renderer::Surface& frame, uint32_t x, uint32_t y, std::array<uint8_t, 3> colour) {
    uint8_t* pixel = frame.rgb.data() + (static_cast<std::size_t>(y) * frame.width + x) * 3U;
    pixel[0] = colour[0];
    pixel[1] = colour[1];
    pixel[2] = colour[2];
}

constexpr uint32_t small_width = 32;
constexpr uint32_t small_height = 16;
constexpr std::array<uint8_t, 3> spark{0, 252, 0};

void reads_two_pictures() {
    const auto small = made_picture(small_width, small_height);
    const auto large = made_picture(small_width * 4, small_height * 4);
    const auto small_file = png_of(small_width, small_height, small, png::ColorType::rgb);
    const auto large_file = png_of(small_width * 4, small_height * 4, large, png::ColorType::rgb);
    const auto art = renderer::read_large_menu_art(small_file, large_file);
    expect(art.has_value(), "two pictures four times apart are read");
    if (art) {
        expect(art->width == small_width && art->height == small_height, "the small size is kept");
        expect(art->scale == 4, "the scale is the large width over the small");
        expect(art->small_rgb == small, "the small picture's pixels are kept");
        expect(art->large_rgb == large, "the large picture's pixels are kept");
    }

    // Refused: the same size, a size that is no whole multiple, more than the
    // most allowed, a small picture that is no whole number of tiles, a file
    // of grey, and bytes that are no PNG.
    expect(!renderer::read_large_menu_art(small_file, small_file), "the same size is refused");
    const auto uneven = png_of(
        small_width * 4,
        small_height * 3,
        made_picture(small_width * 4, small_height * 3),
        png::ColorType::rgb
    );
    expect(!renderer::read_large_menu_art(small_file, uneven), "an uneven scale is refused");
    const auto tiny = png_of(8, 8, made_picture(8, 8), png::ColorType::rgb);
    const auto huge = png_of(72, 72, made_picture(72, 72), png::ColorType::rgb);
    expect(!renderer::read_large_menu_art(tiny, huge), "nine times is refused");
    const auto odd = png_of(12, 8, made_picture(12, 8), png::ColorType::rgb);
    const auto odd_large = png_of(24, 16, made_picture(24, 16), png::ColorType::rgb);
    expect(!renderer::read_large_menu_art(odd, odd_large), "a part tile is refused");
    const std::vector<uint8_t> grey_rows(static_cast<std::size_t>(small_width) * small_height, 9);
    const auto grey = png_of(small_width, small_height, grey_rows, png::ColorType::grey);
    expect(!renderer::read_large_menu_art(grey, large_file), "a grey picture is refused");
    const std::vector<uint8_t> noise(64, 3);
    expect(!renderer::read_large_menu_art(noise, large_file), "bytes that are no PNG are refused");
    expect(!renderer::read_large_menu_art(small_file, noise), "a large file that is no PNG too");
}

void matches_tiles() {
    renderer::LargeMenuArt art;
    art.width = small_width;
    art.height = small_height;
    art.scale = 4;
    art.small_rgb = made_picture(small_width, small_height);
    renderer::Surface frame;
    frame.width = small_width;
    frame.height = small_height;
    frame.rgb = art.small_rgb;
    renderer::LargeMenuMatch match;
    match.runs.push_back({1, 2, 3});

    // The menu as the art was made from: one run a row of tiles, no sparks.
    renderer::match_large_menu(art, frame, spark, match);
    expect(match.runs.size() == 2, "each row of tiles is one run");
    if (match.runs.size() == 2) {
        expect(match.runs[0].x == 0 && match.runs[0].y == 0, "the first run starts the picture");
        expect(match.runs[0].width == small_width, "a run takes the whole row");
        expect(match.runs[1].y == renderer::large_menu_tile, "the second run is the next row");
    }
    expect(match.sparks.empty(), "no sparks on the art's own picture");

    // A spark is the same, and listed; a pixel of another colour is not, and
    // breaks the run around its tile; a spark in that tile is not listed.
    put(frame, 3, 2, spark);
    put(frame, 18, 9, {9, 9, 9});
    put(frame, 17, 10, spark);
    renderer::match_large_menu(art, frame, spark, match);
    expect(match.runs.size() == 3, "the changed tile splits its row");
    if (match.runs.size() == 3) {
        expect(match.runs[0].width == small_width, "the row with the spark is whole");
        expect(match.runs[1].x == 0 && match.runs[1].width == 16, "the run before the tile");
        expect(match.runs[2].x == 24 && match.runs[2].width == 8, "the run after the tile");
    }
    expect(match.sparks.size() == 1, "one spark is listed");
    if (match.sparks.size() == 1)
        expect(match.sparks[0].x == 3 && match.sparks[0].y == 2, "the spark's place");

    // On a menu without sparks that colour is a change like any other.
    renderer::match_large_menu(art, frame, std::nullopt, match);
    expect(match.runs.size() == 3 && match.sparks.empty(), "no spark colour, no sparks");
    if (match.runs.size() == 3)
        expect(match.runs[0].x == 8, "the first tile is then changed");

    // A frame of another size matches nowhere.
    frame.width = small_width - 8;
    renderer::match_large_menu(art, frame, spark, match);
    expect(match.runs.empty() && match.sparks.empty(), "another size matches nowhere");
}

void spark_colour_is_the_palettes() {
    oa::Image background;
    expect(
        renderer::menu_spark_colour(background) == std::array<uint8_t, 3>{0xff, 0xff, 0xff},
        "white without a palette"
    );
    background.palette.emplace();
    const std::size_t entry = renderer::menu_spark_pixel * 4U;
    (*background.palette)[entry] = 1;
    (*background.palette)[entry + 1] = 2;
    (*background.palette)[entry + 2] = 3;
    expect(
        renderer::menu_spark_colour(background) == std::array<uint8_t, 3>{1, 2, 3},
        "the palette's spark entry"
    );
}

} // namespace

int main() {
    reads_two_pictures();
    matches_tiles();
    spark_colour_is_the_palettes();
    return failures == 0 ? 0 : 1;
}
