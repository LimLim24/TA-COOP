// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// SDL output textures, viewport sizing and frame presentation.
#include "mod_install_watch.hpp"
#include "window_live_size.hpp"
#include "oa/platform/app_loop.hpp"
#include "oa/app/frame_coordinates.hpp"
#include "oa/app/window_surface.hpp"
#include "oa/app/runtime.hpp"
#include "match_finish.hpp"
#include "oa/platform/screen_reader.hpp"
#include "photo_state.hpp"
#include "oa/app/game_directory.hpp"
#include "graphics_report.hpp"
#include "oa_layer.hpp"
#include "pad_state.hpp"
#include "render_host.hpp"
#include "render_state.hpp"
#include "render_run.hpp"
#include "oa/app/input_hints.hpp"
#include "phone_hud.hpp"
#include "touch_layer.hpp"
#include "xrgb_conversion.hpp"
#include "oa/base/float_precision.hpp"
#include "oa/platform/machine.hpp"
#include "oa/present/world_renderer/world_camera.hpp"
#include "oa/ui/frontend_dialogs.hpp"
#include "oa/ui/frontend_renderer/large_widgets.hpp"
#include "oa/ui/hud/shape_cues.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cfenv>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace oa::app {
namespace {

[[nodiscard]] int64_t elapsed_since(std::chrono::steady_clock::time_point since) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now() - since
    )
        .count();
}

/// Tells whether a resize is waiting to be handled.
///
/// A size the game has not handled yet is still delivered as that resize,
/// so laying the match out for it early is the same scale, and is not a
/// size that arrived with no resize at all.
///
/// @return true when a resize or a pixel-size change is queued
[[nodiscard]] bool resize_event_waiting() {
    SDL_Event waiting{};
    if (SDL_PeepEvents(
            &waiting, 1, SDL_PEEKEVENT, SDL_EVENT_WINDOW_RESIZED, SDL_EVENT_WINDOW_RESIZED
        ) > 0)
        return true;
    return SDL_PeepEvents(
               &waiting,
               1,
               SDL_PEEKEVENT,
               SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED,
               SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED
           ) > 0;
}

} // namespace

void Runtime::ensure_texture(int width, int height) {
    if (frontend_texture_.ensure(
            sdl_.renderer,
            front_end_layer_format(),
            width,
            height,
            render_texture_limit(),
            SDL_BLENDMODE_NONE
        ) ||
        output_texture_w_ != width || output_texture_h_ != height) {
        output_texture_w_ = width;
        output_texture_h_ = height;
    }
}

SDL_Point Runtime::match_canvas_point() const {
    // On a window at native density a layout pixel is a window point, which
    // logical presentation stretches over the display's pixels, so the
    // processor lays out and draws what it does on any other window of that
    // size; elsewhere a layout pixel is a window pixel.
    int width = kCanvasWidth;
    int height = kCanvasHeight;
    if (sdl_.window != nullptr) {
        if (native_density_window())
            SDL_GetWindowSize(sdl_.window, &width, &height);
        else
            SDL_GetWindowSizeInPixels(sdl_.window, &width, &height);
    }
    // Full screen on the desktop's mode at a screen size of its own draws
    // the match at that size.
    const SDL_Point scaled = scaled_frame_size();
    if (scaled.x > 0 && scaled.y > 0)
        return scaled;
    return {width, height};
}

void Runtime::sync_live_window_size() {
    if (sdl_.window == nullptr)
        return;
    const SDL_WindowFlags flags = SDL_GetWindowFlags(sdl_.window);
    // Full screen and a maximised or minimised window report their own size
    // as they change; asking again would move a window the player placed.
    if ((flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED)) != 0)
        return;
    int live_width = 0;
    int live_height = 0;
    if (!platform_window_content_size(sdl_.window, live_width, live_height))
        return;
    if (live_width == nudged_window_width_ && live_height == nudged_window_height_)
        return;
    int taken_width = 0;
    int taken_height = 0;
    SDL_GetWindowSize(sdl_.window, &taken_width, &taken_height);
    if (live_width == taken_width && live_height == taken_height)
        return;
    std::cout << "open-annihilation: the window is " << live_width << 'x' << live_height
              << " and had been taken as " << taken_width << 'x' << taken_height << '\n';
    // Asked once for this size, whether or not the window took it, so a size
    // it refuses is not asked again every frame.
    nudged_window_width_ = live_width;
    nudged_window_height_ = live_height;
    std::ignore = SDL_SetWindowSize(sdl_.window, live_width, live_height);
}

void Runtime::follow_window_output() {
    if (sdl_.renderer == nullptr)
        return;
    sync_live_window_size();
    if (screen_ != Screen::match)
        return;
    const SDL_Point canvas = match_canvas_point();
    if (canvas.x <= 0 || canvas.y <= 0)
        return;
    if (canvas.x == followed_canvas_width_ && canvas.y == followed_canvas_height_)
        return;
    // A resize still waiting is handled in its turn. A layout that is not
    // this window, with no resize waiting, was taken from an earlier size.
    if ((match_layout_.width != canvas.x || match_layout_.height != canvas.y) &&
        !resize_event_waiting()) {
        int window_width = 0;
        int window_height = 0;
        if (sdl_.window != nullptr)
            SDL_GetWindowSize(sdl_.window, &window_width, &window_height);
        std::cout << "open-annihilation: the match was laid out at " << match_layout_.width << 'x'
                  << match_layout_.height << " for a " << window_width << 'x' << window_height
                  << " window\n";
    }
    apply_output_mode();
}

void Runtime::apply_output_mode() {
    if (sdl_.renderer == nullptr)
        return;
    if (screen_ == Screen::match) {
        const bool native_density = native_density_window();
        const SDL_Point canvas = match_canvas_point();
        int width = canvas.x;
        int height = canvas.y;
        // The window's size in points, from which the layout's density, its
        // safe area and (with touch controls) its device class come; none
        // without a window.
        int window_width = 0, window_height = 0;
        if (sdl_.window != nullptr)
            SDL_GetWindowSize(sdl_.window, &window_width, &window_height);
        // Full screen on the desktop's mode at a screen size of its own
        // draws the match at that size, laid out as a window of it, and
        // scales the frame to the screen.
        const SDL_Point scaled = scaled_frame_size();
        oa::ui::display_layout::Insets safe{};
        if (scaled.x > 0 && scaled.y > 0) {
            width = window_width = scaled.x;
            height = window_height = scaled.y;
        } else {
            safe = window_safe_insets();
        }
        scaled_frame_width_ = scaled.x;
        scaled_frame_height_ = scaled.y;
        const auto laid_out = match_layout_;
        // The play layout at this size. Photo mode shows the battlefield
        // alone, and keeps this play layout to put back on leaving, so a
        // resize does not restore the size the window had on entering.
        auto play_layout =
            make_window_match_layout(width, height, window_width, window_height, safe);
        // The side column narrows to the game's tallest unit page; a phone
        // layout has none.
        play_layout = oa::ui::display_layout::fit_side_column(play_layout, side_column_page_rows());
        // ui.resource-panel's clock line may need the chrome smaller.
        play_layout = make_room_for_clock_line(play_layout);
        // A replay shows no top bar under every player or the whole map.
        play_layout = drop_replay_top_bar(play_layout);
        if (photo_mode()) {
            photo_->layout = play_layout;
            match_layout_ = oa::ui::display_layout::make_battlefield_layout(width, height);
        } else {
            match_layout_ = play_layout;
        }
        // On a phone the HUD's pieces are placed for this canvas.
        refresh_placed_hud_regions();
        // On a screen of another size the pointer's place is known again
        // only once SDL reports it.
        if (match_layout_.width != laid_out.width || match_layout_.height != laid_out.height)
            match_pointer_known_ = false;
        // The size just laid out, so a later frame lays out only when the
        // window's size is no longer this one.
        followed_canvas_width_ = width;
        followed_canvas_height_ = height;
        try {
            // A scaled frame is letterboxed, or held in whole steps, as Menu
            // scaling holds the menus' frame.
            if (scaled_frame_width_ > 0
                    ? !set_frame_presentation(
                          sdl_.renderer, menu_scaling(), match_layout_.width, match_layout_.height
                      )
                    : !SDL_SetRenderLogicalPresentation(
                          sdl_.renderer,
                          match_layout_.width,
                          match_layout_.height,
                          native_density ? SDL_LOGICAL_PRESENTATION_STRETCH
                                         : SDL_LOGICAL_PRESENTATION_DISABLED
                      ))
                throw_present_error("SDL logical presentation");
            // The standard tier draws the scaled frame's layers with the
            // frame's filter, found now, before any frame begins.
            scaled_frame_mode_ = scaled_frame_width_ > 0
                                     ? standard_frame_scale_mode(match_layout_.width)
                                     : SDL_SCALEMODE_NEAREST;
            // A match never draws the front end's texture: beyond the
            // renderer's limit it is not made at the window's size at all.
            const auto limit = render_texture_limit();
            if (limit != 0 && (static_cast<uint32_t>(match_layout_.width) > limit ||
                               static_cast<uint32_t>(match_layout_.height) > limit)) {
                frontend_texture_.reset();
                output_texture_w_ = 0;
                output_texture_h_ = 0;
            } else {
                ensure_texture(match_layout_.width, match_layout_.height);
            }
        } catch (const PresentError& error) {
            note_present_error(error.what(), false);
        }
    } else {
        // The load and save dialogs and the in-game briefing keep the size of the
        // frame they are drawn over, and the end screen the match's size while
        // it darkens the match's last frame.
        match_layout_ = {};
        match_pointer_known_ = false;
        followed_canvas_width_ = 0;
        followed_canvas_height_ = 0;
        scaled_frame_width_ = 0;
        scaled_frame_height_ = 0;
        scaled_frame_mode_ = SDL_SCALEMODE_NEAREST;
        int width = kCanvasWidth, height = kCanvasHeight;
        if (const auto* parent = panel_parent(); parent != nullptr) {
            width = static_cast<int>(parent->width);
            height = static_cast<int>(parent->height);
        } else if (const auto* battlefield = end_screen_battlefield_size()) {
            width = battlefield->width;
            height = battlefield->height;
        }
        try {
            if (!set_frame_presentation(sdl_.renderer, menu_scaling(), width, height))
                throw_present_error("SDL logical presentation");
            ensure_texture(width, height);
        } catch (const PresentError& error) {
            note_present_error(error.what(), false);
        }
    }
}

[[nodiscard]] float Runtime::match_zoom() const {
    return match_zoom_;
}

[[nodiscard]] int Runtime::visible_map_width() const {
    return std::max(
        1,
        static_cast<int>(std::lround(
            static_cast<double>(match_layout_.battlefield_width()) /
            static_cast<double>(match_zoom())
        ))
    );
}

[[nodiscard]] int Runtime::visible_map_height() const {
    return std::max(
        1,
        static_cast<int>(std::lround(
            static_cast<double>(match_layout_.battlefield_height()) /
            static_cast<double>(match_zoom())
        ))
    );
}

[[nodiscard]] oa::present::world_renderer::BattlefieldViewport
Runtime::live_viewport(int32_t camera_x, int32_t camera_y) const {
    return {
        camera_x,
        camera_y,
        match_layout_.left,
        match_layout_.top,
        static_cast<uint32_t>(match_layout_.battlefield_width()),
        static_cast<uint32_t>(match_layout_.battlefield_height()),
        static_cast<uint32_t>(match_layout_.width),
        static_cast<uint32_t>(match_layout_.height),
        match_zoom()
    };
}

WorldScaling Runtime::world_scaling() const {
    // The Full tier draws at the zoom with no split: the card draws the
    // terrain, and the processor the rest over it, in screen pixels at the
    // zoom, as the standard tier plans its frame. The far view is drawn at
    // the zoom with no split in every tier, by the processor.
    if (!scene_draw_scale_ && (full_presentation() || far_view_frame()) && screen_ == Screen::match)
        return oa::app::world_scaling(
            match_zoom(),
            match_layout_.battlefield_width(),
            match_layout_.battlefield_height(),
            std::nullopt
        );
    // The accelerated presentation draws at its own draw scale, within its
    // budget; a check's draw scale, and every other frame, as before. The
    // megamap covers the battlefield it opens over, so a frame under it
    // draws at the zoom and the megamap is presented 1:1, never through the
    // card's magnification of a scene it hides.
    if (!scene_draw_scale_ && accelerated_presentation() && screen_ == Screen::match &&
        !megamap_shown())
        return accelerated_world_scaling(
            match_zoom(),
            match_layout_.battlefield_width(),
            match_layout_.battlefield_height(),
            accelerated_.rung.budget,
            accelerated_.rung.magnify
        );
    return oa::app::world_scaling(
        match_zoom(),
        match_layout_.battlefield_width(),
        match_layout_.battlefield_height(),
        scene_draw_scale_
    );
}

void Runtime::initialize_sdl() {
    // Touch controls on from the start read fingers and the pen with their
    // own hints; a desktop without them keeps SDL's.
    if (touch_controls_active())
        oa::app::set_input_hints();
    if (sdl_.window == nullptr || sdl_.renderer == nullptr) {
        if (!SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1"))
            throw std::runtime_error("SDL mouse focus click-through hint was rejected");
        // Closing the window reaches the game as a close request, which a
        // running match answers with its surrender confirmation, rather than
        // as a quit SDL adds on its own.
        if (!SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0"))
            throw std::runtime_error("SDL last-window quit hint was rejected");
        if (!SDL_Init(SDL_INIT_VIDEO))
            throw std::runtime_error(std::string("SDL_Init: ") + SDL_GetError());
        // Sound starts on its own, as in main.cpp: without a sound driver the
        // game plays silently.
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
            std::cerr << "warning: sound is not available: " << SDL_GetError() << '\n';
        start_gamepad_subsystem();
        watch_opened_files();
        // A window the runtime makes itself has no renderer host, and opens
        // at the window system's density.
        oa::platform::screen_reader::Preference reader_mode =
            oa::platform::screen_reader::Preference::automatic;
        {
            static const std::string reader_key{oa::platform::screen_reader::preference_key};
            const auto reader = preference_values_.find(reader_key);
            if (reader != preference_values_.end())
                reader_mode = oa::platform::screen_reader::preference_of(reader->second);
        }
        sdl_.window = SDL_CreateWindow(
            "Open Annihilation",
            kDefaultWindowWidth,
            kDefaultWindowHeight,
            screen_reader_window_flags(
                game_window_flags(options_.start_full_screen, false),
                screen_reader_hides_window(reader_mode)
            )
        );
        if (sdl_.window == nullptr)
            throw std::runtime_error(std::string("SDL_CreateWindow: ") + SDL_GetError());
        attach_screen_reader_and_show(sdl_.window, reader_mode);
        sdl_.renderer = SDL_CreateRenderer(sdl_.window, nullptr);
        if (sdl_.renderer == nullptr)
            throw std::runtime_error(std::string("SDL_CreateRenderer: ") + SDL_GetError());
        // A window this runtime made itself still takes a check's pixel density.
        apply_asked_pixel_density(sdl_.window);
        const auto facts = report_game_renderer(sdl_.renderer);
        take_renderer_names(facts.renderer, stats_adapter_name(facts));
        oa::base::float_precision::restore_program_float_control();
    }
    apply_output_mode();
    load_game_cursors();
    install_engine_settings_menu_item();
    // A renderer made here starts without Vertical sync, as every renderer does.
    apply_vertical_sync();
}

bool Runtime::take_full_screen_event(const SDL_Event& event) {
    const bool key_event = event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP;
    // Loading and a movie hand the event here without the run's feed. The
    // layout's chord is known only after that feed. A key the bindings hold
    // back is not the switch until they admit it; its release is still taken,
    // so a held chord's key can come up.
    if (key_event && !match_key_already_fed_ && feed_input_actions(event) &&
        event.type == SDL_EVENT_KEY_DOWN)
        return false;
    const oa::ui::key_bindings::ActionEvent* full_screen = fired_action("ui.full-screen");
    const bool switch_chord = event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
                              full_screen != nullptr &&
                              full_screen->phase == oa::ui::key_bindings::Phase::pressed;
    return oa::app::take_full_screen_event(sdl_.window, full_screen_switch_, event, switch_chord);
}

void Runtime::trace_window(std::string_view reason) {
    if (!options_.trace_input || sdl_.window == nullptr)
        return;
    SDL_Window* const window = sdl_.window;
    WindowTrace trace{};
    trace.reason = reason;
    // A value SDL cannot read stays 0, and the line shows it so.
    std::ignore = SDL_GetWindowPosition(window, &trace.window.x, &trace.window.y);
    std::ignore = SDL_GetWindowSize(window, &trace.window.w, &trace.window.h);
    std::ignore = SDL_GetWindowSizeInPixels(window, &trace.pixel_width, &trace.pixel_height);
    trace.display = SDL_GetDisplayForWindow(window);
    if (trace.display != 0) {
        std::ignore = SDL_GetDisplayBounds(trace.display, &trace.bounds);
        std::ignore = SDL_GetDisplayUsableBounds(trace.display, &trace.usable);
    }
    trace.scale = SDL_GetWindowDisplayScale(window);
    trace.flags = SDL_GetWindowFlags(window);
    trace.exclusive = SDL_GetWindowFullscreenMode(window) != nullptr;
    if (const SDL_Rect* held = SDL_GetWindowMouseRect(window); held != nullptr)
        trace.mouse_rect = *held;
    std::ignore = SDL_GetGlobalMouseState(&trace.pointer_x, &trace.pointer_y);
    std::cerr << window_trace_line(trace) << '\n';
}

void Runtime::take_full_screen_switch(const FullScreenSwitch& full_screen) noexcept {
    full_screen_switch_ = full_screen;
}

void Runtime::take_renderer_names(std::string driver, std::string adapter) {
    renderer_driver_ = std::move(driver);
    renderer_adapter_ = std::move(adapter);
}

void Runtime::ensure_streaming_texture(
    SDL_Texture*& texture,
    SDL_PixelFormat format,
    int width,
    int height,
    int& stored_w,
    int& stored_h
) {
    if (texture != nullptr && texture->format == format && stored_w == width && stored_h == height)
        return;
    // The old texture is forgotten before the new one is made, so that a
    // failure leaves none to draw, upload into or destroy again.
    if (texture != nullptr)
        SDL_DestroyTexture(texture);
    texture = nullptr;
    stored_w = 0;
    stored_h = 0;
    auto* made =
        SDL_CreateTexture(sdl_.renderer, format, SDL_TEXTUREACCESS_STREAMING, width, height);
    if (made == nullptr)
        throw_present_error("SDL_CreateTexture");
    // An opaque layer in an alpha format is drawn with no blending, which
    // SDL turns on for alpha formats.
    if (SDL_ISPIXELFORMAT_ALPHA(format) && !SDL_SetTextureBlendMode(made, SDL_BLENDMODE_NONE)) {
        SDL_DestroyTexture(made);
        throw_present_error("SDL texture blend");
    }
    if (!SDL_SetTextureScaleMode(made, SDL_SCALEMODE_NEAREST)) {
        SDL_DestroyTexture(made);
        throw_present_error("SDL texture scale");
    }
    // Nothing draws what the card's memory held before the first upload.
    if (!clear_streaming_texture(made)) {
        SDL_DestroyTexture(made);
        throw_present_error("SDL_LockTexture");
    }
    texture = made;
    stored_w = width;
    stored_h = height;
}

namespace {

/// Returns SDL's pixel format for a layer's format.
///
/// @param format the layer's format
/// @return SDL's format
SDL_PixelFormat sdl_format(render_policy::LayerFormat format) noexcept {
    switch (format) {
    case render_policy::LayerFormat::rgb24:
        return SDL_PIXELFORMAT_RGB24;
    case render_policy::LayerFormat::xrgb8888:
        return SDL_PIXELFORMAT_XRGB8888;
    case render_policy::LayerFormat::rgb565:
        return SDL_PIXELFORMAT_RGB565;
    case render_policy::LayerFormat::argb8888:
        return SDL_PIXELFORMAT_ARGB8888;
    }
    return SDL_PIXELFORMAT_XRGB8888;
}

} // namespace

SDL_PixelFormat Runtime::opaque_layer_format() const {
    if (render_run_)
        return sdl_format(render_run_->host->opaque_format());
    if (sdl_.renderer == nullptr || sdl_.window == nullptr)
        return SDL_PIXELFORMAT_XRGB8888;
    const char* name = SDL_GetRendererName(sdl_.renderer);
    const bool software = name != nullptr && std::strcmp(name, SDL_SOFTWARE_RENDERER) == 0;
    return software && SDL_GetWindowPixelFormat(sdl_.window) == SDL_PIXELFORMAT_RGB565
               ? SDL_PIXELFORMAT_RGB565
               : SDL_PIXELFORMAT_XRGB8888;
}

SDL_PixelFormat Runtime::loading_layer_format() const {
    return render_run_ ? sdl_format(render_run_->host->layer_formats().loading)
                       : SDL_PIXELFORMAT_XRGB8888;
}

SDL_PixelFormat Runtime::front_end_layer_format() const {
    return render_run_ ? sdl_format(render_run_->host->layer_formats().front_end)
                       : SDL_PIXELFORMAT_RGB24;
}

uint32_t Runtime::render_texture_limit() const {
    return render_run_ ? render_run_->host->texture_limit() : 0;
}

namespace {

/// Which frame a streaming texture holds since upload_rgb24_frame last
/// uploaded into it. It is kept among the texture's properties, so that it
/// goes with the texture: a texture made again, at a new size or after the
/// device went, starts without one and is uploaded whole. The frame's
/// pixels are not kept: the caller's frame before the next one stands for
/// them.
struct UploadedFrame {
    uint64_t frame{};  ///< the caller's number for the frame
    uint32_t width{};  ///< the surface's pixels in a row
    uint32_t height{}; ///< its rows
    /// The display gamma the texture's pixels went through; unset for a
    /// gamma of 1.
    std::optional<std::array<uint8_t, 256>> gamma;
    /// The bands of xrgb_band_rows rows that differ from the frame before,
    /// one entry a band.
    std::vector<uint8_t> changed;
};

/// The name of the texture property that holds its UploadedFrame.
constexpr const char* uploaded_frame_property = "oa.uploaded_rgb24_frame";

/// Lets a texture's UploadedFrame go with the texture's properties.
///
/// @param value the UploadedFrame
void free_uploaded_frame(void*, void* value) {
    delete static_cast<UploadedFrame*>(value);
}

} // namespace

void Runtime::upload_rgb24_frame(
    SDL_Texture* texture,
    const renderer::Surface& source,
    uint64_t frame,
    const renderer::Surface* before
) {
    if (texture == nullptr || source.rgb.empty())
        return;
    const auto* gamma = gamma_identity_ ? nullptr : &gamma_table_;
    // XRGB8888 and ARGB8888 take the same opaque words.
    const bool rgb565 = texture->format == SDL_PIXELFORMAT_RGB565;
    const SDL_PropertiesID properties = SDL_GetTextureProperties(texture);
    auto* uploaded = properties != 0
                         ? static_cast<UploadedFrame*>(
                               SDL_GetPointerProperty(properties, uploaded_frame_property, nullptr)
                           )
                         : nullptr;
    const std::size_t row_bytes = static_cast<std::size_t>(source.width) * 3U;
    // The frame before stands for what the texture holds when the texture
    // holds that frame, through the same gamma, and it is the source's size.
    const bool follows =
        uploaded != nullptr && before != nullptr && uploaded->frame + 1U == frame &&
        uploaded->width == source.width && uploaded->height == source.height &&
        before->width == source.width && before->height == source.height &&
        before->rgb.size() == source.rgb.size() && source.rgb.size() >= row_bytes * source.height &&
        uploaded->gamma.has_value() == (gamma != nullptr) &&
        (gamma == nullptr || *uploaded->gamma == *gamma);
    if (!follows) {
        void* pixels = nullptr;
        int pitch = 0;
        if (!SDL_LockTexture(texture, nullptr, &pixels, &pitch))
            throw_present_error("SDL_LockTexture");
        (rgb565 ? convert_rgb24_rgb565 : convert_rgb24_xrgb)(
            source.rgb.data(),
            source.width,
            source.height,
            static_cast<uint8_t*>(pixels),
            static_cast<std::size_t>(pitch),
            gamma,
            draw_pool_.get()
        );
        SDL_UnlockTexture(texture);
        if (properties == 0)
            return;
        if (uploaded == nullptr) {
            uploaded = new UploadedFrame;
            if (!SDL_SetPointerPropertyWithCleanup(
                    properties, uploaded_frame_property, uploaded, free_uploaded_frame, nullptr
                ))
                // SDL let the record go already; every upload stays whole.
                return;
        }
        uploaded->frame = frame;
        uploaded->width = source.width;
        uploaded->height = source.height;
        uploaded->gamma.reset();
        if (gamma != nullptr)
            uploaded->gamma = *gamma;
        uploaded->changed.assign(
            platform::job_pool::bands_of_rows(source.height, xrgb_band_rows), 0
        );
        return;
    }
    // Only the bands that differ from the frame before, which the texture
    // holds, are uploaded, a run of neighbouring bands at once.
    find_changed_rgb24_bands(
        source.rgb.data(), before->rgb.data(), source.width, source.height, uploaded->changed
    );
    const auto bands = static_cast<uint32_t>(uploaded->changed.size());
    for (uint32_t band = 0; band < bands;) {
        if (uploaded->changed[band] == 0) {
            ++band;
            continue;
        }
        uint32_t end = band + 1;
        while (end < bands && uploaded->changed[end] != 0)
            ++end;
        const uint32_t first_row = band * xrgb_band_rows;
        const uint32_t end_row = std::min(source.height, end * xrgb_band_rows);
        const SDL_Rect rows{
            0,
            static_cast<int>(first_row),
            static_cast<int>(source.width),
            static_cast<int>(end_row - first_row)
        };
        void* pixels = nullptr;
        int pitch = 0;
        if (!SDL_LockTexture(texture, &rows, &pixels, &pitch))
            throw_present_error("SDL_LockTexture");
        const uint8_t* from = source.rgb.data() + static_cast<std::size_t>(first_row) * row_bytes;
        (rgb565 ? convert_rgb24_rgb565 : convert_rgb24_xrgb)(
            from,
            source.width,
            end_row - first_row,
            static_cast<uint8_t*>(pixels),
            static_cast<std::size_t>(pitch),
            gamma,
            draw_pool_.get()
        );
        SDL_UnlockTexture(texture);
        band = end;
    }
    uploaded->frame = frame;
}

void Runtime::upload_rgb24_tiles(
    TiledTexture& texture, const renderer::Surface& source, const std::array<uint8_t, 256>* gamma
) {
    if (source.rgb.empty() || static_cast<int>(source.width) != texture.width() ||
        static_cast<int>(source.height) != texture.height())
        return;
    const auto convert = texture.format() == SDL_PIXELFORMAT_RGB565 ? convert_rgb24_rgb565_rect
                                                                    : convert_rgb24_xrgb_rect;
    const auto rgb_pitch = static_cast<std::size_t>(source.width) * 3U;
    texture.upload([&](const SDL_Rect& part, uint8_t* pixels, int pitch) {
        convert(
            source.rgb.data() + static_cast<std::size_t>(part.y) * rgb_pitch +
                static_cast<std::size_t>(part.x) * 3U,
            rgb_pitch,
            static_cast<uint32_t>(part.w),
            static_cast<uint32_t>(part.h),
            pixels,
            static_cast<std::size_t>(pitch),
            gamma,
            draw_pool_.get()
        );
    });
}

void Runtime::destroy_match_layer_textures() {
    if (match_hud_tex_ != nullptr) {
        SDL_DestroyTexture(match_hud_tex_);
        match_hud_tex_ = nullptr;
    }
    match_world_tex_.reset();
    if (turned_world_tex_ != nullptr)
        SDL_DestroyTexture(turned_world_tex_);
    turned_world_tex_ = nullptr;
    turned_world_source_ = nullptr;
    if (match_cursor_tex_ != nullptr) {
        SDL_DestroyTexture(match_cursor_tex_);
        match_cursor_tex_ = nullptr;
    }
    match_dialog_tex_.reset();
    if (match_dialog_side_tex_ != nullptr) {
        SDL_DestroyTexture(match_dialog_side_tex_);
        match_dialog_side_tex_ = nullptr;
    }
    if (oa_layer_)
        oa_layer_->destroy_textures();
    // The touch layer's texture goes with them; the next present makes it again.
    TouchDrawAccess::forget_textures(*this);
    match_dialog_side_tex_w_ = match_dialog_side_tex_h_ = 0;
    match_hud_tex_w_ = match_hud_tex_h_ = 0;
    match_cursor_tex_w_ = match_cursor_tex_h_ = 0;
}

void Runtime::release_renderer_textures() {
    destroy_match_layer_textures();
    if (indexed_output_.texture != nullptr)
        SDL_DestroyTexture(indexed_output_.texture);
    indexed_output_.texture = nullptr;
    indexed_output_.width = 0;
    indexed_output_.height = 0;
    frontend_texture_.reset();
}

std::array<Runtime::HudStrip, 4> Runtime::match_hud_strips() const {
    const int left = match_layout_.left;
    // The bars run from the column's edge to the window's right edge at
    // their scale, over as many source columns as that width holds, the
    // last cut by the window's edge: past 640 on the layer on a window
    // wider than the interface, where extend_match_bars continues their
    // art (no more than the layer holds).
    int bar_w = match_layout_.bar_width();
    int bar_columns = match_layout_.bar_columns();
    if (const auto held = static_cast<int>(match_hud_cpu_.width) - kBattlefieldLeft;
        bar_columns > held) {
        bar_columns = std::max(0, held);
        bar_w = static_cast<int>(std::lround(bar_columns * match_layout_.scale));
    }
    // The side column is drawn at its own scale, the chrome's unless the
    // game's tallest unit page narrows it (display_layout::fit_side_column):
    // its 128 columns then fill its width exactly.
    const double column_scale =
        match_layout_.column_narrowed() ? match_layout_.column_scale : match_layout_.scale;
    const auto canvas = [column_scale](int source) {
        return static_cast<int>(std::lround(source * column_scale));
    };
    // A unit's page past 480 rows grows the HUD; the side column then shows
    // those rows too, at the column's scale.
    int column_rows = kCanvasHeight;
    int column_height =
        match_layout_.column_narrowed() ? canvas(kCanvasHeight) : match_layout_.hud_height;
    const auto rows = static_cast<int>(match_hud_cpu_.height);
    if (rows > kCanvasHeight) {
        column_rows = rows;
        column_height = std::min(match_layout_.height, canvas(rows));
    }
    // A page taller than the column, which only a page the game's tallest
    // did not count can be: the column shows the rows above its panel, and
    // the page, whole, is scaled down under them to the column's last row.
    HudStrip page{};
    if (const auto scale = match_side_page_scale();
        scale.scaled() && scale.top + scale.authored_rows <= rows) {
        const int top = canvas(scale.top);
        const int bottom = canvas(scale.top + scale.shown_rows);
        const int page_left = canvas(scale.left);
        const int page_columns = kBattlefieldLeft - scale.left;
        column_rows = scale.top;
        column_height = top;
        page = {
            scale.left,
            scale.top,
            page_columns,
            scale.authored_rows,
            page_left,
            top,
            canvas(scale.left + scale.to_column(page_columns)) - page_left,
            std::min(match_layout_.height, bottom) - top
        };
    }
    return {{
        {0, 0, kBattlefieldLeft, column_rows, 0, 0, left, column_height},
        {kBattlefieldLeft, 0, bar_columns, kBattlefieldTop, left, 0, bar_w, match_layout_.top},
        {kBattlefieldLeft,
         kCanvasHeight - kBattlefieldBottom,
         bar_columns,
         kBattlefieldBottom,
         left,
         match_layout_.bottom_bar_y(),
         bar_w,
         match_layout_.bottom},
        page,
    }};
}

void Runtime::compose_match_layers(renderer::Surface& frame) {
    frame.width = static_cast<uint32_t>(match_layout_.width);
    frame.height = static_cast<uint32_t>(match_layout_.height);
    frame.rgb.assign(static_cast<std::size_t>(frame.width) * frame.height * 3U, 0);
    // Photo mode keeps the world and leaves the HUD layer empty.
    const bool photo_bare =
        photo_mode() && match_hud_cpu_.rgb.empty() && !match_world_cpu_.rgb.empty();
    if ((match_hud_cpu_.rgb.empty() || match_world_cpu_.rgb.empty()) && !photo_bare)
        return;
    if (!photo_bare)
        PhoneHudAccess::prepare_frame(*this);
    // In placed mode the HUD's pieces go over the full-bleed battlefield.
    // The strips repeat each pixel of the HUD layer (NEAREST) at every
    // scale, so that the frame holds the game's own colours, as a
    // screenshot, a film frame and the checks read them; the window filters
    // them as it presents them (present_match_layers).
    const bool placed = oa::ui::display_layout::placed_mode(match_layout_);
    if (!placed && !photo_bare)
        for (const auto& strip : match_hud_strips())
            if (strip.w > 0 && strip.h > 0 && strip.source_w > 0 && strip.source_h > 0)
                scale_blit(
                    frame,
                    match_hud_cpu_,
                    strip.x,
                    strip.y,
                    strip.w,
                    strip.h,
                    strip.source_x,
                    strip.source_y,
                    strip.source_w,
                    strip.source_h
                );
    blit_rect(
        frame,
        match_world_cpu_,
        match_layout_.left,
        match_layout_.top,
        0,
        0,
        static_cast<int>(match_world_cpu_.width),
        static_cast<int>(match_world_cpu_.height)
    );
    if (placed && !photo_bare)
        PhoneHudAccess::blit_regions(*this, frame);
    if (!photo_bare && !match_dialog_side_.rgb.empty() && placed_panel_area())
        blit_rect(
            frame,
            match_dialog_side_,
            match_dialog_side_at_.x,
            match_dialog_side_at_.y,
            0,
            0,
            static_cast<int>(match_dialog_side_.width),
            static_cast<int>(match_dialog_side_.height)
        );
}

void Runtime::compose_match_frame(renderer::Surface& frame) {
    compose_match_layers(frame);
    const bool photo_bare =
        photo_mode() && match_hud_cpu_.rgb.empty() && !match_world_cpu_.rgb.empty();
    if ((match_hud_cpu_.rgb.empty() || match_world_cpu_.rgb.empty()) && !photo_bare)
        return;
    const auto pixels = static_cast<std::size_t>(frame.width) * frame.height;
    apply_gamma_rgb(frame.rgb.data(), pixels, 3);
    // The touch controls go over the world and the HUD, under the settings
    // and the dialogs; the placed regions over the touch controls' sheets.
    // Photo mode draws the photo line over the battlefield and nothing else.
    if (!photo_bare) {
        compose_touch_layer(frame);
        compose_placed_hud_regions(frame);
    }
    oa_layer().compose_match(frame);
    if (photo_bare)
        return;
    if (!match_use_layers_ || oa::ui::frontend_dialogs::dialog_count() == 0 ||
        match_dialog_rgba_.size() != pixels * 4U)
        return;
    for (std::size_t i = 0; i < pixels; ++i) {
        const auto* source = match_dialog_rgba_.data() + i * 4U;
        const unsigned alpha = source[3];
        auto* target = frame.rgb.data() + i * 3U;
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const unsigned shown =
                gamma_identity_ ? source[channel] : gamma_table_[source[channel]];
            target[channel] =
                static_cast<uint8_t>((shown * alpha + target[channel] * (255U - alpha)) / 255U);
        }
    }
}

bool Runtime::compose_match_dialog_layer() {
    if (oa::ui::frontend_dialogs::dialog_count() == 0)
        return false;
    if (match_hud_ && !match_hud_->layout.gadgets.empty()) {
        const auto& root = match_hud_->layout.gadgets.front().common;
        oa::ui::frontend_dialogs::dialog_shade_below(
            match_hud_cpu_, root.x, root.y, root.width, root.height, match_palette_
        );
    }
    oa::ui::frontend_dialogs::dialog_draw_layer(
        static_cast<uint32_t>(match_layout_.width),
        static_cast<uint32_t>(match_layout_.height),
        match_dialog_rgba_
    );
    match_dialog_tex_.ensure(
        sdl_.renderer,
        SDL_PIXELFORMAT_RGBA32,
        match_layout_.width,
        match_layout_.height,
        render_texture_limit(),
        SDL_BLENDMODE_BLEND
    );
    const uint8_t* dialog_pixels = match_dialog_rgba_.data();
    std::vector<uint8_t> corrected;
    if (!gamma_identity_) {
        corrected = match_dialog_rgba_;
        apply_gamma_rgb(corrected.data(), corrected.size() / 4U, 4);
        dialog_pixels = corrected.data();
    }
    match_dialog_tex_.update(dialog_pixels, match_layout_.width * 4, 4);
    return true;
}

void Runtime::present_photo_world() {
    if (sdl_.renderer == nullptr)
        return;
    // A look is painted after the player's gamma, into a copy. The card's
    // picture is not used: a turned frame kept on the card has not been
    // filtered, and the processor buffer of that frame is only the key.
    const bool looked = photo_look_active();
    if (looked && !refresh_photo_look_cpu())
        return;
    // A held picture is the copy stamped into the processor buffer. The
    // card's live picture would reframe it, so it is not used while held.
    // Otherwise a turned frame the card keeps is drawn from the card, as
    // play draws it. The processor buffer of that frame is only the overlay
    // canvas, filled with the key, so uploading it leaves the window black.
    SDL_Texture* const card_world =
        looked || photo_picture_held() ? nullptr : compose_turned_overlay();
    const renderer::Surface& world_source = looked ? photo_look_cpu_ : match_world_cpu_;
    if (card_world == nullptr && world_source.rgb.empty())
        return;
    const auto frame_format = opaque_layer_format();
    const auto upload_start = std::chrono::steady_clock::now();
    int world_width = static_cast<int>(world_source.width);
    int world_height = static_cast<int>(world_source.height);
    if ((world_width <= 0 || world_height <= 0) && card_world != nullptr) {
        world_width = card_world->w;
        world_height = card_world->h;
    }
    if (world_width <= 0 || world_height <= 0)
        return;
    if (card_world == nullptr) {
        match_world_tex_.ensure(
            sdl_.renderer,
            frame_format,
            world_width,
            world_height,
            render_texture_limit(),
            SDL_BLENDMODE_NONE
        );
        upload_rgb24_tiles(
            match_world_tex_, world_source, looked || gamma_identity_ ? nullptr : &gamma_table_
        );
    }
    const auto present_start = std::chrono::steady_clock::now();
    phase_times_.upload += elapsed_since(upload_start);
    if (!SDL_SetRenderDrawColor(sdl_.renderer, 0, 0, 0, 255) || !SDL_RenderClear(sdl_.renderer))
        throw_present_error("SDL_RenderClear");
    if (card_world != nullptr) {
        if (!SDL_SetTextureScaleMode(card_world, scaled_frame_mode_))
            std::ignore = SDL_SetTextureScaleMode(card_world, SDL_SCALEMODE_NEAREST);
    } else if (!match_world_tex_.set_scale_mode(scaled_frame_mode_)) {
        std::ignore = match_world_tex_.set_scale_mode(SDL_SCALEMODE_NEAREST);
    }
    const SDL_FRect world{
        static_cast<float>(match_layout_.left),
        static_cast<float>(match_layout_.top),
        static_cast<float>(world_width),
        static_cast<float>(world_height)
    };
    if (card_world == nullptr)
        match_world_tex_.draw(sdl_.renderer, nullptr, &world);
    else if (!SDL_RenderTexture(sdl_.renderer, card_world, nullptr, &world))
        throw_present_error("SDL_RenderTexture");
    finish_match_layers(frame_format, false, upload_start, present_start);
    if (scaled_frame_mode_ != SDL_SCALEMODE_NEAREST)
        std::ignore = match_world_tex_.set_scale_mode(SDL_SCALEMODE_NEAREST);
}

void Runtime::present_match_layers() {
    // A photo asked for as photo mode opened is taken once this present has
    // shown a photo-mode frame. The destructor runs on every return, and
    // not while a present error is leaving.
    struct PendingPhoto {
        Runtime& runtime;
        int exceptions{std::uncaught_exceptions()};

        ~PendingPhoto() {
            if (std::uncaught_exceptions() == exceptions)
                runtime.deliver_pending_photo();
        }
    } pending_photo{*this};

    if (match_world_cpu_.rgb.empty())
        return;
    if (match_hud_cpu_.rgb.empty()) {
        if (!photo_mode())
            return;
        // A held picture is the copy, not a new Full frame and not the card.
        if (photo_picture_held()) {
            present_photo_world();
            return;
        }
        // The accelerated tier's HUD texture is sized from the HUD layer.
        // An empty layer has no size, so photo mode presents the world
        // through the standard tier, or the Full tier when that draws it.
        if (accelerated_presentation() && !live_renderer_active()) {
            try {
                if (full_presentation() && present_full_match_layers(false))
                    return;
            } catch (const AccelerationError& error) {
                take_acceleration_error(error);
            }
        }
        present_photo_world();
        return;
    }
    PhoneHudAccess::prepare_frame(*this);
    const bool dialogs = compose_match_dialog_layer();
    if (accelerated_presentation() && !live_renderer_active()) {
        try {
            // The Full tier draws the battlefield on the card; a frame it
            // drops, or cannot draw, Basic presents, the world drawn again
            // as the standard tier draws it, since the frame's world layer
            // is the overlay canvas.
            if (full_presentation() && present_full_match_layers(dialogs))
                return;
            if (full_frame_drawn())
                ensure_screen_world();
            present_accelerated_match_layers(dialogs);
            return;
        } catch (const AccelerationError& error) {
            take_acceleration_error(error);
        }
    }
    const auto frame_format = opaque_layer_format();
    ensure_streaming_texture(
        match_hud_tex_,
        frame_format,
        static_cast<int>(match_hud_cpu_.width),
        static_cast<int>(match_hud_cpu_.height),
        match_hud_tex_w_,
        match_hud_tex_h_
    );
    // The HUD strips of a turned view the card keeps, which Legacy 3D and
    // Full 3D present here, are drawn by the chrome's filter, as those
    // renderers draw them over a view that is not turned; the standard
    // tier's by its filter for the HUD, found before any of the frame is
    // drawn. In placed mode the HUD's pieces are drawn after the world
    // (finish_match_layers).
    const bool placed = oa::ui::display_layout::placed_mode(match_layout_);
    bool card_hud = !placed && accelerated_presentation();
    if (card_hud) {
        try {
            ensure_hud_prescale(match_display_density());
        } catch (const AccelerationError& error) {
            take_acceleration_error(error);
            card_hud = false;
        }
    }
    const SDL_ScaleMode hud_mode =
        placed || card_hud ? SDL_SCALEMODE_NEAREST : standard_hud_scale_mode();
    const auto upload_start = std::chrono::steady_clock::now();
    // A turned frame the card keeps is drawn from the card, with what was
    // painted over it added there; any other battlefield is uploaded. A look
    // is uploaded from the filtered copy, which already carries the gamma.
    const bool looked = photo_look_active();
    if (looked && !refresh_photo_look_cpu())
        return;
    SDL_Texture* const card_world = looked ? nullptr : compose_turned_overlay();
    const renderer::Surface& world_source = looked ? photo_look_cpu_ : match_world_cpu_;
    if (card_world == nullptr)
        match_world_tex_.ensure(
            sdl_.renderer,
            frame_format,
            static_cast<int>(world_source.width),
            static_cast<int>(world_source.height),
            render_texture_limit(),
            SDL_BLENDMODE_NONE
        );
    upload_rgb24_frame(
        match_hud_tex_, match_hud_cpu_, accelerated_.hud_revision, &spare_match_hud_
    );
    if (card_world == nullptr)
        upload_rgb24_tiles(
            match_world_tex_, world_source, looked || gamma_identity_ ? nullptr : &gamma_table_
        );
    const auto present_start = std::chrono::steady_clock::now();
    phase_times_.upload += elapsed_since(upload_start);
    // The clear is the blank fill for strip area beyond the chrome's largest
    // (1280x1024) size: under the side column.
    if (!SDL_SetRenderDrawColor(sdl_.renderer, 0, 0, 0, 255) || !SDL_RenderClear(sdl_.renderer))
        throw_present_error("SDL_RenderClear");
    // The HUD strips take the HUD's filter, and a scaled frame's world the
    // frame's; a mode the texture refuses leaves it NEAREST.
    if (!SDL_SetTextureScaleMode(match_hud_tex_, hud_mode))
        std::ignore = SDL_SetTextureScaleMode(match_hud_tex_, SDL_SCALEMODE_NEAREST);
    if (card_world != nullptr) {
        if (!SDL_SetTextureScaleMode(card_world, scaled_frame_mode_))
            std::ignore = SDL_SetTextureScaleMode(card_world, SDL_SCALEMODE_NEAREST);
    } else if (!match_world_tex_.set_scale_mode(scaled_frame_mode_)) {
        std::ignore = match_world_tex_.set_scale_mode(SDL_SCALEMODE_NEAREST);
    }
    if (card_hud) {
        try {
            draw_accelerated_hud_strips();
        } catch (const AccelerationError& error) {
            // The strips are drawn again as the standard tier draws them.
            take_acceleration_error(error);
            card_hud = false;
        }
    }
    if (!placed && !card_hud)
        for (const auto& strip : match_hud_strips()) {
            if (strip.w <= 0 || strip.h <= 0 || strip.source_w <= 0 || strip.source_h <= 0)
                continue;
            const SDL_FRect source{
                static_cast<float>(strip.source_x),
                static_cast<float>(strip.source_y),
                static_cast<float>(strip.source_w),
                static_cast<float>(strip.source_h)
            };
            const SDL_FRect destination{
                static_cast<float>(strip.x),
                static_cast<float>(strip.y),
                static_cast<float>(strip.w),
                static_cast<float>(strip.h)
            };
            if (!SDL_RenderTexture(sdl_.renderer, match_hud_tex_, &source, &destination))
                throw_present_error("SDL_RenderTexture");
        }
    const SDL_FRect world{
        static_cast<float>(match_layout_.left),
        static_cast<float>(match_layout_.top),
        static_cast<float>(world_source.width),
        static_cast<float>(world_source.height)
    };
    if (card_world == nullptr)
        match_world_tex_.draw(sdl_.renderer, nullptr, &world);
    else if (!SDL_RenderTexture(sdl_.renderer, card_world, nullptr, &world))
        throw_present_error("SDL_RenderTexture");
    finish_match_layers(frame_format, dialogs, upload_start, present_start);
    // Once the frame is presented the textures go back to NEAREST, as the
    // accelerated tier draws them.
    if (hud_mode != SDL_SCALEMODE_NEAREST)
        std::ignore = SDL_SetTextureScaleMode(match_hud_tex_, SDL_SCALEMODE_NEAREST);
    if (scaled_frame_mode_ != SDL_SCALEMODE_NEAREST)
        std::ignore = match_world_tex_.set_scale_mode(SDL_SCALEMODE_NEAREST);
}

void Runtime::finish_match_layers(
    SDL_PixelFormat frame_format,
    bool dialogs,
    std::chrono::steady_clock::time_point upload_start,
    std::chrono::steady_clock::time_point present_start
) {
    // A frame drawn again to be read back is read as the battlefield stands.
    if (accelerated_.reading_back)
        return;
    present_hud_large_frame();
    present_hd_minimap();
    // The layers laid out 1:1 reach the display's pixels on a window at
    // native density: NEAREST, but in the accelerated tier at a density
    // that is not a whole number.
    const SDL_ScaleMode one_to_one = one_to_one_scale_mode();
    // The touch controls go over the world and the HUD, under the dialogs;
    // the placed regions over the touch controls' sheets.
    present_touch_layer();
    present_placed_hud_regions();
    // A placed dialog's part over the side column goes over the HUD layer.
    if (!match_dialog_side_.rgb.empty() && placed_panel_area()) {
        ensure_streaming_texture(
            match_dialog_side_tex_,
            frame_format,
            static_cast<int>(match_dialog_side_.width),
            static_cast<int>(match_dialog_side_.height),
            match_dialog_side_tex_w_,
            match_dialog_side_tex_h_
        );
        upload_rgb24_frame(match_dialog_side_tex_, match_dialog_side_);
        const SDL_FRect side{
            static_cast<float>(match_dialog_side_at_.x),
            static_cast<float>(match_dialog_side_at_.y),
            static_cast<float>(match_dialog_side_.width),
            static_cast<float>(match_dialog_side_.height)
        };
        draw_one_to_one(sdl_.renderer, match_dialog_side_tex_, &side, one_to_one);
    }
    oa_layer().present(nullptr);
    if (dialogs)
        draw_one_to_one(sdl_.renderer, match_dialog_tex_, nullptr, nullptr, one_to_one);
    present_software_cursor(true);
    capture_render_target();
    if (render_fault_due(RenderFaultPoint::present))
        throw PresentError("injected present error");
    if (render_fault_due(RenderFaultPoint::float_state))
        std::fesetround(FE_TOWARDZERO);
    // In a browser SDL gives the page a turn inside every present, and the loop
    // gives it another at the end of its own turn: two waits for the screen in
    // each frame, which halve the frames a second. The loop's is enough here.
    // SDL's sleeps wait by the same hint, so it holds for this call alone.
    if constexpr (oa::platform::loop_returns_between_turns)
        SDL_SetHint(SDL_HINT_EMSCRIPTEN_ASYNCIFY, "0");
    const bool presented = SDL_RenderPresent(sdl_.renderer);
    if constexpr (oa::platform::loop_returns_between_turns)
        SDL_ResetHint(SDL_HINT_EMSCRIPTEN_ASYNCIFY);
    if (!presented)
        note_present_refused("SDL_RenderPresent");
    oa::base::float_precision::restore_program_float_control();
    phase_times_.present += elapsed_since(present_start);
    const auto present_ns = static_cast<uint64_t>(elapsed_since(upload_start));
    frame_pacing::note_frame_measure(frame_stats_, frame_pacing::FrameMeasure::present, present_ns);
    note_present_time(present_ns);
}

void Runtime::capture_render_target() {
    // A lost device has no picture to read.
    if (render_run_ && render_run_->device_lost)
        return;
    // Above the picture, the strip, the screens and the match's menu, and
    // under the badge. Hidden, this draws nothing and leaves the renderer.
    if (oa_layer_)
        oa_layer_->present_family_ring();
    // After the frame, before it is shown, on the front end and in a match.
    // With no client connected this draws nothing, so a frame that is not
    // driven is unchanged. The read below then includes the badge.
    oa_layer().present_mcp_badge();
    if (video_capture_)
        video_capture_->add_frame(sdl_.renderer);
    if (capture_frame_ == nullptr)
        return;
    // A check of the OA layer, whose screens and backdrop are drawn in the
    // window's own pixels, reads back the whole window on the front end, the
    // letterbox round the picture with it (OaLayer::read_whole_window).
    std::optional<RenderState> window_pixels;
    if (screen_ != Screen::match && oa_layer().reads_whole_window()) {
        window_pixels.emplace(sdl_.renderer);
        window_pixels->use_window_pixels();
    }
    SDL_Surface* target = SDL_RenderReadPixels(sdl_.renderer, nullptr);
    SDL_Surface* rgb =
        target != nullptr ? SDL_ConvertSurface(target, SDL_PIXELFORMAT_RGB24) : nullptr;
    SDL_DestroySurface(target);
    if (rgb == nullptr)
        throw_present_error("SDL_RenderReadPixels");
    const auto width = static_cast<std::size_t>(rgb->w);
    capture_frame_->width = static_cast<uint32_t>(rgb->w);
    capture_frame_->height = static_cast<uint32_t>(rgb->h);
    capture_frame_->rgb.resize(width * static_cast<std::size_t>(rgb->h) * 3U);
    for (int row = 0; row < rgb->h; ++row)
        std::memcpy(
            capture_frame_->rgb.data() + static_cast<std::size_t>(row) * width * 3U,
            static_cast<const uint8_t*>(rgb->pixels) +
                static_cast<std::ptrdiff_t>(row) * rgb->pitch,
            width * 3U
        );
    SDL_DestroySurface(rgb);
}

void Runtime::present_software_cursor(bool match_layers) {
    if (!cursors_loaded_ || cursor_image_ == nullptr || frame_without_cursor_)
        return;
    // A finger or a gamepad frames a photo with no cursor. A mouse keeps it.
    if (photo_hides_pointer())
        return;
    // A middle-click pan draws its own direction at the pointer. Photo mode
    // draws no marks, so its pointer stays.
    if (middle_pan_shows_direction() && !photo_mode())
        return;
    // With touch controls the cursor is hidden while no finger rests, or
    // lifted above the finger on the battlefield.
    float cursor_x = pointer_x_;
    float cursor_y = pointer_y_;
    if (const auto touch = touch_cursor(); touch.replaces_pointer) {
        if (!touch.visible)
            return;
        cursor_x = touch.x;
        cursor_y = touch.y;
    } else if (!pointer_shows_cursor())
        return;
    const auto rendered = oa::formats::gaf::render_normal(*cursor_image_);
    if (!rendered.ok())
        return;
    const auto& frame = *rendered.frame;
    // Cursor size draws the sprite that many times larger, its hot spot
    // still on the pointer's point.
    const int32_t size_percent = cursor_size_percent();
    const bool enlarged = size_percent > 100;
    const float size = static_cast<float>(size_percent) / 100.0F;
    // Above an OA screen the cursor is stamped into a texture the size of
    // the picture, at the same whole pixels as the cursor in the picture,
    // and enlarged with the picture, while the whole sprite sits inside that
    // picture. A texture of the cursor alone, scaled on its own rectangle,
    // does not land on those pixels. A sprite that crosses the picture, as
    // the pointer does over a footer in the letterbox, is drawn in the
    // window's own pixels on the rectangle the picture is drawn in. So is
    // an enlarged cursor, over an OA screen or not: its pixels are not the
    // picture's, so it is never stamped, and tick_and_draw_cursor left it
    // out of the picture.
    const bool front_end = !match_layers && screen_ != Screen::match;
    const bool over_layer = front_end && oa_layer().shows(false);
    const bool above_picture = over_layer || (front_end && enlarged);
    const int sprite_x = static_cast<int>(cursor_x) - frame.origin_x;
    const int sprite_y = static_cast<int>(cursor_y) - frame.origin_y;
    const bool stamp_in_picture = over_layer && !enlarged && sprite_x >= 0 && sprite_y >= 0 &&
                                  sprite_x + static_cast<int>(frame.width) <= output_texture_w_ &&
                                  sprite_y + static_cast<int>(frame.height) <= output_texture_h_;
    const int canvas_w = stamp_in_picture ? output_texture_w_ : static_cast<int>(frame.width);
    const int canvas_h = stamp_in_picture ? output_texture_h_ : static_cast<int>(frame.height);
    if (canvas_w <= 0 || canvas_h <= 0)
        return;
    if (match_cursor_tex_ == nullptr || match_cursor_tex_w_ != canvas_w ||
        match_cursor_tex_h_ != canvas_h) {
        if (match_cursor_tex_ != nullptr)
            SDL_DestroyTexture(match_cursor_tex_);
        match_cursor_tex_ = SDL_CreateTexture(
            sdl_.renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, canvas_w, canvas_h
        );
        if (match_cursor_tex_ == nullptr)
            return;
        // Unblended, the cursor would cover the battlefield with its clear
        // pixels; a texture that cannot blend is dropped as one that cannot
        // be made is, and the next frame tries again.
        if (!SDL_SetTextureBlendMode(match_cursor_tex_, SDL_BLENDMODE_BLEND)) {
            SDL_DestroyTexture(match_cursor_tex_);
            match_cursor_tex_ = nullptr;
            return;
        }
        match_cursor_tex_w_ = canvas_w;
        match_cursor_tex_h_ = canvas_h;
    }
    void* pixels = nullptr;
    int pitch = 0;
    if (!SDL_LockTexture(match_cursor_tex_, nullptr, &pixels, &pitch))
        return;
    const auto& pal = match_palette_.size() >= 1024 ? match_palette_ : resources_.gui_palette;
    const auto cursor_texel = [&frame, &pal](std::size_t offset) {
        if (offset >= frame.coverage.size() || frame.coverage[offset] == 0)
            return 0u;
        const auto pal_i = static_cast<std::size_t>(frame.pixels[offset]) * 4U;
        if (pal_i + 2 >= pal.size())
            return 0u;
        return 0xff000000u | (static_cast<uint32_t>(pal[pal_i]) << 16) |
               (static_cast<uint32_t>(pal[pal_i + 1]) << 8) | static_cast<uint32_t>(pal[pal_i + 2]);
    };
    if (stamp_in_picture) {
        for (int row = 0; row < canvas_h; ++row) {
            auto* dst = reinterpret_cast<uint32_t*>(
                static_cast<uint8_t*>(pixels) + static_cast<std::size_t>(row) * pitch
            );
            std::fill(dst, dst + canvas_w, 0u);
        }
        // The same whole pixels tick_and_draw_cursor writes into the picture.
        const int destination_x = sprite_x;
        const int destination_y = sprite_y;
        for (uint32_t row = 0; row < frame.height; ++row) {
            const int y = destination_y + static_cast<int>(row);
            if (y < 0 || y >= canvas_h)
                continue;
            auto* dst = reinterpret_cast<uint32_t*>(
                static_cast<uint8_t*>(pixels) + static_cast<std::size_t>(y) * pitch
            );
            for (uint32_t column = 0; column < frame.width; ++column) {
                const int x = destination_x + static_cast<int>(column);
                if (x < 0 || x >= canvas_w)
                    continue;
                dst[x] = cursor_texel(static_cast<std::size_t>(row) * frame.width + column);
            }
            if (!gamma_identity_)
                gamma_xrgb_row(dst, canvas_w, gamma_table_);
        }
    } else {
        for (uint32_t row = 0; row < frame.height; ++row) {
            auto* dst = reinterpret_cast<uint32_t*>(
                static_cast<uint8_t*>(pixels) + static_cast<std::size_t>(row) * pitch
            );
            for (uint32_t column = 0; column < frame.width; ++column)
                dst[column] = cursor_texel(static_cast<std::size_t>(row) * frame.width + column);
            if (!gamma_identity_)
                gamma_xrgb_row(dst, static_cast<int>(frame.width), gamma_table_);
        }
    }
    SDL_UnlockTexture(match_cursor_tex_);
    if (above_picture && !stamp_in_picture) {
        int logical_w = 0;
        int logical_h = 0;
        SDL_RendererLogicalPresentation presentation = SDL_LOGICAL_PRESENTATION_DISABLED;
        SDL_FRect reckoned{};
        if (SDL_GetRenderLogicalPresentation(
                sdl_.renderer, &logical_w, &logical_h, &presentation
            ) &&
            presentation != SDL_LOGICAL_PRESENTATION_DISABLED && logical_w > 0 && logical_h > 0 &&
            SDL_GetRenderLogicalPresentationRect(sdl_.renderer, &reckoned) && reckoned.w > 0.0F &&
            reckoned.h > 0.0F) {
            // The picture's filter, read before the window-pixel state drops
            // the logical presentation this lookup needs. An enlarged cursor
            // is sampled nearest-neighbour whatever the picture's is.
            const SDL_ScaleMode picture_mode =
                enlarged ? SDL_SCALEMODE_NEAREST : standard_frame_scale_mode(output_texture_w_);
            RenderState window_pixels(sdl_.renderer);
            window_pixels.use_window_pixels();
            const SDL_Rect picture = drawn_frame_rect(reckoned);
            const float scale_x = static_cast<float>(picture.w) / static_cast<float>(logical_w);
            const float scale_y = static_cast<float>(picture.h) / static_cast<float>(logical_h);
            // The sprite's corner, in the picture's pixels: the pointer's
            // whole pixel less the hot spot's distance from it, enlarged.
            const float sprite_left = static_cast<float>(static_cast<int>(cursor_x)) -
                                      static_cast<float>(frame.origin_x) * size;
            const float sprite_top = static_cast<float>(static_cast<int>(cursor_y)) -
                                     static_cast<float>(frame.origin_y) * size;
            const SDL_FRect outside{
                static_cast<float>(picture.x) + sprite_left * scale_x,
                static_cast<float>(picture.y) + sprite_top * scale_y,
                static_cast<float>(frame.width) * size * scale_x,
                static_cast<float>(frame.height) * size * scale_y
            };
            const bool filtered = picture_mode != SDL_SCALEMODE_NEAREST;
            if (filtered)
                std::ignore = SDL_SetTextureScaleMode(match_cursor_tex_, picture_mode);
            else
                std::ignore = SDL_SetTextureScaleMode(match_cursor_tex_, SDL_SCALEMODE_NEAREST);
            std::ignore = SDL_RenderTexture(sdl_.renderer, match_cursor_tex_, nullptr, &outside);
            if (filtered && SDL_GetVersion() < SDL_VERSIONNUM(3, 2, 10))
                std::ignore = SDL_FlushRenderer(sdl_.renderer);
            if (filtered)
                std::ignore = SDL_SetTextureScaleMode(match_cursor_tex_, SDL_SCALEMODE_NEAREST);
            return;
        }
    }
    if (stamp_in_picture) {
        // The picture's filter, over the picture's whole rectangle, so the
        // cursor enlarges as it does inside the picture.
        const SDL_ScaleMode mode = standard_frame_scale_mode(canvas_w);
        const bool filtered = mode != SDL_SCALEMODE_NEAREST;
        if (filtered)
            std::ignore = SDL_SetTextureScaleMode(match_cursor_tex_, mode);
        else
            std::ignore = SDL_SetTextureScaleMode(match_cursor_tex_, SDL_SCALEMODE_NEAREST);
        std::ignore = SDL_RenderTexture(sdl_.renderer, match_cursor_tex_, nullptr, nullptr);
        // An older SDL draws a queued texture with the scale mode it has
        // when the queue runs. Put NEAREST back only after this draw has run.
        if (filtered && SDL_GetVersion() < SDL_VERSIONNUM(3, 2, 10))
            std::ignore = SDL_FlushRenderer(sdl_.renderer);
        if (filtered)
            std::ignore = SDL_SetTextureScaleMode(match_cursor_tex_, SDL_SCALEMODE_NEAREST);
        return;
    }
    const SDL_FRect dest{
        cursor_x - static_cast<float>(frame.origin_x) * size,
        cursor_y - static_cast<float>(frame.origin_y) * size,
        static_cast<float>(frame.width) * size,
        static_cast<float>(frame.height) * size
    };
    SDL_ScaleMode kept_mode = SDL_SCALEMODE_NEAREST;
    const bool put_back = enlarged && SDL_GetTextureScaleMode(match_cursor_tex_, &kept_mode) &&
                          kept_mode != SDL_SCALEMODE_NEAREST;
    // On a window at native density, and over a scaled frame, the cursor
    // over the match goes to the display's pixels with the match's layers;
    // any other frame keeps SDL's LINEAR. An enlarged cursor is sampled
    // nearest-neighbour instead, and the texture's own mode put back after
    // the draw, so that going back to 100% draws as before. A mode the
    // texture refuses leaves it as it was.
    if (enlarged)
        std::ignore = SDL_SetTextureScaleMode(match_cursor_tex_, SDL_SCALEMODE_NEAREST);
    else if (native_density_window() || scaled_frame_width_ > 0)
        std::ignore = SDL_SetTextureScaleMode(
            match_cursor_tex_, match_layers ? one_to_one_scale_mode() : SDL_SCALEMODE_LINEAR
        );
    // A cursor the renderer refuses is missing from this frame alone: the
    // next frame draws it again.
    std::ignore = SDL_RenderTexture(sdl_.renderer, match_cursor_tex_, nullptr, &dest);
    if (put_back) {
        // An older SDL draws a queued texture with the scale mode it has
        // when the queue runs.
        if (SDL_GetVersion() < SDL_VERSIONNUM(3, 2, 10))
            std::ignore = SDL_FlushRenderer(sdl_.renderer);
        std::ignore = SDL_SetTextureScaleMode(match_cursor_tex_, kept_mode);
    }
}

bool Runtime::native_density_window() const noexcept {
    return sdl_.window != nullptr && at_native_density(SDL_GetWindowFlags(sdl_.window));
}

double Runtime::match_display_density() const {
    if (sdl_.renderer == nullptr || match_layout_.width <= 0)
        return 1.0;
    // A scaled frame covers the width it is presented at.
    if (scaled_frame_width_ > 0) {
        SDL_FRect area{};
        if (!SDL_GetRenderLogicalPresentationRect(sdl_.renderer, &area) || !(area.w > 0.0F))
            return 1.0;
        return static_cast<double>(area.w) / static_cast<double>(match_layout_.width);
    }
    if (!native_density_window())
        return 1.0;
    int output_width = 0;
    int output_height = 0;
    if (!SDL_GetRenderOutputSize(sdl_.renderer, &output_width, &output_height) || output_width <= 0)
        return 1.0;
    return static_cast<double>(output_width) / static_cast<double>(match_layout_.width);
}

SDL_ScaleMode Runtime::one_to_one_scale_mode() const {
    if (scaled_frame_width_ > 0 && !accelerated_presentation())
        return scaled_frame_mode_;
    if (!accelerated_presentation() || (!native_density_window() && scaled_frame_width_ <= 0))
        return SDL_SCALEMODE_NEAREST;
    return direct_scale_mode(
        render_policy::chrome_filter(accelerated_.rung, match_display_density())
    );
}

SDL_ScaleMode Runtime::standard_frame_scale_mode(int width) {
    SDL_FRect area{};
    if (sdl_.renderer == nullptr || width <= 0 ||
        !SDL_GetRenderLogicalPresentationRect(sdl_.renderer, &area) || !(area.w > 0.0F))
        return SDL_SCALEMODE_NEAREST;
    const double scale = static_cast<double>(area.w) / static_cast<double>(width);
    const auto scaling = menu_scaling();
    // The pixel-art mode is looked for only where the frame would take it.
    const bool pixelart =
        render_policy::frame_wants_pixelart(scaling, scale) && frame_pixelart_works();
    return direct_scale_mode(render_policy::frame_filter(scaling, nullptr, pixelart, scale));
}

SDL_ScaleMode Runtime::standard_hud_scale_mode() {
    if (scaled_frame_width_ > 0 && menu_scaling() == render_policy::MenuScaling::unfiltered)
        return SDL_SCALEMODE_NEAREST;
    const double scale = match_layout_.scale * match_display_density();
    // The pixel-art mode is looked for only where the strips would take it.
    const bool pixelart = render_policy::hud_wants_pixelart(scale) && frame_pixelart_works();
    return direct_scale_mode(render_policy::hud_filter(nullptr, pixelart, scale));
}

bool Runtime::frame_pixelart_works() {
    if (frame_pixelart_)
        return *frame_pixelart_;
    bool works = false;
    if (render_run_ && sdl_.renderer != nullptr && !render_run_->device_lost) {
        const RendererHost& host = *render_run_->host;
        const render_policy::TierInputs& tier = host.tier_inputs();
        const char* name = SDL_GetRendererName(sdl_.renderer);
        const bool software =
            name != nullptr && name == oa::platform::render_probe::software_renderer;
        // The probe draws into a render target of its own, so it runs only
        // where the graphics card could be used for more.
        const bool probe = tier.function_test == render_policy::FunctionTest::not_run &&
                           !software && tier.memory >= render_policy::smallest_accelerated_memory &&
                           !oa::platform::running_on_windows_before_vista() &&
                           tier.capability == render_policy::Capability::capable &&
                           !tier.accelerated_unusable_record &&
                           tier.drop == render_policy::Drop::none && !tier.device_lost;
        if (tier.function_test == render_policy::FunctionTest::passed)
            works = host.start_rung().card == render_policy::CardFilter::pixelart;
        else if (probe)
            works = probe_pixelart(sdl_.renderer, nullptr);
    }
    frame_pixelart_ = works;
    return works;
}

void Runtime::render() {
    // Drawing reads Game.viewpoint_player. A replay's watched player, and a
    // Brain Lab seat's view, are presentation, so the simulation's viewpoint
    // is put back before this returns and before the next tick. Keyframes
    // are taken with the step, earlier.
    struct ShownViewpoint {
        oa::Game* game = nullptr;
        uint8_t recorded = 0;

        explicit ShownViewpoint(Runtime& runtime) {
            const bool replay = (runtime.current_extension_state() & extension_state::replay) != 0;
            if ((!replay && !runtime.brain_lab_running()) || runtime.match_ == nullptr)
                return;
            const uint8_t shown = runtime.match_view_player();
            oa::Game& live = runtime.match_->state().game;
            if (shown >= OA_PLAYER_COUNT || shown == live.viewpoint_player)
                return;
            recorded = live.viewpoint_player;
            live.viewpoint_player = shown;
            game = &live;
        }

        ShownViewpoint(const ShownViewpoint&) = delete;
        ShownViewpoint& operator=(const ShownViewpoint&) = delete;

        ~ShownViewpoint() {
            if (game != nullptr)
                game->viewpoint_player = recorded;
        }
    } shown_viewpoint{*this};

    // The frame is drawn at the window's size, including a size that changed
    // with no resize. A headless check and a director lay the match out at a
    // size of their own; the window must not replace it.
    if (!options_.headless_check && director_ == nullptr)
        follow_window_output();
    if (render_run_ && !render_run_->pending_rebuild.empty() && !render_run_->device_lost)
        rebuild_renderer(render_run_->pending_rebuild);
    // A reset device took the front end's texture with it.
    if (sdl_.renderer != nullptr && frontend_texture_.tile_count() == 0 &&
        screen_ != Screen::match && screen_ != Screen::loading)
        apply_output_mode();
    // The frame's tier and renderer decide how its battlefield is drawn, so
    // they come before the frame is composed; then each renderer's part of
    // the frame: Hardware 2D's memory guard, which may drop the tier, and
    // Full 3D's self-check where it is due.
    update_render_tier();
    run_renderer_frames();
    // The window presents a turned view through the card's device.
    follow_card_presentation();
    const auto compose_start = std::chrono::steady_clock::now();
    {
        // What this frame draws is drawn to be presented.
        struct Presenting {
            bool& flag;

            explicit Presenting(bool& presenting) : flag(presenting) { flag = true; }

            Presenting(const Presenting&) = delete;
            Presenting& operator=(const Presenting&) = delete;

            ~Presenting() { flag = false; }
        } presenting{presenting_frame_};

        rebuild_surface();
    }
    const auto composed = elapsed_since(compose_start);
    phase_times_.compose += composed;
    frame_pacing::note_frame_measure(
        frame_stats_, frame_pacing::FrameMeasure::draw, static_cast<uint64_t>(composed)
    );
    if (render_run_ && render_run_->last_screen != screen_) {
        render_run_->last_screen = screen_;
        render_run_->screen_since_ns =
            static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch()
            )
                                      .count());
    }
    // The loading screen went out through the display sink as it was drawn.
    if (screen_ == Screen::loading) {
        note_shown_frame();
        return;
    }
    try {
        if (screen_ == Screen::match && match_use_layers_) {
            present_match_layers();
            note_shown_frame();
            return;
        }
        present_front_end();
        note_shown_frame();
    } catch (const PresentError& error) {
        note_present_error(error.what(), true);
    }
}

void Runtime::present_front_end() {
    // A match's surface_ is composed at the display gamma already.
    const auto present_start = std::chrono::steady_clock::now();
    const bool gamma = !gamma_identity_ && screen_ != Screen::match;
    // A window larger than the picture draws the main menu's OA buttons again
    // from an icon at least that large, so those squares are put back to the
    // menu under them first.
    std::vector<uint8_t> menu_buttons;
    const bool sharp_menu_buttons = replace_menu_button_pixels(menu_buttons);
    const uint8_t* source_rgb = sharp_menu_buttons ? menu_buttons.data() : surface_.rgb.data();
    if (frontend_texture_.format() == SDL_PIXELFORMAT_RGB24) {
        const uint8_t* frame = source_rgb;
        std::vector<uint8_t> corrected;
        if (gamma) {
            corrected.assign(source_rgb, source_rgb + surface_.rgb.size());
            apply_gamma_rgb(corrected.data(), corrected.size() / 3U, 3);
            frame = corrected.data();
        }
        frontend_texture_.update(frame, static_cast<int>(surface_.width * 3U), 3);
    } else if (sharp_menu_buttons) {
        renderer::Surface punched = surface_;
        punched.rgb = menu_buttons;
        if (gamma)
            apply_gamma_rgb(punched.rgb.data(), punched.rgb.size() / 3U, 3);
        upload_rgb24_tiles(frontend_texture_, punched, nullptr);
    } else {
        upload_rgb24_tiles(frontend_texture_, surface_, gamma ? &gamma_table_ : nullptr);
    }
    // Place the picture from the drawing surface this frame, before the scale
    // mode is read from that place. A drawable that grew after the window
    // opened, as a 2× display whose first size was in points, would otherwise
    // keep the picture in the corner.
    const int frame_w = output_texture_w_ > 0 ? output_texture_w_ : kCanvasWidth;
    const int frame_h = output_texture_h_ > 0 ? output_texture_h_ : kCanvasHeight;
    if (!set_frame_presentation(sdl_.renderer, menu_scaling(), frame_w, frame_h))
        throw_present_error("SDL logical presentation");
    int output_w = 0;
    int output_h = 0;
    SDL_RendererLogicalPresentation presented_mode = SDL_LOGICAL_PRESENTATION_DISABLED;
    const bool have_output = SDL_GetRenderOutputSize(sdl_.renderer, &output_w, &output_h) &&
                             output_w > 0 && output_h > 0;
    std::ignore =
        SDL_GetRenderLogicalPresentation(sdl_.renderer, nullptr, nullptr, &presented_mode);
    const bool whole_steps = presented_mode == SDL_LOGICAL_PRESENTATION_INTEGER_SCALE;
    const SDL_FRect wanted =
        have_output ? frame_letterbox(output_w, output_h, frame_w, frame_h, whole_steps)
                    : SDL_FRect{};
    SDL_FRect reckoned{};
    const bool have_rect = SDL_GetRenderLogicalPresentationRect(sdl_.renderer, &reckoned);
    const bool sdl_places =
        !have_output ||
        (have_rect && std::fabs(reckoned.x - wanted.x) <= 0.05F &&
         std::fabs(reckoned.y - wanted.y) <= 0.05F && std::fabs(reckoned.w - wanted.w) <= 0.05F &&
         std::fabs(reckoned.h - wanted.h) <= 0.05F);
    // The standard tier's scale mode is found before the frame begins: the
    // first look at the pixel-art mode draws into a target of its own.
    const SDL_ScaleMode standard_mode = standard_frame_scale_mode(output_texture_w_);
    // The logical presentation does not match the drawing surface. Draw the
    // frame into the letterbox ourselves, in the window's own pixels.
    if (!sdl_places) {
        std::ignore = SDL_SetRenderLogicalPresentation(
            sdl_.renderer, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED
        );
        std::ignore = SDL_SetRenderScale(sdl_.renderer, 1.0F, 1.0F);
        std::ignore = SDL_SetRenderViewport(sdl_.renderer, nullptr);
        std::ignore = SDL_SetRenderClipRect(sdl_.renderer, nullptr);
    }
    // The bars beside the picture are black, whatever colour the renderer
    // last drew with (the launch's quiet frame leaves its backdrop colour).
    if (!SDL_SetRenderDrawColor(sdl_.renderer, 0, 0, 0, 255) || !SDL_RenderClear(sdl_.renderer))
        throw_present_error("SDL render");
    // The front end's picture goes through the card's filter where it is one
    // texture; tiles beyond the renderer's limit are drawn as before.
    bool drawn = false;
    if (!sdl_places) {
        draw_frame(sdl_.renderer, frontend_texture_, standard_mode, &wanted);
        drawn = true;
    } else if (accelerated_presentation() && frontend_texture_.single() != nullptr) {
        try {
            draw_accelerated_screen(
                frontend_texture_.single(),
                output_texture_w_,
                output_texture_h_,
                accelerated_.screen_revision
            );
            drawn = true;
        } catch (const AccelerationError& error) {
            take_acceleration_error(error);
        }
    }
    if (!drawn)
        draw_frame(sdl_.renderer, frontend_texture_, standard_mode);
    present_menu_sides(wanted);
    // A menu's larger frame goes over the scaled picture where the frame is
    // the menu's noted drawing and nothing else, and under the icons, the
    // cursor and the screens. Its pixels are not passed through the display
    // gamma, so a gamma other than the identity leaves the picture as drawn.
    if (large_frame_wanted()) {
        SDL_FRect picture = wanted;
        if (!sdl_places || SDL_GetRenderLogicalPresentationRect(sdl_.renderer, &picture))
            present_large_frame(picture);
    }
    // The icons go over the scaled picture and under the screens, which cover
    // the buttons while a dialog is open.
    if (sharp_menu_buttons)
        present_menu_icon_buttons();
    // The cursor was left out of the picture so the window-pixel buttons
    // could replace it. It goes above those buttons. So it does above a menu
    // shown from its larger frame, which is compared without it. A cursor larger than
    // the sprite's own is always left out of the picture, and goes above it
    // here, or above the OA layer's screens below.
    if (menu_button_cursor_held() || (large_frame_wanted() && !oa_layer().shows(false)) ||
        (screen_ != Screen::match && cursor_size_percent() > 100 && !oa_layer().shows(false)))
        present_software_cursor(false);
    // Open Annihilation's own screens go over the picture in the window's own
    // pixels, and the software cursor over them (tick_and_draw_cursor left it
    // out of the frame).
    if (oa_layer().shows(false)) {
        // The picture's place. When the logical presentation was set aside,
        // SDL's rectangle is the whole output; the frame was drawn at wanted.
        if (!sdl_places) {
            oa_layer().present(&wanted);
        } else {
            SDL_FRect picture_area{};
            if (SDL_GetRenderLogicalPresentationRect(sdl_.renderer, &picture_area))
                oa_layer().present(&picture_area);
        }
        present_software_cursor(false);
    }
    capture_render_target();
    if (render_fault_due(RenderFaultPoint::present))
        throw PresentError("injected present error");
    if (render_fault_due(RenderFaultPoint::float_state))
        std::fesetround(FE_TOWARDZERO);
    if (!SDL_RenderPresent(sdl_.renderer))
        note_present_refused("SDL render");
    oa::base::float_precision::restore_program_float_control();
    const auto present_ns = static_cast<uint64_t>(elapsed_since(present_start));
    frame_pacing::note_frame_measure(frame_stats_, frame_pacing::FrameMeasure::present, present_ns);
    note_present_time(present_ns);
}

void Runtime::find_large_art() {
    release_large_frame_texture();
    large_art_.clear();
    large_art_keys_.clear();
    large_art_bytes_ = 0;
    build_pictures_read_ = false;
    large_art_scale_ = 0;
    large_frame_mark_.reset();
    hud_large_drawing_ = {};
    hud_bezel_art_.reset();
    try {
        // The larger pictures' folder says how many times larger they are.
        const auto scale_file =
            assets_.read_if_present(std::string(renderer::large_art_folder) + "scale.txt");
        if (!scale_file || scale_file->bytes.empty())
            return;
        const uint8_t digit = scale_file->bytes.front();
        if (digit >= '2' && digit <= '0' + renderer::large_frame_most_scale)
            large_art_scale_ = static_cast<uint32_t>(digit - '0');
        if (const auto bezel_file = assets_.read_if_present(
                std::string(renderer::large_art_folder) + "000000000000be2e.png"
            ))
            hud_bezel_art_ = renderer::read_large_art(bezel_file->bytes);
    } catch (const std::exception&) {
        // A file that cannot be read is a file the game does not hold.
        large_art_scale_ = 0;
    }
}

void Runtime::release_large_frame_texture() noexcept {
    if (large_frame_texture_ != nullptr)
        SDL_DestroyTexture(large_frame_texture_);
    large_frame_texture_ = nullptr;
    large_frame_texture_mark_.reset();
    if (menu_sides_texture_ != nullptr)
        SDL_DestroyTexture(menu_sides_texture_);
    menu_sides_texture_ = nullptr;
    menu_sides_width_ = 0;
    menu_sides_height_ = 0;
    if (loading_large_texture_ != nullptr)
        SDL_DestroyTexture(loading_large_texture_);
    loading_large_texture_ = nullptr;
    release_hud_large_texture();
}

void Runtime::release_hud_large_texture() noexcept {
    if (hud_large_texture_ != nullptr)
        SDL_DestroyTexture(hud_large_texture_);
    hud_large_texture_ = nullptr;
    hud_large_texture_whole_ = false;
    release_hd_minimap_texture();
}

void Runtime::release_hd_minimap_texture() noexcept {
    if (hd_minimap_texture_ != nullptr)
        SDL_DestroyTexture(hd_minimap_texture_);
    hd_minimap_texture_ = nullptr;
    hd_minimap_world_ = nullptr;
    hd_minimap_w_ = 0;
    hd_minimap_h_ = 0;
    hd_minimap_base_.clear();
    hd_minimap_rgb_.clear();
    hd_minimap_fogged_.clear();
    hd_minimap_fogged_ns_ = 0;
    hd_minimap_shown_ = {};
    if (hud_bezel_ext_texture_ != nullptr)
        SDL_DestroyTexture(hud_bezel_ext_texture_);
    hud_bezel_ext_texture_ = nullptr;
    hud_bezel_ext_w_ = 0;
    hud_bezel_ext_h_ = 0;
}

namespace {

/// Smooths the two-tone rules across the brushed metal of the double-size
/// buttons once, before caching. The HUD has lettering and lamps on the
/// face itself, so only the exposed metal takes the neighbouring colours.
void smooth_button_face(renderer::LargeArt& art) {
    const uint32_t width = art.width;
    const uint32_t height = art.height;
    const bool menu = (height == 40 && (width == 160 || width == 192 || width == 224 ||
                                        width == 240 || width == 642)) ||
                      (height == 62 && width == 192);
    const bool hud = (height == 60 && (width == 108 || width == 110)) ||
                     (height == 42 && (width == 226 || width == 228)) ||
                     (height == 36 && width == 116);
    if ((!menu && !hud) || art.channels != 4)
        return;
    const auto pixel = [&](uint32_t x, uint32_t y) {
        return art.pixels.data() + (y * width + x) * 4U;
    };
    constexpr uint32_t sample = 8;
    constexpr uint8_t rim = 14;
    constexpr uint8_t menu_edge = 24;
    if (*pixel(0, sample) != rim || (menu && *pixel(1, sample) != menu_edge))
        return;

    constexpr uint8_t raised = 162;
    constexpr uint8_t disabled = 63;
    constexpr uint8_t pressed = 23;
    const uint8_t edge = *pixel(1, sample);
    if (hud && edge != raised && edge != disabled && edge != pressed)
        return;

    // Pressing a menu button shifts the two rows down one pixel.
    uint32_t row = height == 62 ? 24U : height * 3U / 8U;
    constexpr int menu_contrast = 60;
    constexpr int hud_contrast = 22;
    const auto contrast = [&](uint32_t y) { return *pixel(sample, y + 1) - *pixel(sample, y); };
    if (menu && contrast(row) < menu_contrast)
        ++row;
    if (contrast(row) < (menu ? menu_contrast : hud_contrast))
        return;

    if (menu) {
        // The vertical pair sits between identical stretches of the face.
        // On controls with lamps it lies just to the left of their panel.
        uint32_t x = width / 2;
        while (x < width - sample && *pixel(x + 1, sample) - *pixel(x, sample) < menu_contrast)
            ++x;
        if (x == width - sample)
            return;
        for (uint32_t y = 0; y < height; ++y) {
            if (std::memcmp(pixel(x - 1, y), pixel(x + 2, y), 4) != 0)
                return;
        }
        for (uint32_t y = 0; y < height; ++y) {
            std::memcpy(pixel(x, y), pixel(x - 1, y), 4);
            std::memcpy(pixel(x + 1, y), pixel(x - 1, y), 4);
        }
    }

    for (uint32_t y : {row, row + 1}) {
        const uint32_t neighbour = y == row ? row - 1 : row + 2;
        const uint32_t inset = menu ? 5U : 4U;
        std::array<uint8_t, 4> metal{};
        std::memcpy(metal.data(), pixel(sample, y), metal.size());
        for (uint32_t x = inset; x < width - inset; ++x) {
            if ((menu && x == inset) || std::memcmp(pixel(x, y), metal.data(), 4) == 0)
                std::memcpy(pixel(x, y), pixel(sample, neighbour), 4);
        }
    }
}

[[nodiscard]] double catmull_rom_weight(double t) noexcept {
    const double a = std::abs(t);
    if (a < 1.0)
        return (1.5 * a - 2.5) * a * a + 1.0;
    if (a < 2.0)
        return ((-0.5 * a + 2.5) * a - 4.0) * a + 2.0;
    return 0.0;
}

[[nodiscard]] uint8_t clamp_channel(double value) noexcept {
    if (value <= 0.0)
        return 0;
    if (value >= 255.0)
        return 255;
    return static_cast<uint8_t>(std::lround(value));
}

// De-dithers and upscales an opaque 64x64 unit build portrait at runtime so
// every unit picture (including mods) gets crisp shading and a dark steel bevel
// without shipping hundreds of pre-baked portrait PNGs.
[[nodiscard]] std::optional<renderer::LargeArt>
remaster_unit_portrait(const renderer::DrawOp& op, uint32_t scale) {
    constexpr uint32_t kPortraitSize = 64;
    if (op.kind != renderer::DrawKind::sprite || op.width != kPortraitSize ||
        op.height != kPortraitSize || scale < 2 ||
        op.pixels.size() < static_cast<std::size_t>(kPortraitSize) * kPortraitSize * 4)
        return std::nullopt;

    constexpr std::size_t kPixels = static_cast<std::size_t>(kPortraitSize) * kPortraitSize;
    std::size_t opaque = 0;
    for (std::size_t i = 0; i < kPixels; ++i) {
        if (op.pixels[i * 4 + 3] == 255)
            ++opaque;
    }
    if (opaque < (kPixels * 95) / 100)
        return std::nullopt;

    std::vector<double> r(kPixels), g(kPixels), b(kPixels);
    std::vector<double> nr(kPixels), ng(kPixels), nb(kPixels);
    for (std::size_t i = 0; i < kPixels; ++i) {
        r[i] = static_cast<double>(op.pixels[i * 4 + 0]);
        g[i] = static_cast<double>(op.pixels[i * 4 + 1]);
        b[i] = static_cast<double>(op.pixels[i * 4 + 2]);
    }

    // Two-pass 3x3 edge-preserving bilateral de-dither to smooth 256-colour
    // checkerboard grain while keeping unit silhouettes crisp.
    constexpr double kInv2Sigma2 = 1.0 / (2.0 * 32.0 * 32.0);
    for (int pass = 0; pass < 2; ++pass) {
        for (int y = 0; y < static_cast<int>(kPortraitSize); ++y) {
            for (int x = 0; x < static_cast<int>(kPortraitSize); ++x) {
                const std::size_t center =
                    static_cast<std::size_t>(y) * kPortraitSize + static_cast<std::size_t>(x);
                const double cr = r[center];
                const double cg = g[center];
                const double cb = b[center];
                double sr = 0.0;
                double sg = 0.0;
                double sb = 0.0;
                double sw = 0.0;
                for (int dy = -1; dy <= 1; ++dy) {
                    const int yy = std::clamp(y + dy, 0, static_cast<int>(kPortraitSize) - 1);
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = std::clamp(x + dx, 0, static_cast<int>(kPortraitSize) - 1);
                        const std::size_t idx = static_cast<std::size_t>(yy) * kPortraitSize +
                                                static_cast<std::size_t>(xx);
                        const double dr = r[idx] - cr;
                        const double dg = g[idx] - cg;
                        const double db = b[idx] - cb;
                        const double dist2 = dr * dr + dg * dg + db * db;
                        const double spatial =
                            (dx == 0 && dy == 0) ? 2.0 : ((dx == 0 || dy == 0) ? 1.0 : 0.7);
                        const double weight = spatial * std::exp(-dist2 * kInv2Sigma2);
                        sr += r[idx] * weight;
                        sg += g[idx] * weight;
                        sb += b[idx] * weight;
                        sw += weight;
                    }
                }
                nr[center] = sr / sw;
                ng[center] = sg / sw;
                nb[center] = sb / sw;
            }
        }
        r.swap(nr);
        g.swap(ng);
        b.swap(nb);
    }

    // Catmull-Rom bicubic upscale to (64 * scale) x (64 * scale).
    const uint32_t dw = kPortraitSize * scale;
    const uint32_t dh = kPortraitSize * scale;
    const std::size_t dst_pixels = static_cast<std::size_t>(dw) * dh;
    std::vector<double> ur(dst_pixels), ug(dst_pixels), ub(dst_pixels);
    const double inv_scale = 1.0 / static_cast<double>(scale);
    for (uint32_t y = 0; y < dh; ++y) {
        const double sy = (static_cast<double>(y) + 0.5) * inv_scale - 0.5;
        const int iy = static_cast<int>(std::floor(sy));
        const double fy = sy - static_cast<double>(iy);
        double wy[4];
        int py[4];
        for (int k = 0; k < 4; ++k) {
            wy[k] = catmull_rom_weight(fy - static_cast<double>(k - 1));
            py[k] = std::clamp(iy + k - 1, 0, static_cast<int>(kPortraitSize) - 1);
        }
        for (uint32_t x = 0; x < dw; ++x) {
            const double sx = (static_cast<double>(x) + 0.5) * inv_scale - 0.5;
            const int ix = static_cast<int>(std::floor(sx));
            const double fx = sx - static_cast<double>(ix);
            double wx[4];
            int px[4];
            for (int k = 0; k < 4; ++k) {
                wx[k] = catmull_rom_weight(fx - static_cast<double>(k - 1));
                px[k] = std::clamp(ix + k - 1, 0, static_cast<int>(kPortraitSize) - 1);
            }
            double vr = 0.0;
            double vg = 0.0;
            double vb = 0.0;
            for (int ky = 0; ky < 4; ++ky) {
                const std::size_t row_off = static_cast<std::size_t>(py[ky]) * kPortraitSize;
                for (int kx = 0; kx < 4; ++kx) {
                    const double w = wx[kx] * wy[ky];
                    const std::size_t idx = row_off + static_cast<std::size_t>(px[kx]);
                    vr += r[idx] * w;
                    vg += g[idx] * w;
                    vb += b[idx] * w;
                }
            }
            const std::size_t out_idx = static_cast<std::size_t>(y) * dw + x;
            ur[out_idx] = std::clamp(vr, 0.0, 255.0);
            ug[out_idx] = std::clamp(vg, 0.0, 255.0);
            ub[out_idx] = std::clamp(vb, 0.0, 255.0);
        }
    }

    // Mild unsharp mask, subtle edge vignette, and dark machined steel bevel frame.
    renderer::LargeArt art;
    art.width = dw;
    art.height = dh;
    art.channels = 4;
    art.pixels.resize(dst_pixels * 4);
    const double half_w = static_cast<double>(dw) * 0.5;
    const double half_h = static_cast<double>(dh) * 0.5;
    for (uint32_t y = 0; y < dh; ++y) {
        const double ny = (static_cast<double>(y) - half_h) / half_h;
        for (uint32_t x = 0; x < dw; ++x) {
            const double nx = (static_cast<double>(x) - half_w) / half_w;
            double br = 0.0;
            double bg = 0.0;
            double bb = 0.0;
            for (int dy = -1; dy <= 1; ++dy) {
                const uint32_t yy = static_cast<uint32_t>(
                    std::clamp(static_cast<int>(y) + dy, 0, static_cast<int>(dh) - 1)
                );
                const std::size_t row_off = static_cast<std::size_t>(yy) * dw;
                for (int dx = -1; dx <= 1; ++dx) {
                    const uint32_t xx = static_cast<uint32_t>(
                        std::clamp(static_cast<int>(x) + dx, 0, static_cast<int>(dw) - 1)
                    );
                    const std::size_t idx = row_off + xx;
                    br += ur[idx];
                    bg += ug[idx];
                    bb += ub[idx];
                }
            }
            br /= 9.0;
            bg /= 9.0;
            bb /= 9.0;
            const std::size_t out_idx = static_cast<std::size_t>(y) * dw + x;
            double cr = ur[out_idx] + (ur[out_idx] - br) * 0.55;
            double cg = ug[out_idx] + (ug[out_idx] - bg) * 0.55;
            double cb = ub[out_idx] + (ub[out_idx] - bb) * 0.55;

            const double dist = std::sqrt(nx * nx + ny * ny);
            const double vig = 1.0 - std::min(0.28, std::max(0.0, (dist - 0.65) * 0.42));
            cr = ((cr - 128.0) * 1.08 + 126.0) * vig;
            cg = ((cg - 128.0) * 1.08 + 126.0) * vig;
            cb = ((cb - 128.0) * 1.08 + 126.0) * vig;

            if (x == 0 || y == 0 || x == dw - 1 || y == dh - 1) {
                cr = 14.0;
                cg = 16.0;
                cb = 18.0;
            } else if (x == 1 || y == 1) {
                cr = cr * 0.55 + 115.0;
                cg = cg * 0.55 + 120.0;
                cb = cb * 0.55 + 124.0;
            } else if (x == dw - 2 || y == dh - 2) {
                cr = cr * 0.45 + 22.0;
                cg = cg * 0.45 + 24.0;
                cb = cb * 0.45 + 26.0;
            }

            art.pixels[out_idx * 4 + 0] = clamp_channel(cr);
            art.pixels[out_idx * 4 + 1] = clamp_channel(cg);
            art.pixels[out_idx * 4 + 2] = clamp_channel(cb);
            art.pixels[out_idx * 4 + 3] = 255;
        }
    }
    return art;
}

[[nodiscard]] uint32_t mirror_coord(uint32_t v, uint32_t n) noexcept {
    if (n == 0)
        return 0;
    const uint32_t period = n * 2U;
    const uint32_t m = v % period;
    return m >= n ? (period - 1U - m) : m;
}

// Synthesizes a seamless 2x dark industrial steel armor bezel for the in-match
// HUD background (top bar, bottom bar, and left sidebar column) using the
// Main-Menu-style dark armor plate texture when present, smoothly upscaling
// PANELTOP's METAL/ENERGY/+/- badges over the dark plate.
[[nodiscard]] std::optional<renderer::LargeArt> remaster_hud_bezel(
    const renderer::DrawOp& op,
    uint32_t scale,
    const renderer::LargeArt* bezel_tex,
    const oa::ui::display_layout::Rect& panel
) {
    if (op.kind != renderer::DrawKind::picture || op.x != 0 || op.y != 0 || op.width < 640 ||
        op.height < 480 || scale < 2 ||
        op.pixels.size() < static_cast<std::size_t>(op.width) * op.height * 3U)
        return std::nullopt;

    const uint32_t dw = op.width * scale;
    const uint32_t dh = op.height * scale;
    const uint32_t side_w = 128U * scale;
    const uint32_t top_h = 32U * scale;
    const uint32_t bot_y0 = (480U - 32U) * scale;
    const uint32_t bot_y1 = 480U * scale;

    const bool has_bezel = bezel_tex != nullptr && bezel_tex->width > 0 && bezel_tex->height > 0 &&
                           bezel_tex->channels >= 3 &&
                           bezel_tex->pixels.size() >= static_cast<std::size_t>(bezel_tex->width) *
                                                           bezel_tex->height * bezel_tex->channels;

    renderer::LargeArt art;
    art.width = dw;
    art.height = dh;
    art.channels = 3;
    art.pixels.assign(static_cast<std::size_t>(dw) * dh * 3U, 0);

    const auto sample_bezel = [&](uint32_t x, uint32_t y, double& br, double& bg, double& bb) {
        const uint32_t bx = mirror_coord(x, bezel_tex->width);
        const uint32_t by = mirror_coord(y, bezel_tex->height);
        const std::size_t off =
            (static_cast<std::size_t>(by) * bezel_tex->width + bx) * bezel_tex->channels;
        br = static_cast<double>(bezel_tex->pixels[off + 0]);
        bg = static_cast<double>(bezel_tex->pixels[off + 1]);
        bb = static_cast<double>(bezel_tex->pixels[off + 2]);
    };

    const auto grain_of = [](uint32_t y, uint32_t x) noexcept -> double {
        const uint32_t h = ((y * 2654435761U) ^ ((x >> 3) * 2246822519U));
        return (static_cast<double>(h & 0xFFU) / 255.0 - 0.5) * 4.5;
    };

    const auto sample_src = [&](double sx, double sy, double& sr, double& sg, double& sb) {
        const double cx = std::clamp(sx, 0.0, static_cast<double>(op.width - 1));
        const double cy = std::clamp(sy, 0.0, static_cast<double>(op.height - 1));
        const uint32_t x0 = static_cast<uint32_t>(std::floor(cx));
        const uint32_t y0 = static_cast<uint32_t>(std::floor(cy));
        const uint32_t x1 = std::min(x0 + 1U, op.width - 1U);
        const uint32_t y1 = std::min(y0 + 1U, op.height - 1U);
        const double fx = cx - static_cast<double>(x0);
        const double fy = cy - static_cast<double>(y0);
        const auto px = [&](uint32_t xx, uint32_t yy, uint32_t c) -> double {
            return static_cast<double>(
                op.pixels[(static_cast<std::size_t>(yy) * op.width + xx) * 3U + c]
            );
        };
        const auto bilerp = [&](uint32_t c) {
            const double top = px(x0, y0, c) * (1.0 - fx) + px(x1, y0, c) * fx;
            const double bot = px(x0, y1, c) * (1.0 - fx) + px(x1, y1, c) * fx;
            return top * (1.0 - fy) + bot * fy;
        };
        sr = bilerp(0);
        sg = bilerp(1);
        sb = bilerp(2);
    };

    // The open Options page beside the column: the same armour, raised, with
    // a lit edge.
    const int64_t times = scale;
    const int64_t panel_x0 = panel.x * times;
    const int64_t panel_x1 = (int64_t{panel.x} + panel.width) * times;
    const int64_t panel_y0 = panel.y * times;
    const int64_t panel_y1 = (int64_t{panel.y} + panel.height) * times;
    const auto panel_pixel = [&](uint32_t x, uint32_t y, uint8_t* out) {
        const int64_t edge = std::min(
            {int64_t{x} - panel_x0, panel_x1 - 1 - x, int64_t{y} - panel_y0, panel_y1 - 1 - y}
        );
        const bool lit = int64_t{x} - panel_x0 == edge || int64_t{y} - panel_y0 == edge;
        double r = 34.0;
        double g = 38.0;
        double b = 44.0;
        if (has_bezel)
            sample_bezel(x + 90U, y + 60U, r, g, b);
        r = r * 1.12 + 3.0;
        g = g * 1.12 + 3.0;
        b = b * 1.12 + 3.0;
        if (edge == 0) {
            r = 8.0;
            g = 9.0;
            b = 11.0;
        } else if (edge <= 2) {
            r = lit ? 104.0 : 38.0;
            g = lit ? 111.0 : 42.0;
            b = lit ? 119.0 : 47.0;
        } else if (edge <= 6) {
            r = 58.0;
            g = 63.0;
            b = 69.0;
        } else if (edge <= 8) {
            r = lit ? 18.0 : 82.0;
            g = lit ? 20.0 : 88.0;
            b = lit ? 23.0 : 95.0;
        }
        out[0] = clamp_channel(r);
        out[1] = clamp_channel(g);
        out[2] = clamp_channel(b);
    };

    const double inv_scale = 1.0 / static_cast<double>(scale);
    for (uint32_t y = 0; y < dh; ++y) {
        const bool in_top = (y < top_h);
        const bool in_bot = (y >= bot_y0 && y < bot_y1);
        const double row_grain = grain_of(y, 0);

        for (uint32_t x = 0; x < dw; ++x) {
            const bool in_side = (x < side_w);
            if (x >= panel_x0 && x < panel_x1 && y >= panel_y0 && y < panel_y1) {
                panel_pixel(x, y, art.pixels.data() + (static_cast<std::size_t>(y) * dw + x) * 3U);
                continue;
            }
            if (!in_side && !in_top && !in_bot)
                continue;

            const std::size_t out = (static_cast<std::size_t>(y) * dw + x) * 3U;
            if (in_side) {
                double r = 0.0, g = 0.0, b = 0.0;
                if (has_bezel) {
                    sample_bezel(x, y, r, g, b);
                } else {
                    const double ht = static_cast<double>(x) / static_cast<double>(side_w);
                    r = 24.0 + (1.0 - std::abs(ht - 0.5) * 1.4) * 8.0 + row_grain * 0.7;
                    g = 27.0 + (1.0 - std::abs(ht - 0.5) * 1.4) * 9.0 + row_grain * 0.7;
                    b = 32.0 + (1.0 - std::abs(ht - 0.5) * 1.4) * 10.0 + row_grain * 0.7;
                }
                if (x == 0) {
                    r = 56.0;
                    g = 62.0;
                    b = 70.0;
                } else if (x == side_w - 2U) {
                    r = 66.0;
                    g = 74.0;
                    b = 84.0;
                } else if (x == side_w - 1U) {
                    r = 9.0;
                    g = 11.0;
                    b = 14.0;
                }
                art.pixels[out + 0] = clamp_channel(r);
                art.pixels[out + 1] = clamp_channel(g);
                art.pixels[out + 2] = clamp_channel(b);
                continue;
            }

            // Top or bottom horizontal dark armor bezel strip.
            const uint32_t local_y = in_top ? y : (y - bot_y0);
            const uint32_t strip_h = in_top ? top_h : (bot_y1 - bot_y0);
            double r = 0.0, g = 0.0, b = 0.0;
            if (has_bezel) {
                // Sample distinct vertical bands of the 512x512 plate for top & bottom bars
                // so neither bar clashes visually with the other.
                const uint32_t sample_y = in_top ? (local_y + 110U) : (local_y + 340U);
                sample_bezel(x, sample_y, r, g, b);
            } else {
                const double t = static_cast<double>(local_y) / static_cast<double>(strip_h - 1U);
                r = (40.0 * (1.0 - t) + 18.0 * t) + row_grain + grain_of(y, x) * 0.35;
                g = (45.0 * (1.0 - t) + 21.0 * t) + row_grain + grain_of(y, x) * 0.35;
                b = (52.0 * (1.0 - t) + 26.0 * t) + row_grain + grain_of(y, x) * 0.35;
            }

            if (in_top) {
                if (local_y == 0) {
                    r = 76.0;
                    g = 84.0;
                    b = 94.0;
                } else if (local_y == strip_h - 2U) {
                    r = 54.0;
                    g = 60.0;
                    b = 68.0;
                } else if (local_y == strip_h - 1U) {
                    r = 9.0;
                    g = 11.0;
                    b = 14.0;
                }
                // Composite smooth upscaled METAL / ENERGY / + / - labels and dark troughs.
                const double sx = (static_cast<double>(x) + 0.5) * inv_scale - 0.5;
                const double sy = (static_cast<double>(y) + 0.5) * inv_scale - 0.5;
                double sr = 0.0, sg = 0.0, sb = 0.0;
                sample_src(sx, sy, sr, sg, sb);
                const double mx = std::max({sr, sg, sb});
                const double mn = std::min({sr, sg, sb});
                const bool is_label = (mx >= 72.0) || (mx >= 54.0 && (mx - mn) >= 32.0);
                const bool is_trough =
                    (local_y >= 9U * scale && local_y <= 18U * scale && mx <= 16.0);
                if (is_label) {
                    const double blend = std::clamp((mx - 54.0) / 36.0, 0.0, 1.0);
                    r = r * (1.0 - blend) + sr * blend;
                    g = g * (1.0 - blend) + sg * blend;
                    b = b * (1.0 - blend) + sb * blend;
                } else if (is_trough) {
                    r = 10.0;
                    g = 12.0;
                    b = 15.0;
                }
            } else {
                if (local_y == 0) {
                    r = 9.0;
                    g = 11.0;
                    b = 14.0;
                } else if (local_y == 1) {
                    r = 72.0;
                    g = 80.0;
                    b = 90.0;
                } else if (local_y == strip_h - 1U) {
                    r = 9.0;
                    g = 11.0;
                    b = 14.0;
                }
            }

            art.pixels[out + 0] = clamp_channel(r);
            art.pixels[out + 1] = clamp_channel(g);
            art.pixels[out + 2] = clamp_channel(b);
        }
    }
    return art;
}

/// Turns the menus' dull yellow lettering to bright gold, larger. Lettering
/// of other colours is left to the frame's own enlarging.
[[nodiscard]] std::optional<renderer::LargeArt>
remaster_menu_text(const renderer::DrawOp& op, uint32_t scale) {
    const std::size_t count = static_cast<std::size_t>(op.width) * op.height;
    if (count == 0 || scale < 2 || op.pixels.size() < count * 4U)
        return std::nullopt;
    std::size_t coloured = 0;
    std::size_t yellow = 0;
    for (std::size_t at = 0; at < count; ++at) {
        const uint8_t* pixel = op.pixels.data() + at * 4U;
        if (pixel[3] == 0 || std::max({pixel[0], pixel[1], pixel[2]}) < 45)
            continue; // not drawn, or the black outline
        ++coloured;
        yellow += renderer::lettering_yellow(pixel[0], pixel[1], pixel[2]) ? 1U : 0U;
    }
    if (coloured == 0 || yellow * 2U < coloured)
        return std::nullopt;
    return renderer::golden_lettering(op.pixels, op.width, op.height, scale);
}

} // namespace

bool Runtime::large_frame_wanted() const noexcept {
    return large_art_scale_ != 0 && menu_drawing_noted_ && screen_ != Screen::match &&
           gamma_identity_ && sdl_.renderer != nullptr;
}

namespace {

/// Reckons the key of the plate remaster_hud_bezel draws for a picture: of
/// the picture it takes only its top bar's lettering, so the panels of every
/// unit of a side share one plate.
[[nodiscard]] uint64_t
hud_plate_key(const renderer::DrawOp& op, const oa::ui::display_layout::Rect& panel) {
    // The top bar's 32 rows, and the one the last of them is blended with.
    constexpr std::size_t bar_rows = 33;
    renderer::DrawOp bar;
    bar.kind = renderer::DrawKind::picture;
    bar.width = op.width;
    bar.height = op.height;
    const std::size_t bytes = std::min(op.pixels.size(), std::size_t{op.width} * bar_rows * 3U);
    bar.pixels.assign(op.pixels.begin(), op.pixels.begin() + static_cast<std::ptrdiff_t>(bytes));
    for (const int32_t value : {panel.x, panel.y, panel.width, panel.height})
        for (int shift = 0; shift < 32; shift += 8)
            bar.pixels.push_back(static_cast<uint8_t>(static_cast<uint32_t>(value) >> shift));
    return renderer::quick_art_key(bar);
}

/// Reads a larger picture and finishes it as the game's screens show it.
///
/// @param file the PNG file
/// @param scale how many times larger the game's larger pictures are
/// @param sprite true for a sprite's picture
/// @return the picture, or nullopt for a file that is no such picture
[[nodiscard]] std::optional<renderer::LargeArt>
finished_large_art(std::span<const uint8_t> file, uint32_t scale, bool sprite) {
    auto art = renderer::read_large_art(file);
    if (!art || scale != 2)
        return art;
    smooth_button_face(*art);
    if (sprite && art->channels == 4 && art->width >= 96 && art->width <= 256 &&
        (art->height == 36 || art->height == 42 || art->height == 60 || art->height == 62)) {
        for (uint32_t y = 0; y < art->height; ++y)
            for (uint32_t x = 0; x < art->width; ++x)
                match_finish::steel(art->pixels.data() + (y * art->width + x) * 4U, x, y);
    }
    return art;
}

/// Tells whether a PNG file's header names a build picture's size, larger.
[[nodiscard]] bool build_picture_size(std::span<const uint8_t> file) {
    if (file.size() < 24)
        return false;
    const auto side = [&file](std::size_t at) {
        return uint32_t{file[at]} << 24U | uint32_t{file[at + 1]} << 16U |
               uint32_t{file[at + 2]} << 8U | uint32_t{file[at + 3]};
    };
    // 64 by 64, give or take the odd one drawn two pixels off, at 2 to 4 times.
    const uint32_t width = side(16);
    const uint32_t height = side(20);
    return width >= 120 && width <= 264 && height >= 120 && height <= 264;
}

} // namespace

const renderer::LargeArt* Runtime::large_art_of(const renderer::DrawOp& op) {
    const bool match_plate =
        screen_ == Screen::match && op.kind == renderer::DrawKind::picture && large_art_scale_ >= 2;
    const auto panel = match_plate ? preferences_panel_rows() : oa::ui::display_layout::Rect{};
    // A match's plate is drawn round the open Options page, so that names it too.
    const uint64_t quick =
        renderer::quick_art_key(op) ^ (match_plate ? hud_plate_key(op, panel) : 0U);
    const auto kept_as = [&](uint64_t key) -> const std::optional<renderer::LargeArt>* {
        const auto kept = large_art_.find(key);
        if (kept == large_art_.end())
            return nullptr;
        large_art_keys_.insert_or_assign(quick, key);
        return &kept->second;
    };
    if (const auto known = large_art_keys_.find(quick); known != large_art_keys_.end())
        if (const auto* kept = kept_as(known->second))
            return *kept ? &**kept : nullptr;
    uint64_t key = renderer::art_key(op);
    if (!match_plate)
        if (const auto* kept = kept_as(key))
            return *kept ? &**kept : nullptr;
    std::optional<renderer::LargeArt> art;
    try {
        if (const auto file = assets_.read_if_present(renderer::art_file(key)))
            art = finished_large_art(
                file->bytes, large_art_scale_, op.kind == renderer::DrawKind::sprite
            );
    } catch (const std::exception&) {
        // A picture that cannot be read is a picture the game does not hold.
        art.reset();
    }
    if (!art && match_plate) {
        key = hud_plate_key(op, panel);
        if (const auto* kept = kept_as(key))
            return *kept ? &**kept : nullptr;
    }
    if (!art && large_art_scale_ >= 2) {
        if (match_plate)
            art = remaster_hud_bezel(
                op, large_art_scale_, hud_bezel_art_ ? &*hud_bezel_art_ : nullptr, panel
            );
        else if (op.kind == renderer::DrawKind::text)
            art = remaster_menu_text(op, large_art_scale_);
        else if (screen_ != Screen::match && op.kind == renderer::DrawKind::sprite)
            art = renderer::steel_button(op, large_art_scale_);
        if (!art && op.kind != renderer::DrawKind::text)
            art = remaster_unit_portrait(op, large_art_scale_);
    }
    large_art_bytes_ += art ? art->pixels.size() : 0;
    large_art_.insert_or_assign(key, std::move(art));
    const auto* kept = kept_as(key);
    return *kept ? &**kept : nullptr;
}

void Runtime::trim_large_art() {
    // The most bytes of larger pictures kept read. The build pictures are
    // about 55 MB of them. Past it the screens' own, which are few and
    // large, are dropped and read again as they are drawn; the small ones
    // go only when they are too many by themselves.
    constexpr std::size_t most_kept_bytes = std::size_t{192} * 1024 * 1024;
    constexpr std::size_t large_picture_bytes = std::size_t{1024} * 1024;
    if (large_art_bytes_ <= most_kept_bytes)
        return;
    std::erase_if(large_art_, [this](const auto& entry) {
        const std::size_t bytes = entry.second ? entry.second->pixels.size() : 0;
        if (bytes < large_picture_bytes)
            return false;
        large_art_bytes_ -= bytes;
        return true;
    });
    if (large_art_bytes_ > most_kept_bytes) {
        large_art_.clear();
        large_art_bytes_ = 0;
        build_pictures_read_ = false;
    }
    large_art_keys_.clear();
}

void Runtime::read_build_pictures() {
    if (large_art_scale_ == 0 || build_pictures_read_ || options_.headless_check)
        return;
    build_pictures_read_ = true;

    struct Picture {
        uint64_t key = 0;
        std::vector<uint8_t> file;
        std::optional<renderer::LargeArt> art;
    };

    std::vector<Picture> pictures;
    try {
        for (const std::string& name : assets_.list_effective(
                 renderer::large_art_folder.substr(0, renderer::large_art_folder.size() - 1U),
                 ".png"
             )) {
            const std::size_t slash = name.find_last_of("/\\");
            const std::string stem =
                name.substr(slash == std::string::npos ? 0 : slash + 1, name.size());
            Picture picture;
            const char* const digits = stem.data();
            const auto read = std::from_chars(digits, digits + stem.size(), picture.key, 16);
            if (read.ec != std::errc{} || read.ptr != digits + 16 ||
                large_art_.contains(picture.key))
                continue;
            auto file = assets_.read_if_present(name);
            if (!file || !build_picture_size(file->bytes))
                continue;
            picture.file = std::move(file->bytes);
            pictures.push_back(std::move(picture));
        }
    } catch (const std::exception&) {
        // What is left is read as it is drawn.
    }
    oa::platform::job_pool::run_bands(
        draw_pool_.get(), static_cast<uint32_t>(pictures.size()), [&](uint32_t at) {
            try {
                pictures[at].art = finished_large_art(pictures[at].file, large_art_scale_, true);
            } catch (const std::exception&) {
                pictures[at].art.reset();
            }
        }
    );
    for (Picture& picture : pictures) {
        if (!picture.art)
            continue;
        large_art_bytes_ += picture.art->pixels.size();
        large_art_.insert_or_assign(picture.key, std::move(picture.art));
    }
}

void Runtime::present_hud_large_frame() {
    if (large_art_scale_ == 0 || !hud_drawing_noted_ || !gamma_identity_ ||
        sdl_.renderer == nullptr || photo_mode() ||
        oa::ui::display_layout::placed_mode(match_layout_))
        return;
    if (hud_drawing_.width == 0 || hud_drawing_.height == 0 ||
        hud_drawing_.width != match_hud_cpu_.width || hud_drawing_.height != match_hud_cpu_.height)
        return;
    // Only the parts of the HUD drawn otherwise than before are drawn larger
    // again: a resource's number changes many times a second, and the panels
    // round it seldom.
    trim_large_art();
    const auto larger_art = [this](const renderer::DrawOp& op) { return large_art_of(op); };
    const std::vector<renderer::DrawPart> changed =
        renderer::changed_parts(hud_large_drawing_, hud_drawing_, larger_art);
    if (!changed.empty()) {
        if (hud_large_frame_.width != hud_drawing_.width * large_art_scale_ ||
            hud_large_frame_.height != hud_drawing_.height * large_art_scale_ ||
            hud_large_drawing_.width != hud_drawing_.width ||
            hud_large_drawing_.height != hud_drawing_.height) {
            renderer::replay_small(hud_drawing_, hud_large_check_);
            renderer::replay_large(hud_drawing_, large_art_scale_, larger_art, hud_large_frame_);
            hud_large_texture_whole_ = false;
        } else {
            for (const renderer::DrawPart& part : changed) {
                renderer::replay_small(hud_drawing_, part, hud_large_check_);
                renderer::replay_large(
                    hud_drawing_, part, large_art_scale_, larger_art, hud_large_frame_
                );
            }
        }
        hud_large_drawing_ = hud_drawing_;
    }
    renderer::same_tiles(hud_large_check_, match_hud_cpu_, std::nullopt, hud_large_same_);
    if (hud_large_same_.runs.empty()) {
        // The parts changed now are not sent, so the next frame sends all.
        hud_large_texture_whole_ = hud_large_texture_whole_ && changed.empty();
        return;
    }
    const int width = static_cast<int>(hud_large_frame_.width);
    const int height = static_cast<int>(hud_large_frame_.height);
    float texture_w = 0.0F;
    float texture_h = 0.0F;
    if (hud_large_texture_ != nullptr &&
        (!SDL_GetTextureSize(hud_large_texture_, &texture_w, &texture_h) ||
         static_cast<int>(texture_w) != width || static_cast<int>(texture_h) != height))
        release_hud_large_texture();
    if (hud_large_texture_ == nullptr) {
        // Static, not streaming: SDL's OpenGL ES renderer, the browser's, sends
        // the whole of a streaming texture for every part of it updated, and
        // the bar's figures alone update several parts a frame.
        hud_large_texture_ = SDL_CreateTexture(
            sdl_.renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, width, height
        );
        if (hud_large_texture_ == nullptr ||
            !SDL_SetTextureScaleMode(hud_large_texture_, SDL_SCALEMODE_LINEAR) ||
            !SDL_SetTextureBlendMode(hud_large_texture_, SDL_BLENDMODE_NONE)) {
            release_hud_large_texture();
            return;
        }
    }
    const auto send = [&](const SDL_Rect& part) {
        const std::size_t first =
            (static_cast<std::size_t>(part.y) * hud_large_frame_.width + part.x) * 3U;
        return SDL_UpdateTexture(
            hud_large_texture_, &part, hud_large_frame_.rgb.data() + first, width * 3
        );
    };
    bool sent = true;
    const bool kept_whole = hud_large_texture_whole_;
    if (!hud_large_texture_whole_) {
        sent = send({0, 0, width, height});
    } else {
        const auto times = static_cast<int>(large_art_scale_);
        for (const renderer::DrawPart& part : changed)
            sent = sent && send(
                               {static_cast<int>(part.x) * times,
                                static_cast<int>(part.y) * times,
                                static_cast<int>(part.width) * times,
                                static_cast<int>(part.height) * times}
                           );
    }
    if (!sent) {
        release_hud_large_texture();
        return;
    }
    hud_large_texture_whole_ = true;
    // The figures and player mark arrive after the panel drawing was noted.
    // Composite just those live pixels over the large metal plate so a digit
    // never exposes a square of the old panel behind it. Only the blocks of
    // columns whose pixels changed are drawn again: a figure changes many
    // times a second, and the rest of the bar seldom.
    bool top_ready = false;
    const auto top_bar = match_hud_strips()[1];
    if (top_bar.source_w > 0 && top_bar.source_h > 0 && top_bar.w > 0 && top_bar.source_x >= 0 &&
        top_bar.source_h <= static_cast<int>(hud_large_check_.height) &&
        top_bar.source_x + top_bar.source_w <= static_cast<int>(hud_large_check_.width)) {
        constexpr uint32_t block_columns = 32;
        // Columns past a block's edge that reach into its enlarged steps.
        constexpr uint32_t margin = 2;
        const auto columns = static_cast<uint32_t>(top_bar.source_w);
        const auto rows = static_cast<uint32_t>(top_bar.source_h);
        const auto start = static_cast<uint32_t>(top_bar.source_x);
        const std::size_t line = static_cast<std::size_t>(hud_large_check_.width) * 3U;
        const std::size_t bar_line = static_cast<std::size_t>(columns) * 3U;
        // A changed part of the plate was sent without the figures on it, so
        // the whole bar is drawn again, as it is at another size.
        const bool plate_changed =
            !kept_whole ||
            std::any_of(changed.begin(), changed.end(), [rows](const renderer::DrawPart& part) {
                return part.y < rows;
            });
        const bool anew = plate_changed || hud_readout_shown_.size() != bar_line * rows ||
                          hud_readout_columns_ != columns;
        if (anew) {
            hud_readout_shown_.assign(bar_line * rows, 0);
            hud_readout_columns_ = columns;
        }
        top_ready = true;
        const auto shown_row = [&](uint32_t y) {
            return match_hud_cpu_.rgb.data() + y * line + static_cast<std::size_t>(start) * 3U;
        };
        // Every block is compared before any is kept, so that a change in a
        // block's margin is seen by the block beside it too.
        std::vector<uint8_t> stale((columns + block_columns - 1U) / block_columns, anew ? 1U : 0U);
        for (std::size_t block = 0; !anew && block < stale.size(); ++block) {
            const uint32_t x0 = static_cast<uint32_t>(block) * block_columns;
            const uint32_t from = x0 - std::min(x0, margin);
            const uint32_t to = std::min(x0 + block_columns + margin, columns);
            for (uint32_t y = 0; y < rows && stale[block] == 0; ++y)
                stale[block] = std::memcmp(
                                   shown_row(y) + static_cast<std::size_t>(from) * 3U,
                                   hud_readout_shown_.data() + y * bar_line +
                                       static_cast<std::size_t>(from) * 3U,
                                   static_cast<std::size_t>(to - from) * 3U
                               ) != 0
                                   ? 1U
                                   : 0U;
        }
        for (std::size_t block = 0; block < stale.size(); ++block) {
            if (stale[block] == 0)
                continue;
            const uint32_t x0 = static_cast<uint32_t>(block) * block_columns;
            const uint32_t x1 = std::min(x0 + block_columns, columns);
            const uint32_t from = x0 - std::min(x0, margin);
            const uint32_t to = std::min(x1 + margin, columns);
            std::vector<uint8_t> mask(static_cast<std::size_t>(to - from) * rows * 4U);
            for (uint32_t y = 0; y < rows; ++y)
                for (uint32_t x = from; x < to; ++x) {
                    const uint8_t* shown = shown_row(y) + static_cast<std::size_t>(x) * 3U;
                    const uint8_t* plate = hud_large_check_.rgb.data() + y * line +
                                           static_cast<std::size_t>(start + x) * 3U;
                    if (std::memcmp(shown, plate, 3) == 0)
                        continue;
                    auto* out =
                        mask.data() + (static_cast<std::size_t>(y) * (to - from) + x - from) * 4U;
                    std::copy_n(shown, 3, out);
                    out[3] = 255;
                }
            const auto ink = renderer::enlarged_pixels(mask, to - from, rows, large_art_scale_);
            if (ink.pixels.empty())
                continue;
            renderer::Surface part_of_bar;
            part_of_bar.width = (x1 - x0) * large_art_scale_;
            part_of_bar.height = rows * large_art_scale_;
            const std::size_t pitch = static_cast<std::size_t>(part_of_bar.width) * 3U;
            part_of_bar.rgb.resize(pitch * part_of_bar.height);
            const std::size_t first = static_cast<std::size_t>(start + x0) * large_art_scale_;
            for (uint32_t y = 0; y < part_of_bar.height; ++y)
                std::copy_n(
                    hud_large_frame_.rgb.data() +
                        (static_cast<std::size_t>(y) * hud_large_frame_.width + first) * 3U,
                    pitch,
                    part_of_bar.rgb.data() + y * pitch
                );
            match_finish::lettering(
                part_of_bar,
                ink,
                -static_cast<int>((x0 - from) * large_art_scale_),
                0,
                static_cast<int>(ink.width),
                static_cast<int>(ink.height)
            );
            const SDL_Rect part{
                static_cast<int>(first),
                0,
                static_cast<int>(part_of_bar.width),
                static_cast<int>(part_of_bar.height)
            };
            if (!SDL_UpdateTexture(
                    hud_large_texture_, &part, part_of_bar.rgb.data(), static_cast<int>(pitch)
                )) {
                release_hud_large_texture();
                return;
            }
        }
        for (uint32_t y = 0; y < rows; ++y)
            std::copy_n(shown_row(y), bar_line, hud_readout_shown_.data() + y * bar_line);
    }
    const auto scale = static_cast<float>(large_art_scale_);
    for (const auto& strip : match_hud_strips()) {
        if (strip.w <= 0 || strip.h <= 0 || strip.source_w <= 0 || strip.source_h <= 0)
            continue;
        const auto sx0 = static_cast<uint32_t>(strip.source_x);
        const auto sy0 = static_cast<uint32_t>(strip.source_y);
        const uint32_t sx1 = sx0 + static_cast<uint32_t>(strip.source_w);
        const uint32_t sy1 = sy0 + static_cast<uint32_t>(strip.source_h);
        const float across = static_cast<float>(strip.w) / static_cast<float>(strip.source_w);
        const float down = static_cast<float>(strip.h) / static_cast<float>(strip.source_h);
        if (top_ready && strip.source_x == top_bar.source_x && strip.source_y == 0) {
            const SDL_FRect from{
                static_cast<float>(sx0) * scale,
                0.0F,
                static_cast<float>(strip.source_w) * scale,
                static_cast<float>(strip.source_h) * scale
            };
            const SDL_FRect to{
                static_cast<float>(strip.x),
                static_cast<float>(strip.y),
                static_cast<float>(strip.w),
                static_cast<float>(strip.h)
            };
            SDL_RenderTexture(sdl_.renderer, hud_large_texture_, &from, &to);
            continue;
        }
        for (const renderer::SameRun& run : hud_large_same_.runs) {
            const uint32_t ix0 = std::max(run.x, sx0);
            const uint32_t iy0 = std::max(run.y, sy0);
            const uint32_t ix1 = std::min(run.x + run.width, sx1);
            const uint32_t iy1 = std::min(run.y + renderer::large_frame_tile, sy1);
            if (ix1 <= ix0 || iy1 <= iy0)
                continue;
            const SDL_FRect from{
                static_cast<float>(ix0) * scale,
                static_cast<float>(iy0) * scale,
                static_cast<float>(ix1 - ix0) * scale,
                static_cast<float>(iy1 - iy0) * scale
            };
            const float left = static_cast<float>(strip.x) + static_cast<float>(ix0 - sx0) * across;
            const float top = static_cast<float>(strip.y) + static_cast<float>(iy0 - sy0) * down;
            const float right =
                static_cast<float>(strip.x) + static_cast<float>(ix1 - sx0) * across;
            const float bottom = static_cast<float>(strip.y) + static_cast<float>(iy1 - sy0) * down;
            const SDL_FRect to{left, top, right - left, bottom - top};
            SDL_RenderTexture(sdl_.renderer, hud_large_texture_, &from, &to);
        }
    }
    present_large_preferences();

    // Continue the left sidebar's Main-Menu-style dark armor plate seamlessly
    // down to the bottom of the screen with zero horizontal break below the
    // order buttons and a clean corner flow into the bottom bar.
    int side_bottom = 0;
    for (const auto& strip : match_hud_strips()) {
        if (strip.w > 0 && strip.h > 0 && strip.x < match_layout_.left)
            side_bottom = std::max(side_bottom, strip.y + strip.h);
    }
    if (match_layout_.left > 0 && side_bottom > 0 && side_bottom < match_layout_.height) {
        const int ext_w = match_layout_.left;
        const int ext_h = match_layout_.height - side_bottom;
        const float sw = static_cast<float>(ext_w);
        const float sy = static_cast<float>(side_bottom);
        const float sh = static_cast<float>(ext_h);

        if (hud_bezel_art_ && hud_bezel_art_->width > 0 && hud_bezel_art_->height > 0 &&
            hud_bezel_art_->channels >= 3) {
            if (hud_bezel_ext_texture_ == nullptr || hud_bezel_ext_w_ != ext_w ||
                hud_bezel_ext_h_ != ext_h) {
                if (hud_bezel_ext_texture_ != nullptr)
                    SDL_DestroyTexture(hud_bezel_ext_texture_);
                hud_bezel_ext_texture_ = SDL_CreateTexture(
                    sdl_.renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, ext_w, ext_h
                );
                if (hud_bezel_ext_texture_ != nullptr) {
                    SDL_SetTextureScaleMode(hud_bezel_ext_texture_, SDL_SCALEMODE_LINEAR);
                    SDL_SetTextureBlendMode(hud_bezel_ext_texture_, SDL_BLENDMODE_NONE);
                    std::vector<uint8_t> rgb(
                        static_cast<std::size_t>(ext_w) * static_cast<std::size_t>(ext_h) * 3U
                    );
                    // Continue directly from y = 960 (where ARMPAN/CORPAN ended at 2x)
                    // scaled to match the 256-pixel sidebar width so plates align seamlessly.
                    const double scale_to_2x = 256.0 / static_cast<double>(std::max(1, ext_w));
                    for (int py = 0; py < ext_h; ++py) {
                        const uint32_t sy2 =
                            960U + static_cast<uint32_t>(
                                       std::lround(static_cast<double>(py) * scale_to_2x)
                                   );
                        const uint32_t by = mirror_coord(sy2, hud_bezel_art_->height);
                        for (int px = 0; px < ext_w; ++px) {
                            const uint32_t sx2 = static_cast<uint32_t>(
                                std::lround(static_cast<double>(px) * scale_to_2x)
                            );
                            const uint32_t bx = mirror_coord(sx2, hud_bezel_art_->width);
                            const std::size_t src_off =
                                (static_cast<std::size_t>(by) * hud_bezel_art_->width + bx) *
                                hud_bezel_art_->channels;
                            const std::size_t dst_off =
                                (static_cast<std::size_t>(py) * static_cast<std::size_t>(ext_w) +
                                 static_cast<std::size_t>(px)) *
                                3U;
                            rgb[dst_off + 0] = hud_bezel_art_->pixels[src_off + 0];
                            rgb[dst_off + 1] = hud_bezel_art_->pixels[src_off + 1];
                            rgb[dst_off + 2] = hud_bezel_art_->pixels[src_off + 2];
                        }
                    }
                    SDL_UpdateTexture(hud_bezel_ext_texture_, nullptr, rgb.data(), ext_w * 3);
                    hud_bezel_ext_w_ = ext_w;
                    hud_bezel_ext_h_ = ext_h;
                }
            }
            if (hud_bezel_ext_texture_ != nullptr) {
                const SDL_FRect dst{0.0F, sy, sw, sh};
                SDL_RenderTexture(sdl_.renderer, hud_bezel_ext_texture_, nullptr, &dst);
            }
        } else {
            SDL_SetRenderDrawBlendMode(sdl_.renderer, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(sdl_.renderer, 22, 26, 31, 255);
            const SDL_FRect dst{0.0F, sy, sw, sh};
            SDL_RenderFillRect(sdl_.renderer, &dst);
        }

        // Continuous vertical steel edge trim flowing cleanly down to the bottom
        // bar's battlefield edge (stopping at the bottom bar so the L-corner flows).
        SDL_SetRenderDrawBlendMode(sdl_.renderer, SDL_BLENDMODE_BLEND);
        const float bot_bar_top =
            static_cast<float>(match_layout_.top + match_layout_.battlefield_height());
        const float trim_end = std::max(sy, std::min(sy + sh, bot_bar_top));
        SDL_SetRenderDrawColor(sdl_.renderer, 68, 76, 86, 150);
        SDL_RenderLine(sdl_.renderer, 0.0F, sy, 0.0F, sy + sh);
        if (trim_end > sy) {
            SDL_SetRenderDrawColor(sdl_.renderer, 72, 80, 90, 180);
            SDL_RenderLine(sdl_.renderer, sw - 2.0F, sy, sw - 2.0F, trim_end);
            SDL_SetRenderDrawColor(sdl_.renderer, 9, 11, 14, 245);
            SDL_RenderLine(sdl_.renderer, sw - 1.0F, sy, sw - 1.0F, trim_end);
        }
        SDL_SetRenderDrawColor(sdl_.renderer, 9, 11, 14, 240);
        SDL_RenderLine(sdl_.renderer, 0.0F, sy + sh - 1.0F, sw, sy + sh - 1.0F);
    }
}

void Runtime::present_hd_minimap() {
    if (!match_ || !selected_tnt_ || !gamma_identity_ || sdl_.renderer == nullptr || photo_mode() ||
        match_interface_hidden() || oa::ui::display_layout::placed_mode(match_layout_))
        return;
    const auto& world = match_->state();
    if (radar_state_.built_for != &world)
        return;
    const auto& game = world.game;
    const int pic_w = game.radar_width;
    const int pic_h = game.radar_height;
    if (pic_w <= 0 || pic_h <= 0 || game.map_pixel_width <= 0 || game.map_pixel_height <= 0)
        return;

    const uint32_t hd_w = static_cast<uint32_t>(pic_w) * 2U;
    const uint32_t hd_h = static_cast<uint32_t>(pic_h) * 2U;
    const std::size_t hd_pixels = static_cast<std::size_t>(hd_w) * hd_h;

    // Build and cache the 2x de-dithered terrain image once per map/match.
    if (hd_minimap_world_ != &world || hd_minimap_w_ != hd_w || hd_minimap_h_ != hd_h ||
        hd_minimap_base_.size() != hd_pixels * 3U) {
        hd_minimap_world_ = &world;
        hd_minimap_w_ = hd_w;
        hd_minimap_h_ = hd_h;
        hd_minimap_base_.assign(hd_pixels * 3U, 0);
        const auto& map = *selected_tnt_;
        const bool has_tnt_minimap =
            map.minimap.has_value() && map.minimap->width >= hd_w && map.minimap->height >= hd_h &&
            map.minimap->palette_indices.size() >=
                static_cast<std::size_t>(map.minimap->width) * map.minimap->height;
        const bool has_tiles =
            map.attribute_width == map.tile_width * 2U &&
            map.tile_indices.size() >= static_cast<std::size_t>(map.tile_width) * map.tile_height &&
            map.tile_palette_indices.size() >= static_cast<std::size_t>(map.tile_count) * 1024U;
        const int32_t tiles_per_row = std::max<int32_t>(1, game.map_width / 2);

        std::vector<double> r(hd_pixels, 0.0), g(hd_pixels, 0.0), b(hd_pixels, 0.0);
        for (uint32_t y = 0; y < hd_h; ++y) {
            for (uint32_t x = 0; x < hd_w; ++x) {
                uint8_t idx = 0;
                if (has_tnt_minimap) {
                    idx =
                        map.minimap
                            ->palette_indices[static_cast<std::size_t>(y) * map.minimap->width + x];
                } else if (has_tiles) {
                    const int32_t map_x =
                        static_cast<int32_t>(static_cast<int64_t>(game.map_pixel_width) * x / hd_w);
                    const int32_t map_y = static_cast<int32_t>(
                        static_cast<int64_t>(game.map_pixel_height) * y / hd_h
                    );
                    const auto tile_idx =
                        static_cast<std::size_t>(tiles_per_row) * (map_y / 32) + (map_x / 32);
                    int32_t tile = tile_idx < map.tile_indices.size()
                                       ? static_cast<int32_t>(map.tile_indices[tile_idx])
                                       : 0;
                    if (tile < 0 || static_cast<uint32_t>(tile) >= map.tile_count)
                        tile = 0;
                    idx = map.tile_palette_indices
                              [(static_cast<std::size_t>(tile) * 32U + (map_y % 32)) * 32U +
                               (map_x % 32)];
                } else if (radar_state_.surfaces.picture != nullptr) {
                    const auto sx =
                        std::min<uint32_t>(x / 2U, static_cast<uint32_t>(std::max(0, pic_w - 1)));
                    const auto sy =
                        std::min<uint32_t>(y / 2U, static_cast<uint32_t>(std::max(0, pic_h - 1)));
                    idx = radar_state_.surfaces.picture
                              ->pixels[sy * radar_state_.surfaces.picture->pitch + sx];
                }
                const auto pal = static_cast<std::size_t>(idx) * 4U;
                const std::size_t out = static_cast<std::size_t>(y) * hd_w + x;
                r[out] = static_cast<double>(match_palette_[pal + 0]);
                g[out] = static_cast<double>(match_palette_[pal + 1]);
                b[out] = static_cast<double>(match_palette_[pal + 2]);
            }
        }

        // Single-pass 3x3 edge-preserving bilateral de-dither + subtle contrast lift.
        constexpr double kInv2Sigma2 = 1.0 / (2.0 * 24.0 * 24.0);
        for (int y = 0; y < static_cast<int>(hd_h); ++y) {
            for (int x = 0; x < static_cast<int>(hd_w); ++x) {
                const std::size_t c =
                    static_cast<std::size_t>(y) * hd_w + static_cast<std::size_t>(x);
                const double cr = r[c];
                const double cg = g[c];
                const double cb = b[c];
                double sr = 0.0;
                double sg = 0.0;
                double sb = 0.0;
                double sw = 0.0;
                for (int dy = -1; dy <= 1; ++dy) {
                    const int yy = std::clamp(y + dy, 0, static_cast<int>(hd_h) - 1);
                    const std::size_t row_off = static_cast<std::size_t>(yy) * hd_w;
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = std::clamp(x + dx, 0, static_cast<int>(hd_w) - 1);
                        const std::size_t i = row_off + static_cast<std::size_t>(xx);
                        const double dr = r[i] - cr;
                        const double dg = g[i] - cg;
                        const double db = b[i] - cb;
                        const double spatial =
                            (dx == 0 && dy == 0) ? 2.2 : ((dx == 0 || dy == 0) ? 1.0 : 0.65);
                        const double w =
                            spatial * std::exp(-(dr * dr + dg * dg + db * db) * kInv2Sigma2);
                        sr += r[i] * w;
                        sg += g[i] * w;
                        sb += b[i] * w;
                        sw += w;
                    }
                }
                const double mr = ((sr / sw) - 128.0) * 1.07 + 128.0;
                const double mg = ((sg / sw) - 128.0) * 1.07 + 128.0;
                const double mb = ((sb / sw) - 128.0) * 1.07 + 128.0;
                hd_minimap_base_[c * 3U + 0] = clamp_channel(mr);
                hd_minimap_base_[c * 3U + 1] = clamp_channel(mg);
                hd_minimap_base_[c * 3U + 2] = clamp_channel(mb);
            }
        }
    }

    // What the blips, the rings and the view's frame are drawn from: they
    // move with the match's ticks, the camera and the pointer alone.
    const auto pair = [](int first, int second) {
        return uint64_t{static_cast<uint32_t>(first)} << 32U | static_cast<uint32_t>(second);
    };
    const uint64_t now = frame_pacing::steady_now_ns();
    // Units uncover ground a little at a time, so the fog under the blips is
    // worked out a few times a second.
    constexpr uint64_t fog_interval_ns = 200'000'000;
    const bool fog_due = hd_minimap_fogged_.size() != hd_pixels * 3U ||
                         hd_minimap_fogged_ns_ == 0 ||
                         now - hd_minimap_fogged_ns_ >= fog_interval_ns;
    if (fog_due)
        hd_minimap_fogged_ns_ = now;
    // Shots cross the map in a second or two, so every other tick is drawn.
    const std::array<uint64_t, 7> shown{
        match_->simulation().tick / 2U,
        pair(game.radar_view_rect.x1, game.radar_view_rect.y1),
        pair(game.radar_view_rect.x2, game.radar_view_rect.y2),
        pair(game.radar_offset_x, game.radar_offset_y),
        pair(static_cast<int>(game.cursor_unit_id), static_cast<int>(game.radar_blink_flags)),
        hd_minimap_fogged_ns_,
        radar_state_.hot_unit_count
    };
    const bool redraw = hd_minimap_texture_ == nullptr || shown != hd_minimap_shown_;
    hd_minimap_fogged_.resize(hd_pixels * 3U);

    // 1. Composite terrain with smooth bilinear Fog of War & sleek tactical shroud.
    const int grid_w = std::max(1, game.map_width / 2);
    const int grid_h = std::max(1, game.map_height / 2);
    const auto grid_cells = static_cast<std::size_t>(grid_w) * static_cast<std::size_t>(grid_h);
    const bool has_sight =
        radar_state_.sight_bits.size() >= grid_cells && radar_state_.coverage.size() >= grid_cells;
    const auto viewer_bit = static_cast<uint16_t>(1U << (game.viewpoint_player & 0x1FU));

    for (uint32_t y = 0; fog_due && y < hd_h; ++y) {
        const double gy = (static_cast<double>(y) + 0.5) * static_cast<double>(grid_h) /
                              static_cast<double>(hd_h) -
                          0.5;
        const int y0 = std::clamp(static_cast<int>(std::floor(gy)), 0, grid_h - 1);
        const int y1 = std::clamp(y0 + 1, 0, grid_h - 1);
        const double fy = std::clamp(gy - static_cast<double>(y0), 0.0, 1.0);
        const double scan = (y & 1U) != 0 ? 0.965 : 1.0;

        for (uint32_t x = 0; x < hd_w; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * hd_w + x;
            const double br = static_cast<double>(hd_minimap_base_[idx * 3U + 0]);
            const double bg = static_cast<double>(hd_minimap_base_[idx * 3U + 1]);
            const double bb = static_cast<double>(hd_minimap_base_[idx * 3U + 2]);

            double explored = 1.0;
            double seen = 1.0;
            if (has_sight) {
                const double gx = (static_cast<double>(x) + 0.5) * static_cast<double>(grid_w) /
                                      static_cast<double>(hd_w) -
                                  0.5;
                const int x0 = std::clamp(static_cast<int>(std::floor(gx)), 0, grid_w - 1);
                const int x1 = std::clamp(x0 + 1, 0, grid_w - 1);
                const double fx = std::clamp(gx - static_cast<double>(x0), 0.0, 1.0);
                const auto c00 = static_cast<std::size_t>(y0) * grid_w + x0;
                const auto c10 = static_cast<std::size_t>(y0) * grid_w + x1;
                const auto c01 = static_cast<std::size_t>(y1) * grid_w + x0;
                const auto c11 = static_cast<std::size_t>(y1) * grid_w + x1;
                const auto exp_of = [&](std::size_t c) {
                    return (radar_state_.sight_bits[c] & viewer_bit) != 0 ? 1.0 : 0.0;
                };
                const auto cov_of = [&](std::size_t c) {
                    return radar_state_.coverage[c] != 0 ? 1.0 : 0.0;
                };
                const double e0 = exp_of(c00) * (1.0 - fx) + exp_of(c10) * fx;
                const double e1 = exp_of(c01) * (1.0 - fx) + exp_of(c11) * fx;
                explored = e0 * (1.0 - fy) + e1 * fy;
                const double s0 = cov_of(c00) * (1.0 - fx) + cov_of(c10) * fx;
                const double s1 = cov_of(c01) * (1.0 - fx) + cov_of(c11) * fx;
                seen = (s0 * (1.0 - fy) + s1 * fy) * explored;
            }

            // Sleek dark slate tactical shroud for explored-but-unseen terrain,
            // deep charcoal for unexplored, vivid terrain for live vision.
            const double luma = 0.299 * br + 0.587 * bg + 0.114 * bb;
            const double shroud_r = (luma * 0.40 + br * 0.14) * 0.90;
            const double shroud_g = (luma * 0.40 + bg * 0.14) * 0.96;
            const double shroud_b = (luma * 0.40 + bb * 0.14) * 1.06;

            const double vis_r = shroud_r * (1.0 - seen) + br * seen;
            const double vis_g = shroud_g * (1.0 - seen) + bg * seen;
            const double vis_b = shroud_b * (1.0 - seen) + bb * seen;

            const double out_r = (12.0 * (1.0 - explored) + vis_r * explored) * scan;
            const double out_g = (15.0 * (1.0 - explored) + vis_g * explored) * scan;
            const double out_b = (19.0 * (1.0 - explored) + vis_b * explored) * scan;

            hd_minimap_fogged_[idx * 3U + 0] = clamp_channel(out_r);
            hd_minimap_fogged_[idx * 3U + 1] = clamp_channel(out_g);
            hd_minimap_fogged_[idx * 3U + 2] = clamp_channel(out_b);
        }
    }

    if (redraw)
        hd_minimap_rgb_ = hd_minimap_fogged_;

    const auto blend_px = [&](int px, int py, double r, double g, double b, double alpha) {
        if (px < 0 || py < 0 || px >= static_cast<int>(hd_w) || py >= static_cast<int>(hd_h) ||
            alpha <= 0.0)
            return;
        const double a = std::min(1.0, alpha);
        const std::size_t off =
            (static_cast<std::size_t>(py) * hd_w + static_cast<std::size_t>(px)) * 3U;
        hd_minimap_rgb_[off + 0] =
            clamp_channel(static_cast<double>(hd_minimap_rgb_[off + 0]) * (1.0 - a) + r * a);
        hd_minimap_rgb_[off + 1] =
            clamp_channel(static_cast<double>(hd_minimap_rgb_[off + 1]) * (1.0 - a) + g * a);
        hd_minimap_rgb_[off + 2] =
            clamp_channel(static_cast<double>(hd_minimap_rgb_[off + 2]) * (1.0 - a) + b * a);
    };

    const auto draw_aa_ring = [&](double cx,
                                  double cy,
                                  double radius,
                                  double r,
                                  double g,
                                  double b,
                                  bool dashed,
                                  bool blink_phase) {
        if (radius < 1.5)
            return;
        const double outer_r = radius + 2.4;
        const double outer_r2 = outer_r * outer_r;
        const double inner_r = std::max(0.0, radius - 2.4);
        const double inner_r2 = inner_r * inner_r;
        const int max_px = static_cast<int>(hd_w) - 1;
        const int min_y = std::max(0, static_cast<int>(std::floor(cy - outer_r - 1.0)));
        const int max_y =
            std::min(static_cast<int>(hd_h) - 1, static_cast<int>(std::ceil(cy + outer_r + 1.0)));
        const auto plot_span = [&](int py, double dy, double dy2, int x_start, int x_end) {
            const int lo = std::max(0, x_start);
            const int hi = std::min(max_px, x_end);
            for (int px = lo; px <= hi; ++px) {
                const double dx = (static_cast<double>(px) + 0.5) - cx;
                const double d = std::sqrt(dx * dx + dy2);
                const double edge = std::abs(d - radius);
                if (edge > 2.4)
                    continue;
                if (dashed) {
                    const double ang = std::atan2(dy, dx) + 3.14159265358979323846;
                    const int seg =
                        static_cast<int>(std::floor(ang * 12.0 / 3.14159265358979323846));
                    if (((seg + (blink_phase ? 1 : 0)) & 1) != 0)
                        continue;
                }
                const double core = std::clamp(1.15 - edge, 0.0, 1.0);
                const double glow = std::clamp(1.0 - edge / 2.4, 0.0, 1.0) * 0.28;
                blend_px(px, py, r, g, b, std::max(core * 0.92, glow));
            }
        };
        for (int py = min_y; py <= max_y; ++py) {
            const double dy = (static_cast<double>(py) + 0.5) - cy;
            const double dy2 = dy * dy;
            if (dy2 > outer_r2)
                continue;
            const double outer_dx = std::sqrt(outer_r2 - dy2);
            const int span_left = static_cast<int>(std::floor(cx - outer_dx - 1.0));
            const int span_right = static_cast<int>(std::ceil(cx + outer_dx + 1.0));
            if (dy2 >= inner_r2) {
                plot_span(py, dy, dy2, span_left, span_right);
            } else {
                const double inner_dx = std::sqrt(inner_r2 - dy2);
                const int left_end = static_cast<int>(std::ceil(cx - inner_dx));
                const int right_start = static_cast<int>(std::floor(cx + inner_dx));
                if (left_end >= right_start) {
                    plot_span(py, dy, dy2, span_left, span_right);
                } else {
                    plot_span(py, dy, dy2, span_left, left_end);
                    plot_span(py, dy, dy2, right_start, span_right);
                }
            }
        }
    };

    // Precomputed integer-alpha blip stamps (radius 2.5 normal, 3.2 major) avoid
    // per-pixel hypot/double math when hundreds of units are on the minimap.
    struct BlipTap {
        int8_t dx{};
        int8_t dy{};
        uint16_t out_a{}; // 0..256
        uint16_t in_a{};  // 0..256
        uint8_t hi{};     // 0 or 34
    };

    const auto build_blip_stamp = [](double radius) {
        std::vector<BlipTap> taps;
        const double outer = radius + 1.15;
        const int reach = static_cast<int>(std::ceil(outer + 0.6));
        taps.reserve(static_cast<std::size_t>((2 * reach + 1) * (2 * reach + 1)));
        for (int dy_i = -reach; dy_i <= reach; ++dy_i) {
            const double dy = static_cast<double>(dy_i);
            for (int dx_i = -reach; dx_i <= reach; ++dx_i) {
                const double dx = static_cast<double>(dx_i);
                const double d = std::sqrt(dx * dx + dy * dy);
                if (d > outer + 0.6)
                    continue;
                const auto out_a = static_cast<uint16_t>(
                    std::lround(std::clamp(outer + 0.5 - d, 0.0, 1.0) * 0.88 * 256.0)
                );
                uint16_t in_a = 0;
                uint8_t hi = 0;
                if (d < radius + 0.5) {
                    in_a = static_cast<uint16_t>(
                        std::lround(std::clamp(radius + 0.45 - d, 0.0, 1.0) * 256.0)
                    );
                    if (dx < 0.0 && dy < 0.0 && d < radius * 0.65)
                        hi = 34U;
                }
                if (out_a != 0U || in_a != 0U)
                    taps.push_back(
                        {static_cast<int8_t>(dx_i), static_cast<int8_t>(dy_i), out_a, in_a, hi}
                    );
            }
        }
        return taps;
    };
    static const std::vector<BlipTap> kNormalBlipStamp = build_blip_stamp(2.5);
    static const std::vector<BlipTap> kMajorBlipStamp = build_blip_stamp(3.2);

    const auto draw_aa_blip =
        [&](double cx, double cy, bool major, uint8_t r, uint8_t g, uint8_t b, bool hovered) {
            const int ix = static_cast<int>(std::floor(cx));
            const int iy = static_cast<int>(std::floor(cy));
            const int w_i = static_cast<int>(hd_w);
            const int h_i = static_cast<int>(hd_h);
            const auto& stamp = major ? kMajorBlipStamp : kNormalBlipStamp;
            uint8_t* const rgb = hd_minimap_rgb_.data();
            for (const BlipTap& tap : stamp) {
                const int px = ix + tap.dx;
                const int py = iy + tap.dy;
                if (static_cast<unsigned>(px) >= static_cast<unsigned>(w_i) ||
                    static_cast<unsigned>(py) >= static_cast<unsigned>(h_i))
                    continue;
                const std::size_t off =
                    (static_cast<std::size_t>(py) * hd_w + static_cast<std::size_t>(px)) * 3U;
                uint32_t dr = rgb[off + 0];
                uint32_t dg = rgb[off + 1];
                uint32_t db = rgb[off + 2];
                if (tap.out_a != 0U) {
                    const uint32_t inv = 256U - tap.out_a;
                    dr = (dr * inv + 10U * tap.out_a + 128U) >> 8U;
                    dg = (dg * inv + 13U * tap.out_a + 128U) >> 8U;
                    db = (db * inv + 16U * tap.out_a + 128U) >> 8U;
                }
                if (tap.in_a != 0U) {
                    const uint32_t inv = 256U - tap.in_a;
                    const uint32_t sr = std::min<uint32_t>(255U, static_cast<uint32_t>(r) + tap.hi);
                    const uint32_t sg = std::min<uint32_t>(255U, static_cast<uint32_t>(g) + tap.hi);
                    const uint32_t sb = std::min<uint32_t>(255U, static_cast<uint32_t>(b) + tap.hi);
                    dr = (dr * inv + sr * tap.in_a + 128U) >> 8U;
                    dg = (dg * inv + sg * tap.in_a + 128U) >> 8U;
                    db = (db * inv + sb * tap.in_a + 128U) >> 8U;
                }
                rgb[off + 0] = static_cast<uint8_t>(dr);
                rgb[off + 1] = static_cast<uint8_t>(dg);
                rgb[off + 2] = static_cast<uint8_t>(db);
            }
            if (hovered)
                draw_aa_ring(cx, cy, (major ? 3.2 : 2.5) + 2.6, 255.0, 248.0, 196.0, false, false);
        };

    const auto unit_hd_x = [&](const oa::FixedVec3& pos) {
        const double wx =
            static_cast<double>(static_cast<int16_t>(static_cast<uint32_t>(pos.x) >> 16));
        return wx * static_cast<double>(hd_w) / static_cast<double>(game.map_pixel_width);
    };
    const auto unit_hd_y = [&](const oa::FixedVec3& pos) {
        const double wz =
            static_cast<double>(static_cast<int16_t>(static_cast<uint32_t>(pos.z) >> 16));
        const double wy =
            static_cast<double>(static_cast<int16_t>(static_cast<uint32_t>(pos.y) >> 16));
        return (wz - wy * 0.5) * static_cast<double>(hd_h) /
               static_cast<double>(game.map_pixel_height);
    };
    const auto dist_hd = [&](int32_t distance) {
        return static_cast<double>(distance) * static_cast<double>(hd_w) /
               static_cast<double>(game.map_pixel_width);
    };

    const bool blink =
        (game.radar_blink_flags & oa::present::world_renderer::radar_flag_blink) != 0;
    const uint32_t listed =
        std::min(radar_state_.hot_unit_count, static_cast<uint32_t>(radar_state_.hot_units.size()));

    // 2. Smooth anti-aliased sensor / jammer / interceptor range rings for selected units.
    for (uint32_t i = 0; redraw && i < listed; ++i) {
        const oa::Unit* unit = oa::world_unit_at(&world, radar_state_.hot_units[i].unit_id);
        if (unit == nullptr || unit->type_index == 0 || (unit->flags & OA_UNIT_FLAG_SELECTED) == 0)
            continue;
        const oa::UnitDef* def = oa::world_unit_def_of(&world, unit);
        if (def == nullptr)
            continue;
        const double cx = unit_hd_x(unit->position);
        const double cy = unit_hd_y(unit->position);
        if ((unit->state_flags & OA_UNIT_STATE_ACTIVE) != 0 ||
            (def->abilities & OA_UNIT_DEF_ABILITY_ON_OFFABLE) == 0) {
            if (def->radar_distance > 0)
                draw_aa_ring(
                    cx, cy, dist_hd(def->radar_distance), 58.0, 245.0, 112.0, false, false
                );
            if (def->sonar_distance > 0)
                draw_aa_ring(
                    cx, cy, dist_hd(def->sonar_distance), 64.0, 224.0, 245.0, false, false
                );
            if (def->radar_distance_jam > 0)
                draw_aa_ring(
                    cx, cy, dist_hd(def->radar_distance_jam), 255.0, 174.0, 48.0, false, false
                );
            if (def->sonar_distance_jam > 0)
                draw_aa_ring(
                    cx, cy, dist_hd(def->sonar_distance_jam), 255.0, 152.0, 64.0, false, false
                );
        }
        if ((def->flags & OA_UNIT_DEF_FLAG_ANTI_WEAPONS) != 0) {
            for (const oa::UnitWeapon& slot : unit->weapons) {
                const oa::WeaponDef* weapon = oa::world_weapon_def(&world, slot.def);
                if (weapon == nullptr || (weapon->flags & OA_WEAPON_FLAG_INTERCEPTOR) == 0)
                    continue;
                const double rad =
                    dist_hd(weapon->coverage - oa::present::world_renderer::interceptor_ring_inset);
                draw_aa_ring(cx, cy, rad, 118.0, 234.0, 255.0, slot.stockpile != 0, blink);
            }
        }
    }

    // 3. Crisp unit blips with dark outline and hover/damage emphasis.
    std::array<std::array<uint8_t, 3>, OA_PLAYER_COUNT> player_inks{};
    if (redraw)
        for (uint8_t p = 0; p < OA_PLAYER_COUNT; ++p)
            player_inks[p] = palette_rgb(oa::ui::hud::player_dot_color(world, p));
    for (uint32_t i = 0; redraw && i < listed; ++i) {
        const oa::Unit* unit = oa::world_unit_at(&world, radar_state_.hot_units[i].unit_id);
        if (unit == nullptr || unit->type_index == 0 || unit->owner_index >= OA_PLAYER_COUNT)
            continue;
        const auto& ink = player_inks[unit->owner_index];
        uint8_t ur = ink[0];
        uint8_t ug = ink[1];
        uint8_t ub = ink[2];
        if (unit->damage_countdown != 0 && !blink) {
            ur = static_cast<uint8_t>((static_cast<uint32_t>(ur) + 255U) >> 1U);
            ug = static_cast<uint8_t>((static_cast<uint32_t>(ug) + 246U) >> 1U);
            ub = static_cast<uint8_t>((static_cast<uint32_t>(ub) + 190U) >> 1U);
        }
        const oa::UnitDef* def = oa::world_unit_def_of(&world, unit);
        const bool major =
            def != nullptr && ((def->abilities & OA_UNIT_DEF_ABILITY_COMMANDER) != 0 ||
                               (def->flags & OA_UNIT_DEF_FLAG_BUILDER) != 0);
        draw_aa_blip(
            unit_hd_x(unit->position),
            unit_hd_y(unit->position),
            major,
            ur,
            ug,
            ub,
            unit->id == game.cursor_unit_id
        );
    }

    // 4. Shots over the blips: a bright dot for each, and for a nuclear
    // missile or an interceptor its owner's colour in a light ring.
    if (redraw) {
        const auto mark = palette_rgb(
            oa::present::world_renderer::game_ui_color(
                game, oa::present::world_renderer::ui_color_radar_marks
            )
        );
        auto draw_shot = [&](const oa::Projectile& shot, bool icon) {
            const double cx = unit_hd_x(shot.position);
            const double cy = unit_hd_y(shot.position);
            if (icon) {
                const auto ink =
                    shot.owner_index < OA_PLAYER_COUNT ? player_inks[shot.owner_index] : mark;
                draw_aa_blip(cx, cy, true, ink[0], ink[1], ink[2], false);
                draw_aa_ring(cx, cy, 5.2, 255.0, 248.0, 196.0, false, false);
                return;
            }
            // Two pixels a side, the size of the first game's dot here, on a
            // dark edge that keeps it in sight over snow and sand.
            const int left = static_cast<int>(std::floor(cx));
            const int top = static_cast<int>(std::floor(cy));
            for (int dy = -1; dy < 3; ++dy)
                for (int dx = -1; dx < 3; ++dx)
                    blend_px(left + dx, top + dy, 8.0, 10.0, 12.0, 0.6);
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx)
                    blend_px(left + dx, top + dy, mark[0], mark[1], mark[2], 1.0);
        };
        oa::present::world_renderer::radar_each_shot(
            world,
            radar_contact_host(),
            [](void* user, const oa::Projectile& shot, bool icon) {
                (*static_cast<decltype(draw_shot)*>(user))(shot, icon);
            },
            &draw_shot
        );
    }

    // 5. Crisp golden-yellow camera viewport rectangle with corner brackets.
    const int off_x = game.radar_offset_x;
    const int off_y = game.radar_offset_y;
    const int vx0 =
        std::clamp((game.radar_view_rect.x1 - off_x) * 2, 0, static_cast<int>(hd_w) - 1);
    const int vy0 =
        std::clamp((game.radar_view_rect.y1 - off_y) * 2, 0, static_cast<int>(hd_h) - 1);
    const int vx1 =
        std::clamp((game.radar_view_rect.x2 - off_x) * 2 + 1, 0, static_cast<int>(hd_w) - 1);
    const int vy1 =
        std::clamp((game.radar_view_rect.y2 - off_y) * 2 + 1, 0, static_cast<int>(hd_h) - 1);
    if (redraw && vx1 > vx0 && vy1 > vy0) {
        // Subtle outer dark shadow for contrast over bright snow/desert maps
        for (int x = vx0 - 1; x <= vx1 + 1; ++x) {
            blend_px(x, vy0 - 1, 8.0, 10.0, 12.0, 0.72);
            blend_px(x, vy1 + 1, 8.0, 10.0, 12.0, 0.72);
        }
        for (int y = vy0; y <= vy1; ++y) {
            blend_px(vx0 - 1, y, 8.0, 10.0, 12.0, 0.72);
            blend_px(vx1 + 1, y, 8.0, 10.0, 12.0, 0.72);
        }
        // Main crisp golden-yellow viewport border
        for (int x = vx0; x <= vx1; ++x) {
            blend_px(x, vy0, 248.0, 228.0, 130.0, 0.94);
            blend_px(x, vy1, 248.0, 228.0, 130.0, 0.94);
        }
        for (int y = vy0; y <= vy1; ++y) {
            blend_px(vx0, y, 248.0, 228.0, 130.0, 0.94);
            blend_px(vx1, y, 248.0, 228.0, 130.0, 0.94);
        }
        // Bright 6px corner brackets
        const int arm = std::min({6, (vx1 - vx0) / 3, (vy1 - vy0) / 3});
        for (int k = 0; k <= arm; ++k) {
            blend_px(vx0 + k, vy0 + 1, 255.0, 248.0, 196.0, 0.85);
            blend_px(vx1 - k, vy0 + 1, 255.0, 248.0, 196.0, 0.85);
            blend_px(vx0 + k, vy1 - 1, 255.0, 248.0, 196.0, 0.85);
            blend_px(vx1 - k, vy1 - 1, 255.0, 248.0, 196.0, 0.85);
            blend_px(vx0 + 1, vy0 + k, 255.0, 248.0, 196.0, 0.85);
            blend_px(vx1 - 1, vy0 + k, 255.0, 248.0, 196.0, 0.85);
            blend_px(vx0 + 1, vy1 - k, 255.0, 248.0, 196.0, 0.85);
            blend_px(vx1 - 1, vy1 - k, 255.0, 248.0, 196.0, 0.85);
        }
    }

    // 6. Upload & present over the minimap well with a clean dark brushed-steel recess.
    float tex_w = 0.0F;
    float tex_h = 0.0F;
    if (hd_minimap_texture_ != nullptr &&
        (!SDL_GetTextureSize(hd_minimap_texture_, &tex_w, &tex_h) ||
         static_cast<uint32_t>(tex_w) != hd_w || static_cast<uint32_t>(tex_h) != hd_h)) {
        SDL_DestroyTexture(hd_minimap_texture_);
        hd_minimap_texture_ = nullptr;
    }
    if (hd_minimap_texture_ == nullptr) {
        hd_minimap_texture_ = SDL_CreateTexture(
            sdl_.renderer,
            SDL_PIXELFORMAT_RGB24,
            SDL_TEXTUREACCESS_STREAMING,
            static_cast<int>(hd_w),
            static_cast<int>(hd_h)
        );
        if (hd_minimap_texture_ == nullptr ||
            !SDL_SetTextureScaleMode(hd_minimap_texture_, SDL_SCALEMODE_LINEAR) ||
            !SDL_SetTextureBlendMode(hd_minimap_texture_, SDL_BLENDMODE_NONE)) {
            if (hd_minimap_texture_ != nullptr)
                SDL_DestroyTexture(hd_minimap_texture_);
            hd_minimap_texture_ = nullptr;
            return;
        }
    }
    if (redraw &&
        !SDL_UpdateTexture(
            hd_minimap_texture_, nullptr, hd_minimap_rgb_.data(), static_cast<int>(hd_w * 3U)
        )) {
        hd_minimap_shown_ = {};
        return;
    }
    hd_minimap_shown_ = shown;

    const auto well_rect = oa::ui::display_layout::source_rect_to_canvas(
        match_layout_,
        0,
        0,
        oa::present::world_renderer::radar_picture_size,
        oa::present::world_renderer::radar_picture_size
    );
    const auto map_rect =
        oa::ui::display_layout::source_rect_to_canvas(match_layout_, off_x, off_y, pic_w, pic_h);

    // Clean matte dark-steel well covering non-square letterbox margins
    SDL_SetRenderDrawBlendMode(sdl_.renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(sdl_.renderer, 14, 17, 21, 255);
    const SDL_FRect well_f{
        static_cast<float>(well_rect.x),
        static_cast<float>(well_rect.y),
        static_cast<float>(well_rect.width),
        static_cast<float>(well_rect.height)
    };
    SDL_RenderFillRect(sdl_.renderer, &well_f);

    const SDL_FRect dst{
        static_cast<float>(map_rect.x),
        static_cast<float>(map_rect.y),
        static_cast<float>(map_rect.width),
        static_cast<float>(map_rect.height)
    };
    SDL_RenderTexture(sdl_.renderer, hd_minimap_texture_, nullptr, &dst);
}

void Runtime::present_large_frame(const SDL_FRect& picture) {
    if (!large_frame_wanted() || menu_drawing_.width == 0 || menu_drawing_.height == 0 ||
        menu_drawing_.width != surface_.width || menu_drawing_.height != surface_.height)
        return;
    if (!(picture.w > static_cast<float>(surface_.width)) || !(picture.h > 0.0F))
        return;
    // The noted drawing is drawn again, at its own size and larger, only
    // when it is not the drawing of the frame before.
    const uint64_t mark = renderer::draw_list_mark(menu_drawing_);
    if (!large_frame_mark_ || *large_frame_mark_ != mark) {
        trim_large_art();
        renderer::replay_small(menu_drawing_, large_frame_check_);
        // Larger pictures read for this frame stay alive until it is drawn:
        // the kept ones are dropped only between two reads, so each is
        // copied into the frame as soon as it is found.
        renderer::replay_large(
            menu_drawing_,
            large_art_scale_,
            [this](const renderer::DrawOp& op) { return large_art_of(op); },
            large_frame_
        );
        large_frame_mark_ = mark;
    }
    const auto spark = screen_ == Screen::main_menu
                           ? std::optional(renderer::menu_spark_colour(resources_.background))
                           : std::nullopt;
    renderer::same_tiles(large_frame_check_, surface_, spark, large_frame_same_);
    if (large_frame_same_.runs.empty())
        return;
    const int width = static_cast<int>(large_frame_.width);
    const int height = static_cast<int>(large_frame_.height);
    float texture_w = 0.0F;
    float texture_h = 0.0F;
    if (large_frame_texture_ != nullptr &&
        (!SDL_GetTextureSize(large_frame_texture_, &texture_w, &texture_h) ||
         static_cast<int>(texture_w) != width || static_cast<int>(texture_h) != height))
        release_large_frame_texture();
    if (large_frame_texture_ == nullptr) {
        large_frame_texture_ = SDL_CreateTexture(
            sdl_.renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, width, height
        );
        if (large_frame_texture_ == nullptr ||
            !SDL_SetTextureScaleMode(large_frame_texture_, SDL_SCALEMODE_LINEAR) ||
            !SDL_SetTextureBlendMode(large_frame_texture_, SDL_BLENDMODE_NONE)) {
            // A renderer that cannot hold the larger frame shows menus as drawn.
            release_large_frame_texture();
            large_art_scale_ = 0;
            return;
        }
    }
    if (!large_frame_texture_mark_ || *large_frame_texture_mark_ != mark) {
        if (!SDL_UpdateTexture(large_frame_texture_, nullptr, large_frame_.rgb.data(), width * 3)) {
            release_large_frame_texture();
            large_art_scale_ = 0;
            return;
        }
        large_frame_texture_mark_ = mark;
    }
    const RenderState kept(sdl_.renderer);
    kept.use_window_pixels();
    // Edges fall on whole window pixels, so that neighbouring runs meet.
    const float across = picture.w / static_cast<float>(surface_.width);
    const float down = picture.h / static_cast<float>(surface_.height);
    const auto column = [&](uint32_t x) {
        return picture.x + std::round(static_cast<float>(x) * across);
    };
    const auto row = [&](uint32_t y) {
        return picture.y + std::round(static_cast<float>(y) * down);
    };
    const auto scale = static_cast<float>(large_art_scale_);
    for (const renderer::SameRun& run : large_frame_same_.runs) {
        const SDL_FRect from{
            static_cast<float>(run.x) * scale,
            static_cast<float>(run.y) * scale,
            static_cast<float>(run.width) * scale,
            static_cast<float>(renderer::large_frame_tile) * scale
        };
        const float left = column(run.x);
        const float top = row(run.y);
        const SDL_FRect to{
            left,
            top,
            column(run.x + run.width) - left,
            row(run.y + renderer::large_frame_tile) - top
        };
        SDL_RenderTexture(sdl_.renderer, large_frame_texture_, &from, &to);
    }
    if (large_frame_same_.sparks.empty() || !spark)
        return;
    // Draw each menu spark as a layered glowing energy point over the larger
    // frame rather than a flat source-pixel block.
    SDL_SetRenderDrawBlendMode(sdl_.renderer, SDL_BLENDMODE_BLEND);
    const auto draw_spark_layer = [&](float expand, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        SDL_SetRenderDrawColor(sdl_.renderer, r, g, b, a);
        for (const renderer::SparkPixel& pixel : large_frame_same_.sparks) {
            const float left = column(pixel.x);
            const float top = row(pixel.y);
            const float width = column(pixel.x + 1) - left;
            const float height = row(pixel.y + 1) - top;
            const float pad_x = width * expand;
            const float pad_y = height * expand;
            const SDL_FRect at{
                left - pad_x, top - pad_y, width + pad_x * 2.0F, height + pad_y * 2.0F
            };
            SDL_RenderFillRect(sdl_.renderer, &at);
        }
    };
    const uint8_t sr = (*spark)[0];
    const uint8_t sg = (*spark)[1];
    const uint8_t sb = (*spark)[2];
    const auto bright = [](uint8_t channel) {
        return static_cast<uint8_t>(channel + (255U - channel) * 3U / 4U);
    };
    draw_spark_layer(1.25F, sr, sg, sb, 56);
    draw_spark_layer(0.55F, sr, sg, sb, 148);
    draw_spark_layer(0.0F, bright(sr), bright(sg), bright(sb), 255);
}

void Runtime::present_menu_sides(const SDL_FRect& picture, uint8_t light) {
    if (large_art_scale_ == 0 || !hud_bezel_art_ || sdl_.renderer == nullptr || !gamma_identity_)
        return;
    int output_w = 0;
    int output_h = 0;
    if (!SDL_GetRenderOutputSize(sdl_.renderer, &output_w, &output_h))
        return;
    const int width = static_cast<int>(std::ceil(picture.x));
    const int height = static_cast<int>(std::ceil(picture.h));
    // A few columns are left black, as is a window taller than the menu.
    constexpr int least_width = 32;
    if (width < least_width || height <= 0 || width > output_w || height > output_h + 1)
        return;
    if (menu_sides_texture_ == nullptr || menu_sides_width_ != width ||
        menu_sides_height_ != height) {
        if (menu_sides_texture_ != nullptr)
            SDL_DestroyTexture(menu_sides_texture_);
        menu_sides_texture_ = nullptr;
        const renderer::LargeArt plates = renderer::side_plates(
            *hud_bezel_art_, static_cast<uint32_t>(width), static_cast<uint32_t>(height)
        );
        if (plates.pixels.empty())
            return;
        menu_sides_texture_ = SDL_CreateTexture(
            sdl_.renderer,
            SDL_PIXELFORMAT_RGB24,
            SDL_TEXTUREACCESS_STATIC,
            static_cast<int>(plates.width),
            height
        );
        if (menu_sides_texture_ == nullptr)
            return;
        if (!SDL_SetTextureScaleMode(menu_sides_texture_, SDL_SCALEMODE_NEAREST) ||
            !SDL_SetTextureBlendMode(menu_sides_texture_, SDL_BLENDMODE_NONE) ||
            !SDL_UpdateTexture(
                menu_sides_texture_,
                nullptr,
                plates.pixels.data(),
                static_cast<int>(plates.width) * 3
            )) {
            SDL_DestroyTexture(menu_sides_texture_);
            menu_sides_texture_ = nullptr;
            return;
        }
        menu_sides_width_ = width;
        menu_sides_height_ = height;
    }
    const RenderState kept(sdl_.renderer);
    kept.use_window_pixels();
    const auto side = static_cast<float>(width);
    const auto tall = static_cast<float>(height);
    const SDL_FRect left_from{0.0F, 0.0F, side, tall};
    const SDL_FRect right_from{side, 0.0F, side, tall};
    const SDL_FRect left_to{std::round(picture.x) - side, std::round(picture.y), side, tall};
    const SDL_FRect right_to{std::round(picture.x + picture.w), std::round(picture.y), side, tall};
    std::ignore = SDL_SetTextureColorMod(menu_sides_texture_, light, light, light);
    SDL_RenderTexture(sdl_.renderer, menu_sides_texture_, &left_from, &left_to);
    SDL_RenderTexture(sdl_.renderer, menu_sides_texture_, &right_from, &right_to);
}

void Runtime::note_large_sliders(
    const renderer::Surface& frame, const renderer::LayoutScrolls& scrolls, renderer::DrawList& list
) {
    for (const auto& entry : scrolls.bars) {
        auto slider = renderer::large_slider(frame, entry.bar, large_art_scale_);
        if (!slider)
            continue;
        const uint64_t key = renderer::art_key(slider->op);
        list.ops.push_back(std::move(slider->op));
        const std::size_t bytes = slider->art.pixels.size();
        if (large_art_.try_emplace(key, std::move(slider->art)).second)
            large_art_bytes_ += bytes;
    }
}

void Runtime::present_large_preferences() {
    const auto rows = preferences_panel_rows();
    if (rows.width <= 0 || rows.height <= 0 || hud_large_texture_ == nullptr ||
        match_layout_.scale <= 0.0)
        return;
    // The page is compared where it is drawn whole: in its own copy when the
    // bottom bar sits apart from the chrome (place_preferences_rows).
    const renderer::Surface& shown =
        preferences_hud_.rgb.empty() ? match_hud_cpu_ : preferences_hud_;
    renderer::SameTiles same;
    renderer::same_tiles(hud_large_check_, shown, std::nullopt, same);
    const auto times = static_cast<float>(large_art_scale_);
    const auto scaled = [this](uint32_t value) {
        return static_cast<float>(std::lround(static_cast<double>(value) * match_layout_.scale));
    };
    const auto left = static_cast<uint32_t>(rows.x);
    const auto top = static_cast<uint32_t>(rows.y);
    const uint32_t right = left + static_cast<uint32_t>(rows.width);
    const uint32_t bottom = std::min(top + static_cast<uint32_t>(rows.height), shown.height);
    const auto bar_top = static_cast<float>(match_layout_.bottom_bar_y());
    for (const renderer::SameRun& run : same.runs) {
        const uint32_t x0 = std::max(run.x, left);
        const uint32_t y0 = std::max(run.y, top);
        const uint32_t x1 = std::min(run.x + run.width, right);
        const uint32_t y1 = std::min(run.y + renderer::large_frame_tile, bottom);
        if (x1 <= x0 || y1 <= y0 || scaled(y0) >= bar_top)
            continue;
        const SDL_FRect from{
            static_cast<float>(x0) * times,
            static_cast<float>(y0) * times,
            static_cast<float>(x1 - x0) * times,
            static_cast<float>(y1 - y0) * times
        };
        const SDL_FRect to{
            scaled(x0), scaled(y0), scaled(x1) - scaled(x0), scaled(y1) - scaled(y0)
        };
        SDL_RenderTexture(sdl_.renderer, hud_large_texture_, &from, &to);
    }
    // Where the bottom bar sits apart, its columns under the page show the
    // bar's own plate, taken from beside the page.
    if (preferences_hud_.rgb.empty() ||
        right + static_cast<uint32_t>(rows.width) > hud_drawing_.width)
        return;
    constexpr auto band = static_cast<float>(oa::ui::display_layout::kSourceBottomBarY);
    const SDL_FRect from{
        static_cast<float>(right) * times,
        band * times,
        static_cast<float>(rows.width) * times,
        (static_cast<float>(kCanvasHeight) - band) * times
    };
    const SDL_FRect to{
        scaled(left),
        bar_top,
        scaled(right) - scaled(left),
        static_cast<float>(match_layout_.height) - bar_top
    };
    SDL_RenderTexture(sdl_.renderer, hud_large_texture_, &from, &to);
}

[[nodiscard]] oa::ui::gui_input::MenuObject Runtime::input_menu() const {
    return {resources_.layout.gadgets, selected_};
}

bool Runtime::capture_photo_picture() {
    if (photo_ == nullptr)
        return false;
    const auto keep =
        [this](uint32_t kept_width, uint32_t kept_height, const std::vector<uint8_t>& rgb) {
            if (kept_width == 0 || kept_height == 0 ||
                rgb.size() != static_cast<std::size_t>(kept_width) * kept_height * 3U)
                return false;
            photo_->held_width = kept_width;
            photo_->held_height = kept_height;
            photo_->held_rgb = rgb;
            return true;
        };
    // The turned view's processor buffer is only the overlay canvas. Hold
    // the battlefield the card drew; photo mode's line is drawn over that
    // copy while the picture is held.
    if (turned_overlay_painted()) {
        renderer::Surface world;
        if (!turned_card_picture(world))
            return false;
        return keep(world.width, world.height, world.rgb);
    }
    // Full classic: one read-back of the frame's battlefield. A failed read
    // does not keep the overlay canvas.
    if (full_frame_drawn() && full_presentation()) {
        renderer::Surface world;
        if (!read_presented_world(world))
            return false;
        return keep(world.width, world.height, world.rgb);
    }
    return keep(match_world_cpu_.width, match_world_cpu_.height, match_world_cpu_.rgb);
}

void write_ppm(const fs::path& path, const renderer::Surface& surface) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
        throw std::runtime_error("cannot create snapshot: " + path_to_utf8(path));
    output << "P6\n" << surface.width << ' ' << surface.height << "\n255\n";
    output.write(
        reinterpret_cast<const char*>(surface.rgb.data()),
        static_cast<std::streamsize>(surface.rgb.size())
    );
    if (!output)
        throw std::runtime_error("cannot finish snapshot: " + path_to_utf8(path));
}

} // namespace oa::app
