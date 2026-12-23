// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "oa/ui/frontend_renderer/large_widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace oa::ui::frontend_renderer {

namespace {

using Colour = std::array<double, 3>;

// The largest side or row drawn, in pixels: more than any window's.
constexpr uint32_t most_side = 16384;

uint8_t channel(double value) noexcept {
    return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0, 255.0)));
}

/// Sets one pixel of a picture of four channels, over what it holds.
void lay(LargeArt& art, int32_t x, int32_t y, const Colour& colour, double cover) {
    if (x < 0 || y < 0 || cover <= 0.0 || x >= static_cast<int32_t>(art.width) ||
        y >= static_cast<int32_t>(art.height))
        return;
    uint8_t* at = art.pixels.data() +
                  (static_cast<std::size_t>(y) * art.width + static_cast<std::size_t>(x)) * 4U;
    const double over = std::min(cover, 1.0);
    const double under = static_cast<double>(at[3]) / 255.0 * (1.0 - over);
    const double all = over + under;
    for (std::size_t index = 0; index < 3; ++index)
        at[index] = channel((colour[index] * over + static_cast<double>(at[index]) * under) / all);
    at[3] = channel(all * 255.0);
}

/// Fills a rectangle whose colour runs from the top one to the bottom one.
void ramp(
    LargeArt& art,
    int32_t left,
    int32_t top,
    int32_t width,
    int32_t height,
    const Colour& first,
    const Colour& last
) {
    for (int32_t row = 0; row < height; ++row) {
        const double part =
            height > 1 ? static_cast<double>(row) / static_cast<double>(height - 1) : 0.0;
        Colour colour{};
        for (std::size_t index = 0; index < 3; ++index)
            colour[index] = first[index] * (1.0 - part) + last[index] * part;
        for (int32_t column = 0; column < width; ++column)
            lay(art, left + column, top + row, colour, 1.0);
    }
}

/// Draws an arrow's head that points left or right inside a rectangle.
void arrow_head(
    LargeArt& art, int32_t left, int32_t top, int32_t width, int32_t height, bool to_right
) {
    constexpr int32_t steps = 4;
    const auto wide = static_cast<double>(width);
    const auto tall = static_cast<double>(height);
    // The head's edge at a share of its length from the tip, and how much of
    // the pixel lies inside it.
    const auto cover_at = [&](int32_t column, int32_t row, double inset) {
        int32_t inside = 0;
        for (int32_t down = 0; down < steps; ++down)
            for (int32_t across = 0; across < steps; ++across) {
                double x = static_cast<double>(column) + (across + 0.5) / steps;
                if (to_right)
                    x = wide - x;
                const double y = static_cast<double>(row) + (down + 0.5) / steps;
                const double from_tip = x - 1.0 - inset * 1.8;
                const double from_middle = std::abs(y - tall * 0.5);
                const double half = from_tip * (tall * 0.5 - 1.0) / (wide - 2.0);
                if (from_tip > 0.0 && x < wide - 1.0 - inset && from_middle < half)
                    ++inside;
            }
        return static_cast<double>(inside) / (steps * steps);
    };
    for (int32_t row = 0; row < height; ++row)
        for (int32_t column = 0; column < width; ++column) {
            const double down = static_cast<double>(row) / tall;
            lay(art, left + column, top + row, {16.0, 18.0, 20.0}, cover_at(column, row, 0.0));
            const double steel = 178.0 - 90.0 * down;
            lay(art,
                left + column,
                top + row,
                {steel, steel + 4.0, steel + 9.0},
                cover_at(column, row, 1.2));
            lay(art,
                left + column,
                top + row,
                {38.0 - 20.0 * down, 214.0 - 104.0 * down, 52.0 - 28.0 * down},
                cover_at(column, row, 3.2));
        }
}

} // namespace

std::optional<LargeSlider>
large_slider(const Surface& shown, const gui_input::ScrollBar& bar, uint32_t scale) {
    if (!bar.active || scale < 2 || scale > large_frame_most_scale ||
        bar.rect.width <= bar.rect.height || bar.rect.height < 8)
        return std::nullopt;
    int32_t left = bar.rect.x;
    int32_t top = bar.rect.y;
    int32_t right = left + bar.rect.width;
    int32_t bottom = top + bar.rect.height;
    for (const auto* arrow : {&bar.back_arrow, &bar.forward_arrow}) {
        if (arrow->width <= 0 || arrow->height <= 0)
            continue;
        left = std::min<int32_t>(left, arrow->x);
        top = std::min<int32_t>(top, arrow->y);
        right = std::max<int32_t>(right, arrow->x + arrow->width);
        bottom = std::max<int32_t>(bottom, arrow->y + arrow->height);
    }
    if (left < 0 || top < 0 || right > static_cast<int32_t>(shown.width) ||
        bottom > static_cast<int32_t>(shown.height) ||
        shown.rgb.size() < static_cast<std::size_t>(shown.width) * shown.height * 3U)
        return std::nullopt;

    LargeSlider made;
    made.op.kind = DrawKind::sprite;
    made.op.x = left;
    made.op.y = top;
    made.op.width = static_cast<uint32_t>(right - left);
    made.op.height = static_cast<uint32_t>(bottom - top);
    made.op.pixels.reserve(static_cast<std::size_t>(made.op.width) * made.op.height * 4U);
    for (int32_t row = top; row < bottom; ++row)
        for (int32_t column = left; column < right; ++column) {
            const uint8_t* from = shown.rgb.data() + (static_cast<std::size_t>(row) * shown.width +
                                                      static_cast<std::size_t>(column)) *
                                                         3U;
            made.op.pixels.insert(made.op.pixels.end(), {from[0], from[1], from[2], 255});
        }

    const auto times = static_cast<int32_t>(scale);
    made.art.width = made.op.width * scale;
    made.art.height = made.op.height * scale;
    made.art.channels = 4;
    made.art.pixels.assign(static_cast<std::size_t>(made.art.width) * made.art.height * 4U, 0);
    LargeArt& art = made.art;

    // The channel: a steel frame round a dark well, with a rail along it.
    const int32_t x = (bar.rect.x - left) * times;
    const int32_t y = (bar.rect.y - top) * times;
    const int32_t width = bar.rect.width * times;
    const int32_t height = bar.rect.height * times;
    ramp(art, x, y, width, height, {12.0, 14.0, 16.0}, {12.0, 14.0, 16.0});
    ramp(art, x + 1, y + 1, width - 2, height - 2, {150.0, 156.0, 162.0}, {66.0, 70.0, 76.0});
    ramp(art, x + 3, y + 3, width - 6, height - 6, {8.0, 9.0, 11.0}, {18.0, 20.0, 23.0});
    const int32_t middle = y + height / 2;
    ramp(art, x + 5, middle - 2, width - 10, 4, {146.0, 152.0, 158.0}, {58.0, 62.0, 68.0});

    // The knob, where the game's own drawing puts its 10 columns.
    constexpr int32_t knob_columns = 10;
    const int32_t knob_at = std::min<int32_t>(bar.knob + 3, bar.rect.width - 1 - knob_columns - 2);
    const int32_t knob_x = x + std::max<int32_t>(knob_at, 0) * times;
    const int32_t knob_side = knob_columns * times;
    const int32_t knob_y = middle - knob_side / 2;
    const bool dull = bar.grayed;
    ramp(
        art, knob_x - 1, knob_y - 1, knob_side + 2, knob_side + 2, {6.0, 7.0, 8.0}, {6.0, 7.0, 8.0}
    );
    ramp(
        art,
        knob_x,
        knob_y,
        knob_side,
        knob_side,
        dull ? Colour{120.0, 124.0, 128.0} : Colour{214.0, 219.0, 224.0},
        {52.0, 55.0, 60.0}
    );
    ramp(
        art,
        knob_x + 2,
        knob_y + 2,
        knob_side - 4,
        knob_side - 4,
        dull ? Colour{92.0, 95.0, 99.0} : Colour{160.0, 166.0, 172.0},
        dull ? Colour{70.0, 73.0, 77.0} : Colour{104.0, 109.0, 115.0}
    );
    for (const int32_t groove : {-3, 0, 3})
        ramp(
            art,
            knob_x + knob_side / 2 + groove,
            knob_y + 5,
            1,
            knob_side - 10,
            {48.0, 51.0, 55.0},
            {48.0, 51.0, 55.0}
        );

    for (const bool forward : {false, true}) {
        const auto& arrow = forward ? bar.forward_arrow : bar.back_arrow;
        if (arrow.width > 2 && arrow.height > 4)
            arrow_head(
                art,
                (arrow.x - left) * times,
                (arrow.y - top) * times,
                arrow.width * times,
                arrow.height * times,
                forward
            );
    }
    return made;
}

namespace {

/// Returns a fixed share, 0 to 1, for a place: the same every time it is drawn.
double speck(uint32_t x, uint32_t y, uint32_t seed) noexcept {
    uint32_t bits = x * 0x9e3779b9U + y * 0x85ebca6bU + seed * 0xc2b2ae35U;
    bits = (bits ^ (bits >> 15U)) * 0x2c1b3c6dU;
    bits = (bits ^ (bits >> 12U)) * 0x297a2d39U;
    return static_cast<double>((bits ^ (bits >> 15U)) & 0xffffU) / 65535.0;
}

/// Returns a smooth share, 0 to 1: specks `size` pixels apart run together.
double stain(uint32_t x, uint32_t y, double size, uint32_t seed) noexcept {
    const double across = x / size;
    const double down = y / size;
    const auto column = static_cast<uint32_t>(across);
    const auto row = static_cast<uint32_t>(down);
    const auto eased = [](double part) { return part * part * (3.0 - 2.0 * part); };
    const double right = eased(across - column);
    const double low = eased(down - row);
    const double upper =
        speck(column, row, seed) * (1.0 - right) + speck(column + 1U, row, seed) * right;
    const double under =
        speck(column, row + 1U, seed) * (1.0 - right) + speck(column + 1U, row + 1U, seed) * right;
    return upper * (1.0 - low) + under * low;
}

/// Returns a pixel of the lamps' channel: steel worn bright on its corners,
/// pitted, and rusted in patches.
///
/// @param rim the pixel's distance from the row's edge, under 6
/// @param upper whether the nearest edge is the top or the left one
Colour worn_steel(uint32_t x, uint32_t y, int32_t rim, bool upper) noexcept {
    if (rim == 0)
        return {10.0, 11.0, 12.0};
    double steel = 72.0;
    if (rim < 3)
        steel = upper ? 124.0 : 56.0;
    else if (rim == 5)
        steel = upper ? 22.0 : 88.0;
    steel += (speck(x, y, 1) - 0.5) * 20.0 + (stain(x, y, 23.0, 2) - 0.5) * 44.0;
    if (rim < 3 && speck(x / 5U, y, 3) > 0.93)
        steel += 38.0;
    if (speck(x / 2U, y / 2U, 4) > 0.965)
        steel *= 0.42;
    const double rust =
        std::clamp(
            (stain(x, y, 31.0, 5) - 0.66) * 1.9 + (stain(x, y, 5.0, 13) - 0.5) * 0.5, 0.0, 0.5
        ) *
        (stain(x, y, 31.0, 5) > 0.6 ? 1.0 : 0.0);
    return {
        steel * (1.0 - rust) + 98.0 * rust,
        steel * 1.02 * (1.0 - rust) + 56.0 * rust,
        steel * 1.05 * (1.0 - rust) + 30.0 * rust
    };
}

constexpr int32_t lamp_width = 14;

/// Where a pixel lies on a lamp, and which lamp.
struct LampPlace {
    uint32_t x = 0;     ///< in the row
    uint32_t y = 0;     ///< in the row
    uint32_t lamp = 0;  ///< from the left, from 0
    int32_t column = 0; ///< in the lamp
    int32_t row = 0;    ///< in the lamp
    int32_t rows = 1;   ///< the lamp's height
    bool lit = false;
};

/// Returns a pixel of a lamp: a bulb behind old glass, dirty in its corners
/// and along its bottom, scratched here and there, no two alike.
Colour old_lamp(const LampPlace& at, const Colour& glass) noexcept {
    const double across = (at.column + 0.5) / lamp_width * 2.0 - 1.0;
    const double down = (at.row + 0.5) / at.rows * 2.0 - 1.0;
    const double age = speck(at.lamp, 0, 7);
    const double corner =
        std::min(across * across * across * across + down * down * down * down, 1.0);
    const double grime = std::clamp(
        0.10 + 0.36 * corner + 0.16 * std::max(down, 0.0) +
            (stain(at.x, at.y, 6.0, 8) - 0.45) * (0.5 + 0.4 * age),
        0.0,
        0.78
    );
    const double fleck = (speck(at.x, at.y, 9) - 0.5) * 0.12;
    const bool scratched = speck(at.lamp, 1, 10) > 0.62 &&
                           (at.column + at.row / 2 + static_cast<int32_t>(age * 9.0)) % 13 == 0 &&
                           speck(at.x, at.y / 3U, 11) > 0.3;
    Colour pixel{};
    if (at.lit) {
        const double bulb = std::exp(-(across * across * 1.1 + (down + 0.1) * (down + 0.1) * 1.3));
        const double burn = 0.80 + 0.26 * speck(at.lamp, 2, 12);
        const Colour dirt{30.0, 25.0, 16.0};
        for (std::size_t index = 0; index < 3; ++index) {
            const double hot = glass[index] + (255.0 - glass[index]) * 0.42 * bulb * bulb;
            pixel[index] = hot * (0.42 + 0.66 * bulb) * burn * (1.0 - grime + fleck) +
                           dirt[index] * grime * 0.8;
            if (scratched)
                pixel[index] = pixel[index] * 0.72 + 44.0;
        }
    } else {
        const double dull = (27.0 - 9.0 * down) * (1.0 - grime * 0.6) * (1.0 + fleck * 2.0) +
                            (scratched ? 15.0 : 0.0);
        pixel = {dull * 1.02, dull * 1.01, dull * 0.96};
    }
    // The lens stands a little proud: a lit upper lip, a dark lower one, and
    // its corners rounded off.
    const bool side = at.column == 0 || at.column == lamp_width - 1;
    const bool end = at.row == 0 || at.row == at.rows - 1;
    if (side && end)
        return {8.0, 8.0, 9.0};
    if (side || end) {
        const bool upper = at.row == 0 || at.column == 0;
        for (double& value : pixel)
            value = value * (upper ? 0.62 : 0.34) + (upper ? 16.0 : 2.0);
    } else if (at.row == 1 && at.column > 2 && at.column < lamp_width - 3) {
        for (double& value : pixel)
            value = value * 0.9 + 20.0;
    }
    return pixel;
}

} // namespace

LargeArt lamp_row(
    uint32_t width, uint32_t height, uint32_t percent, std::array<uint8_t, 3> colour, uint32_t which
) {
    constexpr int32_t lamp_pitch = 18;
    constexpr int32_t lamp_top = 9;
    LargeArt art;
    if (width < 64 || height < 24 || width > most_side || height > most_side)
        return art;
    art.width = width;
    art.height = height;
    art.channels = 3;
    art.pixels.assign(static_cast<std::size_t>(width) * height * 3U, 0);
    const auto wide = static_cast<int32_t>(width);
    const auto tall = static_cast<int32_t>(height);
    const int32_t lamps = (wide - 16) / lamp_pitch;
    const int32_t first = (wide - lamps * lamp_pitch + lamp_pitch - lamp_width) / 2;
    const int32_t lit = (lamps * static_cast<int32_t>(std::min(percent, 100U)) + 50) / 100;
    // The game's colour is a plain one: aged glass is a duller shade of it.
    const double grey = (colour[0] + colour[1] + colour[2]) / 3.0;
    Colour glass{};
    for (std::size_t index = 0; index < 3; ++index)
        glass[index] = (colour[index] * 0.86 + grey * 0.14) * 0.94;

    uint8_t* out = art.pixels.data();
    for (int32_t y = 0; y < tall; ++y)
        for (int32_t x = 0; x < wide; ++x, out += 3) {
            const auto column = static_cast<uint32_t>(x);
            const auto row = static_cast<uint32_t>(y);
            const int32_t rim = std::min({x, y, wide - 1 - x, tall - 1 - y});
            const int32_t along = std::max(x - first, 0);
            const int32_t lamp = along / lamp_pitch;
            LampPlace at;
            // Each row is worn in its own places.
            at.x = column + which * 977U;
            at.y = row;
            at.lamp = static_cast<uint32_t>(lamp) + which * 41U;
            at.column = along - lamp * lamp_pitch;
            at.row = y - lamp_top;
            at.rows = tall - 2 * lamp_top;
            at.lit = lamp < lit;
            Colour pixel{};
            if (rim < 6) {
                pixel = worn_steel(at.x, row, rim, y == rim || x == rim);
            } else if (x >= first && lamp < lamps && at.column < lamp_width && at.row >= 0 &&
                       at.row < at.rows) {
                pixel = old_lamp(at, glass);
            } else {
                // The well between the lamps catches the light of a lit one.
                const double dust = 9.0 + speck(at.x, row, 6) * 6.0;
                for (std::size_t index = 0; index < 3; ++index)
                    pixel[index] = dust + (x >= first && at.lit ? glass[index] * 0.10 : 0.0);
            }
            for (std::size_t index = 0; index < 3; ++index)
                out[index] = channel(pixel[index]);
        }
    return art;
}

LargeArt side_plates(const LargeArt& plate, uint32_t width, uint32_t height) {
    LargeArt made;
    if (plate.width == 0 || plate.height == 0 || plate.channels < 3 || width == 0 || height == 0 ||
        width > most_side / 2U || height > most_side ||
        plate.pixels.size() < static_cast<std::size_t>(plate.width) * plate.height * plate.channels)
        return made;
    const auto mirrored = [](uint32_t at, uint32_t size) {
        const uint32_t turn = at % (size * 2U);
        return turn < size ? turn : size * 2U - 1U - turn;
    };
    made.width = width * 2U;
    made.height = height;
    made.channels = 3;
    made.pixels.assign(static_cast<std::size_t>(made.width) * height * 3U, 0);
    for (uint32_t row = 0; row < height; ++row) {
        const uint32_t from_row = mirrored(row, plate.height);
        for (uint32_t out = 0; out < width; ++out) {
            // `out` counts from the menu's edge outwards, on both sides.
            const uint32_t from_column = mirrored(out, plate.width);
            const uint8_t* from =
                plate.pixels.data() +
                (static_cast<std::size_t>(from_row) * plate.width + from_column) * plate.channels;
            const double away = static_cast<double>(out) / static_cast<double>(width);
            const double light = 0.95 - 0.45 * away;
            std::array<double, 3> pixel{
                from[0] * light * 1.04, from[1] * light, from[2] * light * 0.92
            };
            // The steel edge: a dark joint against the menu, a lit bevel, a
            // plain face, and the shadow it throws on the plate.
            if (out < 2)
                pixel = {6.0, 7.0, 8.0};
            else if (out < 4)
                pixel = {112.0, 115.0, 117.0};
            else if (out < 11)
                pixel = {58.0, 60.0, 62.0};
            else if (out < 13)
                pixel = {24.0, 25.0, 26.0};
            else if (out < 27)
                for (double& value : pixel)
                    value *= 0.35 + 0.65 * static_cast<double>(out - 13U) / 14.0;
            const std::size_t line = static_cast<std::size_t>(row) * made.width;
            for (const std::size_t at :
                 {line + (width - 1U - out), line + static_cast<std::size_t>(width) + out})
                for (std::size_t index = 0; index < 3; ++index)
                    made.pixels[at * 3U + index] = channel(pixel[index]);
        }
    }
    return made;
}

} // namespace oa::ui::frontend_renderer
