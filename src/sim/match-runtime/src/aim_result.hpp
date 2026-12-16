// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "oa/core/unit.h"
#include "oa/sim/weapon_execution/weapon_launch.hpp"

#include <cstdint>

namespace oa::sim::match_runtime {

/// The return callback of a weapon slot's Aim script: the script's answer
/// becomes the slot's aim_ready (record_aim_result). A named type, so that a
/// resume image can tell which slot a running Aim script answers to.
struct AimResult {
    UnitWeapon* weapon{};

    /// Records the Aim script's answer in the slot.
    ///
    /// @param result the value the script's RETURN popped
    void operator()(int32_t result) const noexcept {
        sim::weapon_execution::record_aim_result(*weapon, result);
    }
};

} // namespace oa::sim::match_runtime
