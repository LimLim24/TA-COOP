// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Pacing rules of the application loop: the event loop that runs the idle
// tick and sweeps finished sound streams, and how it gives the system its
// turn between passes.

#include <cstdint>

namespace oa::platform {

// The sweep runs after an idle tick once more than this many milliseconds
// passed since the previous one.
inline constexpr int32_t finished_stream_sweep_after_ms = 99;

/// Tests whether the finished-stream sweep is due after an idle tick.
///
/// @param now_ms host millisecond tick count
/// @param last_sweep_ms tick count of the previous sweep
/// @return true when more than finished_stream_sweep_after_ms passed; the
///         difference is signed, so a clock that steps back waits
[[nodiscard]] constexpr bool
finished_stream_sweep_due(uint32_t now_ms, uint32_t last_sweep_ms) noexcept {
    return static_cast<int32_t>(now_ms - last_sweep_ms) > finished_stream_sweep_after_ms;
}

/// Tests whether the loop should block waiting for events.
///
/// An inactive application only waits for events, unless a live multiplayer
/// game or an online session has to keep running.
///
/// @param active whether the application has focus
/// @param live_multiplayer_game whether a multiplayer game is running
/// @param online_session whether an online session is open
/// @return true when the loop may block
[[nodiscard]] constexpr bool application_waits_for_events(
    bool active, bool live_multiplayer_game, bool online_session
) noexcept {
    return !active && !live_multiplayer_game && !online_session;
}

/// Whether the application loop gives control back to the system after each
/// of its turns, rather than blocking in a wait for events or for the next
/// frame: true in a web browser, whose page draws and takes input only
/// between the program's turns and spaces them by its own frame clock.
inline constexpr bool loop_returns_between_turns =
#if defined(__EMSCRIPTEN__)
    true;
#else
    false;
#endif

#if defined(__EMSCRIPTEN__)
/// Ends one turn of the application loop: the page draws what the turn
/// presented and takes its input, and the loop goes on at the page's next
/// frame. The program's stack is kept while it waits.
void end_loop_turn();

/// Returns how long the graphics card itself takes over a frame, smoothed
/// over the last frames, in milliseconds; 0 where the page cannot tell.
[[nodiscard]] double card_frame_milliseconds();
#else
/// Ends one turn of the application loop. A loop that blocks in its own
/// waits has nothing to give back to the system.
inline void end_loop_turn() noexcept {
}

/// Returns 0: only a web page is asked for the card's time.
[[nodiscard]] inline double card_frame_milliseconds() noexcept {
    return 0;
}
#endif

} // namespace oa::platform
