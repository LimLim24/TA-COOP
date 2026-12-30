// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "oa/ui/frontend_renderer/large_frame.hpp"

#include "oa/formats/png.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace oa::ui::frontend_renderer {

namespace {

/// The list this thread's drawing is noted in, or null.
thread_local DrawList* noted_list = nullptr;
/// How many DrawNotesHeld are alive on this thread.
thread_local uint32_t fills_held = 0;

/// The longest side a larger picture may have, in pixels.
constexpr uint32_t most_large_side = 8192;
/// The most pixels a noted sprite may have.
constexpr uint64_t most_sprite_pixels = 1U << 22U;

constexpr uint64_t fnv_start = 0xcbf29ce484222325ULL;
constexpr uint64_t fnv_prime = 0x100000001b3ULL;

/// Mixes bytes into an FNV-1a hash.
uint64_t mix(uint64_t hash, const uint8_t* bytes, std::size_t count) noexcept {
    for (std::size_t at = 0; at < count; ++at) {
        hash ^= bytes[at];
        hash *= fnv_prime;
    }
    return hash;
}

/// Mixes a number's four bytes, low byte first, into an FNV-1a hash.
uint64_t mix(uint64_t hash, uint32_t value) noexcept {
    const std::array<uint8_t, 4> bytes{
        static_cast<uint8_t>(value),
        static_cast<uint8_t>(value >> 8U),
        static_cast<uint8_t>(value >> 16U),
        static_cast<uint8_t>(value >> 24U),
    };
    return mix(hash, bytes.data(), bytes.size());
}

/// The part of a rectangle inside a frame.
struct Inside {
    int64_t left = 0;
    int64_t top = 0;
    int64_t right = 0;  ///< one past the last column
    int64_t bottom = 0; ///< one past the last row

    [[nodiscard]] bool empty() const noexcept { return left >= right || top >= bottom; }
};

/// Returns the part of a rectangle inside another.
Inside inside(int64_t x, int64_t y, int64_t width, int64_t height, const Inside& clip) {
    return {
        std::max<int64_t>(x, clip.left),
        std::max<int64_t>(y, clip.top),
        std::min<int64_t>(x + width, clip.right),
        std::min<int64_t>(y + height, clip.bottom),
    };
}

/// Returns a drawing's part at a scale, held inside a frame.
Inside scaled_part(const DrawPart& part, int64_t times, const Surface& frame) {
    return inside(
        part.x * times,
        part.y * times,
        part.width * times,
        part.height * times,
        {0, 0, frame.width, frame.height}
    );
}

/// Makes a frame of a size, every pixel black.
void make_frame(Surface& frame, uint32_t width, uint32_t height) {
    frame.width = width;
    frame.height = height;
    frame.rgb.assign(static_cast<std::size_t>(width) * height * 3U, 0);
}

uint8_t* pixel_at(Surface& frame, int64_t x, int64_t y) {
    return frame.rgb.data() +
           (static_cast<std::size_t>(y) * frame.width + static_cast<std::size_t>(x)) * 3U;
}

/// Tells whether an op's pixels are as many as its kind and size need.
bool whole(const DrawOp& op) {
    const std::size_t count = static_cast<std::size_t>(op.width) * op.height;
    switch (op.kind) {
    case DrawKind::fill:
        return true;
    case DrawKind::picture:
        return op.pixels.size() == count * 3U;
    case DrawKind::sprite:
    case DrawKind::text:
    case DrawKind::glow:
        return op.pixels.size() == count * 4U;
    }
    return false;
}

/// Fills a rectangle of a frame.
void fill_rect(
    Surface& frame,
    int64_t x,
    int64_t y,
    int64_t width,
    int64_t height,
    std::array<uint8_t, 3> colour,
    const Inside& clip
) {
    const Inside part = inside(x, y, width, height, clip);
    if (part.empty())
        return;
    for (int64_t row = part.top; row < part.bottom; ++row) {
        uint8_t* out = pixel_at(frame, part.left, row);
        for (int64_t column = part.left; column < part.right; ++column, out += 3)
            std::memcpy(out, colour.data(), 3);
    }
}

/// Draws pixels of red, green, blue and alpha over a frame.
///
/// @param frame the frame drawn on
/// @param x left edge in the frame
/// @param y top edge in the frame
/// @param width the picture's width
/// @param height the picture's height
/// @param rgba its width * height * 4 bytes
/// @param clip the part of the frame drawn on
void blend_rgba(
    Surface& frame,
    int64_t x,
    int64_t y,
    uint32_t width,
    uint32_t height,
    const uint8_t* rgba,
    const Inside& clip
) {
    const Inside part = inside(x, y, width, height, clip);
    if (part.empty())
        return;
    for (int64_t row = part.top; row < part.bottom; ++row) {
        const uint8_t* from = rgba + (static_cast<std::size_t>(row - y) * width +
                                      static_cast<std::size_t>(part.left - x)) *
                                         4U;
        uint8_t* out = pixel_at(frame, part.left, row);
        for (int64_t column = part.left; column < part.right; ++column, out += 3, from += 4) {
            const uint32_t alpha = from[3];
            if (alpha == 0)
                continue;
            if (alpha == 255) {
                std::memcpy(out, from, 3);
                continue;
            }
            for (int channel = 0; channel < 3; ++channel)
                out[channel] = static_cast<uint8_t>(
                    (from[channel] * alpha + out[channel] * (255U - alpha) + 127U) / 255U
                );
        }
    }
}

/// Copies pixels of red, green and blue over a frame.
void copy_rgb(
    Surface& frame,
    int64_t x,
    int64_t y,
    uint32_t width,
    uint32_t height,
    const uint8_t* rgb,
    const Inside& clip
) {
    const Inside part = inside(x, y, width, height, clip);
    if (part.empty())
        return;
    const auto bytes = static_cast<std::size_t>(part.right - part.left) * 3U;
    for (int64_t row = part.top; row < part.bottom; ++row)
        std::memcpy(
            pixel_at(frame, part.left, row),
            rgb + (static_cast<std::size_t>(row - y) * width +
                   static_cast<std::size_t>(part.left - x)) *
                      3U,
            bytes
        );
}

/// Makes a picture of red, green, blue and alpha twice the size, each pixel
/// four, with the steps of slanted edges rounded (the Scale2x rule): a
/// corner of the four takes a neighbour's pixel where the two neighbours on
/// its sides are the same and the other two differ from them.
std::vector<uint32_t> twice(const std::vector<uint32_t>& from, uint32_t width, uint32_t height) {
    std::vector<uint32_t> to(static_cast<std::size_t>(width) * height * 4U);
    const auto at = [&](int64_t x, int64_t y) {
        x = std::clamp<int64_t>(x, 0, int64_t{width} - 1);
        y = std::clamp<int64_t>(y, 0, int64_t{height} - 1);
        return from[static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)];
    };
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t here = at(x, y);
            const uint32_t up = at(x, int64_t{y} - 1);
            const uint32_t down = at(x, int64_t{y} + 1);
            const uint32_t left = at(int64_t{x} - 1, y);
            const uint32_t right = at(int64_t{x} + 1, y);
            uint32_t* out = to.data() + (static_cast<std::size_t>(y) * 2U * width + x) * 2U;
            const bool differ = up != down && left != right;
            out[0] = differ && left == up ? left : here;
            out[1] = differ && up == right ? right : here;
            out[static_cast<std::size_t>(width) * 2U] = differ && left == down ? left : here;
            out[static_cast<std::size_t>(width) * 2U + 1U] = differ && down == right ? right : here;
        }
    }
    return to;
}

/// Makes a sprite larger: by rounded doubling while the scale halves, then
/// by repeating pixels.
///
/// @param op a sprite or lettering
/// @param scale how many times larger, each way
/// @return op.width * scale by op.height * scale pixels of red, green, blue and alpha
std::vector<uint8_t> enlarged(const DrawOp& op, uint32_t scale) {
    uint32_t width = op.width;
    uint32_t height = op.height;
    std::vector<uint32_t> pixels(static_cast<std::size_t>(width) * height);
    for (std::size_t at = 0; at < pixels.size(); ++at) {
        const uint8_t* from = op.pixels.data() + at * 4U;
        // A pixel that is not drawn is one value, whatever colour lies under it.
        pixels[at] = from[3] == 0 ? 0U
                                  : (uint32_t{from[0]} | uint32_t{from[1]} << 8U |
                                     uint32_t{from[2]} << 16U | 0xff000000U);
    }
    uint32_t left = scale;
    while (left % 2U == 0) {
        pixels = twice(pixels, width, height);
        width *= 2U;
        height *= 2U;
        left /= 2U;
    }
    std::vector<uint8_t> rgba(static_cast<std::size_t>(width) * left * height * left * 4U);
    for (uint32_t y = 0; y < height * left; ++y) {
        for (uint32_t x = 0; x < width * left; ++x) {
            const uint32_t pixel = pixels[static_cast<std::size_t>(y / left) * width + x / left];
            uint8_t* out = rgba.data() + (static_cast<std::size_t>(y) * width * left + x) * 4U;
            out[0] = static_cast<uint8_t>(pixel);
            out[1] = static_cast<uint8_t>(pixel >> 8U);
            out[2] = static_cast<uint8_t>(pixel >> 16U);
            out[3] = static_cast<uint8_t>(pixel >> 24U);
        }
    }
    return rgba;
}

/// Tells whether a tile of a shown frame is the same as the check frame's.
///
/// @param shown_rows the shown frame's pixels at the tile's top left
/// @param check_rows the check frame's pixels there
/// @param stride bytes from one row to the next, in both
/// @param spark the colour that counts as the same, if any
/// @param left the tile's left edge
/// @param top the tile's top edge
/// @param[in,out] sparks receives the sparks of a tile that is the same
bool same_tile(
    const uint8_t* shown_rows,
    const uint8_t* check_rows,
    std::size_t stride,
    const std::optional<std::array<uint8_t, 3>>& spark,
    uint32_t left,
    uint32_t top,
    std::vector<SparkPixel>& sparks
) {
    const std::size_t tile_bytes = static_cast<std::size_t>(large_frame_tile) * 3U;
    const std::size_t sparks_before = sparks.size();
    for (uint32_t row = 0; row < large_frame_tile; ++row) {
        const uint8_t* shown = shown_rows + row * stride;
        const uint8_t* check = check_rows + row * stride;
        if (std::memcmp(shown, check, tile_bytes) == 0)
            continue;
        // The row differs: every pixel that does must be a spark.
        for (uint32_t column = 0; column < large_frame_tile; ++column) {
            const uint8_t* pixel = shown + static_cast<std::size_t>(column) * 3U;
            if (std::memcmp(pixel, check + static_cast<std::size_t>(column) * 3U, 3) == 0)
                continue;
            if (!spark || std::memcmp(pixel, spark->data(), 3) != 0) {
                sparks.resize(sparks_before);
                return false;
            }
            sparks.push_back({left + column, top + row});
        }
    }
    return true;
}

} // namespace

DrawNotes::DrawNotes(DrawList& list) noexcept : before_(noted_list) {
    list.width = 0;
    list.height = 0;
    list.ops.clear();
    noted_list = &list;
}

DrawNotes::~DrawNotes() {
    noted_list = before_;
}

DrawNotesHeld::DrawNotesHeld() noexcept {
    ++fills_held;
}

DrawNotesHeld::~DrawNotesHeld() {
    --fills_held;
}

bool drawing_noted() noexcept {
    return noted_list != nullptr;
}

void note_size(uint32_t width, uint32_t height) {
    if (noted_list == nullptr)
        return;
    noted_list->width = width;
    noted_list->height = height;
}

void note_picture(
    int32_t x, int32_t y, uint32_t width, uint32_t height, std::span<const uint8_t> rgb
) {
    const uint64_t count = uint64_t{width} * height;
    if (noted_list == nullptr || count == 0 || count > most_sprite_pixels ||
        rgb.size() < count * 3U)
        return;
    DrawOp op;
    op.kind = DrawKind::picture;
    op.x = x;
    op.y = y;
    op.width = width;
    op.height = height;
    op.pixels.assign(rgb.begin(), rgb.begin() + static_cast<std::ptrdiff_t>(count * 3U));
    noted_list->ops.push_back(std::move(op));
}

void note_fill(
    int32_t x, int32_t y, uint32_t width, uint32_t height, std::array<uint8_t, 3> colour
) {
    if (noted_list == nullptr || fills_held != 0 || width == 0 || height == 0)
        return;
    DrawOp op;
    op.kind = DrawKind::fill;
    op.x = x;
    op.y = y;
    op.width = width;
    op.height = height;
    op.colour = colour;
    noted_list->ops.push_back(std::move(op));
}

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
) {
    const uint64_t count = uint64_t{width} * height;
    if (noted_list == nullptr || count == 0 || count > most_sprite_pixels ||
        indices.size() < count || coverage.size() < count ||
        (kind != DrawKind::sprite && kind != DrawKind::text))
        return;
    DrawOp op;
    op.kind = kind;
    op.x = x;
    op.y = y;
    op.width = width;
    op.height = height;
    op.pixels.assign(static_cast<std::size_t>(count) * 4U, 0);
    for (std::size_t at = 0; at < count; ++at) {
        if (coverage[at] == 0)
            continue;
        const uint8_t index = through != nullptr ? through[indices[at]] : indices[at];
        const uint8_t* colour = palette.data() + static_cast<std::size_t>(index) * 4U;
        uint8_t* out = op.pixels.data() + at * 4U;
        out[0] = colour[0];
        out[1] = colour[1];
        out[2] = colour[2];
        out[3] = 255;
    }
    noted_list->ops.push_back(std::move(op));
}

uint64_t art_key(const DrawOp& op) noexcept {
    uint64_t hash = fnv_start;
    const uint8_t kind = op.kind == DrawKind::picture ? 1 : 2;
    hash = mix(hash, &kind, 1);
    hash = mix(hash, op.width);
    hash = mix(hash, op.height);
    return mix(hash, op.pixels.data(), op.pixels.size());
}

uint64_t quick_art_key(const DrawOp& op) noexcept {
    // Eight bytes at a time, in four lanes the processor works side by side.
    constexpr uint64_t odd = 0x9e3779b97f4a7c15U;
    std::array<uint64_t, 4> lanes{1, 2, 3, 4};
    const uint8_t* at = op.pixels.data();
    std::size_t left = op.pixels.size();
    for (; left >= sizeof lanes; left -= sizeof lanes, at += sizeof lanes) {
        std::array<uint64_t, 4> words{};
        std::memcpy(words.data(), at, sizeof words);
        for (std::size_t lane = 0; lane < lanes.size(); ++lane) {
            lanes[lane] = (lanes[lane] ^ words[lane]) * odd;
            lanes[lane] ^= lanes[lane] >> 32U;
        }
    }
    uint64_t hash = mix(fnv_start, at, left);
    for (const uint64_t lane : lanes) {
        hash = (hash ^ lane) * odd;
        hash ^= hash >> 32U;
    }
    const uint8_t kind = op.kind == DrawKind::picture ? 1 : 2;
    hash = mix(hash, &kind, 1);
    hash = mix(hash, op.width);
    return mix(hash, op.height);
}

std::string art_file(uint64_t key) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string name(large_art_folder);
    for (int shift = 60; shift >= 0; shift -= 4)
        name.push_back(digits[(key >> static_cast<unsigned>(shift)) & 0xfU]);
    name += ".png";
    return name;
}

uint64_t draw_list_mark(const DrawList& list) noexcept {
    uint64_t hash = fnv_start;
    hash = mix(hash, list.width);
    hash = mix(hash, list.height);
    for (const DrawOp& op : list.ops) {
        const auto kind = static_cast<uint8_t>(op.kind);
        hash = mix(hash, &kind, 1);
        hash = mix(hash, static_cast<uint32_t>(op.x));
        hash = mix(hash, static_cast<uint32_t>(op.y));
        hash = mix(hash, op.width);
        hash = mix(hash, op.height);
        hash = mix(hash, op.colour.data(), op.colour.size());
        hash = mix(hash, op.pixels.data(), op.pixels.size());
    }
    return hash;
}

std::optional<LargeArt> read_large_art(std::span<const uint8_t> file) {
    namespace png = oa::formats::png;
    if (!png::has_signature(file))
        return std::nullopt;
    const png::Messages messages;
    png::Info info;
    if (!png::read_info(file, messages, &info))
        return std::nullopt;
    const png::Header& header = info.header;
    const bool indexed = header.color_type == png::ColorType::palette;
    if ((header.color_type != png::ColorType::rgb &&
         header.color_type != png::ColorType::rgb_alpha && !indexed) ||
        header.bit_depth != 8 || header.interlace != png::Interlace::none || header.width == 0 ||
        header.height == 0 || header.width > most_large_side || header.height > most_large_side ||
        (indexed && !info.has_palette))
        return std::nullopt;
    const png::Transforms transforms;
    const std::size_t samples = png::channel_count(header.color_type);
    const std::size_t stride = png::row_bytes(header, transforms);
    if (stride != static_cast<std::size_t>(header.width) * samples)
        return std::nullopt;
    std::vector<uint8_t> rows(stride * header.height);
    const png::Progress progress = png::read_image(file, info, transforms, messages, rows);
    if (progress != png::Progress::rows && progress != png::Progress::end)
        return std::nullopt;
    LargeArt art;
    art.width = header.width;
    art.height = header.height;
    if (!indexed) {
        art.channels = static_cast<uint32_t>(samples);
        art.pixels = std::move(rows);
        return art;
    }
    // A palette's picture becomes one of red, green and blue. An index past
    // the palette's end is black.
    art.channels = 3;
    art.pixels.assign(rows.size() * 3U, 0);
    for (std::size_t at = 0; at < rows.size(); ++at) {
        if (rows[at] >= info.palette_entries || rows[at] >= png::k_max_palette_entries)
            continue;
        const png::Rgb& colour = info.palette[rows[at]];
        art.pixels[at * 3U] = colour.r;
        art.pixels[at * 3U + 1U] = colour.g;
        art.pixels[at * 3U + 2U] = colour.b;
    }
    return art;
}

std::vector<DrawPart>
changed_parts(const DrawList& before, const DrawList& after, const LargeArtSource& art) {
    // Past this many parts one that holds them all costs less than each alone.
    constexpr std::size_t most_parts = 16;
    if (before.width != after.width || before.height != after.height)
        return {{0, 0, after.width, after.height}};
    const Inside frame{0, 0, after.width, after.height};
    std::vector<Inside> parts;
    // Adds a place, joined with every part it meets, so that none overlap.
    const auto add = [&parts](Inside place) {
        for (std::size_t at = 0; at < parts.size();) {
            const Inside& other = parts[at];
            if (place.left >= other.right || other.left >= place.right ||
                place.top >= other.bottom || other.top >= place.bottom) {
                ++at;
                continue;
            }
            place = {
                std::min(place.left, other.left),
                std::min(place.top, other.top),
                std::max(place.right, other.right),
                std::max(place.bottom, other.bottom)
            };
            parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(at));
            at = 0;
        }
        parts.push_back(place);
    };
    const auto same = [](const DrawOp& old, const DrawOp& now) {
        return old.kind == now.kind && old.x == now.x && old.y == now.y && old.width == now.width &&
               old.height == now.height && old.colour == now.colour && old.pixels == now.pixels;
    };
    // Adds where two pictures in one place differ. False, with nothing
    // added, for ops that are not two such pictures of one larger picture.
    const auto add_difference = [&](const DrawOp& old, const DrawOp& now) {
        if (!art || old.kind != DrawKind::picture || now.kind != DrawKind::picture ||
            old.x != now.x || old.y != now.y || old.width != now.width ||
            old.height != now.height || !whole(old) || !whole(now) || art(old) != art(now))
            return false;
        const std::size_t stride = static_cast<std::size_t>(now.width) * 3U;
        uint32_t left = now.width;
        uint32_t right = 0;
        uint32_t top = now.height;
        uint32_t bottom = 0;
        for (uint32_t row = 0; row < now.height; ++row) {
            const uint8_t* was = old.pixels.data() + row * stride;
            const uint8_t* is = now.pixels.data() + row * stride;
            if (std::memcmp(was, is, stride) == 0)
                continue;
            const auto alike = [&](uint32_t column) {
                return std::memcmp(was + column * 3U, is + column * 3U, 3) == 0;
            };
            top = std::min(top, row);
            bottom = row + 1U;
            uint32_t first = 0;
            while (first < left && alike(first))
                ++first;
            left = first;
            uint32_t end = now.width;
            while (end > right && alike(end - 1U))
                --end;
            right = end;
        }
        if (left < right)
            if (const Inside place = inside(
                    int64_t{now.x} + left, int64_t{now.y} + top, right - left, bottom - top, frame
                );
                !place.empty())
                add(place);
        return true;
    };
    // A panel with more buttons than the one before it moves every op after
    // them along, so what the lists end with alike is paired from the ends.
    const std::size_t common = std::min(before.ops.size(), after.ops.size());
    std::size_t first = 0;
    while (first < common && (same(before.ops[first], after.ops[first]) ||
                              add_difference(before.ops[first], after.ops[first])))
        ++first;
    std::size_t before_end = before.ops.size();
    std::size_t after_end = after.ops.size();
    while (before_end > first && after_end > first &&
           same(before.ops[before_end - 1U], after.ops[after_end - 1U])) {
        --before_end;
        --after_end;
    }
    for (std::size_t at = first; at < std::max(before_end, after_end); ++at) {
        const DrawOp* old = at < before_end ? &before.ops[at] : nullptr;
        const DrawOp* now = at < after_end ? &after.ops[at] : nullptr;
        if (old != nullptr && now != nullptr && same(*old, *now))
            continue;
        for (const DrawOp* op : {old, now})
            if (op != nullptr)
                if (const Inside place = inside(op->x, op->y, op->width, op->height, frame);
                    !place.empty())
                    add(place);
    }
    if (parts.size() > most_parts) {
        Inside all = parts.front();
        for (const Inside& part : parts)
            all = {
                std::min(all.left, part.left),
                std::min(all.top, part.top),
                std::max(all.right, part.right),
                std::max(all.bottom, part.bottom)
            };
        parts.assign(1, all);
    }
    std::vector<DrawPart> found;
    for (const Inside& part : parts)
        found.push_back(
            {static_cast<uint32_t>(part.left),
             static_cast<uint32_t>(part.top),
             static_cast<uint32_t>(part.right - part.left),
             static_cast<uint32_t>(part.bottom - part.top)}
        );
    return found;
}

namespace {

/// Draws a glow: the lit colours it was noted with, or what is under it lit.
void light_rgba(
    Surface& frame, const DrawOp& op, int64_t times, bool noted_colours, const Inside& clip
) {
    const int64_t x = op.x * times;
    const int64_t y = op.y * times;
    const Inside part = inside(x, y, op.width * times, op.height * times, clip);
    for (int64_t row = part.top; row < part.bottom; ++row) {
        const uint8_t* from =
            op.pixels.data() + static_cast<std::size_t>((row - y) / times) * op.width * 4U;
        uint8_t* out = pixel_at(frame, part.left, row);
        for (int64_t column = part.left; column < part.right; ++column, out += 3) {
            const uint8_t* lit = from + static_cast<std::size_t>((column - x) / times) * 4U;
            if (lit[3] == 0)
                continue;
            for (std::size_t channel = 0; channel < 3; ++channel)
                out[channel] =
                    noted_colours
                        ? lit[channel]
                        : static_cast<uint8_t>(out[channel] + (255 - out[channel]) * lit[3] / 255);
        }
    }
}

/// The rows of a remastered button's face from its top edge, sampled from the
/// finished art (tools/coop/web/large-art): red, green and blue are within a
/// few of each other, so one number a row and a fixed tint give them back.
constexpr uint32_t steel_edge = 4;
constexpr std::array<uint8_t, steel_edge> raised_top{16, 28, 116, 207};
constexpr std::array<uint8_t, steel_edge> raised_bottom{55, 60, 28, 16};
constexpr std::array<uint8_t, steel_edge> pressed_top{16, 28, 35, 51};
constexpr std::array<uint8_t, steel_edge> pressed_bottom{211, 147, 28, 16};
constexpr std::array<uint8_t, steel_edge> raised_left{16, 28, 116, 209};
constexpr std::array<uint8_t, steel_edge> raised_right{53, 65, 28, 16};
constexpr std::array<uint8_t, steel_edge> pressed_left{16, 28, 35, 48};
constexpr std::array<uint8_t, steel_edge> pressed_right{206, 137, 28, 16};
/// The brush marks: how much lighter or darker each row is than the face.
constexpr std::array<int8_t, 16> brush{0, 5, 3, -2, -5, 1, 6, 4, -3, 2, 5, -4, -6, 3, 0, -2};

/// The tint of the steel: a little less red and a little more blue than grey.
void put_steel(uint8_t* out, int32_t level) noexcept {
    out[0] = static_cast<uint8_t>(std::clamp(level - 4, 0, 255));
    out[1] = static_cast<uint8_t>(std::clamp(level, 0, 255));
    out[2] = static_cast<uint8_t>(std::clamp(level + 4, 0, 255));
    out[3] = 255;
}

/// The least of a letter's own brightness that shows as gold; what is
/// darker is a gap or an edge and takes the outline's colour.
constexpr double letter_floor = 0.48;
/// The share at which a letter is wholly gold.
constexpr double letter_full = 0.86;
constexpr double outline_level = 20.0;

} // namespace

void note_glow(
    int32_t x, int32_t y, uint32_t width, uint32_t height, std::span<const uint8_t> rgba
) {
    const uint64_t count = uint64_t{width} * height;
    if (noted_list == nullptr || count == 0 || count > most_sprite_pixels ||
        rgba.size() < count * 4U)
        return;
    DrawOp op;
    op.kind = DrawKind::glow;
    op.x = x;
    op.y = y;
    op.width = width;
    op.height = height;
    op.pixels.assign(rgba.begin(), rgba.begin() + static_cast<std::ptrdiff_t>(count * 4U));
    noted_list->ops.push_back(std::move(op));
}

LargeArt steel_plate(uint32_t width, uint32_t height, SteelLook look) {
    LargeArt plate;
    if (width < 12 || height < 12 || width > most_large_side || height > most_large_side)
        return plate;
    plate.width = width;
    plate.height = height;
    plate.channels = 4;
    plate.pixels.resize(static_cast<std::size_t>(width) * height * 4U);
    const bool pressed = look == SteelLook::pressed;
    const auto& top = pressed ? pressed_top : raised_top;
    const auto& bottom = pressed ? pressed_bottom : raised_bottom;
    const auto& left = pressed ? pressed_left : raised_left;
    const auto& right = pressed ? pressed_right : raised_right;
    // The face runs from light to dark, the other way when pressed.
    const int32_t from = look == SteelLook::disabled ? 92 : (pressed ? 122 : 148);
    const int32_t to = look == SteelLook::disabled ? 67 : (pressed ? 153 : 107);
    const auto inner = static_cast<int32_t>(height - 2 * steel_edge);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            int32_t level = 0;
            // The outer ring wins at the corners.
            const uint32_t down = height - 1 - y;
            const uint32_t across = width - 1 - x;
            const uint32_t ring = std::min({y, down, x, across});
            if (ring >= steel_edge) {
                const auto row = static_cast<int32_t>(y - steel_edge);
                level = from + (to - from) * row / std::max(inner - 1, 1) +
                        brush[static_cast<std::size_t>(row) % brush.size()];
            } else if (ring == y) {
                level = top[y];
            } else if (ring == x) {
                level = left[x];
            } else if (ring == down) {
                level = bottom[steel_edge - 1 - down];
            } else {
                level = right[steel_edge - 1 - across];
            }
            put_steel(plate.pixels.data() + (static_cast<std::size_t>(y) * width + x) * 4U, level);
        }
    }
    return plate;
}

bool lettering_yellow(uint8_t red, uint8_t green, uint8_t blue) noexcept {
    return red >= 70 && green >= 70 && blue + 12 <= std::min(red, green);
}

LargeArt
enlarged_pixels(std::span<const uint8_t> rgba, uint32_t width, uint32_t height, uint32_t scale) {
    LargeArt art;
    if (width == 0 || height == 0 || scale < 2 || scale > large_frame_most_scale ||
        rgba.size() < static_cast<std::size_t>(width) * height * 4U)
        return art;
    art.width = width * scale;
    art.height = height * scale;
    art.channels = 4;
    art.pixels.assign(static_cast<std::size_t>(art.width) * art.height * 4U, 0);
    // Between the pixels' middles, so that slanted strokes come out smooth.
    const auto middle = [scale](uint32_t at, uint32_t size) {
        return std::clamp((at + 0.5) / scale - 0.5, 0.0, static_cast<double>(size - 1U));
    };
    for (uint32_t y = 0; y < art.height; ++y) {
        const double sy = middle(y, height);
        const auto y0 = static_cast<uint32_t>(sy);
        const uint32_t y1 = std::min(y0 + 1U, height - 1U);
        const double fy = sy - y0;
        for (uint32_t x = 0; x < art.width; ++x) {
            const double sx = middle(x, width);
            const auto x0 = static_cast<uint32_t>(sx);
            const uint32_t x1 = std::min(x0 + 1U, width - 1U);
            const double fx = sx - x0;
            const std::array<std::pair<std::size_t, double>, 4> near{{
                {static_cast<std::size_t>(y0) * width + x0, (1.0 - fx) * (1.0 - fy)},
                {static_cast<std::size_t>(y0) * width + x1, fx * (1.0 - fy)},
                {static_cast<std::size_t>(y1) * width + x0, (1.0 - fx) * fy},
                {static_cast<std::size_t>(y1) * width + x1, fx * fy},
            }};
            double drawn = 0.0;
            std::array<double, 3> sum{};
            for (const auto& [at, weight] : near) {
                const double part = weight * rgba[at * 4U + 3U] / 255.0;
                drawn += part;
                for (std::size_t channel = 0; channel < 3; ++channel)
                    sum[channel] += part * rgba[at * 4U + channel];
            }
            if (drawn < 0.35)
                continue;
            uint8_t* out = art.pixels.data() + (static_cast<std::size_t>(y) * art.width + x) * 4U;
            for (std::size_t channel = 0; channel < 3; ++channel)
                out[channel] = static_cast<uint8_t>(std::lround(sum[channel] / drawn));
            out[3] = static_cast<uint8_t>(
                std::lround(std::clamp((drawn - 0.30) / 0.45, 0.0, 1.0) * 255.0)
            );
        }
    }
    return art;
}

LargeArt
golden_lettering(std::span<const uint8_t> rgba, uint32_t width, uint32_t height, uint32_t scale) {
    LargeArt art;
    const std::size_t count = static_cast<std::size_t>(width) * height;
    if (count == 0 || scale < 2 || scale > large_frame_most_scale || rgba.size() < count * 4U)
        return art;
    std::vector<uint8_t> tinted(
        rgba.begin(), rgba.begin() + static_cast<std::ptrdiff_t>(count * 4U)
    );
    int32_t brightest = 1;
    for (std::size_t at = 0; at < count; ++at) {
        const uint8_t* pixel = tinted.data() + at * 4U;
        if (pixel[3] != 0 && lettering_yellow(pixel[0], pixel[1], pixel[2]))
            brightest = std::max(brightest, static_cast<int32_t>(std::max(pixel[0], pixel[1])));
    }
    for (uint32_t y = 0; y < height; ++y) {
        const double down = height > 1 ? static_cast<double>(y) / (height - 1U) : 0.0;
        const std::array<double, 3> gold{
            255.0 - 39.0 * down, 248.0 - 62.0 * down, 186.0 - 98.0 * down
        };
        for (uint32_t x = 0; x < width; ++x) {
            uint8_t* pixel = tinted.data() + (static_cast<std::size_t>(y) * width + x) * 4U;
            if (pixel[3] == 0 || !lettering_yellow(pixel[0], pixel[1], pixel[2]))
                continue;
            const double share = static_cast<double>(std::max(pixel[0], pixel[1])) / brightest;
            const double lit =
                std::clamp((share - letter_floor) / (letter_full - letter_floor), 0.0, 1.0);
            for (std::size_t channel = 0; channel < 3; ++channel)
                pixel[channel] = static_cast<uint8_t>(
                    std::lround(outline_level + (gold[channel] - outline_level) * lit)
                );
        }
    }
    return enlarged_pixels(tinted, width, height, scale);
}

std::optional<LargeArt> steel_button(const DrawOp& op, uint32_t scale) {
    // The game's small menu buttons: the side, the ally symbol, the metal and
    // energy boxes and the player's name.
    constexpr uint32_t inset = 3;
    if (op.kind != DrawKind::sprite || op.width < 30 || op.width > 330 || op.height < 18 ||
        op.height > 40 || scale < 2 || scale > large_frame_most_scale)
        return std::nullopt;
    const std::size_t count = static_cast<std::size_t>(op.width) * op.height;
    if (op.pixels.size() < count * 4U)
        return std::nullopt;
    std::vector<uint8_t> marks(count * 4U, 0);
    std::size_t grey = 0;
    std::size_t faces = 0;
    int64_t bright = 0;
    for (std::size_t at = 0; at < count; ++at) {
        const uint8_t* pixel = op.pixels.data() + at * 4U;
        if (pixel[3] == 0)
            return std::nullopt;
        const auto x = static_cast<uint32_t>(at % op.width);
        const auto y = static_cast<uint32_t>(at / op.width);
        if (x < inset || y < inset || x >= op.width - inset || y >= op.height - inset)
            continue;
        const int32_t most = std::max({pixel[0], pixel[1], pixel[2]});
        const int32_t least = std::min({pixel[0], pixel[1], pixel[2]});
        if (lettering_yellow(pixel[0], pixel[1], pixel[2]) || most < 60) {
            std::memcpy(marks.data() + at * 4U, pixel, 4);
            continue;
        }
        ++faces;
        grey += most - least <= 56 ? 1U : 0U;
        bright += most;
    }
    const std::size_t inner =
        static_cast<std::size_t>(op.width - 2 * inset) * (op.height - 2 * inset);
    if (faces * 4U < inner || grey * 10U < faces * 9U)
        return std::nullopt;
    const auto mean = bright / static_cast<int64_t>(faces);
    if (mean < 84)
        return std::nullopt;
    const SteelLook look = mean >= 185  ? SteelLook::pressed
                           : mean < 126 ? SteelLook::disabled
                                        : SteelLook::raised;
    LargeArt button = steel_plate(op.width * scale, op.height * scale, look);
    const LargeArt lettering = golden_lettering(marks, op.width, op.height, scale);
    if (button.pixels.empty() || lettering.pixels.size() != button.pixels.size())
        return std::nullopt;
    for (std::size_t at = 0; at < button.pixels.size(); at += 4U) {
        const int32_t part = lettering.pixels[at + 3U];
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const int32_t under = button.pixels[at + channel];
            button.pixels[at + channel] =
                static_cast<uint8_t>(under + (lettering.pixels[at + channel] - under) * part / 255);
        }
    }
    return button;
}

void replay_small(const DrawList& list, Surface& frame) {
    make_frame(frame, list.width, list.height);
    replay_small(list, {0, 0, list.width, list.height}, frame);
}

void replay_small(const DrawList& list, const DrawPart& part, Surface& frame) {
    const Inside clip = scaled_part(part, 1, frame);
    if (clip.empty())
        return;
    fill_rect(frame, clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top, {}, clip);
    for (const DrawOp& op : list.ops) {
        if (!whole(op))
            continue;
        switch (op.kind) {
        case DrawKind::fill:
            fill_rect(frame, op.x, op.y, op.width, op.height, op.colour, clip);
            break;
        case DrawKind::picture:
            copy_rgb(frame, op.x, op.y, op.width, op.height, op.pixels.data(), clip);
            break;
        case DrawKind::sprite:
        case DrawKind::text:
            blend_rgba(frame, op.x, op.y, op.width, op.height, op.pixels.data(), clip);
            break;
        case DrawKind::glow:
            light_rgba(frame, op, 1, true, clip);
            break;
        }
    }
}

void replay_large(const DrawList& list, uint32_t scale, const LargeArtSource& art, Surface& frame) {
    scale = std::clamp<uint32_t>(scale, 2, large_frame_most_scale);
    make_frame(frame, list.width * scale, list.height * scale);
    replay_large(list, {0, 0, list.width, list.height}, scale, art, frame);
}

void replay_large(
    const DrawList& list,
    const DrawPart& part,
    uint32_t scale,
    const LargeArtSource& art,
    Surface& frame
) {
    scale = std::clamp<uint32_t>(scale, 2, large_frame_most_scale);
    const int64_t times = scale;
    const Inside clip = scaled_part(part, times, frame);
    if (clip.empty())
        return;
    fill_rect(frame, clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top, {}, clip);
    for (const DrawOp& op : list.ops) {
        if (!whole(op))
            continue;
        const int64_t x = op.x * times;
        const int64_t y = op.y * times;
        if (inside(x, y, op.width * times, op.height * times, clip).empty())
            continue;
        if (op.kind == DrawKind::fill) {
            fill_rect(frame, x, y, op.width * times, op.height * times, op.colour, clip);
            continue;
        }
        if (op.kind == DrawKind::glow) {
            light_rgba(frame, op, times, false, clip);
            continue;
        }
        const LargeArt* larger = art ? art(op) : nullptr;
        if (larger != nullptr &&
            (larger->width != op.width * scale || larger->height != op.height * scale ||
             larger->pixels.size() !=
                 static_cast<std::size_t>(larger->width) * larger->height * larger->channels))
            larger = nullptr;
        if (op.kind == DrawKind::picture) {
            if (larger != nullptr && larger->channels == 3) {
                copy_rgb(frame, x, y, larger->width, larger->height, larger->pixels.data(), clip);
                continue;
            }
            if (larger != nullptr && larger->channels == 4) {
                blend_rgba(frame, x, y, larger->width, larger->height, larger->pixels.data(), clip);
                continue;
            }
            // Without a larger picture each pixel is repeated.
            const Inside shown = inside(x, y, op.width * times, op.height * times, clip);
            for (int64_t row = shown.top; row < shown.bottom; ++row) {
                const uint8_t* from =
                    op.pixels.data() + static_cast<std::size_t>((row - y) / times) * op.width * 3U;
                uint8_t* out = pixel_at(frame, shown.left, row);
                for (int64_t column = shown.left; column < shown.right; ++column, out += 3)
                    std::memcpy(out, from + static_cast<std::size_t>((column - x) / times) * 3U, 3);
            }
            continue;
        }
        if (larger != nullptr && larger->channels == 4) {
            blend_rgba(frame, x, y, larger->width, larger->height, larger->pixels.data(), clip);
            continue;
        }
        const std::vector<uint8_t> made = enlarged(op, scale);
        blend_rgba(frame, x, y, op.width * scale, op.height * scale, made.data(), clip);
    }
}

void same_tiles(
    const Surface& check,
    const Surface& shown,
    std::optional<std::array<uint8_t, 3>> spark,
    SameTiles& same
) {
    same.runs.clear();
    same.sparks.clear();
    const std::size_t stride = static_cast<std::size_t>(check.width) * 3U;
    if (check.width == 0 || check.height == 0 || shown.width != check.width ||
        shown.height != check.height || check.rgb.size() < stride * check.height ||
        shown.rgb.size() < stride * check.height)
        return;
    for (uint32_t top = 0; top + large_frame_tile <= check.height; top += large_frame_tile) {
        SameRun run;
        for (uint32_t left = 0; left + large_frame_tile <= check.width; left += large_frame_tile) {
            const std::size_t at = top * stride + static_cast<std::size_t>(left) * 3U;
            if (same_tile(
                    shown.rgb.data() + at,
                    check.rgb.data() + at,
                    stride,
                    spark,
                    left,
                    top,
                    same.sparks
                )) {
                if (run.width == 0)
                    run = {left, top, 0};
                run.width += large_frame_tile;
                continue;
            }
            if (run.width != 0)
                same.runs.push_back(run);
            run = {};
        }
        if (run.width != 0)
            same.runs.push_back(run);
    }
}

} // namespace oa::ui::frontend_renderer
