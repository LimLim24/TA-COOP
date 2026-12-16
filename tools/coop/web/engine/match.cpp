// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// A scripted match on the engine's own simulation, the same program built
// for the browser and for this machine. A builder, a tank and a factory
// type stand on a flat 32 by 32 cell map with no game data. The tank is
// sent to a point, stopped and sent on; the builder places and builds a
// factory. Each tick the program prints the tick and the match-state
// digest a savegame comparison uses, and on a few ticks where each unit
// stands; check.py compares the lines of the two builds.
//
//   oa-web-match [ticks]

#include "oa/sim/match_runtime.hpp"
#include "oa/sim/state_hash.hpp"
#include "oa/test/match_services.hpp"

#include <array>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

using namespace oa;

namespace {

constexpr int32_t map_cells = 32;
constexpr uint16_t builder_type = 1; // mobile builder
constexpr uint16_t factory_type = 2; // 2x2 structure that builds tanks
constexpr uint16_t tank_type = 3;    // mobile unit
constexpr std::size_t type_count = 4;
constexpr uint32_t default_ticks = 360;
constexpr uint32_t first_tick = 100;

// The orders, by the tick counted from the start of the run.
constexpr uint32_t tank_move_tick = 4;
constexpr uint32_t builder_build_tick = 8;
constexpr uint32_t tank_stop_tick = 60;
constexpr uint32_t tank_second_move_tick = 120;
constexpr std::array<uint32_t, 5> report_ticks{0, 59, 60, 119, 359};

std::array<uint32_t, 3> at(int32_t x, int32_t z) {
    return {static_cast<uint32_t>(x) << 16, 0, static_cast<uint32_t>(z) << 16};
}

sim::ground_orders::Point point(int32_t x, int32_t z) {
    return {x << 16, 0, z << 16};
}

/// The map, the unit types and the match over them; each lives as long as
/// the match.
struct Scene {
    formats::tnt::Map map;
    std::vector<sim::visibility_state::TerrainCell> terrain =
        std::vector<sim::visibility_state::TerrainCell>(map_cells * map_cells);
    std::array<sim::visibility_state::SightMask, 1> masks{};
    std::shared_ptr<formats::objects3d::Model> model =
        std::make_shared<formats::objects3d::Model>();
    std::shared_ptr<formats::cob::CobProgram> script = std::make_shared<formats::cob::CobProgram>();
    std::shared_ptr<formats::cob::CobProgram> factory_script =
        std::make_shared<formats::cob::CobProgram>();
    std::array<sim::unit_spawn::LoadedType, type_count> loaded;
    std::array<sim::unit_spawn::Type, type_count> types;
    std::array<data::unit_definitions::UnitDefinition, type_count> defs;
    data::unit_definitions::UnitTargetCategoryMasks target_masks;
    data::unit_definitions::RuntimeDefinitionMetadata metadata;
    std::array<sim::match_runtime::RuntimeTypeFields, type_count> fields{};
    std::array<uint8_t, 4> yard{4, 4, 4, 4};
    // Open-yard cells, free for a product once the yard opens.
    std::array<uint8_t, 4> factory_yard{0x35, 0x35, 0x35, 0x35};
    std::vector<sim::spatial_state::Plot> plots =
        std::vector<sim::spatial_state::Plot>(map_cells * map_cells);
    sim::combat_state::WeaponRegistry weapons;
    oa::test::QuietServices services;
    oa::test::EmptyScenario scenario;
    std::unique_ptr<sim::match_runtime::Match> match;

    Scene() {
        map.attribute_width = map.attribute_height = map_cells;
        map.attributes.resize(map_cells * map_cells);
        masks[0].width = masks[0].height = 1;
        masks[0].pixels.assign(1, 1);
        model->objects.resize(1);
        model->objects[0].name = "root";
        model->objects[0].vertices = {{0, 0, 0}, {0, 20 << 16, 0}};
        script->code = {sim::script_vm::opcode::return_};
        script->scripts = {{"Create", 0}};
        script->entry_points = {0};
        script->piece_names = {"root"};
        // Activate opens the yard (YARD_OPEN) and enters the build stance.
        using namespace sim::script_vm;
        factory_script->code = {
            opcode::return_,
            opcode::push_constant,
            18,
            opcode::push_constant,
            1,
            opcode::set_unit_value,
            opcode::push_constant,
            5,
            opcode::push_constant,
            1,
            opcode::set_unit_value,
            opcode::return_
        };
        factory_script->scripts = {{"Create", 0}, {"Activate", 1}};
        factory_script->entry_points = {0, 1};
        factory_script->piece_names = {"root"};
        for (std::size_t i = 1; i < type_count; ++i) {
            loaded[i].model = model;
            loaded[i].script = script;
            types[i].simulation.flags = OA_UNIT_DEF_FLAG_AVAILABLE;
            types[i].simulation.maximum_health = 100;
            types[i].footprint_x = types[i].footprint_z = 1;
            types[i].bm_code = 1;
            types[i].model = reinterpret_cast<uintptr_t>(model.get());
            types[i].cob = reinterpret_cast<uintptr_t>(script.get());
            defs[i].sight_distance = 200;
            defs[i].acceleration_fixed = 65536;
            defs[i].brake_rate_fixed = 65536;
            defs[i].max_velocity_fixed = 2 * 65536;
            defs[i].turn_rate = 1024;
            defs[i].worker_time = 60;
            defs[i].build_distance = 64;
            defs[i].build_time = 100;
            defs[i].build_cost_energy = 200;
            defs[i].build_cost_metal = 50;
            defs[i].energy_storage = 1000.0F;
            defs[i].metal_storage = 1000.0F;
            fields[i].definition = &defs[i];
            fields[i].yard_mask = yard;
            fields[i].runtime_metadata = &metadata;
            fields[i].target_masks = &target_masks;
        }
        types[builder_type].simulation.flags |= OA_UNIT_DEF_FLAG_BUILDER;
        types[builder_type].simulation.abilities =
            OA_UNIT_DEF_ABILITY_CAN_MOVE | OA_UNIT_DEF_ABILITY_CAN_REPAIR |
            OA_UNIT_DEF_ABILITY_CAN_RECLAMATE | OA_UNIT_DEF_ABILITY_CAN_PATROL |
            OA_UNIT_DEF_ABILITY_CAN_GUARD;
        types[factory_type].simulation.flags |= OA_UNIT_DEF_FLAG_BUILDER;
        types[factory_type].simulation.maximum_health = 1000;
        types[factory_type].bm_code = 0;
        types[factory_type].footprint_x = types[factory_type].footprint_z = 2;
        loaded[factory_type].script = factory_script;
        types[factory_type].cob = reinterpret_cast<uintptr_t>(factory_script.get());
        fields[factory_type].yard_mask = factory_yard;
        types[tank_type].simulation.abilities =
            OA_UNIT_DEF_ABILITY_CAN_MOVE | OA_UNIT_DEF_ABILITY_CAN_PATROL;
        for (const auto mobile : {builder_type, tank_type})
            defs[mobile].can_move = defs[mobile].can_patrol = true;
        for (std::size_t i = 1; i < type_count; ++i) {
            loaded[i].type = types[i];
            if (i != factory_type)
                fields[i].movement_class = 0;
        }
        loaded[tank_type].unit_name = "TANK";
        sim::match_runtime::OfflineInputs input{
            map,
            loaded,
            types,
            fields,
            weapons,
            terrain,
            masks,
            16,
            16,
            12,
            2,
            0,
            30,
            1,
            &scenario,
            {},
            plots,
            {}
        };
        match = std::make_unique<sim::match_runtime::Match>(input, services);
        match->configure_strategic_environment({0, 0.5F, 0});
        for (uint8_t p = 0; p < 2; ++p) {
            match->simulation().players[p].present = true;
            match->simulation().players[p].status = p == 0 ? 1 : 2;
            std::array<uint8_t, 10> allies{};
            allies[p] = 1;
            match->configure_player_alliances(p, allies);
            auto& player = match->state().game.players[p];
            player.energy = player.energy_storage = 1000.0F;
            player.metal = player.metal_storage = 1000.0F;
        }
        std::array<uint8_t, 10> local_allies{};
        local_allies[0] = 1;
        match->configure_outcomes(0, local_allies, true);
        match->state().game.tick = first_tick;
    }

    sim::unit_spawn::Slot* spawn(uint8_t player, uint16_t type, int32_t x, int32_t z) {
        auto* slot = match->create({player, type, at(x, z), true, 1, 0});
        return slot != nullptr && slot->unit != nullptr ? slot : nullptr;
    }

    const sim::unit_spawn::Slot* find(uint16_t type) const {
        for (const auto& slot : match->world().slots)
            if (slot.unit && slot.record.type_index == type)
                return &slot;
        return nullptr;
    }
};

void report(uint32_t step, const char* name, const sim::unit_spawn::Slot* slot) {
    if (slot == nullptr) {
        std::printf("unit %" PRIu32 " %s none\n", step, name);
        return;
    }
    std::printf(
        "unit %" PRIu32 " %s %" PRIu16 " x=%" PRId32 " z=%" PRId32 " build_remaining=%.6f\n",
        step,
        name,
        slot->unit_index,
        static_cast<int32_t>(slot->record.position.x),
        static_cast<int32_t>(slot->record.position.z),
        static_cast<double>(slot->record.build_remaining)
    );
}

} // namespace

int main(int argc, char** argv) {
    const uint32_t ticks =
        argc > 1 ? static_cast<uint32_t>(std::strtoul(argv[1], nullptr, 10)) : default_ticks;
    Scene scene;
    if (const char* fault = scene.match->fault()) {
        std::printf("fault at start: %s\n", fault);
        return 1;
    }
    auto* builder = scene.spawn(0, builder_type, 100, 100);
    auto* tank = scene.spawn(0, tank_type, 200, 200);
    if (builder == nullptr || tank == nullptr) {
        std::printf("fault: a unit was not created\n");
        return 1;
    }
    const uint16_t builder_id = builder->unit_index;
    const uint16_t tank_id = tank->unit_index;
    base::game_loop::Timing timing;
    uint32_t clock = first_tick;
    for (uint32_t step = 0; step < ticks; ++step) {
        if (step == tank_move_tick)
            (void)scene.match->issue_ground_move(tank_id, point(400, 300), false);
        if (step == builder_build_tick)
            (void)scene.match->issue_mobile_build(builder_id, factory_type, point(150, 101), false);
        if (step == tank_stop_tick)
            (void)scene.match->issue_stop(tank_id);
        if (step == tank_second_move_tick)
            (void)scene.match->issue_ground_move(tank_id, point(100, 400), false);
        scene.match->simulation().tick = clock++;
        scene.match->tick();
        if (const char* fault = scene.match->fault()) {
            std::printf("fault at %" PRIu32 ": %s\n", step, fault);
            return 1;
        }
        timing.tick = scene.match->state().game.tick;
        const uint64_t digest = sim::trace::match_state_hash(*scene.match, timing, 0, 0, nullptr);
        std::printf("tick %" PRIu32 " %016" PRIx64 "\n", step, digest);
        for (const uint32_t wanted : report_ticks)
            if (step == wanted) {
                report(step, "builder", scene.find(builder_type));
                report(step, "tank", scene.find(tank_type));
                report(step, "factory", scene.find(factory_type));
            }
    }
    return 0;
}
