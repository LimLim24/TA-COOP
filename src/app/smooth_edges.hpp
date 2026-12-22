// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Smooth edges in a web browser: the battlefield's own drawing caught on its
// way to the window, and put there with its edges smoothed by the graphics
// card, by multisampling or by a pass over the finished picture (FXAA).
#pragma once

#include "oa/platform/app_loop.hpp"

#include <SDL3/SDL.h>
#include <cstdint>

namespace oa::app::smooth_edges {

/// How edges are smoothed. The values are the ones the page's script reads.
enum class Mode : uint8_t {
    off,
    msaa, ///< each pixel's edges covered by the card's samples
    fxaa, ///< edges found in the finished picture and blended along
};

/// Whether this build smooths edges this way: a web browser's, in place of
/// drawing the battlefield several times larger.
inline constexpr bool built = oa::platform::loop_returns_between_turns;

#if defined(__EMSCRIPTEN__)
/// Asks for the graphics context smoothing needs, WebGL 2, before the
/// window is made.
///
/// @param flags the window's flags
/// @return the flags to make it with, which keep the context asked for
[[nodiscard]] SDL_WindowFlags ask_for_context(SDL_WindowFlags flags);

/// Begins catching what is drawn to the window. Nothing is caught when the
/// context cannot smooth, and drawing goes on as without it.
///
/// @param renderer the window's renderer
/// @param mode how edges are smoothed
/// @return true when end() is to be called
[[nodiscard]] bool begin(SDL_Renderer* renderer, Mode mode);

/// Ends the catching and puts a part of what was caught in the window,
/// smoothed. The rest of the window stays as it was.
///
/// @param renderer the window's renderer
/// @param part the part, in the window's pixels
void end(SDL_Renderer* renderer, const SDL_Rect& part);
#else
/// Nothing to ask for: this build smooths no edges this way.
[[nodiscard]] inline SDL_WindowFlags ask_for_context(SDL_WindowFlags flags) {
    return flags;
}

/// Catches nothing: this build smooths no edges this way.
[[nodiscard]] inline bool begin(SDL_Renderer* /*renderer*/, Mode /*mode*/) {
    return false;
}

/// Puts nothing in the window: nothing was caught.
inline void end(SDL_Renderer* /*renderer*/, const SDL_Rect& /*part*/) {
}
#endif

} // namespace oa::app::smooth_edges
