// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The application loop's turn in a web browser: the program waits, with its
// stack kept, until the page's next animation frame.

#include "oa/platform/app_loop.hpp"

#include <emscripten/emscripten.h>

namespace {

// Resolves at the page's next animation frame, or after a tenth of a second
// when the page is hidden and draws no frames, so that sound, the network
// and a match's clock still move. A graphics card that has fallen behind is
// waited for, a page frame at a time, once two frames are still to be drawn:
// the page would go on taking frames from the program, and then hold it for
// a second or more while the card caught up.
// clang-format off
EM_ASYNC_JS(void, wait_for_page_frame, (), {
    const next_frame = function () {
        return new Promise(function (resolve) {
            const timer = setTimeout(resolve, 100);
            requestAnimationFrame(function () {
                clearTimeout(timer);
                resolve();
            });
        });
    };
    const gl = typeof GLctx === "undefined" ? null : GLctx;
    if (!gl || !gl.fenceSync || gl.isContextLost()) {
        await next_frame();
        return;
    }
    let kept = Module.oaFramesOnCard;
    if (!kept || kept.gl !== gl) kept = Module.oaFramesOnCard = { gl: gl, fences: [] };
    // How long the card itself takes over a frame: one is timed at a time.
    if (kept.timer === undefined) kept.timer = gl.getExtension("EXT_disjoint_timer_query_webgl2");
    if (kept.timing) gl.endQuery(kept.timer.TIME_ELAPSED_EXT);
    kept.timing = false;
    const fence = gl.fenceSync(gl.SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (fence) kept.fences.push(fence);
    gl.flush();
    const began = performance.now();
    do {
        await next_frame();
        while (kept.fences.length > 0 && (gl.isContextLost() ||
               gl.getSyncParameter(kept.fences[0], gl.SYNC_STATUS) !== gl.UNSIGNALED))
            gl.deleteSync(kept.fences.shift());
    } while (kept.fences.length >= 2 && performance.now() - began < 1000);
    if (kept.query && (gl.isContextLost() ||
                       gl.getQueryParameter(kept.query, gl.QUERY_RESULT_AVAILABLE))) {
        const time = gl.getQueryParameter(kept.query, gl.QUERY_RESULT);
        if (time > 0 && time < 1e9) {
            const before = Module.oaCardMilliseconds || time / 1e6;
            Module.oaCardMilliseconds = before + (time / 1e6 - before) * 0.1;
        }
        gl.deleteQuery(kept.query);
        kept.query = null;
    }
    if (kept.timer && !kept.query && !gl.isContextLost()) {
        kept.query = gl.createQuery();
        gl.beginQuery(kept.timer.TIME_ELAPSED_EXT, kept.query);
        kept.timing = true;
    }
    // A card that never answers is not waited for again.
    while (kept.fences.length >= 8) gl.deleteSync(kept.fences.shift());
});

EM_JS(double, card_milliseconds, (), { return Module.oaCardMilliseconds || 0; });
// clang-format on

} // namespace

namespace oa::platform {

void end_loop_turn() {
    wait_for_page_frame();
}

double card_frame_milliseconds() {
    return card_milliseconds();
}

} // namespace oa::platform
