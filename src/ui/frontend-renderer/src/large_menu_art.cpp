// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "oa/ui/frontend_renderer/large_menu_art.hpp"

#include "oa/formats/png.hpp"

#include <cstring>
#include <limits>

namespace oa::ui::frontend_renderer {

namespace {

/// The longest side a large picture may have, in pixels.
constexpr uint32_t most_large_side = 8192;

/// One decoded picture of red, green and blue bytes.
struct Picture {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgb;
};

/// Decodes a PNG file of 8-bit red, green and blue, not interlaced.
///
/// @param file the file's bytes
/// @return the picture, or nullopt when the file is another kind or is cut short
std::optional<Picture> read_rgb_png(std::span<const uint8_t> file) {
    namespace png = oa::formats::png;
    if (!png::has_signature(file))
        return std::nullopt;
    const png::Messages messages;
    png::Info info;
    if (!png::read_info(file, messages, &info))
        return std::nullopt;
    const png::Header& header = info.header;
    if (header.color_type != png::ColorType::rgb || header.bit_depth != 8 ||
        header.interlace != png::Interlace::none || header.width == 0 || header.height == 0 ||
        header.width > most_large_side || header.height > most_large_side)
        return std::nullopt;
    const png::Transforms transforms;
    const std::size_t stride = png::row_bytes(header, transforms);
    if (stride != static_cast<std::size_t>(header.width) * 3U)
        return std::nullopt;
    Picture picture;
    picture.width = header.width;
    picture.height = header.height;
    picture.rgb.assign(stride * header.height, 0);
    const png::Progress progress = png::read_image(file, info, transforms, messages, picture.rgb);
    if (progress != png::Progress::rows && progress != png::Progress::end)
        return std::nullopt;
    return picture;
}

} // namespace

std::optional<LargeMenuArt>
read_large_menu_art(std::span<const uint8_t> small_png, std::span<const uint8_t> large_png) {
    auto small = read_rgb_png(small_png);
    if (!small || small->width % large_menu_tile != 0 || small->height % large_menu_tile != 0)
        return std::nullopt;
    auto large = read_rgb_png(large_png);
    if (!large || large->width % small->width != 0)
        return std::nullopt;
    const uint32_t scale = large->width / small->width;
    if (scale < 2 || scale > large_menu_most_scale || large->height != small->height * scale)
        return std::nullopt;
    LargeMenuArt art;
    art.width = small->width;
    art.height = small->height;
    art.scale = scale;
    art.small_rgb = std::move(small->rgb);
    art.large_rgb = std::move(large->rgb);
    return art;
}

void match_large_menu(
    const LargeMenuArt& art,
    const Surface& frame,
    std::optional<std::array<uint8_t, 3>> spark,
    LargeMenuMatch& match
) {
    match.runs.clear();
    match.sparks.clear();
    const std::size_t bytes = static_cast<std::size_t>(art.width) * art.height * 3U;
    if (art.width == 0 || art.height == 0 || frame.width != art.width ||
        frame.height != art.height || frame.rgb.size() < bytes || art.small_rgb.size() < bytes)
        return;
    const std::size_t stride = static_cast<std::size_t>(art.width) * 3U;
    const std::size_t tile_bytes = static_cast<std::size_t>(large_menu_tile) * 3U;
    for (uint32_t top = 0; top < art.height; top += large_menu_tile) {
        LargeMenuRun run;
        for (uint32_t left = 0; left < art.width; left += large_menu_tile) {
            const std::size_t sparks_before = match.sparks.size();
            bool same = true;
            for (uint32_t row = top; same && row < top + large_menu_tile; ++row) {
                const std::size_t at = row * stride + static_cast<std::size_t>(left) * 3U;
                const uint8_t* drawn = frame.rgb.data() + at;
                const uint8_t* kept = art.small_rgb.data() + at;
                if (std::memcmp(drawn, kept, tile_bytes) == 0)
                    continue;
                // The row differs: every pixel that does must be a spark.
                for (uint32_t column = 0; column < large_menu_tile; ++column) {
                    const uint8_t* pixel = drawn + static_cast<std::size_t>(column) * 3U;
                    if (std::memcmp(pixel, kept + static_cast<std::size_t>(column) * 3U, 3) == 0)
                        continue;
                    if (!spark || std::memcmp(pixel, spark->data(), 3) != 0) {
                        same = false;
                        break;
                    }
                    match.sparks.push_back({left + column, row});
                }
            }
            if (!same) {
                match.sparks.resize(sparks_before);
                if (run.width != 0)
                    match.runs.push_back(run);
                run = {};
                continue;
            }
            if (run.width == 0) {
                run.x = left;
                run.y = top;
            }
            run.width += large_menu_tile;
        }
        if (run.width != 0)
            match.runs.push_back(run);
    }
}

} // namespace oa::ui::frontend_renderer
