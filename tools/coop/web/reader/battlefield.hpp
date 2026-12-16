// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the browser battle draws and plays besides the units: a map's
// features and metal, prepared by the engine's map loader; the weapons'
// effects, the units' sounds and wrecks, and the colours they are drawn
// in; the frames of a GAF sequence; and a sound's samples, chosen by the
// engine's sound loader. Every file is read with the engine's parsers
// (TNT, TDF, GAF and the wave loader); nothing here touches a file system
// or a thread.

#include "mounts.hpp"
#include "units.hpp"

#include "oa/base/bytes.hpp"
#include "oa/formats/gaf.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oa::coop::web {

/// Most bytes of a map file read whole for its features and metal.
inline constexpr uint32_t map_byte_limit = 64 * 1024 * 1024;
/// Most frames one sequence is drawn with.
inline constexpr uint32_t sheet_frame_limit = 256;
/// Most pixels of all a sequence's frames together.
inline constexpr uint32_t sheet_pixel_limit = 16 * 1024 * 1024;
/// Most bytes of one sound file read.
inline constexpr uint32_t sound_byte_limit = 8 * 1024 * 1024;
/// Most feature files read.
inline constexpr uint32_t feature_file_limit = 4096;

/// A map's features and metal as the engine prepares them for a match
/// (oa::sim::map_runtime::prepare of src/sim/map-runtime, as
/// src/app/runtime_skirmish_start.cpp calls it), as one JSON object:
///
///   {"width":<cells>,"height":<cells>,"sea":<sea level>,
///    "metal":"<two hex digits a cell, row by row, or -- where the map's
///             SurfaceMetal stands>",
///    "kinds":[{"name","<field>":"<value as written>"...}...],
///    "features":[[<kind>,<cell x>,<cell z>,<lift>]...],
///    "missing":["<a feature name no features/**/*.tdf defines>"...]}
///
/// A kind is an entry of the map file's feature table with its section's
/// fields; a feature is a placed one, its kind, its origin cell and the
/// pixels its picture is lifted by (plan_feature_draw of
/// src/present/model). The engine stops on a missing definition; here the
/// feature is left out and named. With no map file, or one the engine's
/// parser refuses, the object has no features and no metal.
///
/// @param mounts the mounted archives
/// @param map the map's name, maps/<map>.tnt
/// @return the JSON text
[[nodiscard]] std::string battlefield_map(const Mounts& mounts, std::string_view map);

/// The battle's effects, sounds and wrecks, as one JSON object:
///
///   {"weapons":{"<weapon lower-case>":{"<field>":"<value>"...}},
///    "units":{"<unit lower-case>":{"soundcategory","corpse","explodeas",
///             "selfdestructas"}},
///    "sounds":{"<category lower-case>":{"<event>":["<sound>"...]}},
///    "features":{"<feature lower-case>":{"<field>":"<value>"...}},
///    "colours":[[r,g,b]...256], "palette":[[r,g,b]...256]}
///
/// Weapons are every weapons/*.tdf block, the first of a name, with the
/// fields that draw and sound them (src/data/defs/src/weapons.cpp); a
/// unit's are its unit file's; sounds are gamedata/sound.tdf's categories
/// with each event's choices in the order the engine loads them (event,
/// then event1, event2...: sound_category_table_load of
/// src/data/defs/src/sound_categories.cpp); features are the wrecks the
/// units leave and those their wrecks leave, from features/**/*.tdf. A
/// colour is the interface colour a weapon's color names: the GUI palette's
/// entry mapped to the nearest game palette entry (ensure_ui_colors of
/// src/app/runtime_loading.cpp).
///
/// @param mounts the mounted archives
/// @return the JSON text
[[nodiscard]] std::string effects_catalog(const Mounts& mounts);

/// The frames of one GAF sequence drawn through the game's palette, each
/// in a cell of the same size with the frames' origins at one anchor,
/// stacked top to bottom, and how long each shows.
struct Sheet {
    Rgba image;                     ///< frames x cell height rows
    uint32_t frames{};              ///< cells in the image
    std::vector<uint16_t> duration; ///< animation ticks a frame shows
};

/// Draws GAF sequences, keeping each archive parsed until the next mount.
class SheetPainter {
  public:

    /// Draws a sequence of anims/<archive>.gaf.
    ///
    /// @param mounts the mounted archives
    /// @param archive the archive's name, such as fx
    /// @param sequence the sequence's name, compared in any case
    /// @return the frames; not_found when the archive or sequence is
    ///         absent, malformed when the archive does not parse,
    ///         limit_exceeded when the frames are too many or too large
    [[nodiscard]] base::bytes::Decoded<Sheet>
    paint(const Mounts& mounts, std::string_view archive, std::string_view sequence);

    /// Forgets the archives and the palette, for the next mount.
    void forget() noexcept;

  private:

    bool loaded_{};
    std::vector<uint8_t> palette_;
    std::map<std::string, std::optional<formats::gaf::Archive>> archives_;
};

/// A sound's samples as the engine's sound loader reads them
/// (oa::audio::describe_wave of src/audio/src/wave_chunks.cpp): a RIFF
/// wave's format and data chunks, a DIGI file's rate, or a headerless
/// file at 11025 Hz, 8 bits, mono.
struct Sound {
    uint32_t rate{};
    uint16_t bits{};
    uint16_t channels{};
    std::vector<uint8_t> samples; ///< little-endian PCM as stored
};

/// Reads sounds/<name>.wav (sound_resource of src/audio).
///
/// @param mounts the mounted archives
/// @param name the configured name, with or without .wav
/// @return the samples; not_found when there is no such file, malformed
///         for a format the loader refuses or samples past the file's end
[[nodiscard]] base::bytes::Decoded<Sound> sound(const Mounts& mounts, std::string_view name);

} // namespace oa::coop::web
