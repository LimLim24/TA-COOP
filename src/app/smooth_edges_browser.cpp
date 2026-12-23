// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Smooth edges over the page's WebGL 2 context. SDL draws to the window by
// binding framebuffer null; while a frame's battlefield is drawn that
// binding is given a framebuffer of this file's own instead, so that nothing
// that draws the battlefield knows of it.

#include "smooth_edges.hpp"

#include <emscripten/em_js.h>
#include <emscripten/emscripten.h>

#include <tuple>

namespace {

// clang-format off
EM_JS(int, smooth_edges_begin, (int mode), {
    const gl = typeof GLctx === "undefined" ? null : GLctx;
    if (!gl || typeof WebGL2RenderingContext === "undefined" ||
        !(gl instanceof WebGL2RenderingContext) || gl.isContextLost()) return 0;
    const width = gl.drawingBufferWidth;
    const height = gl.drawingBufferHeight;
    let kept = Module.oaSmoothEdges;
    if (!kept || kept.gl !== gl) kept = Module.oaSmoothEdges = { gl };
    if (kept.width !== width || kept.height !== height || kept.mode !== mode) {
        for (const buffer of [kept.caught, kept.picture]) if (buffer) gl.deleteFramebuffer(buffer);
        if (kept.samples) gl.deleteRenderbuffer(kept.samples);
        if (kept.texture) gl.deleteTexture(kept.texture);
        kept.caught = kept.picture = kept.samples = kept.texture = null;
        kept.width = width;
        kept.height = height;
        kept.mode = mode;
        const bound = gl.getParameter(gl.FRAMEBUFFER_BINDING);
        // The picture the smoothed battlefield is taken from.
        kept.texture = gl.createTexture();
        const texture = gl.getParameter(gl.TEXTURE_BINDING_2D);
        gl.bindTexture(gl.TEXTURE_2D, kept.texture);
        gl.texStorage2D(gl.TEXTURE_2D, 1, gl.RGBA8, width, height);
        for (const edge of [gl.TEXTURE_WRAP_S, gl.TEXTURE_WRAP_T])
            gl.texParameteri(gl.TEXTURE_2D, edge, gl.CLAMP_TO_EDGE);
        for (const filter of [gl.TEXTURE_MIN_FILTER, gl.TEXTURE_MAG_FILTER])
            gl.texParameteri(gl.TEXTURE_2D, filter, gl.LINEAR);
        gl.bindTexture(gl.TEXTURE_2D, texture);
        kept.picture = gl.createFramebuffer();
        gl.bindFramebuffer(gl.FRAMEBUFFER, kept.picture);
        gl.framebufferTexture2D(
            gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, kept.texture, 0);
        kept.ready = gl.checkFramebufferStatus(gl.FRAMEBUFFER) === gl.FRAMEBUFFER_COMPLETE;
        if (mode === 1) {
            const most = gl.getInternalformatParameter(gl.RENDERBUFFER, gl.RGBA8, gl.SAMPLES);
            const samples = Math.min(4, most.length ? most[0] : 0);
            kept.samples = gl.createRenderbuffer();
            gl.bindRenderbuffer(gl.RENDERBUFFER, kept.samples);
            gl.renderbufferStorageMultisample(gl.RENDERBUFFER, samples, gl.RGBA8, width, height);
            gl.bindRenderbuffer(gl.RENDERBUFFER, null);
            kept.caught = gl.createFramebuffer();
            gl.bindFramebuffer(gl.FRAMEBUFFER, kept.caught);
            gl.framebufferRenderbuffer(
                gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.RENDERBUFFER, kept.samples);
            kept.ready = kept.ready && samples > 1 &&
                gl.checkFramebufferStatus(gl.FRAMEBUFFER) === gl.FRAMEBUFFER_COMPLETE;
        }
        gl.bindFramebuffer(gl.FRAMEBUFFER, bound);
    }
    if (kept.ready && mode === 2 && !kept.program) {
        const shader = (kind, source) => {
            const made = gl.createShader(kind);
            gl.shaderSource(made, source);
            gl.compileShader(made);
            return made;
        };
        const program = gl.createProgram();
        gl.attachShader(program, shader(gl.VERTEX_SHADER, UTF8ToString(_smooth_edges_corners())));
        gl.attachShader(program, shader(gl.FRAGMENT_SHADER, UTF8ToString(_smooth_edges_blend())));
        gl.linkProgram(program);
        if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
            console.error("smooth edges: " + gl.getProgramInfoLog(program));
            kept.ready = false;
        }
        kept.program = program;
        kept.corners = gl.createVertexArray();
    }
    if (!kept.ready) return 0;
    const target = mode === 1 ? kept.caught : kept.picture;
    kept.bind = gl.bindFramebuffer;
    gl.bindFramebuffer = (kind, buffer) => kept.bind.call(gl, kind, buffer || target);
    kept.bind.call(gl, gl.FRAMEBUFFER, target);
    gl.disable(gl.SCISSOR_TEST);
    gl.clearColor(0, 0, 0, 1);
    gl.clear(gl.COLOR_BUFFER_BIT);
    return 1;
});

EM_JS(void, smooth_edges_end, (int x, int y, int width, int height), {
    const kept = Module.oaSmoothEdges;
    const gl = kept.gl;
    // The binding is the context's own again.
    delete gl.bindFramebuffer;
    const bottom = kept.height - y - height;
    const right = x + width;
    const top = bottom + height;
    gl.disable(gl.SCISSOR_TEST);
    if (kept.mode === 1) {
        // The samples are averaged into the picture, which is then copied:
        // one copy cannot do both into a window of another pixel format.
        gl.bindFramebuffer(gl.READ_FRAMEBUFFER, kept.caught);
        gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, kept.picture);
        gl.blitFramebuffer(
            x, bottom, right, top, x, bottom, right, top, gl.COLOR_BUFFER_BIT, gl.NEAREST);
        gl.bindFramebuffer(gl.READ_FRAMEBUFFER, kept.picture);
        gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, null);
        gl.blitFramebuffer(
            x, bottom, right, top, x, bottom, right, top, gl.COLOR_BUFFER_BIT, gl.NEAREST);
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        return;
    }
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    gl.disable(gl.BLEND);
    gl.viewport(x, bottom, width, height);
    gl.useProgram(kept.program);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, kept.texture);
    gl.bindVertexArray(kept.corners);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    gl.bindVertexArray(null);
});
// clang-format on

} // namespace

extern "C" {

/// Returns the vertex shader: one triangle over the whole viewport.
EMSCRIPTEN_KEEPALIVE const char* smooth_edges_corners() {
    return R"(#version 300 es
void main() {
    vec2 corner = vec2(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0);
    gl_Position = vec4(corner, 0.0, 1.0);
}
)";
}

/// Returns the fragment shader. A pixel whose neighbours at its corners
/// differ in brightness by little is left as it is; at any other the
/// picture is averaged along the edge those neighbours show, over a wider
/// stretch unless that reaches past the neighbours' own brightness.
EMSCRIPTEN_KEEPALIVE const char* smooth_edges_blend() {
    return R"(#version 300 es
precision highp float;
uniform sampler2D picture;
out vec4 colour;
const vec3 weights = vec3(0.299, 0.587, 0.114);
// The least difference that is an edge: of white, and of the brightest neighbour.
const float least_difference = 0.14;
const float least_share = 0.3;
// The farthest the picture is averaged along an edge, in pixels.
const float reach = 4.0;
// How much of the averaged picture an edge takes; the rest stays its own.
const float strength = 0.75;
float brightness(ivec2 at) { return dot(texelFetch(picture, at, 0).rgb, weights); }
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    vec2 size = vec2(textureSize(picture, 0));
    vec3 here = texelFetch(picture, at, 0).rgb;
    ivec2 last = textureSize(picture, 0) - 1;
    float nw = brightness(clamp(at + ivec2(-1, -1), ivec2(0), last));
    float ne = brightness(clamp(at + ivec2(1, -1), ivec2(0), last));
    float sw = brightness(clamp(at + ivec2(-1, 1), ivec2(0), last));
    float se = brightness(clamp(at + ivec2(1, 1), ivec2(0), last));
    float middle = dot(here, weights);
    float least = min(middle, min(min(nw, ne), min(sw, se)));
    float most = max(middle, max(max(nw, ne), max(sw, se)));
    if (most - least < max(least_difference, most * least_share)) {
        colour = vec4(here, 1.0);
        return;
    }
    vec2 along = vec2((sw + se) - (nw + ne), (nw + sw) - (ne + se));
    float damped = max((nw + ne + sw + se) * 0.03125, 0.0078125);
    float scale = 1.0 / (min(abs(along.x), abs(along.y)) + damped);
    along = clamp(along * scale, -reach, reach) / size;
    vec2 place = gl_FragCoord.xy / size;
    vec3 near = 0.5 * (texture(picture, place - along / 6.0).rgb +
                       texture(picture, place + along / 6.0).rgb);
    vec3 far = 0.5 * near + 0.25 * (texture(picture, place - along * 0.5).rgb +
                                    texture(picture, place + along * 0.5).rgb);
    float reached = dot(far, weights);
    colour = vec4(mix(here, reached < least || reached > most ? near : far, strength), 1.0);
}
)";
}
}

namespace oa::app::smooth_edges {

SDL_WindowFlags ask_for_context(SDL_WindowFlags flags) {
    // SDL's OpenGL ES renderer keeps a context asked for with the window
    // when it is one it can draw with, as WebGL 2 is.
    constexpr int webgl2_major = 3;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, webgl2_major);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    return flags | SDL_WINDOW_OPENGL;
}

bool begin(SDL_Renderer* renderer, Mode mode) {
    // What SDL holds back is drawn first, and what it remembers of the
    // context's state is forgotten, before and after the script changes it.
    return mode != Mode::off && SDL_FlushRenderer(renderer) &&
           smooth_edges_begin(static_cast<int>(mode)) != 0 && SDL_FlushRenderer(renderer);
}

void end(SDL_Renderer* renderer, const SDL_Rect& part) {
    std::ignore = SDL_FlushRenderer(renderer);
    smooth_edges_end(part.x, part.y, part.w, part.h);
    std::ignore = SDL_FlushRenderer(renderer);
}

} // namespace oa::app::smooth_edges
