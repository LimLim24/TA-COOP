// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The walker of the bridge's animation scene (oa_web_start_animation_scene
// in bridge.cpp): the units fixture's walker model
// (reader/animation_fixture.hpp) and a unit script that moves its pieces as
// a walking, aiming and firing unit's script does. No game data.

#pragma once

#include "oa/formats/cob.hpp"
#include "oa/formats/objects3d.hpp"

#include <memory>

namespace oa::coop::web::animation_scene {

/// Loads the walker's model from the fixture's 3DO bytes.
///
/// @return the model, or null when the engine's loader refuses it
std::shared_ptr<formats::objects3d::Model> walker_model();

/// Makes the walker's unit script. Create hides the flare, spins the turret
/// about its vertical axis and starts two endless scripts, each after a
/// random wait of up to a second: Walk swings the
/// legs back and forth about their x axes, waiting for each turn, and Fire
/// shows the flare and kicks the barrel back at once, hides the flare a
/// tenth of a second later and runs the barrel out again over the rest of
/// a second.
///
/// @return the script
std::shared_ptr<formats::cob::CobProgram> walker_script();

} // namespace oa::coop::web::animation_scene
