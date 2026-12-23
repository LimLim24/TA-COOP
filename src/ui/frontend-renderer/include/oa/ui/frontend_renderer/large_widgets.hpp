// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

/// @file
/// Parts of the menus drawn larger without a picture of their own: the
/// sliders, the loading screen's lamps, and the plates beside a menu
/// narrower than the window.

#pragma once

#include "oa/ui/frontend_renderer/large_frame.hpp"
#include "oa/ui/gui_input/scroll_bar.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace oa::ui::frontend_renderer {

/// A slider as drawn, and the same slider larger.
struct LargeSlider {
    DrawOp op;    ///< the slider's pixels in the frame it was drawn in
    LargeArt art; ///< the slider larger, clear round its arrows
};

/// Draws a slider that lies on its side larger, from its place and its knob.
///
/// @param shown the frame the slider was drawn in
/// @param bar the slider, bound
/// @param scale how many times larger, 2 or more
/// @return the slider; nullopt for a hidden or upright bar, or one that is
///     not wholly inside the frame
[[nodiscard]] std::optional<LargeSlider>
large_slider(const Surface& shown, const gui_input::ScrollBar& bar, uint32_t scale);

/// Draws one row of the loading screen's lamps larger: a steel channel with
/// lamps in it, lit from the left, all of them old: dirty, scratched and
/// rusted, no two alike.
///
/// @param width the row's width, in the larger frame's pixels
/// @param height the row's height, in the larger frame's pixels
/// @param percent how much of the row is lit, 0 to 100
/// @param colour the lit lamps' colour
/// @param which the row's number, so that no two rows are worn alike
/// @return the row, opaque, of three channels; empty when it is too small to draw
[[nodiscard]] LargeArt lamp_row(
    uint32_t width,
    uint32_t height,
    uint32_t percent,
    std::array<uint8_t, 3> colour,
    uint32_t which = 0
);

/// Draws the plates that fill the window on both sides of a menu narrower
/// than it: dark armour, a steel edge against the menu, darker outwards.
///
/// @param plate the armour, of at least three channels, repeated mirrored
/// @param width one side's width, in pixels
/// @param height their height, in pixels
/// @return the left side's plate with the right side's to its right, twice
///     `width` wide, of three channels; empty for an empty plate or size
[[nodiscard]] LargeArt side_plates(const LargeArt& plate, uint32_t width, uint32_t height);

} // namespace oa::ui::frontend_renderer
