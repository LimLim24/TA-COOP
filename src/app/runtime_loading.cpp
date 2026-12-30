// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Loading screen and entering/leaving a match.
#include "oa/app/runtime.hpp"
#include "engine_settings_state.hpp"
#include "oa/app/hook_call.hpp"
#include "oa/ui/decoded.hpp"
#include "oa/app/asset_files.hpp"
#include "oa/data/campaign/campaign_file.hpp"
#include "oa/sim/scenario/commander_rules.hpp"
#include "oa/sim/selection.hpp"
#include "oa/data/defs/palette.hpp"
#include "oa/ui/frontend_renderer/gadget_draw.hpp"
#include "oa/ui/frontend_renderer/large_widgets.hpp"
#include "oa/present/blit.hpp"
#include "oa/present/colour_vision/colour_vision.hpp"
#include "oa/present/palette_tables.hpp"
#include "oa/present/pcx.hpp"
#include "oa/present/raster.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace oa::app {
namespace {

bool read_image_palette(void* context, const char* path, uint8_t* palette) {
    try {
        const auto image = oa::ui::decoded::require(
            oa::decode_pcx(static_cast<const oa::AssetStore*>(context)->read(path).bytes), path
        );
        if (!image.palette)
            return false;
        std::copy(image.palette->begin(), image.palette->end(), palette);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

} // namespace

oa::PaletteBytes load_active_palette(const oa::AssetStore& assets) {
    const oa::data::defs::Files files = asset_files(assets);
    oa::PaletteBytes palette{};
    static_assert(palette.size() == oa::data::defs::palette_file_bytes);
    if (!oa::data::defs::load_palette_file(
            &files,
            "PALETTE",
            {const_cast<oa::AssetStore*>(&assets), read_image_palette},
            palette.data()
        ))
        throw std::runtime_error("palettes/PALETTE.PAL");
    return palette;
}

void Runtime::ensure_ui_colors() {
    namespace vision = oa::present::colour_vision;
    const vision::Mode mode = vision::active_mode();
    if (ui_colors_ready_ && ui_colors_mode_ == static_cast<uint8_t>(mode))
        return;
    try {
        loading_palette_ = load_active_palette(assets_);
        const auto gui = assets_.read("palettes/guipal.pal").bytes;
        oa::PaletteBytes gui_palette{};
        if (gui.size() != gui_palette.size())
            throw std::runtime_error("palette has invalid size");
        std::copy(gui.begin(), gui.end(), gui_palette.begin());
        // A failed rebuild leaves the previous table. The remap is built
        // again, then the mode writes its slots, so one mode does not stack
        // on another.
        oa::PaletteMap colours = oa::remap_palette(gui_palette, loading_palette_);
        vision::paint_mark_slots(colours, loading_palette_, mode);
        // Produced and consumed figures keep their own indices. They are not
        // written into the slots, the game or a save.
        vision::match_resource_figures(loading_palette_);
        ui_colors_ = colours;
        ui_colors_mode_ = static_cast<uint8_t>(mode);
        ui_colors_ready_ = true;
        if (match_ != nullptr) {
            auto& game = match_->state().game;
            std::copy_n(ui_colors_.begin(), sizeof game.ui_colors, game.ui_colors);
        }
    } catch (const std::exception& error) {
        std::cerr << "ui palettes unavailable: " << error.what() << '\n';
    }
}

void Runtime::refresh_mark_colours() {
    namespace vision = oa::present::colour_vision;
    const vision::Mode mode = vision::active_mode();
    if (!ui_colors_ready_) {
        // Off still builds the table the first time something draws it.
        if (mode == vision::Mode::off)
            return;
        ensure_ui_colors();
        return;
    }
    if (ui_colors_mode_ == static_cast<uint8_t>(mode))
        return;
    ensure_ui_colors();
}

void Runtime::ensure_loading_screen() {
    if (loading_background_.surface.pixels != nullptr)
        return;
    ensure_ui_colors();
    try {
        const auto bytes = assets_.read("bitmaps/Loadgame2bg.pcx").bytes;
        oa::present::MemoryReader reader{bytes};
        auto stream = oa::present::memory_reader_stream(reader);
        const auto status = oa::present::load_pcx_surface(stream, loading_background_, nullptr);
        if (status != oa::present::PcxStatus::ok) {
            loading_background_ = {};
            std::cerr << "loadgame2bg unavailable: " << oa::present::pcx_status_text(status)
                      << '\n';
        } else if (large_art_scale_ != 0) {
            // In the game's palette as it is read, whose colours no setting
            // changes, so that its larger picture is found by them.
            loading_background_rgb_ = oa::present::to_rgb(
                loading_background_.surface,
                oa::present::palette_from_bytes(load_active_palette(assets_))
            );
        }
    } catch (const std::exception& error) {
        std::cerr << "loadgame2bg unavailable: " << error.what() << '\n';
    }
    const auto load_gaf = [this](const char* path, oa::present::GafSprites& gaf) {
        try {
            const auto status = oa::present::relocate_gaf(assets_.read(path).bytes, gaf);
            if (status != oa::present::GafStatus::ok) {
                gaf = {};
                std::cerr << path << " unavailable: " << oa::present::gaf_status_text(status)
                          << '\n';
            }
        } catch (const std::exception& error) {
            std::cerr << path << " unavailable: " << error.what() << '\n';
        }
    };
    ensure_gui_font();
    load_gaf("anims/commongui.gaf", loading_gui_);
    loading_lightbar_ =
        oa::present::gaf_frame(oa::present::find_gaf_sequence(loading_gui_, "LIGHTBAR"), 0);
}

void Runtime::begin_loading_screen() {
    load_progress_.fill(0);
    loading_flash_.fill(0);
    screen_ = Screen::loading;
    apply_output_mode();
    ensure_loading_screen();
    enter_loading_display();
    pump_loading_screen();
}

void Runtime::set_load_progress(std::size_t row, uint8_t percent) {
    if (row < load_progress_.size()) {
        const auto clamped = percent > 100 ? uint8_t{100} : percent;
        if (clamped == 100 && load_progress_[row] != 100)
            loading_flash_[row] = 0x1e;
        load_progress_[row] = clamped;
    }
    // The world is built without frames; the extension keeps its own work
    // going here.
    call_hook_or_report<&Extension::load_progress>(
        extension_, hook_error_report(), *this, load_progress_.data(), load_progress_.size()
    );
    pump_loading_screen();
}

void Runtime::pump_loading_screen() {
    if (sdl_.window == nullptr && !options_.headless_check)
        return;
    screen_ = Screen::loading;
    if (options_.headless_check) {
        draw_loading_screen();
        return;
    }
    render();
    SDL_PumpEvents();
    SDL_Event event;
    // A quit asked through ScreenServices::quit or the automation endpoint
    // stops the load as the window's close button does; the run then ends.
    if (quit_requested_)
        throw std::runtime_error("loading cancelled");
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
            throw std::runtime_error("loading cancelled");
        // A reset or lost device during the load is handled as in the
        // game, so that the match's first frame finds working textures.
        if (take_render_event(event))
            continue;
        // Alt+Enter switches full screen while a match loads too. The
        // loading screen takes no other input, so whether it was Alt+Enter
        // does not matter.
        std::ignore = take_full_screen_event(event);
    }
}

void Runtime::enter_loading_display() {
    auto& display = display_.context;
    const auto palette = oa::present::palette_from_bytes(loading_palette_);
    oa::present::apply_palette_entries(
        display, palette.entries, 0, OA_PALETTE_COLORS, display.device_palette
    );
    oa::present::use_standard_offscreen(display, display_.offscreen);
}

namespace {

// Offsets into the guipal-derived colour table used for the progress chips.
constexpr std::size_t kLoadChipDoneColor = 10;
constexpr std::size_t kLoadChipBusyColor = 12;
constexpr int32_t kLoadLabelX = 0x5a;
constexpr int32_t kLoadChipLeft = 0xcd;
constexpr int32_t kLoadChipHeight = 0x14;
constexpr uint8_t kLoadFlashStep = 2;
// The rows' words lie in these columns, between the picture's left edge and
// the lamps, and this many rows down from the row's top.
constexpr int32_t kLoadLabelWidth = kLoadChipLeft - kLoadLabelX;
constexpr int32_t kLoadLabelRows = 24;
constexpr std::array<int32_t, 6> kLoadRowTops{0x87, 0xb1, 0xda, 0x106, 0x130, 0x15b};
// LIGHTBAR's size, which the larger lamps keep.
constexpr uint32_t kLoadLampsWidth = 351;
constexpr uint32_t kLoadLampsHeight = 21;

/// Returns what drawing changed in a part of a surface, as lettering.
///
/// @param before the part's pixels before, row by row
/// @param target the surface drawn on
/// @param left the part's left column
/// @param top the part's top row
/// @param palette the surface's colours
/// @return the lettering; its pixels are clear where nothing changed
renderer::DrawOp drawn_words(
    const std::vector<uint8_t>& before,
    const oa::Surface& target,
    int32_t left,
    int32_t top,
    const oa::PaletteBytes& palette
) {
    renderer::DrawOp op;
    op.kind = renderer::DrawKind::text;
    op.x = left;
    op.y = top;
    op.width = static_cast<uint32_t>(kLoadLabelWidth);
    op.height = static_cast<uint32_t>(kLoadLabelRows);
    op.pixels.assign(static_cast<std::size_t>(op.width) * op.height * 4U, 0);
    for (std::size_t at = 0; at < before.size(); ++at) {
        const auto column = static_cast<int32_t>(at % op.width);
        const auto row = static_cast<int32_t>(at / op.width);
        const uint8_t index =
            target.pixels[static_cast<std::ptrdiff_t>(top + row) * target.pitch + left + column];
        if (index == before[at])
            continue;
        const uint8_t* colour = palette.data() + static_cast<std::size_t>(index) * 4U;
        std::copy_n(colour, 3, op.pixels.data() + at * 4U);
        op.pixels[at * 4U + 3U] = 255;
    }
    return op;
}

/// Returns a part of a surface, row by row.
std::vector<uint8_t> part_of(const oa::Surface& target, int32_t left, int32_t top) {
    std::vector<uint8_t> part;
    part.reserve(static_cast<std::size_t>(kLoadLabelWidth) * kLoadLabelRows);
    for (int32_t row = 0; row < kLoadLabelRows; ++row) {
        const uint8_t* from =
            target.pixels + static_cast<std::ptrdiff_t>(top + row) * target.pitch + left;
        part.insert(part.end(), from, from + kLoadLabelWidth);
    }
    return part;
}

} // namespace

void Runtime::draw_large_loading_screen(const std::vector<renderer::DrawOp>& lettering) {
    const auto& picture = loading_background_.surface;
    if (large_art_scale_ == 0 || !gamma_identity_ || picture.pixels == nullptr ||
        picture.width != kCanvasWidth || picture.height != kCanvasHeight ||
        loading_background_rgb_.empty())
        return;
    renderer::DrawList list;
    list.width = static_cast<uint32_t>(kCanvasWidth);
    list.height = static_cast<uint32_t>(kCanvasHeight);
    renderer::DrawOp background;
    background.kind = renderer::DrawKind::picture;
    background.width = list.width;
    background.height = list.height;
    background.pixels = loading_background_rgb_;
    if (large_art_of(background) == nullptr)
        return;
    list.ops.push_back(std::move(background));
    std::vector<renderer::LargeArt> lamps;
    for (std::size_t row = 0; row < kLoadRowTops.size(); ++row) {
        const auto percent = static_cast<uint32_t>(load_progress_[row]);
        const uint8_t index = ui_colors_[percent >= 100 ? kLoadChipDoneColor : kLoadChipBusyColor];
        const uint8_t* colour = loading_palette_.data() + static_cast<std::size_t>(index) * 4U;

        // Each row is kept as it was drawn: most of the time only one moves on.
        struct DrawnRow {
            std::array<uint32_t, 5> made_for{};
            renderer::LargeArt art;
        };

        static thread_local std::array<DrawnRow, kLoadRowTops.size()> drawn;
        const std::array<uint32_t, 5> made_for{
            static_cast<uint32_t>(large_art_scale_), percent, colour[0], colour[1], colour[2]
        };
        if (drawn[row].made_for != made_for) {
            drawn[row].art = renderer::lamp_row(
                kLoadLampsWidth * large_art_scale_,
                kLoadLampsHeight * large_art_scale_,
                percent,
                {colour[0], colour[1], colour[2]},
                static_cast<uint32_t>(row)
            );
            drawn[row].made_for = made_for;
        }
        lamps.push_back(drawn[row].art);
        renderer::DrawOp place;
        place.kind = renderer::DrawKind::picture;
        place.x = kLoadChipLeft;
        place.y = kLoadRowTops[row];
        place.width = kLoadLampsWidth;
        place.height = kLoadLampsHeight;
        place.pixels.assign(static_cast<std::size_t>(place.width) * place.height * 3U, 0);
        list.ops.push_back(std::move(place));
    }
    list.ops.insert(list.ops.end(), lettering.begin(), lettering.end());
    renderer::replay_large(
        list,
        large_art_scale_,
        [&](const renderer::DrawOp& op) -> const renderer::LargeArt* {
            const auto at = static_cast<std::size_t>(&op - list.ops.data());
            if (at >= 1 && at <= lamps.size())
                return &lamps[at - 1];
            return large_art_of(op);
        },
        loading_large_frame_
    );
}

void Runtime::draw_loading_screen() {
    namespace present = oa::present;
    present::set_active_surface(&display_.offscreen.surface);
    oa::Surface target{};
    if (present::lock_display_surface(target) == 0)
        return;
    if (loading_background_.surface.pixels != nullptr)
        present::blit_surface(&target, &loading_background_.surface, 0, 0);
    const auto* font = gui_font_.sequences.empty() ? nullptr : &gui_font_;
    static constexpr std::array<const char*, 6> labels{
        "Textures", "Terrain", "Units", "Animation", "3D Data", "Explosions"
    };
    static_assert(labels.size() == kLoadRowTops.size());
    constexpr auto& bar_y = kLoadRowTops;
    std::vector<renderer::DrawOp> lettering;
    // Room for the words' part on the surface, which is the game's 640 by 480.
    const bool noted =
        large_art_scale_ != 0 && target.width >= kCanvasWidth && target.height >= kCanvasHeight;
    for (std::size_t i = 0; i < labels.size(); ++i) {
        if (loading_flash_[i] > 1)
            loading_flash_[i] = static_cast<uint8_t>(loading_flash_[i] - kLoadFlashStep);
        else
            loading_flash_[i] = 0;
        const auto percent = static_cast<int32_t>(load_progress_[i]);
        const auto chip_color =
            ui_colors_[percent >= 100 ? kLoadChipDoneColor : kLoadChipBusyColor];
        present::set_text_colors(chip_color, static_cast<int32_t>(present::text_transparent()));
        // The loading screen keeps the game's own fonts whatever the
        // Language settings say: a character a font lacks is drawn
        // in the modern fonts, as with them off. The label is in the game's
        // language, as gamedata\translate.tdf gives it.
        const char* translated = game_translation(labels[i]);
        const std::vector<uint8_t> before =
            noted ? part_of(target, kLoadLabelX, bar_y[i]) : std::vector<uint8_t>{};
        renderer::draw_gadget_text(
            &target,
            font,
            translated != nullptr ? translated : labels[i],
            kLoadLabelX,
            bar_y[i],
            renderer::gadget_text_unbounded,
            loading_flash_[i],
            false
        );
        if (noted)
            lettering.push_back(
                drawn_words(before, target, kLoadLabelX, bar_y[i], loading_palette_)
            );
        const oa::Rect32 chip{
            kLoadChipLeft, bar_y[i], kLoadChipLeft + (percent * 7) / 2, bar_y[i] + kLoadChipHeight
        };
        present::fill_clipped_rect(&target, chip, chip_color);
        // LIGHTBAR is chrome with holes over the chips; its hotspot is
        // zeroed before every draw.
        if (loading_lightbar_ != nullptr) {
            loading_lightbar_->origin_x = 0;
            loading_lightbar_->origin_y = 0;
            present::draw_sprite(&target, loading_lightbar_, kLoadChipLeft, bar_y[i]);
        }
    }
    // What an extension draws on the screen has no larger form: a frame it
    // draws on is shown as drawn.
    const auto rows_of = [&target] {
        return std::vector<uint8_t>(
            target.pixels, target.pixels + static_cast<std::ptrdiff_t>(target.pitch) * target.height
        );
    };
    const std::vector<uint8_t> own = noted ? rows_of() : std::vector<uint8_t>{};
    call_hook_or_report<&Extension::draw_loading>(
        extension_, hook_error_report(), *this, target, font
    );
    loading_large_frame_ = {};
    if (noted && own == rows_of())
        draw_large_loading_screen(lettering);
    present::unlock_display_surface();
    show_display_frame();
}

void Runtime::teardown_match() {
    // Photos accepted during the match finish writing before the match goes.
    // Leaving photo mode does not join them: the player can leave while a
    // photo is still queued.
    finish_photo_writes();
    // Orders a stepped clock still holds go with the match. The bag is
    // keyed by this runtime, so a later match at the same address starts clear.
    drop_held_play_orders();
    // Director mode holds the match's sound hooks and camera paths; it
    // gives them back before the match goes.
    leave_director_mode();
    // Photo mode holds the player's layout and camera. It gives them back
    // before the match goes, as director mode does.
    leave_photo_mode();
    call_hook_or_report<&Extension::match_event>(
        extension_, hook_error_report(), *this, MatchEvent::torn_down
    );
    // The minimap movie's listener goes with the match; its frames stay.
    forget_minimap_movie_match();
    // A team panel open as the match ended goes with it, and so do the
    // preferences its in-game menu opened.
    forget_team_panel();
    forget_match_preferences();
    // A watcher's switched view and what other machines reported go with
    // the match; the resource panel keeps its place.
    watched_player_ = OA_PLAYER_COUNT;
    watched_sight_ = WatchedSight::game;
    forget_brain_lab_match();
    resource_panel_.viewed_slot = 0;
    resource_panel_.locked_slot = 0;
    resource_panel_.dragging = false;
    shared_views_ = {};
    whiteboard_ = {};
    whiteboard_input_ = {};
    megamap_open_ = false;
    megamap_ = {};
    offline_effects_.unbind();
    offline_services_.clear_match();
    offline_services_.set_on_screen_test(nullptr, nullptr);
    effect_boundary_.clock = nullptr;
    release_live_renderer();
    reset_match_effect_sources();
    match_.reset();
    // A pause the window's absence held goes with its match; whether the
    // window is away stays.
    away_pause_.held = false;
    away_pause_.resume_ns.reset();
    // The brains this match seated go with it. A list held for the next
    // start stays: a new start tears the previous match down before it
    // configures the players that list is for.
    seated_brains_.clear();
    release_match_mutators();
    // A replay or a saved game puts the player's mutators back once its match
    // ends. A teardown before that match starts leaves the held list as it is.
    finish_loadout_once();
    // The menus keep the sides the game started with.
    restore_run_side_table();
    release_unsaved_unit_limit();
    // A later match may be built at the same address on other game data:
    // the side column's pages are measured again for it.
    side_column_measured_for_ = nullptr;
    game_speed_lock_.reset();
    end_render_tier_match();
    unit_playout_.reset();
    // Its models and radar are keyed by address; a later match can reuse the
    // addresses, and so can the sprite pages' frames.
    match_models_.reset();
    // The explosion frames rendered for its draws go too; the files they
    // were read from stay checked for the next match.
    explosion_frame_cache_.reset();
    free_full_match_state();
    // Each 3D feature's cached image and silhouette go with the match's
    // renderer, as they did when the renderer kept them.
    for (auto& feature : match_features_)
        feature.state = {};
    radar_state_.release();
    selected_match_unit_ = 0;
    hovered_match_unit_ = 0;
    on_screen_units_.clear();
    unit_info_panel_.reset();
    stop_match_tracking();
    match_hud_.reset();
    match_hud_art_.reset();
    // A GAF this match could not read is tried again in the next match.
    missing_gaf_paths_.clear();
    match_tick_blocked_ = false;
    // The rules the player's overrides changed while it ran apply from here,
    // so that the next match is built with them.
    if (engine_settings_ && engine_settings_->restored_enhanced_started)
        release_enhanced_rules_once();
    play_latest_profile();
    // A match that ended deletes the crash record. A fatal unwind never
    // reaches here, so the file stays for the next start.
    clear_mutator_sentinel();
}

void Runtime::leave_match() {
    print_shadow_reports();
    if (match_)
        call_hook_or_report<&Extension::match_event>(
            extension_, hook_error_report(), *this, MatchEvent::left
        );
    match_paused_ = false;
    match_panels_keyboard_ = false;
    leave_hud_button_focus();
    match_finished_ = false;
    // A stage belongs to the match it set up.
    stage_.reset();
    outcome_over_menu_ = false;
    match_outcome_ = sim::scenario::Outcome::ongoing;
    campaign_mission_ = false;
    stop_match_tracking();
    unit_info_panel_.reset();
    chat_composing_ = false;
    chat_buffer_.clear();
    chat_composition_.clear();
    seat_chat_.reset();
    match_zoom_ = kDefaultBattlefieldZoom;
    match_zoom_target_ = kDefaultBattlefieldZoom;
    zoom_focus_ = {};
    exact_view_ = {};
    view_hold_ = {};
    zoom_wheel_ = {};
    zoom_clock_valid_ = false;
    terrain_cache_cam_x_ = kUncachedTerrainCamera;
    terrain_cache_zoom_ = -1.0F;
    match_terrain_cache_ = {};
    far_terrain_ = {};
    match_scene_cpu_ = {};
    match_hud_cpu_ = {};
    match_world_cpu_ = {};
    destroy_match_layer_textures();
    free_accelerated_match_textures();
    teardown_match();
    start_menu_music();
    // The match that used a pack map's files is over: they are unmounted.
    release_pack_map();
}

void Runtime::enter_match_view() {
    // Mission start sets the session's cheat flag.
    if (match_)
        session_cheats_allowed_ = sim::scenario::session_cheats_allowed(
            match_session_kind(), match_->state(), session_cheats_allowed_
        );
    stop_menu_music();
    match_palette_ = load_active_palette(assets_);
    if (!texture_catalog_)
        texture_catalog_ = oa::present::world_renderer::load_texture_catalog(assets_);
    if (match_fx_.sequences.empty())
        append_gaf_file(match_fx_, "anims/FX.GAF");
    if (match_fog_.sequences.empty())
        append_gaf_file(match_fog_, "anims/FOG.GAF");
    read_build_pictures();
    load_side_hud();
    load_match_chrome();
    screen_ = Screen::match;
    selected_ = -1;
    hovered_.reset();
    match_command_ = MatchCommand::none;
    // No building site has been tested under the pointer yet.
    if (match_) {
        auto& game = match_->state().game;
        oa::sim::gameplay_input::set_pointer_flags(
            game,
            static_cast<uint8_t>(
                oa::sim::gameplay_input::pointer_flags(game) &
                ~oa::sim::gameplay_input::pointer_build_site_clear
            )
        );
    }
    apply_output_mode();
    // With --trace-input, the window and the pointer as the match begins.
    trace_window("match");
    select_local_commander();
    apply_match_hud_for_selection();
    render_match_surface();
    touch_match_started();
    // The megamap's picture is made with the match, so that its first open
    // shows at once.
    prepare_megamap_picture();
}

void Runtime::select_local_commander() {
    // A Brain Lab match's first seat is a computer's, not the person's.
    if (!match_ || brain_lab_running())
        return;
    for (auto& slot : match_->world().slots) {
        if (slot.unit_index == 0 || slot.unit == nullptr ||
            slot.owner_index != match_local_player_ || !slot.unit->type_index)
            continue;
        clear_local_selection();
        slot.unit->flags |= OA_UNIT_FLAG_SELECTED;
        match_->selection().panel_unit_id = 0;
        match_->selection().frame_flags |= oa::sim::selection::frame_flag_selection_changed;
        offline_services_.refresh_selected_unit(slot);
        selected_match_unit_ = slot.unit_index;
        status_ = "commander selected";
        return;
    }
}

} // namespace oa::app
