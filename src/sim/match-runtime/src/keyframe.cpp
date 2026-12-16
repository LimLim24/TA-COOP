// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "oa/sim/match_runtime/keyframe.hpp"

#include "oa/core/world_image.hpp"
#include "oa/formats/cob.hpp"
#include "oa/sim/match_runtime.hpp"
#include "aim_result.hpp"
#include "oa/sim/ai.hpp"
#include "oa/sim/match_runtime/keyframe_padding.hpp"
#include "oa/sim/match_runtime/spawn_bridge.hpp"
#include "oa/sim/script_state.hpp"

#include <algorithm>
#include <bit>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace oa::sim::match_runtime {

namespace keyframe {

namespace {
// A section's mark in the varying region: the name's length and bytes, whether the section holds
// bytes, whether they are in the fixed region, and the section's byte count.
constexpr std::size_t mark_tail_bytes = 1 + 1 + 4;
} // namespace

void Buffer::reserve(std::size_t bytes) {
    if (bytes <= capacity_)
        return;
    // The bytes past size_ are written by append before anything reads them,
    // so the grown capacity is not zero-filled.
    auto grown = std::make_unique_for_overwrite<uint8_t[]>(bytes);
    if (size_ != 0)
        std::memcpy(grown.get(), data_.get(), size_);
    data_ = std::move(grown);
    capacity_ = bytes;
}

void Buffer::append(const void* data, std::size_t size) {
    if (size == 0)
        return;
    if (size_ + size > capacity_)
        reserve(std::max(size_ + size, capacity_ + capacity_ / 2));
    std::memcpy(data_.get() + size_, data, size);
    size_ += size;
}

void Writer::restart(Omission omission) {
    omission_ = omission;
    fixed_.clear();
    varying_.clear();
    omitting_ = false;
    current_fixed_ = false;
    omitted_ = 0;
    length_at_ = no_mark;
    section_start_ = 0;
}

void Writer::finish() {
    if (length_at_ == no_mark)
        return;
    const auto size =
        static_cast<uint32_t>((current_fixed_ ? fixed_.size() : varying_.size()) - section_start_);
    std::memcpy(varying_.bytes().data() + length_at_, &size, sizeof size);
    length_at_ = no_mark;
}

void Writer::begin(std::string_view name, bool fixed) {
    finish();
    current_fixed_ = fixed;
    omitting_ = omission_.omit != nullptr && omission_.omit(omission_.context, name);
    if (omitting_)
        ++omitted_;
    const auto length = static_cast<uint8_t>(std::min(name.size(), longest_section_name));
    const std::array<uint8_t, 1> length_byte{length};
    varying_.append(length_byte.data(), length_byte.size());
    varying_.append(name.data(), length);
    const std::array<uint8_t, 2> flags{
        omitting_ ? uint8_t{0} : uint8_t{1}, fixed ? uint8_t{1} : uint8_t{0}
    };
    varying_.append(flags.data(), flags.size());
    length_at_ = varying_.size();
    const std::array<uint8_t, sizeof(uint32_t)> size{};
    varying_.append(size.data(), size.size());
    section_start_ = fixed ? fixed_.size() : varying_.size();
}

void Writer::bytes(const void* data, std::size_t size) {
    if (omitting_ || size == 0)
        return;
    (current_fixed_ ? fixed_ : varying_).append(data, size);
}

bool Reader::close_section() {
    if (!section_open_)
        return ok();
    section_open_ = false;
    const auto consumed = (current_fixed_ ? fixed_at_ : varying_at_) - section_start_;
    if (consumed != section_size_)
        return fail("a section was not read to its end", section_name_.data());
    return ok();
}

bool Reader::begin(std::string_view name, bool fixed) {
    if (!close_section())
        return false;
    current_fixed_ = fixed;
    const auto length = static_cast<std::size_t>(std::min(name.size(), longest_section_name));
    if (varying_at_ + 1 + length + mark_tail_bytes > varying_.size())
        return fail("a keyframe ends before a section", name);
    if (varying_[varying_at_] != length ||
        std::memcmp(varying_.data() + varying_at_ + 1, name.data(), length) != 0)
        return fail("a keyframe holds another section than", name);
    const auto* mark = varying_.data() + varying_at_ + 1 + length;
    const bool present = mark[0] != 0;
    if ((mark[1] != 0) != fixed)
        return fail("a section is in the other region", name);
    uint32_t size = 0;
    std::memcpy(&size, mark + 2, sizeof size);
    varying_at_ += 1 + length + mark_tail_bytes;
    if (!present)
        return false;
    section_open_ = true;
    section_name_ = {};
    std::memcpy(section_name_.data(), name.data(), length);
    section_size_ = size;
    section_start_ = fixed ? fixed_at_ : varying_at_;
    if (section_start_ + size > (fixed ? fixed_.size() : varying_.size()))
        return fail("a section is longer than its region", name);
    return true;
}

bool Reader::bytes(void* data, std::size_t size) {
    if (!ok())
        return false;
    if (size == 0)
        return true;
    auto& at = current_fixed_ ? fixed_at_ : varying_at_;
    const auto region = current_fixed_ ? fixed_ : varying_;
    if (!section_open_ || at + size > section_start_ + section_size_)
        return fail("a section is shorter than its reader", section_name_.data());
    std::memcpy(data, region.data() + at, size);
    at += size;
    return true;
}

bool Reader::fail(std::string_view what, std::string_view detail) {
    if (!ok())
        return false;
    const auto text_bytes = std::min(what.size(), longest_error);
    std::memcpy(error_.data(), what.data(), text_bytes);
    std::size_t at = text_bytes;
    if (!detail.empty() && at + 2 < longest_error) {
        error_[at++] = ':';
        error_[at++] = ' ';
        const auto detail_bytes = std::min(detail.size(), longest_error - at);
        std::memcpy(error_.data() + at, detail.data(), detail_bytes);
        at += detail_bytes;
    }
    error_[at] = '\0';
    return false;
}

bool Reader::finish() {
    if (!close_section())
        return false;
    if (fixed_at_ != fixed_.size() || varying_at_ != varying_.size())
        return fail("a keyframe holds more than was read");
    return true;
}

} // namespace keyframe

/// The keyframe's way into a match: it writes and reads the match's private state.
class KeyframeAccess {
  public:

    /// Counts what a match holds.
    static keyframe::Census census(const Match& match);
    /// Writes a match's sections; with `refuse` set, refuses a match that
    /// holds what a keyframe cannot carry.
    static const char* write(const Match& match, keyframe::Writer* out, bool refuse = true);
    /// Reads a match's sections; with `refuse` set, refuses a match that
    /// holds what a keyframe cannot carry.
    static bool read(Match& match, keyframe::Reader* in, bool refuse = true);
    /// Puts back the resume image the match adopted, and empties it.
    static void resume(Match& match);
    /// Writes what a resume image holds beyond a keyframe's sections.
    static void write_resume_state(const Match& match, keyframe::Writer* out);
    /// Reads what write_resume_state wrote.
    static bool read_resume_state(Match& match, keyframe::Reader* in);

  private:

    /// Names the first state a playback session never holds that a match does.
    static const char* unsupported(const Match& match);

    /// What is stored per unit slot, so that the slot's runtime is as it was.
    struct SlotRecord {
        uint32_t generation{};
        uint32_t cached_image_word{};
        uint8_t finished_reported{};
        std::array<uint8_t, 3> weapon_slots_initialized{};
    };

    static_assert(sizeof(SlotRecord) == 12);
    /// The bits of a live unit's flags in the stream.
    static constexpr uint8_t unit_has_ground = 1;
    static constexpr uint8_t unit_has_script = 2;
    static constexpr uint8_t unit_has_instance = 4;
};

namespace {

using keyframe::Reader;
using keyframe::Writer;

/// A section's name made of a prefix and a suffix.
using SectionName = std::array<char, keyframe::longest_section_name + 1>;

/// Joins the two parts of a section's name.
///
/// @param prefix The first part.
/// @param suffix The rest.
/// @return The name, cut at the longest a section's name can be.
SectionName section_name(std::string_view prefix, std::string_view suffix) {
    SectionName name{};
    std::snprintf(
        name.data(),
        name.size(),
        "%.*s%.*s",
        static_cast<int>(prefix.size()),
        prefix.data(),
        static_cast<int>(suffix.size()),
        suffix.data()
    );
    return name;
}

template <class T>
void put_table(Writer* out, std::string_view name, const T* data, std::size_t count) {
    static_assert(std::is_trivially_copyable_v<T>);
    out->begin(name, true);
    out->bytes(data, count * sizeof(T));
}

template <class T>
bool get_table(Reader* in, std::string_view name, T* data, std::size_t count) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (!in->begin(name, true))
        return in->ok();
    return in->bytes(data, count * sizeof(T));
}

/// Writes a run of plain records as a fixed table.
template <class Records>
void put_all(Writer* out, std::string_view name, const Records& records) {
    put_table(out, name, records.data(), records.size());
}

/// Reads a run of plain records back over a run of the same length.
template <class Records>
bool get_all(Reader* in, std::string_view name, Records* records) {
    return get_table(in, name, records->data(), records->size());
}

namespace particles = sim::effect_particles;

// An emitter's bytes with its padding zero: the padding holds what the last write to the slot left
// there, which differs from one run of the same replay to the next.
static_assert(
    sizeof(particles::Emitter) == offsetof(particles::Emitter, variant) + sizeof(int32_t)
);

void put_emitters(Writer* out, const particles::Emitter* slots, std::size_t count) {
    out->begin("match.fx_emitters", true);
    for (std::size_t index = 0; index < count; ++index) {
        particles::Emitter emitter = slots[index];
        auto* bytes = reinterpret_cast<uint8_t*>(&emitter);
        std::memset(
            bytes + offsetof(particles::Emitter, kind) + sizeof(emitter.kind),
            0,
            offsetof(particles::Emitter, deadline) - offsetof(particles::Emitter, kind) -
                sizeof(emitter.kind)
        );
        std::memset(
            bytes + offsetof(particles::Emitter, particles) + sizeof(emitter.particles),
            0,
            offsetof(particles::Emitter, interval) - offsetof(particles::Emitter, particles) -
                sizeof(emitter.particles)
        );
        out->bytes(&emitter, sizeof emitter);
    }
}

// The smoke pool's bytes with the padding of each puff zero, as for an emitter.
void put_smoke(
    Writer* out,
    const particles::ParticlePool<particles::SmokeParticle, particles::smoke_pool_capacity>& pool
) {
    using Pool = particles::ParticlePool<particles::SmokeParticle, particles::smoke_pool_capacity>;
    out->begin("match.fx_smoke", true);
    auto copy = std::make_unique<Pool>(pool);
    for (auto& puff : copy->records)
        std::memset(
            reinterpret_cast<uint8_t*>(&puff) + offsetof(particles::SmokeParticle, remaining) +
                sizeof(puff.remaining),
            0,
            sizeof puff - offsetof(particles::SmokeParticle, remaining) - sizeof(puff.remaining)
        );
    out->bytes(copy.get(), sizeof *copy);
}

static_assert(std::is_trivially_copyable_v<sim::air::AirDriver>);
static_assert(std::is_trivially_copyable_v<sim::air::AirGoal>);
static_assert(std::is_trivially_copyable_v<sim::combat_state::UnitWeapons>);
static_assert(std::is_trivially_copyable_v<sim::spatial_state::Unit>);
static_assert(std::is_trivially_copyable_v<sim::spatial_state::Plot>);
static_assert(std::is_trivially_copyable_v<sim::spatial_state::Bucket>);
static_assert(std::is_trivially_copyable_v<sim::scenario::Controller>);
static_assert(std::is_trivially_copyable_v<sim::scenario::OutcomeState>);
static_assert(std::is_trivially_copyable_v<sim::world_environment::WindState>);
static_assert(std::is_trivially_copyable_v<sim::visibility_state::EyeballMemory>);
static_assert(std::is_trivially_copyable_v<sim::unit_movement::Unit>);
static_assert(std::is_trivially_copyable_v<sim::unit_movement::Movement>);
static_assert(std::is_trivially_copyable_v<sim::ground_orders::MirroredNavigation>);
static_assert(std::is_trivially_copyable_v<sim::effect_particles::Layer>);
static_assert(std::is_trivially_copyable_v<sim::effect_particles::Emitter>);
static_assert(std::is_trivially_copyable_v<sim::effect_particles::ExplosionRecord>);
static_assert(std::is_trivially_copyable_v<sim::effect_particles::DebrisPiece>);
static_assert(std::is_trivially_copyable_v<sim::effect_particles::ShatterFragment>);
static_assert(std::is_trivially_copyable_v<sim::detection::SightedUnit>);

/// What the match keeps of one ground unit's movement object.
struct GroundRecord {
    sim::unit_movement::Unit geometry{};
    sim::unit_movement::Movement movement{};
    sim::ground_orders::MirroredNavigation mirrored_navigation{};
    std::array<sim::ground_orders::Fixed, 3> previous_vector{};
    uint32_t occupancy_changed_tick{};
};

static_assert(std::is_trivially_copyable_v<GroundRecord>);

/// The mirrored sightings of a player as stored: the counts that matter and the lists' fronts.
///
/// The record is made on the stack, so it spells out its last bytes: as padding they held what the
/// stack held, and two images of the same state differed there.
struct SightingCounts {
    uint32_t seen{};
    uint32_t radar{};
    uint32_t pads{};
    uint32_t refreshed_tick{};
    uint8_t radar_fallback{};
    std::array<uint8_t, 3> unused{};
};

static_assert(std::has_unique_object_representations_v<SightingCounts>);

// The bytes between a seen unit's slot and its generation, written zero (write_records).
using sim::detection::SightedUnit;
static_assert(offsetof(SightedUnit, unit) == 0);
static_assert(
    sizeof(SightedUnit) == offsetof(SightedUnit, generation) + sizeof(SightedUnit::generation)
);
constexpr std::array<keyframe::Padding, 1> sighted_padding{{
    {sizeof(SightedUnit::unit), offsetof(SightedUnit, generation) - sizeof(SightedUnit::unit)},
}};
static_assert(
    sizeof(SightedUnit::unit) + sizeof(SightedUnit::generation) +
        keyframe::padding_bytes(sighted_padding) ==
    sizeof(SightedUnit)
);

// The bytes after a wreck's feature and after its pitch, written zero: a wreck is made on the
// stack and copied into the list. Its fields and this padding fill it; a field added to a wreck
// goes in the sum below.
using Wreck = Match::Wreck;
constexpr std::array<keyframe::Padding, 2> wreck_padding{{
    {offsetof(Wreck, feature) + sizeof(Wreck::feature),
     offsetof(Wreck, position) - offsetof(Wreck, feature) - sizeof(Wreck::feature)},
    {offsetof(Wreck, pitch) + sizeof(Wreck::pitch),
     offsetof(Wreck, cell_x) - offsetof(Wreck, pitch) - sizeof(Wreck::pitch)},
}};
static_assert(
    sizeof(Wreck::feature) + sizeof(Wreck::position) + sizeof(Wreck::bank) + sizeof(Wreck::yaw) +
        sizeof(Wreck::pitch) + sizeof(Wreck::cell_x) + sizeof(Wreck::cell_z) +
        keyframe::padding_bytes(wreck_padding) ==
    sizeof(Wreck)
);

/// A run of bytes of the game record that a keyframe does not carry: what the player's own
/// settings and the clock write there, and no tick of a replay reads.
struct GameRange {
    std::size_t first{};
    std::size_t end{};
};

/// The ranges of the game record a keyframe leaves as they are: the video capture's settings, the
/// times the profiler measured, and the chat ring, whose lines are what the player has been shown.
constexpr std::array<GameRange, 4> kept_game_ranges{{
    {offsetof(Game, output_directory), offsetof(Game, block_before_saved_game)},
    {offsetof(Game, profile_times), offsetof(Game, scores)},
    {offsetof(Game, chat_lines), offsetof(Game, players)},
    {offsetof(Game, chat_head), offsetof(Game, chat_tail) + sizeof(uint16_t)},
}};

} // namespace

const char* KeyframeAccess::unsupported(const Match& match) {
    if (!match.orders_.empty())
        return "the match owns orders";
    const auto& world = match.state();
    for (uint32_t slot = 1; slot < world.unit_slot_count; ++slot) {
        const auto& queue = match.state_.orders[slot];
        if (queue.primary != nullptr || queue.secondary != nullptr)
            return "a unit has orders queued";
        if (world.units[slot].type_index == 0)
            continue;
        if (const auto* ground = match.movement_[slot].get()) {
            if (!ground->mirrored_driver || ground->mirrored_navigation.goal != nullptr ||
                ground->navigation.goal != nullptr || ground->navigation.count != 0)
                return "a unit is steered on this machine";
        }
        const auto& driver = match.air_drivers_[slot];
        if (driver.unit != nullptr && driver.local)
            return "an aircraft is steered on this machine";
        if (driver.goal != nullptr && (driver.goal != &match.mirrored_air_goals_[slot] ||
                                       driver.goal->order_events != nullptr))
            return "an aircraft's goal belongs to an order";
        if (driver.arrived.order_events != nullptr ||
            match.mirrored_air_goals_[slot].order_events != nullptr)
            return "an aircraft's goal belongs to an order";
    }
    for (const auto& player : world.game.players)
        if (player.in_use != 0 && player.status == OA_PLAYER_STATUS_COMPUTER)
            return "a computer player plays";
    for (const auto kept : match.player_contacts_kept_)
        if (kept != 0)
            return "a player's radar picture is kept";
    if (match.applied_shot_ != nullptr)
        return "a shot is being placed";
    return nullptr;
}

keyframe::Census KeyframeAccess::census(const Match& match) {
    keyframe::Census census;
    const auto& world = match.state();
    auto& self = const_cast<Match&>(match);
    for (uint32_t slot = 1; slot < world.unit_slot_count; ++slot) {
        const auto& unit = world.units[slot];
        if (unit.type_index == 0)
            continue;
        ++census.live_units;
        if (auto* object = self.instance(static_cast<uint16_t>(slot))) {
            ++census.units_with_instances;
            if (object->script() != nullptr)
                ++census.units_with_scripts;
        }
        if (const auto* ground = match.movement_[slot].get()) {
            ++census.ground_runtimes;
            if (ground->mirrored_driver) {
                ++census.mirrored_ground;
                if (ground->mirrored_navigation.count > 1)
                    ++census.mirrored_routes;
            }
        }
        if (match.air_drivers_[slot].unit != nullptr) {
            if (match.air_drivers_[slot].local)
                ++census.air_drivers_local;
            else
                ++census.air_drivers_mirrored;
        }
        if (match.state_.orders[slot].primary != nullptr ||
            match.state_.orders[slot].secondary != nullptr)
            ++census.unit_order_queues;
    }
    census.orders = static_cast<uint32_t>(match.orders_.size());
    census.wrecks = static_cast<uint32_t>(match.wrecks_.size());
    for (const auto& player_groups : match.groups_)
        census.squads += static_cast<uint32_t>(player_groups.size());
    census.rule_state_tables = match.rule_state_.count;
    for (const auto& layer : match.effects_->layers)
        census.effect_emitters += layer.count;
    census.effect_particles = static_cast<uint32_t>(
        match.effects_->trail.live + match.effects_->nano.live + match.effects_->flame.live +
        match.effects_->wake.live + match.effects_->smoke.live
    );
    census.effect_explosions = static_cast<uint32_t>(std::max(match.effects_->explosion_count, 0));
    for (const auto& piece : match.effects_->debris)
        census.effect_debris += piece.live ? 1u : 0u;
    for (const auto& fragment : match.effects_->fragments)
        census.effect_fragments += fragment.live ? 1u : 0u;
    for (const auto& list : match.sightings_) {
        census.seen_units += list.seen_count;
        census.radar_units += list.radar_count;
    }
    for (const auto kept : match.player_contacts_kept_)
        census.contact_players += kept != 0 ? 1u : 0u;
    census.scenario_conditions =
        static_cast<uint32_t>(match.scenario_.victory_count + match.scenario_.defeat_count);
    census.remembered_sights = static_cast<uint32_t>(std::max(match.remembered_sight_.count, 0));
    for (const auto& klass : match.movement_classes_)
        census.movement_classes += klass.map.has_value() ? 1u : 0u;
    census.placed_features = world.placed_feature_count;
    census.structure_gifts = match.structure_gifts_ != nullptr;
    census.computer_state = match.computer_player_state_ != nullptr;
    census.seat_state = match.seat_state_ != nullptr;
    return census;
}

const char* KeyframeAccess::write(const Match& match, keyframe::Writer* out, bool refuse) {
    if (const char* why = refuse ? unsupported(match) : nullptr)
        return why;
    auto& self = const_cast<Match&>(match);
    auto& world = self.state();
    const auto slots = static_cast<std::size_t>(world.unit_slot_count);

    // The world's tables.
    for (const auto& table : world_image_tables(&world)) {
        out->begin(section_name("world.", table.name).data(), true);
        if (table.data != &world.game) {
            out->bytes(table.data, table.bytes);
            continue;
        }
        // The game record without the fields a keyframe leaves alone, which are zero in the image.
        auto game = std::make_unique<Game>(world.game);
        for (const auto& range : kept_game_ranges)
            std::memset(
                reinterpret_cast<uint8_t*>(game.get()) + range.first, 0, range.end - range.first
            );
        out->bytes(game.get(), sizeof *game);
    }

    // Each live unit's movement object and script.
    out->begin("match.units");
    uint32_t live = 0;
    for (std::size_t slot = 1; slot < slots; ++slot)
        live += world.units[slot].type_index != 0 ? 1u : 0u;
    out->value(live);
    for (std::size_t slot = 1; slot < slots; ++slot) {
        if (world.units[slot].type_index == 0)
            continue;
        out->value(static_cast<uint16_t>(slot));
        const auto* ground = match.movement_[slot].get();
        auto* instance = self.instance(static_cast<uint16_t>(slot));
        const bool scripted = instance != nullptr && instance->script() != nullptr;
        const uint8_t flags = static_cast<uint8_t>(
            (ground != nullptr ? unit_has_ground : 0) |
            (instance != nullptr ? unit_has_instance : 0) | (scripted ? unit_has_script : 0)
        );
        out->value(flags);
        if (ground != nullptr) {
            GroundRecord record{
                ground->geometry,
                ground->movement,
                ground->mirrored_navigation,
                ground->previous_vector,
                ground->occupancy_changed_tick
            };
            // The goal is an order's, which the reader's match holds already.
            record.mirrored_navigation.goal = nullptr;
            out->value(record);
        }
        if (scripted) {
            const auto exported = instance->script()->vm().export_state(
                oa::formats::cob::script_identity(instance->script()->program())
            );
            if (!exported.ok())
                return "a unit's script state cannot be exported";
            const auto bytes = oa::sim::script_state::encode(*exported.state);
            if (bytes.empty())
                return "a unit's script state cannot be encoded";
            out->list(std::span<const uint8_t>(bytes));
        }
    }

    // What each slot's runtime keeps beside the unit's record.
    auto records = std::make_unique<SlotRecord[]>(slots);
    for (std::size_t slot = 1; slot < slots; ++slot) {
        auto& runtime = self.bridge_->runtime(self.slots_[slot]);
        records[slot].generation = runtime.instance_generation;
        records[slot].cached_image_word = runtime.cached_image_word;
        records[slot].finished_reported = runtime.finished_reported ? 1 : 0;
        for (std::size_t w = 0; w < 3; ++w)
            records[slot].weapon_slots_initialized[w] =
                self.state_.assets[slot].weapon_slots_initialized[w] ? 1 : 0;
    }
    put_table(out, "match.slots", records.get(), slots);
    put_all(out, "match.air_drivers", match.air_drivers_);
    put_all(out, "match.air_goals", match.mirrored_air_goals_);
    put_all(out, "match.weapons", match.weapons_);
    put_all(out, "match.spatial_units", match.spatial_units_);
    put_all(out, "match.spatial_plots", match.spatial_.plots);
    put_all(out, "match.spatial_buckets", match.spatial_.buckets);
    put_all(out, "match.sight_coverage", match.sight_.coverage);
    put_all(out, "match.sight_players", match.sight_.player_bits);
    for (std::size_t player = 0; player < match.other_player_coverage_.size(); ++player) {
        const std::array<char, 2> digit{static_cast<char>('0' + player), '\0'};
        put_all(
            out,
            section_name("match.sight_other_", digit.data()).data(),
            match.other_player_coverage_[player]
        );
    }
    const auto cells = static_cast<std::size_t>(world.game.map_width) *
                       static_cast<std::size_t>(world.game.map_height);
    put_table(out, "match.plot_metal", match.plot_metal_.get(), match.plot_metal_ ? cells : 0);

    // The effects: they draw from the stream the simulation shares, so the next tick reads them.
    const auto& effects = *match.effects_;
    put_table(out, "match.fx_layers", effects.layers, std::size(effects.layers));
    put_emitters(out, effects.emitter_block.slots.get(), effects.emitter_block.count);
    put_table(out, "match.fx_trail", &effects.trail, 1);
    put_table(out, "match.fx_nano", &effects.nano, 1);
    put_table(out, "match.fx_flame", &effects.flame, 1);
    put_table(out, "match.fx_wake", &effects.wake, 1);
    put_smoke(out, effects.smoke);
    put_table(out, "match.fx_explosions", effects.explosions, std::size(effects.explosions));
    put_table(out, "match.fx_debris", effects.debris, std::size(effects.debris));
    put_table(out, "match.fx_fragments", effects.fragments, std::size(effects.fragments));

    // The rest of the match.
    out->begin("match.state");
    out->value(match.random_.state());
    out->value(match.lcg_seed_);
    out->value(match.outcome_state_);
    out->value(static_cast<uint8_t>(match.outcome_result_));
    out->value(static_cast<uint8_t>(match.local_game_ended_ ? 1 : 0));
    out->value(static_cast<uint8_t>(match.load_finished_ ? 1 : 0));
    out->value(static_cast<uint8_t>(match.load_pass_waiting_ ? 1 : 0));
    out->value(match.load_tick_);
    out->value(match.wind_);
    out->value(match.environment_wind_);
    out->value(match.weapon_sweep_cursor_);
    out->value(match.scenario_);
    out->value(match.remembered_sight_);
    out->value(static_cast<uint8_t>(match.occupants_projected_ ? 1 : 0));
    out->value(effects.explosion_count);
    out->value(effects.pooled_emitters);
    for (const auto& alliances : match.player_alliances_) {
        out->value(static_cast<uint8_t>(alliances.has_value() ? 1 : 0));
        if (alliances)
            out->value(*alliances);
    }
    out->value(match.spatial_.outside_bucket);
    out->value(match.spatial_.written_occupants);
    out->value(match.spatial_.written_occupant_count);
    out->value(static_cast<uint8_t>(match.spatial_.written_occupants_lost ? 1 : 0));
    out->value(match.spatial_.tick);
    out->value(match.spatial_.fill_round);
    out->value(match.spatial_.last_filled);
    out->value(static_cast<uint32_t>(match.wrecks_.size()));
    keyframe::write_records(
        out,
        std::span<const Wreck>(match.wrecks_),
        std::span<const keyframe::Padding>(wreck_padding)
    );
    for (const auto& player_groups : match.groups_) {
        out->value(static_cast<uint32_t>(player_groups.size()));
        for (const auto& [group, members] : player_groups) {
            out->value(group);
            out->list(std::span<const uint16_t>(members));
        }
    }
    for (std::size_t player = 0; player < match.sightings_.size(); ++player) {
        const auto& list = match.sightings_[player];
        const SightingCounts counts{
            list.seen_count,
            list.radar_count,
            list.pad_count,
            list.refreshed_tick,
            list.radar_fallback,
            {}
        };
        out->value(counts);
        out->bytes(list.seen, counts.seen * sizeof(uint16_t));
        out->bytes(list.radar, counts.radar * sizeof(uint16_t));
        out->bytes(list.pads, counts.pads * sizeof(uint16_t));
        out->value(match.seen_before_count_[player]);
        keyframe::write_records(
            out,
            std::span<const SightedUnit>(
                match.seen_before_[player].get(), match.seen_before_count_[player]
            ),
            std::span<const keyframe::Padding>(sighted_padding)
        );
    }
    out->value(static_cast<uint8_t>(match.rule_state_.count));
    for (uint8_t index = 0; index < match.rule_state_.count; ++index) {
        const auto& table = match.rule_state_.tables[index];
        const std::string_view name(table.name);
        out->value(static_cast<uint8_t>(name.size()));
        out->bytes(name.data(), name.size());
        const auto bytes =
            table.bytes != nullptr ? table.bytes(table.context) : std::span<const uint8_t>{};
        out->list(bytes);
    }
    return nullptr;
}

bool KeyframeAccess::read(Match& match, keyframe::Reader* in, bool refuse) {
    if (const char* why = refuse ? unsupported(match) : nullptr)
        return in->fail(why);
    auto& world = match.state();
    const auto slots = static_cast<std::size_t>(world.unit_slot_count);
    auto before = std::make_unique<uint16_t[]>(slots);
    for (std::size_t slot = 0; slot < slots; ++slot)
        before[slot] = world.units[slot].type_index;

    for (const auto& table : world_image_tables(&world)) {
        if (!in->begin(section_name("world.", table.name).data(), true)) {
            if (!in->ok())
                return false;
            continue;
        }
        if (table.data != &world.game) {
            if (!in->bytes(table.data, table.bytes))
                return false;
            continue;
        }
        // The game record comes back but for the fields it was written without.
        std::size_t kept_bytes = 0;
        for (const auto& range : kept_game_ranges)
            kept_bytes += range.end - range.first;
        auto kept = std::make_unique<uint8_t[]>(kept_bytes);
        auto* game_bytes = reinterpret_cast<uint8_t*>(&world.game);
        std::size_t at = 0;
        for (const auto& range : kept_game_ranges) {
            std::memcpy(kept.get() + at, game_bytes + range.first, range.end - range.first);
            at += range.end - range.first;
        }
        if (!in->bytes(table.data, table.bytes))
            return false;
        at = 0;
        for (const auto& range : kept_game_ranges) {
            std::memcpy(game_bytes + range.first, kept.get() + at, range.end - range.first);
            at += range.end - range.first;
        }
    }

    // Each live unit's movement object and script, and the units that are gone since.
    if (in->begin("match.units")) {
        uint32_t live = 0;
        if (!in->value(&live))
            return false;
        if (live >= slots)
            return in->fail("a keyframe holds more units than the pool");
        auto listed = std::make_unique<uint8_t[]>(slots);
        uint16_t previous = 0;
        for (uint32_t i = 0; i < live; ++i) {
            uint16_t slot = 0;
            uint8_t flags = 0;
            if (!in->value(&slot) || !in->value(&flags))
                return false;
            if (slot <= previous || slot >= slots || world.units[slot].type_index == 0)
                return in->fail("a keyframe lists a unit that its world does not hold");
            previous = slot;
            listed[slot] = 1;
            auto& view = match.slots_[slot];
            const bool retyped = before[slot] != world.units[slot].type_index;
            if ((flags & unit_has_ground) != 0) {
                GroundRecord record{};
                if (!in->value(&record))
                    return false;
                auto& ground = match.movement_[slot];
                if (ground == nullptr || retyped) {
                    ground.reset();
                    view.movement_object = match.create_movement(view);
                }
                if (ground == nullptr)
                    return in->fail("a unit's movement object cannot be made");
                ground->geometry = record.geometry;
                ground->movement = record.movement;
                auto* const goal = ground->mirrored_navigation.goal;
                ground->mirrored_navigation = record.mirrored_navigation;
                ground->mirrored_navigation.goal = goal;
                ground->previous_vector = record.previous_vector;
                ground->occupancy_changed_tick = record.occupancy_changed_tick;
            } else if (match.movement_[slot] != nullptr) {
                match.movement_[slot].reset();
                view.movement_object = 0;
            }
            auto& runtime = match.bridge_->runtime(view);
            if ((flags & unit_has_instance) != 0) {
                if (runtime.instance == nullptr || retyped) {
                    runtime.instance.reset();
                    if (!match.bridge_->rebuild_instance(view))
                        return in->fail("a unit's model cannot be made");
                }
                if ((flags & unit_has_script) != 0) {
                    uint32_t size = 0;
                    if (!in->list_count(&size, std::size_t{1} << 24))
                        return false;
                    auto bytes = std::make_unique<uint8_t[]>(size);
                    if (!in->bytes(bytes.get(), size))
                        return false;
                    auto* script =
                        runtime.instance != nullptr ? runtime.instance->script() : nullptr;
                    if (script == nullptr)
                        return in->fail("a unit that ran a script has none now");
                    const auto& program = script->vm().program();
                    const auto decoded = oa::sim::script_state::decode(
                        std::span<const uint8_t>(bytes.get(), size),
                        oa::formats::cob::script_identity(script->program()),
                        program.static_count,
                        program.piece_count
                    );
                    if (!decoded.ok() || script->vm().import_state(*decoded.state).has_value())
                        return in->fail("a unit's script state does not fit its script");
                }
            } else {
                runtime.instance.reset();
            }
        }
        for (std::size_t slot = 1; slot < slots; ++slot) {
            if (listed[slot] != 0)
                continue;
            match.movement_[slot].reset();
            match.slots_[slot].movement_object = 0;
            match.bridge_->runtime(match.slots_[slot]).instance.reset();
        }
    } else if (!in->ok()) {
        return false;
    }

    auto records = std::make_unique<SlotRecord[]>(slots);
    if (in->begin("match.slots", true)) {
        if (!in->bytes(records.get(), slots * sizeof(SlotRecord)))
            return false;
        for (std::size_t slot = 1; slot < slots; ++slot) {
            auto& runtime = match.bridge_->runtime(match.slots_[slot]);
            runtime.instance_generation = records[slot].generation;
            runtime.cached_image_word = records[slot].cached_image_word;
            runtime.finished_reported = records[slot].finished_reported != 0;
            for (std::size_t w = 0; w < 3; ++w)
                match.state_.assets[slot].weapon_slots_initialized[w] =
                    records[slot].weapon_slots_initialized[w] != 0;
        }
    } else if (!in->ok()) {
        return false;
    }
    if (!get_all(in, "match.air_drivers", &match.air_drivers_) ||
        !get_all(in, "match.air_goals", &match.mirrored_air_goals_) ||
        !get_all(in, "match.weapons", &match.weapons_) ||
        !get_all(in, "match.spatial_units", &match.spatial_units_) ||
        !get_all(in, "match.spatial_plots", &match.spatial_.plots) ||
        !get_all(in, "match.spatial_buckets", &match.spatial_.buckets) ||
        !get_all(in, "match.sight_coverage", &match.sight_.coverage) ||
        !get_all(in, "match.sight_players", &match.sight_.player_bits))
        return false;
    for (std::size_t player = 0; player < match.other_player_coverage_.size(); ++player) {
        const std::array<char, 2> digit{static_cast<char>('0' + player), '\0'};
        if (!get_all(
                in,
                section_name("match.sight_other_", digit.data()).data(),
                &match.other_player_coverage_[player]
            ))
            return false;
    }
    const auto cells = static_cast<std::size_t>(world.game.map_width) *
                       static_cast<std::size_t>(world.game.map_height);
    if (!get_table(in, "match.plot_metal", match.plot_metal_.get(), match.plot_metal_ ? cells : 0))
        return false;

    auto& effects = *match.effects_;
    if (!get_table(in, "match.fx_layers", effects.layers, std::size(effects.layers)) ||
        !get_table(
            in, "match.fx_emitters", effects.emitter_block.slots.get(), effects.emitter_block.count
        ) ||
        !get_table(in, "match.fx_trail", &effects.trail, 1) ||
        !get_table(in, "match.fx_nano", &effects.nano, 1) ||
        !get_table(in, "match.fx_flame", &effects.flame, 1) ||
        !get_table(in, "match.fx_wake", &effects.wake, 1) ||
        !get_table(in, "match.fx_smoke", &effects.smoke, 1) ||
        !get_table(in, "match.fx_explosions", effects.explosions, std::size(effects.explosions)) ||
        !get_table(in, "match.fx_debris", effects.debris, std::size(effects.debris)) ||
        !get_table(in, "match.fx_fragments", effects.fragments, std::size(effects.fragments)))
        return false;

    if (!in->begin("match.state"))
        return in->ok();
    uint32_t random_state = 0;
    uint8_t flag = 0;
    if (!in->value(&random_state) || !in->value(&match.lcg_seed_))
        return false;
    match.random_.restore(random_state);
    if (!in->value(&match.outcome_state_) || !in->value(&flag))
        return false;
    match.outcome_result_ = static_cast<sim::scenario::Outcome>(flag);
    if (!in->value(&flag))
        return false;
    match.local_game_ended_ = flag != 0;
    if (!in->value(&flag))
        return false;
    match.load_finished_ = flag != 0;
    if (!in->value(&flag))
        return false;
    match.load_pass_waiting_ = flag != 0;
    if (!in->value(&match.load_tick_) || !in->value(&match.wind_) ||
        !in->value(&match.environment_wind_) || !in->value(&match.weapon_sweep_cursor_) ||
        !in->value(&match.scenario_) || !in->value(&match.remembered_sight_) || !in->value(&flag))
        return false;
    match.occupants_projected_ = flag != 0;
    if (!in->value(&effects.explosion_count) || !in->value(&effects.pooled_emitters))
        return false;
    for (auto& alliances : match.player_alliances_) {
        if (!in->value(&flag))
            return false;
        if (flag == 0) {
            alliances.reset();
            continue;
        }
        std::array<uint8_t, 10> row{};
        if (!in->value(&row))
            return false;
        alliances = row;
    }
    if (!in->value(&match.spatial_.outside_bucket) ||
        !in->value(&match.spatial_.written_occupants) ||
        !in->value(&match.spatial_.written_occupant_count) || !in->value(&flag))
        return false;
    match.spatial_.written_occupants_lost = flag != 0;
    if (!in->value(&match.spatial_.tick) || !in->value(&match.spatial_.fill_round) ||
        !in->value(&match.spatial_.last_filled))
        return false;
    uint32_t count = 0;
    if (!in->list_count(&count, std::size_t{1} << 20))
        return false;
    match.wrecks_.resize(count);
    if (!in->bytes(match.wrecks_.data(), count * sizeof(Match::Wreck)))
        return false;
    for (auto& player_groups : match.groups_) {
        player_groups.clear();
        if (!in->value(&count))
            return false;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t group = 0;
            uint32_t members = 0;
            if (!in->value(&group) || !in->list_count(&members, slots))
                return false;
            auto& squad = player_groups[group];
            squad.resize(members);
            if (!in->bytes(squad.data(), members * sizeof(uint16_t)))
                return false;
        }
    }
    for (std::size_t player = 0; player < match.sightings_.size(); ++player) {
        auto& list = match.sightings_[player];
        SightingCounts counts{};
        if (!in->value(&counts))
            return false;
        if (counts.seen > list.capacity || counts.radar > list.capacity ||
            counts.pads > list.capacity)
            return in->fail("a sighting list is longer than its storage");
        list.seen_count = counts.seen;
        list.radar_count = counts.radar;
        list.pad_count = counts.pads;
        list.refreshed_tick = counts.refreshed_tick;
        list.radar_fallback = counts.radar_fallback;
        if (!in->bytes(list.seen, counts.seen * sizeof(uint16_t)) ||
            !in->bytes(list.radar, counts.radar * sizeof(uint16_t)) ||
            !in->bytes(list.pads, counts.pads * sizeof(uint16_t)))
            return false;
        uint32_t known = 0;
        if (!in->value(&known))
            return false;
        if (known > slots)
            return in->fail("a seen list is longer than the unit pool");
        if (match.seen_before_room_[player] < known) {
            match.seen_before_[player] = std::make_unique<sim::detection::SightedUnit[]>(known);
            match.seen_before_room_[player] = known;
        }
        match.seen_before_count_[player] = known;
        if (!in->bytes(
                match.seen_before_[player].get(), known * sizeof(sim::detection::SightedUnit)
            ))
            return false;
    }
    uint8_t tables = 0;
    if (!in->value(&tables))
        return false;
    if (tables != match.rule_state_.count)
        return in->fail("a keyframe holds other rule-state tables than the match");
    for (uint8_t index = 0; index < tables; ++index) {
        const auto& table = match.rule_state_.tables[index];
        uint8_t length = 0;
        if (!in->value(&length))
            return false;
        std::array<char, 256> name{};
        if (!in->bytes(name.data(), length))
            return false;
        uint32_t size = 0;
        if (!in->list_count(&size, std::size_t{1} << 26))
            return false;
        auto bytes = std::make_unique<uint8_t[]>(size);
        if (!in->bytes(bytes.get(), size))
            return false;
        if (std::string_view(name.data(), length) != table.name)
            return in->fail("a keyframe holds another rule-state table than", table.name);
        if (table.restore != nullptr &&
            !table.restore(table.context, std::span<const uint8_t>(bytes.get(), size)))
            return in->fail("a rule-state table does not fit", table.name);
    }
    return in->ok();
}

keyframe::Census Match::keyframe_census() const {
    return KeyframeAccess::census(*this);
}

const char* Match::write_keyframe(keyframe::Writer* out) const {
    return KeyframeAccess::write(*this, out);
}

namespace {

/// Tells whether a resume image leaves a section out: the type tables, which
/// a match never changes; the sight grid, which the match keeps elsewhere;
/// and the records that hold addresses, which the load makes again or the
/// resume image's own sections put back field by field.
bool resume_omits(void*, std::string_view section) {
    constexpr std::array<std::string_view, 16> omitted{
        "world.unit_types",
        "world.feature_types",
        "world.extra_weapons",
        "world.extra_sides",
        "world.sight_grid",
        "match.air_drivers",
        "match.air_goals",
        "match.weapons",
        "match.spatial_units",
        "match.fx_trail",
        "match.fx_flame",
        "match.fx_wake",
        "match.fx_smoke",
        "match.fx_explosions",
        "match.fx_debris",
        "match.fx_fragments",
    };
    return std::find(omitted.begin(), omitted.end(), section) != omitted.end();
}

/// Bytes of a resume image before its regions: the fixed region's length,
/// the map's width and height in plots as the image's tables have them, and
/// the layout the image's records have (resume_layout).
constexpr std::size_t resume_header_bytes = 3 * sizeof(uint32_t) + sizeof(uint64_t);

/// Folds sizes into a digest of the layout the image's records have in this
/// build, with the host's byte order: a build whose records differ (another
/// word size, another version of a record) reads no image of this one.
constexpr uint64_t resume_layout_of(std::initializer_list<std::size_t> sizes) {
    uint64_t hash = 0xcbf2'9ce4'8422'2325;
    for (const auto size : sizes) {
        hash ^= size;
        hash *= 0x0000'0100'0000'01b3;
    }
    return hash;
}

} // namespace

namespace {

/// What a resume image keeps of one order: its record and the state the
/// match keeps beside it, without the links between records, which the
/// load makes again from the save's orders.
struct OrderRecord {
    sim::simulation_state::Order order{};
    sim::ground_orders::Point destination{};
    int32_t tolerance{};
    int16_t anchor_x{};
    int16_t anchor_z{};
    uint8_t command_flags{};
    uint8_t has_goal{};
    uint8_t path_failure_reported{};
    uint16_t attack_target{};       ///< the unit the order observes, 0 for none
    uint16_t construction_target{}; ///< the unit the order builds, 0 for none
    uint16_t air_target{};          ///< the unit the aircraft goal links, 0 for none
    sim::ground_orders::Goal goal{};
    sim::air::AirGoal air_goal{};
    AttackOrderState attack{};
    ConstructionOrderState construction{};
};

static_assert(std::is_trivially_copyable_v<OrderRecord>);

/// What a resume image keeps of a ground unit's own navigator, without its
/// goal, which belongs to the unit's order.
struct NavigationRecord {
    std::array<sim::ground_orders::RoutePoint, sim::ground_orders::navigation_capacity> points{};
    uint32_t count{};
    uint32_t last_search_tick{};
    uint8_t flags{};
    uint8_t has_goal{}; ///< the navigator follows a goal, its order's
};

static_assert(std::is_trivially_copyable_v<NavigationRecord>);

/// What a resume image keeps of an aircraft's driver: its steering, whether
/// it follows a goal, and the goal it dropped on arriving, without the
/// links to units and orders the load makes again.
struct AirRecord {
    FixedVec3 position{};
    FixedVec3 velocity{};
    uint16_t heading{};
    uint8_t flags{};
    uint8_t has_goal{};
    sim::air::AirGoal arrived{};
};

static_assert(std::is_trivially_copyable_v<AirRecord>);
static_assert(std::is_trivially_copyable_v<sim::ground_orders::SearchPlayerJobState>);

/// What a resume image keeps of one weapon slot of a unit.
struct WeaponRecord {
    int32_t muzzle_offset{};
    uint8_t stockpile{};
    uint8_t flags{};
};

/// The scalar state of one computer player's controller and knowledge.
struct ComputerRecord {
    uint8_t present{};
    uint8_t player{};
    int32_t sort_countdown{};
    uint32_t commander_build_tick{};
    std::array<sim::ai::ComputerTask, sim::ai::squad_count> tasks{};
    int32_t builder_count{};
    FixedVec3 base_position{};
    int32_t placement_radius{};
    sim::ai::PlacementGrid land_grid{};
    sim::ai::PlacementGrid water_grid{};
    uint32_t metal_spot_count{};
};

static_assert(std::is_trivially_copyable_v<ComputerRecord>);

/// Most entries a list of a resume image may hold.
constexpr std::size_t most_resume_entries = std::size_t{1} << 24;

/// Writes a run of values as a count and the values.
template <class T>
void put_run(Writer* out, const T* values, std::size_t count) {
    out->value(static_cast<uint32_t>(values != nullptr ? count : 0));
    if (values != nullptr)
        out->bytes(values, count * sizeof(T));
}

/// Reads a run put_run wrote over a run of `count` values.
template <class T>
bool get_run(Reader* in, T* values, std::size_t count) {
    uint32_t stored = 0;
    if (!in->list_count(&stored, most_resume_entries))
        return false;
    if (stored == 0 && values == nullptr)
        return true;
    if (values == nullptr || stored != count)
        return in->fail("a table of the resume image does not fit the match");
    return in->bytes(values, count * sizeof(T));
}

/// The things effect records point at, numbered the same way in every match
/// of the same game: GAF sequences (the effect entries, the explosion flash
/// tiers and every weapon's explosions) and unit models (each loaded type's).
/// A resume image holds a pointer as its number plus one, and null as zero.
class EffectLinks {
  public:

    /// Lists what a match's effects can point at.
    ///
    /// @param world The match's effects.
    /// @param weapons The match's weapon registry.
    /// @param types The match's loaded unit types.
    /// @param sequence Resolves a weapon's explosion sequence.
    template <class Resolve>
    EffectLinks(
        const particles::EffectWorld& world,
        const sim::combat_state::WeaponRegistry& weapons,
        std::span<const sim::unit_spawn::LoadedType> types,
        Resolve&& sequence
    ) {
        const std::size_t room = std::size(world.fx) + std::size(world.flash_tiers) +
                                 2 * weapons.capacity() + types.size();
        links_ = std::make_unique<const void*[]>(room);
        sorted_ = std::make_unique<Number[]>(room);
        for (const auto* fx : world.fx)
            add(fx);
        for (const auto* tier : world.flash_tiers)
            add(tier);
        for (std::size_t index = 0; index < weapons.capacity(); ++index) {
            const auto& weapon = weapons.definition(static_cast<uint16_t>(index));
            add(sequence(weapon.explosion_gaf, weapon.explosion_art));
            add(sequence(weapon.water_explosion_gaf, weapon.water_explosion_art));
        }
        for (const auto& type : types)
            add(type.model.get());
        // The first number a pointer has stands for it.
        std::stable_sort(sorted_.get(), sorted_.get() + sorted_count_, [](auto a, auto b) {
            return std::less<const void*>{}(a.link, b.link);
        });
    }

    /// Returns the number that stands for a pointer: 0 for null, or for one
    /// the list does not hold.
    template <class T>
    [[nodiscard]] T* encode(T* link) const {
        const Number* begin = sorted_.get();
        const Number* end = begin + sorted_count_;
        const Number* found = std::lower_bound(
            begin, end, static_cast<const void*>(link), [](Number a, const void* b) {
                return std::less<const void*>{}(a.link, b);
            }
        );
        const uintptr_t number =
            link != nullptr && found != end && found->link == link ? found->number : 0;
        return reinterpret_cast<T*>(number);
    }

    /// Returns the pointer a number stands for: null for 0 or a number past
    /// the list.
    template <class T>
    [[nodiscard]] T* decode(T* number) const {
        const auto index = reinterpret_cast<uintptr_t>(number);
        return index != 0 && index <= count_ ? static_cast<T*>(const_cast<void*>(links_[index - 1]))
                                             : nullptr;
    }

  private:

    struct Number {
        const void* link{};
        uintptr_t number{};
    };

    void add(const void* link) {
        links_[count_++] = link;
        if (link != nullptr)
            sorted_[sorted_count_++] = {link, count_};
    }

    std::unique_ptr<const void*[]> links_;
    std::unique_ptr<Number[]> sorted_;
    std::size_t count_{};
    std::size_t sorted_count_{};
};

/// Rewrites the links of a pool's records, the sequence of each.
template <class Pool, class Rewrite>
void rewrite_sequences(Pool& pool, Rewrite&& rewrite) {
    for (auto& record : pool.records)
        record.sequence = rewrite(record.sequence);
}

/// Rewrites every link of the effects that resume images carry.
template <class Rewrite>
void rewrite_effect_links(particles::EffectWorld& effects, Rewrite&& rewrite) {
    rewrite_sequences(effects.trail, rewrite);
    rewrite_sequences(effects.flame, rewrite);
    rewrite_sequences(effects.wake, rewrite);
    rewrite_sequences(effects.smoke, rewrite);
    for (auto& explosion : effects.explosions) {
        explosion.sprite.sequence = rewrite(explosion.sprite.sequence);
        explosion.flash.sequence = rewrite(explosion.flash.sequence);
    }
    for (auto& piece : effects.debris)
        piece.model = rewrite(piece.model);
    for (auto& fragment : effects.fragments)
        fragment.look.model = rewrite(fragment.look.model);
}

/// Calls `visit` for each order of a unit's two queues, primary first.
template <class Visit>
void each_order(const sim::simulation_state::OrderQueue& queue, Visit&& visit) {
    for (auto* head : {queue.primary, queue.secondary})
        for (auto* order = head; order != nullptr; order = order->next)
            visit(order);
}

} // namespace

void KeyframeAccess::write_resume_state(const Match& match, keyframe::Writer* out) {
    auto& self = const_cast<Match&>(match);
    const auto& world = match.state();
    const auto slots = static_cast<std::size_t>(world.unit_slot_count);

    // Each ground unit's own navigator.
    out->begin("resume.navigation");
    for (std::size_t slot = 1; slot < slots; ++slot) {
        const auto* ground = match.movement_[slot].get();
        if (world.units[slot].type_index == 0 || ground == nullptr)
            continue;
        NavigationRecord record{};
        record.points = ground->navigation.points;
        record.count = ground->navigation.count;
        record.last_search_tick = ground->navigation.last_search_tick;
        record.flags = ground->navigation.flags;
        record.has_goal = ground->navigation.goal != nullptr ? 1 : 0;
        out->value(static_cast<uint16_t>(slot));
        out->value(record);
    }

    // Each unit's orders, in queue order.
    out->begin("resume.orders");
    for (std::size_t slot = 1; slot < slots; ++slot) {
        if (world.units[slot].type_index == 0)
            continue;
        uint32_t count = 0;
        each_order(match.state_.orders[slot], [&](const auto*) { ++count; });
        if (count == 0)
            continue;
        out->value(static_cast<uint16_t>(slot));
        out->value(count);
        each_order(match.state_.orders[slot], [&](const sim::simulation_state::Order* order) {
            OrderRecord record{};
            record.order = *order;
            record.order.next = nullptr;
            if (const auto* entry = match.runtime_order(order)) {
                record.destination = entry->extra.destination;
                record.tolerance = entry->extra.tolerance;
                record.anchor_x = entry->extra.anchor_x;
                record.anchor_z = entry->extra.anchor_z;
                record.command_flags = entry->extra.command_flags;
                record.path_failure_reported = entry->path_failure_reported ? 1 : 0;
                if (entry->extra.goal != nullptr) {
                    record.has_goal = 1;
                    record.goal = *entry->extra.goal;
                    record.goal.order = nullptr;
                }
                const auto id_of = [](const auto* unit) -> uint16_t {
                    return unit != nullptr ? static_cast<uint16_t>(unit->record.id) : 0;
                };
                record.attack_target = id_of(entry->attack.target);
                record.construction_target = id_of(entry->construction.target);
                record.air_target = entry->air_goal.target != nullptr
                                        ? static_cast<uint16_t>(entry->air_goal.target->id)
                                        : uint16_t{0};
                record.air_goal = entry->air_goal;
                record.air_goal.order_events = nullptr;
                record.air_goal.unit = nullptr;
                record.air_goal.target = nullptr;
                record.attack = entry->attack;
                record.attack.target = nullptr;
                record.construction = entry->construction;
                record.construction.target = nullptr;
            }
            out->value(record);
        });
    }

    // The Aim scripts still running for a weapon slot: a load clears the
    // scripts' return callbacks, and each is the slot's aim answer.
    out->begin("resume.script_returns");
    for (std::size_t slot = 1; slot < slots; ++slot) {
        if (world.units[slot].type_index == 0)
            continue;
        auto* instance = self.instance(static_cast<uint16_t>(slot));
        auto* script = instance != nullptr ? instance->script() : nullptr;
        if (script == nullptr)
            continue;
        for (std::size_t context = 0; context < sim::script_vm::context_count; ++context) {
            const auto* aim = script->vm().return_callback(context).target<AimResult>();
            if (aim == nullptr)
                continue;
            const auto* weapons = world.units[slot].weapons;
            const auto weapon = aim->weapon - weapons;
            if (weapon < 0 || weapon >= static_cast<std::ptrdiff_t>(OA_UNIT_WEAPON_COUNT))
                continue;
            out->value(static_cast<uint16_t>(slot));
            out->value(static_cast<uint8_t>(context));
            out->value(static_cast<uint8_t>(weapon));
        }
    }

    // Each aircraft's driver.
    out->begin("resume.air");
    for (std::size_t slot = 1; slot < slots && slot < match.air_drivers_.size(); ++slot) {
        const auto& driver = match.air_drivers_[slot];
        if (world.units[slot].type_index == 0 || driver.unit == nullptr)
            continue;
        AirRecord record{};
        record.position = driver.position;
        record.velocity = driver.velocity;
        record.heading = driver.heading;
        record.flags = driver.flags;
        record.has_goal = driver.goal != nullptr ? 1 : 0;
        record.arrived = driver.arrived;
        record.arrived.order_events = nullptr;
        record.arrived.unit = nullptr;
        record.arrived.target = nullptr;
        out->value(static_cast<uint16_t>(slot));
        out->value(record);
    }

    // Each unit's weapon slots.
    out->begin("resume.weapons");
    for (std::size_t slot = 1; slot < slots && slot < match.weapons_.size(); ++slot) {
        if (world.units[slot].type_index == 0)
            continue;
        out->value(static_cast<uint16_t>(slot));
        for (const auto& weapon : match.weapons_[slot].slots)
            out->value(WeaponRecord{weapon.muzzle_offset, weapon.stockpile, weapon.flags});
    }

    // The computer players' controllers and knowledge.
    out->begin("resume.computer");
    const auto* computers =
        static_cast<const sim::ai::ComputerPlayers*>(match.computer_player_state_.get());
    out->value(static_cast<uint8_t>(computers != nullptr ? 1 : 0));
    if (computers != nullptr) {
        out->value(static_cast<uint8_t>(computers->plan_matches ? 1 : 0));
        out->value(computers->type_count);
        for (const auto& ai : computers->players) {
            const auto& knowledge = ai.knowledge;
            ComputerRecord record{};
            record.present = ai.present;
            record.player = ai.player;
            record.sort_countdown = ai.sort_countdown;
            record.commander_build_tick = ai.commander_build_tick;
            std::copy(std::begin(ai.tasks), std::end(ai.tasks), record.tasks.begin());
            record.builder_count = knowledge.builder_count;
            record.base_position = knowledge.base_position;
            record.placement_radius = knowledge.placement_radius;
            record.land_grid = knowledge.land_grid;
            record.water_grid = knowledge.water_grid;
            record.metal_spot_count = knowledge.metal_spot_count;
            out->value(record);
            const std::size_t types = computers->type_count;
            put_run(out, knowledge.owned_counts, types);
            put_run(out, knowledge.base_weights, types);
            put_run(out, knowledge.weight_percent, types);
            put_run(out, knowledge.weight_locked, types);
            put_run(out, knowledge.limits, types);
            put_run(out, knowledge.limit_locked, types);
            put_run(out, knowledge.metal_spots, knowledge.metal_spot_count);
        }
    }

    // The effects whose records point at sequences and models, with each
    // link as its number in the list both matches share.
    out->begin("resume.effects");
    {
        const auto& effects = *match.effects_;
        const EffectLinks links(
            effects,
            match.input_.weapons,
            match.input_.loaded,
            [&](std::string_view archive, std::string_view entry) {
                return match.weapon_effect_sequence(archive, entry);
            }
        );
        auto copy = std::make_unique<particles::EffectWorld>();
        copy->trail = effects.trail;
        copy->flame = effects.flame;
        copy->wake = effects.wake;
        copy->smoke = effects.smoke;
        std::copy(std::begin(effects.explosions), std::end(effects.explosions), copy->explosions);
        std::copy(std::begin(effects.debris), std::end(effects.debris), copy->debris);
        std::copy(std::begin(effects.fragments), std::end(effects.fragments), copy->fragments);
        rewrite_effect_links(*copy, [&](auto* link) { return links.encode(link); });
        out->value(copy->trail);
        out->value(copy->flame);
        out->value(copy->wake);
        out->value(copy->smoke);
        out->value(copy->explosions);
        out->value(copy->debris);
        out->value(copy->fragments);
    }

    // Each movement class's grid and the tick its occupancy projection
    // stands at, which the path searches read.
    out->begin("resume.movement_maps");
    for (const auto& klass : match.movement_classes_) {
        out->value(static_cast<uint8_t>(klass.map.has_value() ? 1 : 0));
        if (!klass.map)
            continue;
        out->value(klass.handle);
        out->value(klass.map->projection_tick());
        out->list(klass.map->words());
    }

    // The path search's budgets and cursors.
    out->begin("resume.search");
    out->value(match.search_.jobs);
    out->value(match.search_.preferred_pick_phase);
    const auto& active = match.search_.controller.active();
    const auto& worker = match.search_.worker;
    out->value(static_cast<uint16_t>(active.unit != nullptr ? active.unit->record.id : 0));
    if (active.unit != nullptr) {
        // The job's navigator, goal and map are its unit's own.
        out->value(worker.progress());
        out->list(worker.cells());
        out->list(worker.dirty());
        out->list(std::span<const sim::ground_orders::RoutePoint>(worker.route()));
    }
    const auto& heap = worker.heap();
    out->list(heap.node_bytes());
    out->list(std::span<const sim::ground_orders::SearchHeap::Handle>(heap.heap_order()));
    out->value(heap.free_head());
    out->value(static_cast<uint8_t>(heap.deferred_pop() ? 1 : 0));
    out->value(static_cast<uint64_t>(heap.capacity()));

    // The units' spatial projection, without the yard masks, which are the
    // types' own.
    out->begin("resume.spatial_units");
    out->value(static_cast<uint32_t>(match.spatial_units_.size()));
    for (const auto& unit : match.spatial_units_) {
        auto record = unit;
        record.yard_mask = {};
        out->value(record);
    }

    // The players' last settlements and their strategic refreshes.
    out->begin("resume.players");
    out->value(match.settled_spending_);
    for (const auto& strategic : match.strategic_states_) {
        out->list(std::span<const uint8_t>(strategic.classifications));
        out->list(std::span<const std::array<uint8_t, 3>>(strategic.strengths));
        out->list(std::span<const int16_t>(strategic.owned_counts));
    }
    std::ignore = self;
}

bool KeyframeAccess::read_resume_state(Match& match, keyframe::Reader* in) {
    auto& world = match.state();
    const auto slots = static_cast<std::size_t>(world.unit_slot_count);
    const auto slot_of = [&](uint16_t slot) {
        return slot != 0 && slot < slots && world.units[slot].type_index != 0;
    };
    const auto unit_at = [&](uint16_t id) -> sim::simulation_state::Unit* {
        return slot_of(id) && id < match.units_.size() ? &match.units_[id] : nullptr;
    };

    if (in->begin("resume.navigation")) {
        while (in->ok() && !in->section_done()) {
            uint16_t slot = 0;
            NavigationRecord record{};
            if (!in->value(&slot) || !in->value(&record))
                return false;
            auto* ground = slot_of(slot) ? match.movement_[slot].get() : nullptr;
            if (ground == nullptr)
                return in->fail("the resume image steers a unit that does not move");
            ground->navigation.points = record.points;
            ground->navigation.count = record.count;
            ground->navigation.last_search_tick = record.last_search_tick;
            ground->navigation.flags = record.flags;
            // The load gives every unit its head order's goal; a navigator
            // that had arrived and dropped it drops it again.
            if (record.has_goal == 0)
                ground->navigation.goal = nullptr;
            else if (ground->navigation.goal == nullptr)
                return in->fail("the resume image steers a unit to a goal it has no order for");
        }
    } else if (!in->ok()) {
        return false;
    }

    if (in->begin("resume.orders")) {
        while (in->ok() && !in->section_done()) {
            uint16_t slot = 0;
            uint32_t count = 0;
            if (!in->value(&slot) || !in->value(&count))
                return false;
            if (!slot_of(slot))
                return in->fail("the resume image gives orders to a unit that is gone");
            uint32_t held = 0;
            each_order(match.state_.orders[slot], [&](const auto*) { ++held; });
            if (held != count)
                return in->fail("a unit's orders differ from the resume image's");
            bool read = true;
            each_order(match.state_.orders[slot], [&](sim::simulation_state::Order* order) {
                OrderRecord record{};
                if (!read || !in->value(&record)) {
                    read = false;
                    return;
                }
                auto* const next = order->next;
                *order = record.order;
                order->next = next;
                auto* entry = match.runtime_order(order);
                if (entry == nullptr)
                    return;
                entry->extra.destination = record.destination;
                entry->extra.tolerance = record.tolerance;
                entry->extra.anchor_x = record.anchor_x;
                entry->extra.anchor_z = record.anchor_z;
                entry->extra.command_flags = record.command_flags;
                entry->path_failure_reported = record.path_failure_reported != 0;
                if (record.has_goal != 0 && entry->extra.goal != nullptr) {
                    auto* const owner = entry->extra.goal->order;
                    *entry->extra.goal = record.goal;
                    entry->extra.goal->order = owner;
                }
                auto& air = entry->air_goal;
                const auto air_links = std::tuple{air.order_events, air.unit};
                air = record.air_goal;
                std::tie(air.order_events, air.unit) = air_links;
                air.target = record.air_target != 0 && slot_of(record.air_target)
                                 ? &world.units[record.air_target]
                                 : nullptr;
                // The load linked the saved target as the order's observed
                // one whatever the order is; the image says which it observes.
                auto* const observed = entry->attack.target;
                entry->attack = record.attack;
                entry->attack.target = observed;
                auto* const wanted = unit_at(record.attack_target);
                if (wanted != observed)
                    match.link_target_observer(*entry, wanted);
                entry->construction = record.construction;
                entry->construction.target = unit_at(record.construction_target);
            });
            if (!read)
                return false;
        }
    } else if (!in->ok()) {
        return false;
    }

    if (in->begin("resume.script_returns")) {
        while (in->ok() && !in->section_done()) {
            uint16_t slot = 0;
            uint8_t context = 0;
            uint8_t weapon = 0;
            if (!in->value(&slot) || !in->value(&context) || !in->value(&weapon))
                return false;
            auto* instance = slot_of(slot) ? match.instance(slot) : nullptr;
            auto* script = instance != nullptr ? instance->script() : nullptr;
            if (script == nullptr || context >= sim::script_vm::context_count ||
                weapon >= OA_UNIT_WEAPON_COUNT)
                return in->fail("the resume image answers a script that is not running");
            script->vm().set_return_callback(
                context, AimResult{&world.units[slot].weapons[weapon]}
            );
        }
    } else if (!in->ok()) {
        return false;
    }

    if (in->begin("resume.air")) {
        while (in->ok() && !in->section_done()) {
            uint16_t slot = 0;
            AirRecord record{};
            if (!in->value(&slot) || !in->value(&record))
                return false;
            auto* driver = slot_of(slot) && slot < match.air_drivers_.size()
                               ? &match.air_drivers_[slot]
                               : nullptr;
            if (driver == nullptr || driver->unit == nullptr)
                return in->fail("the resume image flies a unit that does not fly");
            driver->position = record.position;
            driver->velocity = record.velocity;
            driver->heading = record.heading;
            driver->flags = record.flags;
            if (record.has_goal == 0)
                driver->goal = nullptr;
            else if (driver->goal == nullptr)
                return in->fail("the resume image flies a unit to a goal it has no order for");
            auto& arrived = driver->arrived;
            const auto links = std::tuple{arrived.order_events, arrived.unit, arrived.target};
            arrived = record.arrived;
            std::tie(arrived.order_events, arrived.unit, arrived.target) = links;
        }
    } else if (!in->ok()) {
        return false;
    }

    if (in->begin("resume.weapons")) {
        while (in->ok() && !in->section_done()) {
            uint16_t slot = 0;
            if (!in->value(&slot))
                return false;
            if (!slot_of(slot) || slot >= match.weapons_.size())
                return in->fail("the resume image arms a unit that is gone");
            for (auto& weapon : match.weapons_[slot].slots) {
                WeaponRecord record{};
                if (!in->value(&record))
                    return false;
                weapon.muzzle_offset = record.muzzle_offset;
                weapon.stockpile = record.stockpile;
                weapon.flags = record.flags;
            }
        }
    } else if (!in->ok()) {
        return false;
    }

    if (in->begin("resume.computer")) {
        uint8_t present = 0;
        if (!in->value(&present))
            return false;
        auto* computers =
            static_cast<sim::ai::ComputerPlayers*>(match.computer_player_state_.get());
        if ((present != 0) != (computers != nullptr))
            return in->fail("the resume image's computer players differ from the match's");
        if (computers != nullptr) {
            uint8_t plan = 0;
            uint32_t types = 0;
            if (!in->value(&plan) || !in->value(&types))
                return false;
            if (types != computers->type_count)
                return in->fail("the resume image's computer players know other unit types");
            computers->plan_matches = plan != 0;
            for (auto& ai : computers->players) {
                ComputerRecord record{};
                if (!in->value(&record))
                    return false;
                auto& knowledge = ai.knowledge;
                ai.present = record.present;
                ai.player = record.player;
                ai.sort_countdown = record.sort_countdown;
                ai.commander_build_tick = record.commander_build_tick;
                std::copy(record.tasks.begin(), record.tasks.end(), std::begin(ai.tasks));
                knowledge.builder_count = record.builder_count;
                knowledge.base_position = record.base_position;
                knowledge.placement_radius = record.placement_radius;
                knowledge.land_grid = record.land_grid;
                knowledge.water_grid = record.water_grid;
                if (record.metal_spot_count != knowledge.metal_spot_count)
                    return in->fail("the resume image's metal spots differ from the match's");
                if (!get_run(in, knowledge.owned_counts, types) ||
                    !get_run(in, knowledge.base_weights, types) ||
                    !get_run(in, knowledge.weight_percent, types) ||
                    !get_run(in, knowledge.weight_locked, types) ||
                    !get_run(in, knowledge.limits, types) ||
                    !get_run(in, knowledge.limit_locked, types) ||
                    !get_run(in, knowledge.metal_spots, knowledge.metal_spot_count))
                    return false;
            }
        }
    } else if (!in->ok()) {
        return false;
    }

    if (in->begin("resume.effects")) {
        auto& effects = *match.effects_;
        const EffectLinks links(
            effects,
            match.input_.weapons,
            match.input_.loaded,
            [&](std::string_view archive, std::string_view entry) {
                return match.weapon_effect_sequence(archive, entry);
            }
        );
        if (!in->value(&effects.trail) || !in->value(&effects.flame) || !in->value(&effects.wake) ||
            !in->value(&effects.smoke) || !in->value(&effects.explosions) ||
            !in->value(&effects.debris) || !in->value(&effects.fragments))
            return false;
        rewrite_effect_links(effects, [&](auto* number) { return links.decode(number); });
    } else if (!in->ok()) {
        return false;
    }

    if (in->begin("resume.movement_maps")) {
        for (auto& klass : match.movement_classes_) {
            uint8_t present = 0;
            if (!in->value(&present))
                return false;
            if ((present != 0) != klass.map.has_value())
                return in->fail("the resume image's movement classes differ from the match's");
            if (!klass.map)
                continue;
            sim::unit_spawn::AssetHandle handle{};
            uint32_t projection = 0;
            uint32_t count = 0;
            if (!in->value(&handle) || !in->value(&projection) ||
                !in->list_count(&count, klass.map->words().size()))
                return false;
            if (handle != klass.handle || count != klass.map->words().size())
                return in->fail("a movement class's grid differs from the resume image's");
            auto words = std::make_unique<uint32_t[]>(count);
            if (!in->bytes(words.get(), count * sizeof(uint32_t)))
                return false;
            std::ignore = klass.map->restore(projection, std::span(words.get(), count));
        }
    } else if (!in->ok()) {
        return false;
    }

    if (in->begin("resume.search")) {
        uint16_t searching = 0;
        if (!in->value(&match.search_.jobs) || !in->value(&match.search_.preferred_pick_phase) ||
            !in->value(&searching))
            return false;
        auto& worker = match.search_.worker;
        if (searching != 0) {
            auto* ground = slot_of(searching) ? match.movement_[searching].get() : nullptr;
            auto* klass =
                ground != nullptr ? match.movement_class_map(ground->movement_class) : nullptr;
            if (klass == nullptr || ground->navigation.goal == nullptr)
                return in->fail("the resume image searches a path for a unit that has no goal");
            sim::ground_orders::SearchWorker::Progress progress{};
            if (!in->value(&progress))
                return false;
            // Reads a list into a new array: its count, then the array.
            const auto read_list = [&](auto& list, uint32_t& count, std::size_t most) {
                using Item = typename std::remove_reference_t<decltype(list)>::element_type;
                if (!in->list_count(&count, most))
                    return false;
                list = std::make_unique<Item[]>(count);
                return in->bytes(list.get(), count * sizeof(Item));
            };
            const std::size_t cells = klass->map->width() * std::size_t{klass->map->height()};
            std::unique_ptr<sim::ground_orders::SearchMapCell[]> cell_list;
            std::unique_ptr<uint32_t[]> dirty_list;
            std::unique_ptr<sim::ground_orders::RoutePoint[]> route_list;
            uint32_t cell_count = 0;
            uint32_t dirty_count = 0;
            uint32_t route_count = 0;
            if (!read_list(cell_list, cell_count, cells) ||
                !read_list(dirty_list, dirty_count, cells) ||
                !read_list(route_list, route_count, most_resume_entries))
                return false;
            const sim::ground_orders::SearchRecord record{
                &match.units_[searching], &ground->navigation, ground->navigation.goal, &*klass->map
            };
            if (!worker.resume(
                    record,
                    match.sight_.player_bits,
                    progress,
                    std::span(cell_list.get(), cell_count),
                    std::span(dirty_list.get(), dirty_count),
                    std::span(route_list.get(), route_count)
                ))
                return in->fail("the resume image's path search does not fit its map");
            match.search_.controller.resume(record);
        }
        uint32_t node_bytes = 0;
        if (!in->list_count(&node_bytes, most_resume_entries))
            return false;
        auto nodes = std::make_unique<std::byte[]>(node_bytes);
        uint32_t order_count = 0;
        if (!in->bytes(nodes.get(), node_bytes) ||
            !in->list_count(&order_count, most_resume_entries))
            return false;
        auto order = std::make_unique<sim::ground_orders::SearchHeap::Handle[]>(order_count);
        int32_t free_head = -1;
        uint8_t deferred = 0;
        uint64_t capacity = 0;
        if (!in->bytes(order.get(), order_count * sizeof(order[0])) || !in->value(&free_head) ||
            !in->value(&deferred) || !in->value(&capacity))
            return false;
        if (!worker.open_set().restore(
                std::span(nodes.get(), node_bytes),
                std::span(order.get(), order_count),
                free_head,
                deferred != 0,
                static_cast<std::size_t>(std::min<uint64_t>(capacity, most_resume_entries))
            ))
            return in->fail("the resume image's open set does not fit together");
    } else if (!in->ok()) {
        return false;
    }

    if (in->begin("resume.spatial_units")) {
        uint32_t count = 0;
        if (!in->value(&count))
            return false;
        if (count != match.spatial_units_.size())
            return in->fail("the resume image's spatial units do not fit the match");
        for (auto& unit : match.spatial_units_) {
            const auto mask = unit.yard_mask;
            if (!in->value(&unit))
                return false;
            unit.yard_mask = mask;
        }
    } else if (!in->ok()) {
        return false;
    }

    if (in->begin("resume.players")) {
        if (!in->value(&match.settled_spending_))
            return false;
        for (auto& strategic : match.strategic_states_) {
            uint32_t count = 0;
            if (!in->list_count(&count, most_resume_entries))
                return false;
            strategic.classifications.resize(count);
            if (!in->bytes(strategic.classifications.data(), count))
                return false;
            if (!in->list_count(&count, most_resume_entries))
                return false;
            strategic.strengths.resize(count);
            if (!in->bytes(strategic.strengths.data(), count * 3))
                return false;
            if (!in->list_count(&count, most_resume_entries))
                return false;
            strategic.owned_counts.resize(count);
            if (!in->bytes(strategic.owned_counts.data(), count * sizeof(int16_t)))
                return false;
        }
    } else if (!in->ok()) {
        return false;
    }
    return in->ok();
}

namespace {

/// The layout of a resume image's records in this build.
constexpr uint64_t resume_layout = resume_layout_of({
    std::endian::native == std::endian::little ? 1u : 2u,
    sizeof(void*),
    sizeof(std::size_t),
    sizeof(Game),
    sizeof(Unit),
    sizeof(Projectile),
    sizeof(MapPlot),
    sizeof(GroundRecord),
    sizeof(SightingCounts),
    sizeof(SightedUnit),
    sizeof(Wreck),
    sizeof(sim::scenario::Controller),
    sizeof(sim::scenario::OutcomeState),
    sizeof(sim::world_environment::WindState),
    sizeof(sim::visibility_state::EyeballMemory),
    sizeof(sim::spatial_state::Unit),
    sizeof(sim::spatial_state::Bucket),
    sizeof(particles::Emitter),
    sizeof(particles::TrailParticle),
    sizeof(particles::FlameParticle),
    sizeof(particles::WakeParticle),
    sizeof(particles::SmokeParticle),
    sizeof(particles::ExplosionRecord),
    sizeof(particles::DebrisPiece),
    sizeof(particles::ShatterFragment),
    sizeof(OrderRecord),
    sizeof(NavigationRecord),
    sizeof(AirRecord),
    sizeof(WeaponRecord),
    sizeof(ComputerRecord),
    sizeof(sim::ai::MetalSpot),
    sizeof(sim::ground_orders::SearchPlayerJobState),
    sizeof(sim::ground_orders::SearchWorker::Progress),
    sizeof(sim::ground_orders::SearchMapCell),
    sizeof(SettledSpending),
});

} // namespace

void KeyframeAccess::resume(Match& match) {
    const auto image = match.resume_.bytes();
    uint32_t fixed_bytes = 0;
    std::array<int32_t, 2> map_size{};
    std::memcpy(&fixed_bytes, image.data(), sizeof fixed_bytes);
    std::memcpy(map_size.data(), image.data() + sizeof fixed_bytes, sizeof map_size);
    const auto regions = image.subspan(resume_header_bytes);
    keyframe::Reader in(regions.first(fixed_bytes), regions.subspan(fixed_bytes));
    // What the load sets of the game record stays as it set it: the pause
    // bit (a loaded game starts running), the local player, the viewpoint and
    // the camera, and the mode and mission the save's writer bound for its
    // sections.
    auto& game = match.state().game;
    const auto run_flags = game.sim_run_flags;
    const auto local_player = game.local_player_index;
    const auto viewpoint = game.viewpoint_player;
    const auto camera_x = game.camera_x;
    const auto camera_y = game.camera_y;
    const auto mode = game.mode;
    const auto mission = game.mission_index;
    const auto map_width = game.map_width;
    const auto map_height = game.map_height;
    const auto player_count = game.player_count;
    // The tables are read at the map size they were written at.
    game.map_width = map_size[0];
    game.map_height = map_size[1];
    const bool read = KeyframeAccess::read(match, &in, false) &&
                      KeyframeAccess::read_resume_state(match, &in) && in.finish();
    game.map_width = map_width;
    game.map_height = map_height;
    game.player_count = player_count;
    game.sim_run_flags = run_flags;
    game.local_player_index = local_player;
    game.viewpoint_player = viewpoint;
    game.camera_x = camera_x;
    game.camera_y = camera_y;
    game.mode = mode;
    game.mission_index = mission;
    std::snprintf(
        match.resume_fault_.data(), match.resume_fault_.size(), "%s", read ? "" : in.error()
    );
    match.resume_.clear();
}

const char* Match::write_resume(keyframe::Buffer* out) const {
    out->clear();
    keyframe::Writer writer({nullptr, resume_omits});
    if (const char* why = KeyframeAccess::write(*this, &writer, false))
        return why;
    KeyframeAccess::write_resume_state(*this, &writer);
    writer.finish();
    const auto fixed = writer.fixed();
    const auto varying = writer.varying();
    const auto fixed_bytes = static_cast<uint32_t>(fixed.size());
    const std::array<int32_t, 2> map_size{state().game.map_width, state().game.map_height};
    out->reserve(resume_header_bytes + fixed.size() + varying.size());
    out->append(&fixed_bytes, sizeof fixed_bytes);
    out->append(map_size.data(), sizeof map_size);
    out->append(&resume_layout, sizeof resume_layout);
    out->append(fixed.data(), fixed.size());
    out->append(varying.data(), varying.size());
    return nullptr;
}

bool Match::adopt_resume(std::span<const uint8_t> image) {
    resume_.clear();
    resume_fault_[0] = '\0';
    if (image.size() < resume_header_bytes)
        return false;
    uint32_t fixed_bytes = 0;
    uint64_t layout = 0;
    std::memcpy(&fixed_bytes, image.data(), sizeof fixed_bytes);
    std::memcpy(&layout, image.data() + resume_header_bytes - sizeof layout, sizeof layout);
    if (fixed_bytes > image.size() - resume_header_bytes || layout != resume_layout)
        return false;
    resume_.append(image.data(), image.size());
    return true;
}

void Match::apply_resume() {
    KeyframeAccess::resume(*this);
}

const char* Match::write_state_image(keyframe::Writer* out) const {
    if (const char* why = KeyframeAccess::write(*this, out, false))
        return why;
    KeyframeAccess::write_resume_state(*this, out);
    return nullptr;
}

bool Match::read_keyframe(keyframe::Reader* in) {
    return KeyframeAccess::read(*this, in);
}

} // namespace oa::sim::match_runtime
