// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "campaign_link.hpp"
#include "oa/core/unit.h"
#include "oa/data/mission_types.hpp"
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace oa::app::campaign_link {
namespace {
namespace fs = std::filesystem;
enum class Action {
    issue_ground_move,
    issue_patrol,
    issue_attack_ground,
    issue_feature_reclaim,
    issue_unload,
    issue_help_build,
    issue_repair,
    issue_guard,
    issue_reclaim,
    issue_capture,
    issue_load,
    issue_attack_command,
    issue_attack_special,
    issue_stop,
    issue_mobile_build,
    change_queued_count,
    issue_state_order,
    issue_order,
    destruct
};

struct Order {
    Action action{};
    uint16_t unit{}, target{}, product{};
    unsigned kind{}, facing{};
    int32_t argument{}, count{};
    bool queued{}, has_point{};
    Point point{};
};

struct Session {
    GameMatch* match{};
    fs::path directory;
    std::vector<Order> pending;
    uint32_t mission{}, turn{}, next_tick{};
    uint64_t map{};
    bool sent{}, failed{};
};

thread_local Session session;
constexpr uint32_t turn_ticks = 4;
constexpr std::size_t max_orders = 4096;

bool submit(const Order& order) {
    if (session.pending.size() >= max_orders)
        return false;
    session.pending.push_back(order);
    return true;
}

bool allowed(unsigned kind, std::initializer_list<const char*> names) {
    for (const char* name : names)
        if (kind == oa::data::mission_types::index_for_name(name))
            return true;
    return false;
}

void apply(GameMatch& match, const Order& o) {
    auto& w = match.state();
    if (!o.unit || o.unit >= w.unit_slot_count || o.target >= w.unit_slot_count ||
        o.product >= w.unit_def_count || !w.units || o.kind > 255 || o.facing > 3)
        return;
    const auto& unit = w.units[o.unit];
    if (unit.owner_index != w.game.local_player_index || !(unit.flags & OA_UNIT_FLAG_LIVE))
        return;
    if (o.target && !(w.units[o.target].flags & OA_UNIT_FLAG_LIVE))
        return;
    switch (o.action) {
    case Action::issue_ground_move:
        match.issue_ground_move(o.unit, o.point, o.queued);
        break;
    case Action::issue_patrol:
        match.issue_patrol(o.unit, o.point, o.queued);
        break;
    case Action::issue_attack_ground:
        match.issue_attack_ground(o.unit, o.point, o.queued);
        break;
    case Action::issue_feature_reclaim:
        match.issue_feature_reclaim(o.unit, o.point, o.queued);
        break;
    case Action::issue_unload:
        match.issue_unload(o.unit, o.point, o.queued);
        break;
    case Action::issue_help_build:
        if (!o.target || o.unit == o.target)
            return;
        match.issue_help_build(o.unit, o.target, o.queued);
        break;
    case Action::issue_repair:
        if (!o.target || o.unit == o.target)
            return;
        match.issue_repair(o.unit, o.target, o.queued);
        break;
    case Action::issue_guard:
        if (!o.target || o.unit == o.target)
            return;
        match.issue_guard(o.unit, o.target, o.queued);
        break;
    case Action::issue_reclaim:
        if (!o.target || o.unit == o.target)
            return;
        match.issue_reclaim(o.unit, o.target, o.queued);
        break;
    case Action::issue_capture:
        if (!o.target || o.unit == o.target)
            return;
        match.issue_capture(o.unit, o.target, o.queued);
        break;
    case Action::issue_load:
        if (!o.target || o.unit == o.target)
            return;
        match.issue_load(o.unit, o.target, o.queued);
        break;
    case Action::issue_attack_command:
        if (!o.target || o.unit == o.target)
            return;
        match.issue_attack_command(o.unit, o.target, o.queued, o.has_point ? &o.point : nullptr);
        break;
    case Action::issue_attack_special:
        match.issue_attack_special(o.unit, o.point, o.queued, o.target);
        break;
    case Action::issue_stop:
        match.issue_stop(o.unit);
        break;
    case Action::issue_mobile_build:
        if (!o.product || o.facing > 3)
            return;
        match.issue_mobile_build(
            o.unit, o.product, o.point, o.queued, static_cast<uint8_t>(o.facing)
        );
        break;
    case Action::change_queued_count:
        if (!allowed(o.kind, {"BUILDWEAPON", "BUILDINGBUILD"}) || o.count < -1000 || o.count > 1000)
            return;
        match.change_queued_count(o.unit, static_cast<uint8_t>(o.kind), o.product, o.count);
        break;
    case Action::issue_state_order:
        if (!allowed(
                o.kind,
                {"ACTIVATE",
                 "DEACTIVATE",
                 "STANDING_FIREORDER",
                 "STANDING_MOVEORDER",
                 "CLOAK_ON",
                 "CLOAK_OFF"}
            ) ||
            o.count < 0 || o.count > 2)
            return;
        match.issue_state_order(o.unit, static_cast<uint8_t>(o.kind), o.count);
        break;
    case Action::issue_order:
        if (!allowed(o.kind, {"RESURRECT", "VTOL_LANDING"}) || o.argument || o.count)
            return;
        match.issue_order(
            o.unit,
            static_cast<uint8_t>(o.kind),
            o.queued,
            o.target,
            o.has_point ? &o.point : nullptr,
            o.argument,
            o.count
        );
        break;
    case Action::destruct:
        match.toggle_self_destruct(std::span<const uint16_t>(&o.unit, 1));
        break;
    }
}

// Only simulation facts are compared. Camera positions and selected units are local.
uint64_t signature(GameMatch& match) {
    const auto& w = match.state();
    uint64_t hash = session.map;
    auto add = [&](uint32_t value) { hash = (hash ^ value) * 1099511628211ULL; };
    add(w.game.difficulty);
    add(w.game.local_player_index);
    add(w.game.map_width);
    add(w.game.map_height);
    for (uint32_t id = 1; id < w.unit_slot_count; ++id) {
        const auto& u = w.units[id];
        if (!(u.flags & OA_UNIT_FLAG_LIVE))
            continue;
        add(id);
        add(u.owner_index);
        add(u.type_index);
        add(u.health);
        add(u.position.x);
        add(u.position.y);
        add(u.position.z);
    }
    return hash;
}

void send(GameMatch& match, uint32_t tick) {
    const auto tmp = session.directory / "sending";
    std::ofstream file(tmp, std::ios::binary);
    file << session.mission << ' ' << session.turn << ' ' << tick << ' ' << signature(match)
         << '\n';
    for (const auto& o : session.pending)
        file << static_cast<int>(o.action) << ' ' << o.unit << ' ' << o.target << ' ' << o.product
             << ' ' << o.kind << ' ' << o.facing << ' ' << o.argument << ' ' << o.count << ' '
             << o.queued << ' ' << o.has_point << ' ' << o.point[0] << ' ' << o.point[1] << ' '
             << o.point[2] << '\n';
    file.close();
    if (!file)
        throw std::runtime_error("Cannot send campaign orders");
    fs::rename(tmp, session.directory / "out");
    session.pending.clear();
    session.sent = true;
}

} // namespace

void begin(GameMatch& match, std::string_view mission) {
    session.match = nullptr;
    if (mission.empty())
        return;
#if defined(_MSC_VER)
    // The folder's name in UTF-16, as Windows keeps it. Visual Studio's C
    // library marks _wgetenv unsafe; _wdupenv_s gives a copy of the same
    // value.
    wchar_t* copied = nullptr;
    std::size_t length = 0;
    if (_wdupenv_s(&copied, &length, L"TA_COOP_SESSION") != 0 || copied == nullptr)
        return;
    const std::wstring value(copied);
    std::free(copied);
    const wchar_t* path = value.c_str();
#elif defined(_WIN32)
    const auto* path = _wgetenv(L"TA_COOP_SESSION");
#else
    const auto* path = std::getenv("TA_COOP_SESSION");
#endif
    if (!path || !*path)
        return;
    const auto number = session.mission + 1;
    session = {};
    session.match = &match;
    session.directory = fs::path(path);
    session.mission = number;
    for (unsigned char c : mission)
        session.map = (session.map ^ c) * 1099511628211ULL;
}

bool active(const GameMatch& match) {
    return session.match == &match;
}

bool ready(GameMatch& match, uint32_t tick) {
    if (!active(match))
        return true;
    if (session.failed)
        return false;
    if (tick < session.next_tick)
        return true;
    if (!session.sent)
        send(match, tick);
    const auto path = session.directory / "in";
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    session.failed = true;
    uint32_t mission{}, turn{};
    std::size_t count{};
    if (!(file >> mission >> turn >> count) || mission != session.mission || turn != session.turn ||
        count > max_orders * 2)
        throw std::runtime_error("Campaign peers differ. Check both launchers.");
    std::vector<Order> batch(count);
    for (auto& o : batch) {
        int code{};
        if (!(file >> code >> o.unit >> o.target >> o.product >> o.kind >> o.facing >> o.argument >>
              o.count >> o.queued >> o.has_point >> o.point[0] >> o.point[1] >> o.point[2]) ||
            code < 0 || code > static_cast<int>(Action::destruct))
            throw std::runtime_error("Invalid campaign order");
        o.action = static_cast<Action>(code);
    }
    file.close();
    fs::remove(path);
    for (const auto& o : batch)
        apply(match, o);
    session.sent = false;
    session.next_tick = tick + turn_ticks;
    ++session.turn;
    session.failed = false;
    return true;
}

void Input::toggle_self_destruct(std::span<const uint16_t> units) {
    if (!active(match)) {
        match.toggle_self_destruct(units);
        return;
    }
    for (auto unit : units)
        submit({Action::destruct, unit});
}

bool Input::issue_ground_move(uint16_t unit, const Point& point, bool queued) {
    if (!active(match)) {
        match.issue_ground_move(unit, point, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_ground_move;
    order.unit = unit;
    order.point = point;
    order.has_point = true;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_patrol(uint16_t unit, const Point& point, bool queued) {
    if (!active(match)) {
        match.issue_patrol(unit, point, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_patrol;
    order.unit = unit;
    order.point = point;
    order.has_point = true;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_attack_ground(uint16_t unit, const Point& point, bool queued) {
    if (!active(match)) {
        match.issue_attack_ground(unit, point, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_attack_ground;
    order.unit = unit;
    order.point = point;
    order.has_point = true;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_feature_reclaim(uint16_t unit, const Point& point, bool queued) {
    if (!active(match)) {
        match.issue_feature_reclaim(unit, point, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_feature_reclaim;
    order.unit = unit;
    order.point = point;
    order.has_point = true;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_unload(uint16_t unit, const Point& point, bool queued) {
    if (!active(match)) {
        match.issue_unload(unit, point, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_unload;
    order.unit = unit;
    order.point = point;
    order.has_point = true;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_help_build(uint16_t unit, uint16_t target, bool queued) {
    if (!active(match)) {
        match.issue_help_build(unit, target, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_help_build;
    order.unit = unit;
    order.target = target;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_repair(uint16_t unit, uint16_t target, bool queued) {
    if (!active(match)) {
        match.issue_repair(unit, target, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_repair;
    order.unit = unit;
    order.target = target;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_guard(uint16_t unit, uint16_t target, bool queued) {
    if (!active(match)) {
        match.issue_guard(unit, target, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_guard;
    order.unit = unit;
    order.target = target;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_reclaim(uint16_t unit, uint16_t target, bool queued) {
    if (!active(match)) {
        match.issue_reclaim(unit, target, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_reclaim;
    order.unit = unit;
    order.target = target;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_capture(uint16_t unit, uint16_t target, bool queued) {
    if (!active(match)) {
        match.issue_capture(unit, target, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_capture;
    order.unit = unit;
    order.target = target;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_load(uint16_t unit, uint16_t target, bool queued) {
    if (!active(match)) {
        match.issue_load(unit, target, queued);
        return true;
    }
    Order order{};
    order.action = Action::issue_load;
    order.unit = unit;
    order.target = target;
    order.queued = queued;
    return submit(order);
}

bool Input::issue_attack_command(uint16_t unit, uint16_t target, bool queued, const Point* point) {
    if (!active(match)) {
        return match.issue_attack_command(unit, target, queued, point);
    }
    Order order{};
    order.action = Action::issue_attack_command;
    order.unit = unit;
    order.target = target;
    order.queued = queued;
    if (point)
        order.point = *point;
    order.has_point = point != nullptr;
    return submit(order);
}

bool Input::issue_attack_special(uint16_t unit, const Point& point, bool queued, uint16_t target) {
    if (!active(match)) {
        match.issue_attack_special(unit, point, queued, target);
        return true;
    }
    Order order{};
    order.action = Action::issue_attack_special;
    order.unit = unit;
    order.point = point;
    order.has_point = true;
    order.queued = queued;
    order.target = target;
    return submit(order);
}

bool Input::issue_stop(uint16_t unit) {
    if (!active(match)) {
        match.issue_stop(unit);
        return true;
    }
    Order order{};
    order.action = Action::issue_stop;
    order.unit = unit;
    return submit(order);
}

bool Input::issue_mobile_build(
    uint16_t unit, uint16_t product, const Point& point, bool queued, uint8_t facing
) {
    if (!active(match)) {
        match.issue_mobile_build(unit, product, point, queued, facing);
        return true;
    }
    Order order{};
    order.action = Action::issue_mobile_build;
    order.unit = unit;
    order.product = product;
    order.point = point;
    order.has_point = true;
    order.queued = queued;
    order.facing = facing;
    return submit(order);
}

bool Input::change_queued_count(uint16_t unit, uint8_t kind, uint16_t product, int32_t count) {
    if (!active(match)) {
        match.change_queued_count(unit, kind, product, count);
        return true;
    }
    Order order{};
    order.action = Action::change_queued_count;
    order.unit = unit;
    order.kind = kind;
    order.product = product;
    order.count = count;
    return submit(order);
}

bool Input::issue_state_order(uint16_t unit, uint8_t kind, int32_t count) {
    if (!active(match)) {
        match.issue_state_order(unit, kind, count);
        return true;
    }
    Order order{};
    order.action = Action::issue_state_order;
    order.unit = unit;
    order.kind = kind;
    order.count = count;
    return submit(order);
}

bool Input::issue_order(
    uint16_t unit,
    uint8_t kind,
    bool queued,
    uint16_t target,
    const Point* point,
    int32_t argument,
    int32_t count
) {
    if (!active(match)) {
        match.issue_order(unit, kind, queued, target, point, argument, count);
        return true;
    }
    Order order{};
    order.action = Action::issue_order;
    order.unit = unit;
    order.kind = kind;
    order.queued = queued;
    order.target = target;
    if (point)
        order.point = *point;
    order.has_point = point != nullptr;
    order.argument = argument;
    order.count = count;
    return submit(order);
}

} // namespace oa::app::campaign_link
