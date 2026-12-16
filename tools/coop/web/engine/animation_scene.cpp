// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "animation_scene.hpp"

#include "animation_fixture.hpp"
#include "oa/sim/script_vm.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace oa::coop::web::animation_scene {
namespace {

namespace fixture = animation_fixture;
namespace opcode = sim::script_vm::opcode;

/// Axes of a piece instruction.
constexpr uint32_t x_axis = 0;
constexpr uint32_t y_axis = 1;
constexpr uint32_t z_axis = 2;
/// The scripts, by index.
constexpr uint32_t create_script = 0;
constexpr uint32_t walk_script = 1;
constexpr uint32_t fire_script = 2;
/// A leg's swing either way, in angle units (65536 a turn): 33 degrees.
constexpr int32_t leg_swing = 6000;
/// The legs' turn speed, angle units a second.
constexpr int32_t leg_speed = 24000;
/// The turret's spin, angle units a second: a turn in six seconds.
constexpr int32_t turret_spin = 10923;
/// The barrel's kick back along its z axis (the model faces -z), 16.16 map
/// pixels, and the speed it runs out again at, 16.16 map pixels a second.
constexpr int32_t barrel_kick = 4 * 65536;
constexpr int32_t barrel_return = 5 * 65536;
/// Most milliseconds Walk and Fire wait before they start, so that walkers
/// made together fall out of step.
constexpr int32_t start_spread = 990;
/// How long the flare shows, and the rest of a shot's second, milliseconds.
constexpr int32_t flash_time = 100;
constexpr int32_t reload_rest = 900;

/// Appends the words of a value pushed on the script's stack.
void push(std::vector<uint32_t>& code, int32_t value) {
    code.insert(code.end(), {opcode::push_constant, static_cast<uint32_t>(value)});
}

/// Appends a turn of a piece to an angle at a speed.
void turn(std::vector<uint32_t>& code, uint32_t piece, uint32_t axis, int32_t to, int32_t speed) {
    push(code, speed);
    push(code, to);
    code.insert(code.end(), {opcode::turn, piece, axis});
}

/// Appends a sleep of a random time up to start_spread milliseconds.
void sleep_a_while(std::vector<uint32_t>& code) {
    push(code, 0);
    push(code, start_spread);
    code.push_back(opcode::random);
    code.push_back(opcode::sleep);
}

} // namespace

std::shared_ptr<formats::objects3d::Model> walker_model() {
    const std::vector<uint8_t> bytes = fixture::walker_model();
    auto model = formats::objects3d::load_3do(std::as_bytes(std::span(bytes)));
    if (!model.ok())
        return nullptr;
    return std::make_shared<formats::objects3d::Model>(std::move(*model.value));
}

std::shared_ptr<formats::cob::CobProgram> walker_script() {
    auto script = std::make_shared<formats::cob::CobProgram>();
    auto& code = script->code;
    std::vector<uint32_t> entries(3);

    entries[create_script] = static_cast<uint32_t>(code.size());
    code.insert(code.end(), {opcode::hide, fixture::walker_flare});
    push(code, 0); // no spin-up: the turret turns at full speed at once
    push(code, turret_spin);
    code.insert(code.end(), {opcode::spin, fixture::walker_turret, y_axis});
    code.insert(code.end(), {opcode::start_script, walk_script, 0});
    code.insert(code.end(), {opcode::start_script, fire_script, 0});
    code.push_back(opcode::return_);

    entries[walk_script] = static_cast<uint32_t>(code.size());
    sleep_a_while(code);
    const auto walk = static_cast<uint32_t>(code.size());
    for (const int32_t swing : {leg_swing, -leg_swing}) {
        turn(code, fixture::walker_left_leg, x_axis, swing, leg_speed);
        turn(code, fixture::walker_right_leg, x_axis, -swing, leg_speed);
        code.insert(code.end(), {opcode::wait_turn, fixture::walker_left_leg, x_axis});
    }
    code.insert(code.end(), {opcode::jump, walk});

    entries[fire_script] = static_cast<uint32_t>(code.size());
    sleep_a_while(code);
    const auto fire = static_cast<uint32_t>(code.size());
    code.insert(code.end(), {opcode::show, fixture::walker_flare});
    push(code, barrel_kick);
    code.insert(code.end(), {opcode::move_now, fixture::walker_barrel, z_axis});
    push(code, flash_time);
    code.push_back(opcode::sleep);
    code.insert(code.end(), {opcode::hide, fixture::walker_flare});
    push(code, barrel_return);
    push(code, 0);
    code.insert(code.end(), {opcode::move, fixture::walker_barrel, z_axis});
    push(code, reload_rest);
    code.push_back(opcode::sleep);
    code.insert(code.end(), {opcode::jump, fire});

    script->entry_points = entries;
    script->scripts = {
        {"Create", entries[create_script]},
        {"Walk", entries[walk_script]},
        {"Fire", entries[fire_script]},
    };
    for (const char* name : fixture::walker_pieces)
        script->piece_names.emplace_back(name);
    return script;
}

} // namespace oa::coop::web::animation_scene
