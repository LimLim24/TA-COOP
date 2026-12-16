// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// A made-up walker model for the animation checks, written as a 3DO file:
// a body with two legs, and a turret whose barrel carries a muzzle flash.
// It faces -z, as the game's models do.
// The units fixture (units_fixture.cpp) stores it in its archive as
// objects3d/FXWALK.3DO, and the engine's animation scene
// (engine/animation_scene.cpp) loads the same bytes and moves its pieces
// with a test script, so that the page's posed drawing and the engine's
// piece transforms describe one model. It holds no game data.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace oa::coop::web::animation_fixture {

/// The model's name, objects3d/<name>.3do.
inline constexpr const char* walker_object = "FXWALK";

/// The walker's pieces in file order, which is also its script's piece order.
inline constexpr std::array<const char*, 6> walker_pieces{
    "base", "lleg", "rleg", "turret", "barrel", "flare"
};

/// Index of each piece in walker_pieces.
enum WalkerPiece : uint32_t {
    walker_base = 0,
    walker_left_leg = 1,
    walker_right_leg = 2,
    walker_turret = 3,
    walker_barrel = 4,
    walker_flare = 5,
};

/// The palette index of the flash's colour, a bright one in the fixture's
/// palette.
inline constexpr int32_t flash_colour = 252;

namespace detail {

/// Bytes of one 3DO object record, one vertex and one primitive record.
inline constexpr std::size_t object_bytes = 52;
inline constexpr std::size_t primitive_bytes = 32;
/// 3DO units a map pixel.
inline constexpr int32_t units_per_pixel = 65536;
/// No link: an object without a sibling or child stores 0.
inline constexpr int32_t no_link = 0;

/// Writes a little-endian 32-bit word.
///
/// @param[in,out] out the bytes, holding at least `at` + 4
/// @param at where the word starts
/// @param value the word
inline void put32(std::vector<uint8_t>& out, std::size_t at, int32_t value) {
    const auto word = static_cast<uint32_t>(value);
    for (std::size_t i = 0; i < 4; ++i)
        out[at + i] = static_cast<uint8_t>(word >> (8 * i));
}

/// Writes a little-endian 16-bit word.
///
/// @param[in,out] out the bytes, holding at least `at` + 2
/// @param at where the word starts
/// @param value the word; its low 16 bits are written
inline void put16(std::vector<uint8_t>& out, std::size_t at, uint32_t value) {
    out[at] = static_cast<uint8_t>(value);
    out[at + 1] = static_cast<uint8_t>(value >> 8);
}

/// One face: a texture over four corners, or a colour.
struct Face {
    std::array<uint16_t, 4> corners{};
    std::string texture; ///< empty for a coloured face
    int32_t colour{};
};

/// One piece: its offset from its parent and a box of eight corners, in map
/// pixels, and its parent's index (or -1 for the root).
struct Piece {
    std::string name;
    std::array<int32_t, 3> offset{};
    std::array<int32_t, 3> low{};
    std::array<int32_t, 3> high{};
    std::string top;  ///< the top face's texture, or empty for `colour`
    std::string side; ///< the walls' texture, or empty for `colour`
    int32_t colour{};
    int32_t parent{-1};
};

/// Writes pieces, each listed after its parent, as a 3DO file: each piece's
/// first child and next sibling linked in list order.
///
/// @param pieces the pieces, the root first
/// @return the file's bytes
inline std::vector<uint8_t> write_model(const std::vector<Piece>& pieces) {
    std::vector<uint8_t> out(pieces.size() * object_bytes);
    for (std::size_t p = 0; p < pieces.size(); ++p) {
        const Piece& piece = pieces[p];
        const std::size_t record = p * object_bytes;
        const std::size_t name_at = out.size();
        out.insert(out.end(), piece.name.begin(), piece.name.end());
        out.push_back(0);
        // Corners 0..3 the bottom and 4..7 the top, counter-clockwise from
        // the low x, low z corner.
        const std::size_t vertices_at = out.size();
        for (const int32_t y : {piece.low[1], piece.high[1]})
            for (const auto& [x, z] : std::array<std::array<int32_t, 2>, 4>{
                     {{piece.low[0], piece.low[2]},
                      {piece.high[0], piece.low[2]},
                      {piece.high[0], piece.high[2]},
                      {piece.low[0], piece.high[2]}}
                 })
                for (const int32_t c : {x, y, z}) {
                    out.resize(out.size() + 4);
                    put32(out, out.size() - 4, c * units_per_pixel);
                }
        std::vector<Face> faces{{{4, 5, 6, 7}, piece.top, piece.colour}};
        for (uint16_t a = 0; a < 4; ++a) {
            const auto b = static_cast<uint16_t>((a + 1) % 4);
            faces.push_back(
                {{static_cast<uint16_t>(a + 4), static_cast<uint16_t>(b + 4), b, a},
                 piece.side,
                 piece.colour}
            );
        }
        std::vector<std::size_t> corners_at;
        std::vector<std::size_t> texture_at;
        for (const Face& face : faces) {
            corners_at.push_back(out.size());
            for (const uint16_t corner : face.corners) {
                out.resize(out.size() + 2);
                put16(out, out.size() - 2, corner);
            }
            texture_at.push_back(out.size());
            out.insert(out.end(), face.texture.begin(), face.texture.end());
            out.push_back(0);
        }
        const std::size_t primitives_at = out.size();
        for (std::size_t f = 0; f < faces.size(); ++f) {
            out.resize(out.size() + primitive_bytes);
            const std::size_t r = out.size() - primitive_bytes;
            put32(out, r, faces[f].colour);
            put32(out, r + 4, static_cast<int32_t>(faces[f].corners.size()));
            put32(out, r + 12, static_cast<int32_t>(corners_at[f]));
            put32(out, r + 16, faces[f].texture.empty() ? 0 : static_cast<int32_t>(texture_at[f]));
            put32(out, r + 28, faces[f].texture.empty() ? 1 : 0);
        }
        put32(out, record, 1);
        put32(out, record + 4, 8);
        put32(out, record + 8, static_cast<int32_t>(faces.size()));
        put32(out, record + 12, -1);
        for (std::size_t axis = 0; axis < 3; ++axis)
            put32(out, record + 16 + axis * 4, piece.offset[axis] * units_per_pixel);
        put32(out, record + 28, static_cast<int32_t>(name_at));
        put32(out, record + 36, static_cast<int32_t>(vertices_at));
        put32(out, record + 40, static_cast<int32_t>(primitives_at));
        int32_t sibling = no_link;
        for (std::size_t q = p + 1; q < pieces.size() && sibling == no_link; ++q)
            if (pieces[q].parent == piece.parent)
                sibling = static_cast<int32_t>(q * object_bytes);
        int32_t child = no_link;
        for (std::size_t q = p + 1; q < pieces.size() && child == no_link; ++q)
            if (pieces[q].parent == static_cast<int32_t>(p))
                child = static_cast<int32_t>(q * object_bytes);
        put32(out, record + 44, sibling);
        put32(out, record + 48, child);
    }
    return out;
}

} // namespace detail

/// The walker as a 3DO file. Its textures are the units fixture's (fxplate,
/// fxside and the team texture fxteam); without them its faces take the
/// missing-texture colour.
///
/// @return the file's bytes
inline std::vector<uint8_t> walker_model() {
    using detail::Piece;
    return detail::write_model({
        {"base", {0, 0, 0}, {-8, 6, -6}, {8, 16, 6}, "fxplate", "fxside", 30, -1},
        {"lleg", {-5, 8, 0}, {-2, -8, -2}, {2, 0, 2}, "", "", 40, 0},
        {"rleg", {5, 8, 0}, {-2, -8, -2}, {2, 0, 2}, "", "", 40, 0},
        {"turret", {0, 16, 0}, {-5, 0, -5}, {5, 4, 5}, "fxteam", "fxplate", 30, 0},
        {"barrel", {0, 2, -4}, {-1, -1, -12}, {1, 1, 0}, "", "", 20, 3},
        {"flare", {0, 0, -13}, {-3, -3, -5}, {3, 3, 0}, "", "", flash_colour, 4},
    });
}

} // namespace oa::coop::web::animation_fixture
