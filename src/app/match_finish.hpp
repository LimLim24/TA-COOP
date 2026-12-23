// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "oa/ui/frontend_renderer/large_frame.hpp"
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace oa::app::match_finish {
namespace ui_art = oa::ui::frontend_renderer;

/// A fixed fleck pattern in plate coordinates keeps the metal still on a moving panel.
inline int grain(uint32_t x, uint32_t y) {
    uint32_t bits = x * 0x9e3779b9U + y * 0x85ebca6bU;
    bits = (bits ^ (bits >> 16U)) * 0x7feb352dU;
    return static_cast<int>((bits ^ (bits >> 15U)) & 15U) - 7;
}

/// Temper the silver face while keeping the inset letters, lamps and bevel contrast.
inline void steel(uint8_t* rgb, uint32_t x, uint32_t y) {
    const int light = std::max({rgb[0], rgb[1], rgb[2]});
    const int dark = std::min({rgb[0], rgb[1], rgb[2]});
    if (light < 42 || light - dark > 36 || ui_art::lettering_yellow(rgb[0], rgb[1], rgb[2]))
        return;
    const int wear = grain(x, y) + grain(x / 6U, y) / 2;
    const int value = std::max(5, (rgb[0] + 2 * rgb[1] + rgb[2]) * 3 / 20 + wear);
    rgb[0] = static_cast<uint8_t>(value - 4);
    rgb[1] = static_cast<uint8_t>(value);
    rgb[2] = static_cast<uint8_t>(value + 5);
}

/// Keep one enlargement per drawing site while the source pixels stay the same.
struct Enlargement {
    std::vector<uint8_t> source;
    ui_art::LargeArt picture;
    uint32_t factor = 0;

    /// Redraw only when the dimensions, scale or artwork change.
    const ui_art::LargeArt&
    get(std::vector<uint8_t> rgba, uint32_t width, uint32_t height, uint32_t scale, bool gold) {
        if (factor != scale || picture.width != width * scale || picture.height != height * scale ||
            source != rgba || was_gold != gold) {
            picture = gold ? ui_art::golden_lettering(rgba, width, height, scale)
                           : ui_art::enlarged_pixels(rgba, width, height, scale);
            source = std::move(rgba);
            factor = scale;
            was_gold = gold;
        }
        return picture;
    }

    bool was_gold = false;
};

/// Blend a larger title or caption at its original pen and clip against the paint target.
inline void lettering(
    ui_art::Surface& target, const ui_art::LargeArt& art, int left, int top, int width, int height
) {
    if (width <= 0 || height <= 0 || art.width == 0 || art.height == 0 || art.channels != 4)
        return;
    const bool exact =
        art.width == static_cast<uint32_t>(width) && art.height == static_cast<uint32_t>(height);
    for (int y = std::max(0, -top); y < std::min(height, static_cast<int>(target.height) - top);
         ++y) {
        const auto sy = exact ? static_cast<uint64_t>(y)
                              : (static_cast<uint64_t>(2 * y + 1) * art.height) /
                                    (2U * static_cast<uint32_t>(height));
        for (int x = std::max(0, -left); x < std::min(width, static_cast<int>(target.width) - left);
             ++x) {
            const auto sx = exact ? static_cast<uint64_t>(x)
                                  : (static_cast<uint64_t>(2 * x + 1) * art.width) /
                                        (2U * static_cast<uint32_t>(width));
            const auto* ink = art.pixels.data() + (sy * art.width + sx) * 4U;
            if (!ink[3])
                continue;
            auto* out = target.rgb.data() + (static_cast<std::size_t>(top + y) * target.width +
                                             static_cast<uint32_t>(left + x)) *
                                                3U;
            for (int c = 0; c < 3; ++c)
                out[c] =
                    static_cast<uint8_t>((ink[c] * ink[3] + out[c] * (255 - ink[3]) + 127) / 255);
        }
    }
}
} // namespace oa::app::match_finish
