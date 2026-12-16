// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once
#include "oa/sim/match_runtime.hpp"
#include <string_view>

namespace oa::app::campaign_link {
using GameMatch = oa::sim::match_runtime::Match;
using Point = oa::sim::ground_orders::Point;

/// Attach only when a native campaign launcher supplied a session directory.
void begin(GameMatch& match, std::string_view mission);
/// True while this match is sharing its player with another native client.
bool active(const GameMatch& match);
/// Hold the simulation at a turn boundary, leaving presentation and input responsive.
bool ready(GameMatch& match, uint32_t tick);

/// Only human controls pass through here. AI and mission scripts run locally on both PCs.
struct Input {
    GameMatch& match;
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_ground_move(uint16_t unit, const Point& point, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_patrol(uint16_t unit, const Point& point, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_attack_ground(uint16_t unit, const Point& point, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_feature_reclaim(uint16_t unit, const Point& point, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_unload(uint16_t unit, const Point& point, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_help_build(uint16_t unit, uint16_t target, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_repair(uint16_t unit, uint16_t target, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_guard(uint16_t unit, uint16_t target, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_reclaim(uint16_t unit, uint16_t target, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_capture(uint16_t unit, uint16_t target, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_load(uint16_t unit, uint16_t target, bool queued);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_attack_command(uint16_t unit, uint16_t target, bool queued, const Point* point);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_attack_special(uint16_t unit, const Point& point, bool queued, uint16_t target);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_stop(uint16_t unit);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_mobile_build(
        uint16_t unit, uint16_t product, const Point& point, bool queued, uint8_t facing
    );
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool change_queued_count(uint16_t unit, uint8_t kind, uint16_t product, int32_t count);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_state_order(uint16_t unit, uint8_t kind, int32_t count);
    /// Submit this input at the next shared turn, or immediately in ordinary play.
    bool issue_order(
        uint16_t unit,
        uint8_t kind,
        bool queued,
        uint16_t target,
        const Point* point,
        int32_t argument,
        int32_t count
    );
    /// Preserve the selection locally while queuing self-destruct by unit id.
    void toggle_self_destruct(std::span<const uint16_t> units);
};
} // namespace oa::app::campaign_link
