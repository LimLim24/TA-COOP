// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Optional world effects between Full's GPU draw and its interface overlays.
#pragma once

#include "oa/platform/app_loop.hpp"

#include <SDL3/SDL.h>
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace oa::app::full_effects {

/// Reusable upload of the processed battlefield, released before its renderer.
struct Upload {
    SDL_Texture* texture{}; ///< RGBA streaming texture
    int width{};            ///< allocated columns
    int height{};           ///< allocated rows
    /// Releases the reusable upload texture.
    ~Upload();
    Upload() = default;
    Upload(const Upload&) = delete;
    Upload& operator=(const Upload&) = delete;
    /// Releases the texture and its recorded dimensions.
    void reset() noexcept;
};

/// The falloff lights are drawn through, a picture on the card, released before its renderer.
struct LightFalloff {
    /// The square of one less the squared distance from the centre, in radii.
    SDL_Texture* texture{};
    /// Releases the picture.
    ~LightFalloff();
    LightFalloff() = default;
    LightFalloff(const LightFalloff&) = delete;
    LightFalloff& operator=(const LightFalloff&) = delete;
    /// Releases the picture; the next frame with a light makes it again.
    void reset() noexcept;
};

/// One part of a light: a rectangle of the light's square, in its radii from its centre.
struct LightPart {
    float centre_x{}; ///< the light's centre, in the area's pixels
    float centre_y{};
    float radius_x{1}; ///< its radii, in those pixels
    float radius_y{1};
    float left{-1}; ///< the part's edges, -1 to 1 across and down the light
    float top{-1};
    float right{1};
    float bottom{1};
    float red{}; ///< the channel shares added at the centre, 1 for 255 steps
    float green{};
    float blue{};
    /// The share of the light at the part's corners: top left, top right, bottom left, bottom right.
    std::array<float, 4> share{1, 1, 1, 1};
};

/// Where the battlefield lies in what is drawn into.
struct Placement {
    SDL_Rect area{};  ///< the battlefield, in the target's pixels
    float origin_x{}; ///< battlefield coordinate of the area's first pixel
    float origin_y{};
    float scale_x{1}; ///< target pixels per battlefield layout pixel
    float scale_y{1};
};

/// Whether the card draws the effects' light itself and heat distortion,
/// which alone needs the world read back, is left out. In a web browser a
/// readback holds the page's own thread until the browser's graphics process
/// has caught up with every command before it, for longer than the rest of
/// the frame takes.
inline constexpr bool card_draws_light = oa::platform::loop_returns_between_turns;

/// Adds lights to the world the card drew, on the card alone: nothing is
/// read back, and no pixel is worked out by the processor.
///
/// @param renderer renderer holding the completed world
/// @param falloff the falloff's picture, made the first time
/// @param battlefield window layout rectangle, excluding interface strips
/// @param moved_target zoomed-out world target, or null for the window
/// @param moved_factor target pixels per layout pixel; the target has a one-pixel border
/// @param final_target the texture the window's frame is presented into, or null for the window
/// @param gather lists the lights' parts for a placement
/// @return empty on success, otherwise the SDL failure
std::string add_light(
    SDL_Renderer* renderer,
    LightFalloff& falloff,
    const SDL_Rect& battlefield,
    SDL_Texture* moved_target,
    uint32_t moved_factor,
    SDL_Texture* final_target,
    const std::function<std::vector<LightPart>(const Placement&)>& gather
);

/// Mutable RGBA pixels and their mapping to battlefield layout coordinates.
struct Pixels {
    std::span<uint8_t> bytes;
    uint32_t width{};
    uint32_t height{};
    uint32_t pitch{};
    float origin_x{}; ///< battlefield coordinate of the first output pixel
    float origin_y{};
    float scale_x{1}; ///< output pixels per battlefield layout pixel
    float scale_y{1};
    int row_offset{}; ///< cropped rows relative to the complete battlefield readback
};

/// What a pass needs of the world the card drew.
enum class Pass : uint8_t {
    /// The world's own pixels, which heat distortion moves: they are read
    /// back, processed and drawn back in place. The readback waits for the
    /// card to finish drawing the world, supersampled or not.
    world,
    /// Light alone, which only adds to the world: `process` paints it over
    /// opaque black and the card adds the result to the world, which is
    /// never read back. Adding is exact: a channel the processor would have
    /// raised by whole steps, clamped at 255, is raised by the same steps.
    light,
};

/// Reads and processes only the battlefield, restoring window and target state.
///
/// A failure leaves the world as the card drew it: nothing is drawn over it
/// unless the processed pixels were uploaded whole.
///
/// @param renderer renderer holding the completed world
/// @param upload reusable output texture
/// @param battlefield window layout rectangle, excluding interface strips
/// @param moved_target zoomed-out world target, or null for the window
/// @param moved_factor target pixels per layout pixel; the target has a one-pixel border
/// @param process compositor called before the processed pixels are uploaded
/// @param effect_bounds optional affected rectangle in battlefield coordinates, including sampling margin
/// @param fits the memory guard, asked for the bytes the readback and its
///        conversion, or the light pass's layer, and a grown upload hold
///        together before any is made; empty allows every size
/// @param final_target the texture the window's frame is presented into, or null for the window
/// @param pass whether the world is read back and drawn back, or only added to
/// @return empty on success, otherwise the SDL failure or the guard's refusal
std::string compose(
    SDL_Renderer* renderer,
    Upload& upload,
    const SDL_Rect& battlefield,
    SDL_Texture* moved_target,
    uint32_t moved_factor,
    const std::function<void(const Pixels&)>& process,
    const SDL_FRect* effect_bounds = nullptr,
    const std::function<bool(uint64_t bytes)>& fits = {},
    SDL_Texture* final_target = nullptr,
    Pass pass = Pass::world
);

} // namespace oa::app::full_effects
