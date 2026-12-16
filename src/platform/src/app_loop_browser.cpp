// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The application loop's turn in a web browser: the program waits, with its
// stack kept, until the page's next animation frame.

#include "oa/platform/app_loop.hpp"

#include <emscripten/emscripten.h>

namespace {

// Resolves at the page's next animation frame, or after a tenth of a second
// when the page is hidden and draws no frames, so that sound, the network
// and a match's clock still move.
// clang-format off
EM_ASYNC_JS(void, wait_for_page_frame, (), {
    await new Promise(function (resolve) {
        const timer = setTimeout(resolve, 100);
        requestAnimationFrame(function () {
            clearTimeout(timer);
            resolve();
        });
    });
});
// clang-format on

} // namespace

namespace oa::platform {

void end_loop_turn() {
    wait_for_page_frame();
}

} // namespace oa::platform
