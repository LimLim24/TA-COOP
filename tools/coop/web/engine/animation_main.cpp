// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// Plays the bridge's animation scene (oa_web_start_animation_scene) and
// prints, after every tick, each unit's slot, heading, bank and pitch and
// its pieces' snapshot words: translation, rotations, flags and model
// object. check_animation.cjs prints the same lines from the WebAssembly
// build through engine_host.js and holds the two to each other.
//
//   oa-web-animation TICKS

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

extern "C" {
int32_t oa_web_start_animation_scene(int32_t walkers);
const char* oa_web_error();
int32_t oa_web_order(
    int32_t player,
    int32_t order,
    int32_t unit,
    int32_t target,
    int32_t x,
    int32_t z,
    int32_t parameter,
    int32_t queue
);
int32_t oa_web_step(int32_t ticks);
const int32_t* oa_web_snapshot(int32_t flags);
}

namespace {

// Snapshot layout (oa_web_snapshot in bridge.cpp).
constexpr int32_t want_pieces = 2;
constexpr int32_t header_words = 12;
constexpr int32_t player_words = 10;
constexpr int32_t projectile_words = 12;
constexpr int32_t feature_words = 3;
constexpr int32_t order_move = 1;
// Walkers the scene places.
constexpr int32_t walkers = 2;
// The tick the second walker is sent off, and where to, in map pixels.
constexpr int32_t order_tick = 30;
constexpr int32_t order_x = 120;
constexpr int32_t order_z = 420;

/// One line of the scene's state: per unit its slot, heading, bank and
/// pitch, then its pieces' words.
std::string line(int32_t tick, const int32_t* words) {
    const int32_t unit_words = words[10];
    const int32_t piece_words = words[11];
    const int32_t* unit = words + header_words + words[6] * player_words;
    const int32_t* pieces =
        unit + words[3] * unit_words + words[4] * projectile_words + words[5] * feature_words;
    std::string out = "tick " + std::to_string(tick);
    for (int32_t n = 0; n < words[3]; ++n, unit += unit_words) {
        out += " u";
        for (const int32_t word : {unit[0], unit[6], unit[40], unit[41]})
            out += " " + std::to_string(word);
        for (int32_t k = 0; k < unit[35]; ++k) {
            out += " p";
            const int32_t* piece = pieces + (unit[34] + k) * piece_words;
            for (int32_t w = 0; w < piece_words; ++w)
                out += " " + std::to_string(piece[w]);
        }
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: oa-web-animation TICKS\n");
        return 2;
    }
    const int32_t ticks = std::atoi(argv[1]);
    if (oa_web_start_animation_scene(walkers) != 0) {
        std::fprintf(stderr, "%s\n", oa_web_error());
        return 1;
    }
    const int32_t* words = oa_web_snapshot(want_pieces);
    const int32_t second = words[header_words + words[6] * player_words + words[10]];
    for (int32_t tick = 0; tick < ticks; ++tick) {
        if (tick == order_tick &&
            oa_web_order(0, order_move, second, 0, order_x, order_z, 0, 0) != 1) {
            std::fprintf(stderr, "the order was refused\n");
            return 1;
        }
        if (oa_web_step(1) != 0) {
            std::fprintf(stderr, "%s\n", oa_web_error());
            return 1;
        }
        std::printf("%s\n", line(tick, oa_web_snapshot(want_pieces)).c_str());
    }
    return 0;
}
