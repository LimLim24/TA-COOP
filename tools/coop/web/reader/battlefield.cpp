// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "battlefield.hpp"

#include "oa/audio/wave_chunks.hpp"
#include "oa/formats/tdf.hpp"
#include "oa/formats/tnt.hpp"
#include "oa/sim/map_runtime.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace oa::coop::web {
namespace {

namespace tdf = oa::formats::tdf;
namespace gaf = oa::formats::gaf;
namespace tnt = oa::formats::tnt;
namespace map_runtime = oa::sim::map_runtime;
using base::bytes::DecodeCode;
using base::bytes::DecodeError;

/// The feature fields the battle draws and describes a feature with
/// (load_feature_def of src/sim/map-runtime/src/feature_defs.cpp).
constexpr const char* feature_fields[] = {
    "description", "object",         "filename",    "seqname",       "seqnameshad",
    "animating",   "animtrans",      "shadtrans",   "footprintx",    "footprintz",
    "height",      "metal",          "energy",      "damage",        "reclaimable",
    "blocking",    "indestructible", "featuredead", "nodisplayinfo", "nodrawundergray",
};

/// The weapon fields that draw and sound a weapon (load_weapon of
/// src/data/defs/src/weapons.cpp).
constexpr const char* weapon_fields[] = {
    "name",
    "rendertype",
    "color",
    "color2",
    "model",
    "explosiongaf",
    "explosionart",
    "waterexplosiongaf",
    "waterexplosionart",
    "soundstart",
    "soundhit",
    "soundwater",
    "weaponvelocity",
    "startvelocity",
    "weaponacceleration",
    "beamweapon",
    "ballistic",
    "dropped",
    "vlaunch",
    "smoketrail",
    "startsmoke",
    "endsmoke",
    "weapontimer",
    "duration",
    "burst",
    "burstrate",
    "range",
    "areaofeffect",
};

/// The unit fields that sound a unit and leave its wreck.
constexpr const char* unit_fields[] = {"soundcategory", "corpse", "explodeas", "selfdestructas"};

/// Corpse chains followed: a wreck's heap, the heap's...
constexpr uint32_t corpse_chain_limit = 4;

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::optional<std::vector<uint8_t>>
read_whole(const Mounts& mounts, std::string_view path, uint32_t limit) {
    const auto found = mounts.find(path);
    if (!found || found->size > limit)
        return std::nullopt;
    std::vector<uint8_t> bytes(found->size);
    if (found->size == 0)
        return bytes;
    const auto read = mounts.read(*found, 0, bytes);
    if (!read.ok() || *read.value != found->size)
        return std::nullopt;
    return bytes;
}

bool parse_file(const Mounts& mounts, std::string_view path, tdf::OwnedDocument& document) {
    const auto bytes = read_whole(mounts, path, text_byte_limit);
    if (!bytes)
        return false;
    return document.parse(
        std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size())
    );
}

void json_string(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (byte < 0x20) {
            char escaped[8];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", byte);
            out += escaped;
        } else if (byte >= 0x80) {
            // Windows-1252 text, written as its Latin-1 code points.
            out += static_cast<char>(0xc0 | (byte >> 6));
            out += static_cast<char>(0x80 | (byte & 0x3f));
        } else {
            out += c;
        }
    }
    out += '"';
}

/// Writes the listed fields a block holds as "key":"value" pairs, each
/// after a comma when `comma` is set or a pair is already written.
void json_fields(
    std::string& out, const tdf::Block* block, std::span<const char* const> keys, bool comma
) {
    for (const char* key : keys) {
        const char* value = tdf::find_value(block, key);
        if (value == nullptr)
            continue;
        if (comma)
            out += ',';
        comma = true;
        json_string(out, key);
        out += ':';
        json_string(out, value);
    }
}

void json_number(std::string& out, int64_t value) {
    out += std::to_string(value);
}

/// Every features/**/*.tdf, parsed, in the engine's listing order
/// (load_feature_documents of src/sim/map-runtime). A file that does not
/// parse is left out, where the engine stops.
std::vector<tdf::OwnedDocument> feature_documents(const Mounts& mounts) {
    std::vector<tdf::OwnedDocument> documents;
    std::vector<std::string> paths = mounts.list_recursive("features", ".tdf");
    if (paths.size() > feature_file_limit)
        paths.resize(feature_file_limit);
    for (const std::string& path : paths) {
        tdf::OwnedDocument document;
        if (parse_file(mounts, path, document))
            documents.push_back(std::move(document));
    }
    return documents;
}

/// The first section of a name in the documents, in any case.
const tdf::Block*
feature_section(std::span<const tdf::OwnedDocument> documents, std::string_view name) {
    const std::string wanted = lower(name);
    for (const auto& document : documents)
        for (uint32_t i = 0; i < tdf::child_count(document.root()); ++i) {
            const tdf::Block* section = tdf::child_at(document.root(), i);
            if (section->name != nullptr && lower(section->name) == wanted)
                return section;
        }
    return nullptr;
}

/// The line-of-sight masks prepare needs, anims/vismasks.gaf; the battle
/// does not read them, so without the file a one-pixel mask stands in.
gaf::Archive sight_masks(const Mounts& mounts) {
    if (const auto bytes = read_whole(mounts, map_runtime::sight_mask_archive, binary_byte_limit)) {
        auto parsed = gaf::parse(*bytes);
        if (parsed.ok())
            for (const auto& sequence : parsed.archive->sequences)
                if (lower(sequence.name) == map_runtime::sight_mask_sequence &&
                    !sequence.frames.empty())
                    return std::move(*parsed.archive);
    }
    gaf::Archive archive;
    gaf::Sequence sequence;
    sequence.name = std::string(map_runtime::sight_mask_sequence);
    gaf::Frame frame;
    frame.width = 1;
    frame.height = 1;
    frame.pixels = {0};
    sequence.frames.push_back(std::move(frame));
    archive.sequences.push_back(std::move(sequence));
    return archive;
}

} // namespace

std::string battlefield_map(const Mounts& mounts, std::string_view map) {
    std::string out = "{";
    const auto empty = [&] {
        out += "\"width\":0,\"height\":0,\"sea\":0,\"metal\":\"\",\"kinds\":[],\"features\":[],"
               "\"missing\":[]}";
        return out;
    };
    // A map's name may hold spaces; it never names another folder.
    if (map.empty() || map.size() > 64 || map.find_first_of("/\\:") != std::string_view::npos ||
        map.find("..") != std::string_view::npos)
        return empty();
    const auto bytes = read_whole(mounts, "maps/" + std::string(map) + ".tnt", map_byte_limit);
    if (!bytes)
        return empty();
    const tnt::ParseResult parsed = tnt::parse(*bytes);
    if (!parsed.ok())
        return empty();
    const tnt::Map& tnt_map = *parsed.map;

    // Each entry of the map's feature table resolved to its section, as
    // resolve_feature_terrain does; one no file defines stays empty.
    const std::vector<tdf::OwnedDocument> documents = feature_documents(mounts);
    std::vector<const tdf::Block*> sections;
    std::vector<map_runtime::FeatureTerrain> terrain;
    std::vector<std::string> missing;
    const auto catalog = map_runtime::load_feature_catalog(documents);
    for (const auto& feature : tnt_map.features) {
        sections.push_back(feature_section(documents, feature.name));
        map_runtime::FeatureTerrain found{};
        bool known = false;
        if (catalog.ok())
            for (const auto& named : *catalog.value)
                if (lower(named.name) == lower(feature.name)) {
                    found = named.terrain;
                    known = true;
                    break;
                }
        if (!known)
            missing.push_back(feature.name);
        terrain.push_back(std::move(found));
    }

    // The engine's preparation, with SurfaceMetal 0: a plot the features
    // paint no metal on keeps the schema's SurfaceMetal, which the page
    // fills in for the schema it plays.
    const gaf::Archive masks = sight_masks(mounts);
    const auto prepared = map_runtime::prepare(tnt_map, 0, terrain, masks);
    if (!prepared.ok())
        return empty();
    const auto& plots = prepared.value->collision_plots;
    const uint32_t width = tnt_map.attribute_width;
    const uint32_t height = tnt_map.attribute_height;
    out += "\"width\":";
    json_number(out, width);
    out += ",\"height\":";
    json_number(out, height);
    out += ",\"sea\":";
    json_number(out, tnt_map.sea_level);

    // A plot's metal is its feature's paint, else SurfaceMetal: a plot
    // whose word is a metal-overlay feature's, or a continuation of one,
    // was painted (paint_feature_metal).
    std::vector<bool> painted(plots.size(), false);
    for (std::size_t at = 0; at < plots.size(); ++at) {
        const uint16_t word = plots[at].feature_word;
        if (word >= terrain.size())
            continue;
        const auto& feature = terrain[word];
        if (!feature.metal_overlay || feature.metal == 0.0F)
            continue;
        const auto ox = static_cast<int32_t>(at % width), oz = static_cast<int32_t>(at / width);
        for (int32_t z = 0; z < feature.footprint_z; ++z)
            for (int32_t x = 0; x < feature.footprint_x; ++x)
                if (ox + x < static_cast<int32_t>(width) && oz + z < static_cast<int32_t>(height))
                    painted
                        [static_cast<std::size_t>(oz + z) * width +
                         static_cast<std::size_t>(ox + x)] = true;
    }
    out += ",\"metal\":\"";
    constexpr char hex[] = "0123456789abcdef";
    for (std::size_t at = 0; at < plots.size(); ++at) {
        if (!painted[at]) {
            out += "--";
            continue;
        }
        out += hex[plots[at].metal >> 4];
        out += hex[plots[at].metal & 15];
    }
    out += "\",\"kinds\":[";
    for (std::size_t kind = 0; kind < tnt_map.features.size(); ++kind) {
        if (kind != 0)
            out += ',';
        out += "{\"name\":";
        json_string(out, tnt_map.features[kind].name);
        if (sections[kind] != nullptr)
            json_fields(out, sections[kind], feature_fields, true);
        out += '}';
    }

    // The placed features, each at its origin plot, lifted by half the
    // mean height of the plot's four corners (plan_feature_draw of
    // src/present/model/src/sprite_placement.cpp).
    out += "],\"features\":[";
    bool first = true;
    for (const auto& placed : prepared.value->placed_features) {
        const std::size_t at = static_cast<std::size_t>(placed.cell_z) * width +
                               static_cast<std::size_t>(placed.cell_x);
        if (at >= plots.size() || plots[at].feature_word >= terrain.size())
            continue;
        const auto corner = [&](int32_t dx, int32_t dz) -> int32_t {
            const int32_t x = placed.cell_x + dx, z = placed.cell_z + dz;
            if (x < 0 || z < 0 || x >= static_cast<int32_t>(width) ||
                z >= static_cast<int32_t>(height))
                return 0;
            return tnt_map.attributes[static_cast<std::size_t>(z) * width + x].height;
        };
        const int32_t lift = (corner(0, 0) + corner(1, 0) + corner(0, 1) + corner(1, 1)) >> 3;
        if (!first)
            out += ',';
        first = false;
        out += '[';
        json_number(out, plots[at].feature_word);
        out += ',';
        json_number(out, placed.cell_x);
        out += ',';
        json_number(out, placed.cell_z);
        out += ',';
        json_number(out, lift);
        out += ']';
    }
    out += "],\"missing\":[";
    for (std::size_t i = 0; i < missing.size(); ++i) {
        if (i != 0)
            out += ',';
        json_string(out, missing[i]);
    }
    out += "]}";
    return out;
}

std::string effects_catalog(const Mounts& mounts) {
    std::string out = "{\"weapons\":{";
    bool first = true;
    std::unordered_set<std::string> weapons;
    for (const std::string& file : mounts.list("weapons", "*.tdf")) {
        tdf::OwnedDocument document;
        if (!parse_file(mounts, "weapons/" + file, document))
            continue;
        for (uint32_t i = 0; i < tdf::child_count(document.root()); ++i) {
            const tdf::Block* weapon = tdf::child_at(document.root(), i);
            if (weapon->name == nullptr || !plain_name(weapon->name) ||
                !weapons.insert(lower(weapon->name)).second)
                continue;
            if (!first)
                out += ',';
            first = false;
            json_string(out, lower(weapon->name));
            out += ":{";
            json_fields(out, weapon, weapon_fields, false);
            out += '}';
        }
    }

    // The units' sound categories and wrecks, by UnitName, the first file
    // listed with a name keeping it (as unit_catalog).
    out += "},\"units\":{";
    first = true;
    std::unordered_set<std::string> units;
    std::vector<std::string> corpses;
    std::vector<std::string> files = mounts.list("units", "*.fbi");
    if (files.size() > unit_limit)
        files.resize(unit_limit);
    for (const std::string& file : files) {
        tdf::OwnedDocument document;
        if (!parse_file(mounts, "units/" + file, document))
            continue;
        const tdf::Block* info = tdf::find_child(document.root(), "UNITINFO");
        const char* name = info != nullptr ? tdf::find_value(info, "unitname") : nullptr;
        if (name == nullptr || !plain_name(name) || !units.insert(lower(name)).second)
            continue;
        if (const char* corpse = tdf::find_value(info, "corpse"))
            corpses.push_back(lower(corpse));
        if (!first)
            out += ',';
        first = false;
        json_string(out, lower(name));
        out += ":{";
        json_fields(out, info, unit_fields, false);
        out += '}';
    }

    // Sound categories: each event's choices, the event key, then the key
    // numbered from 1 until one is missing.
    out += "},\"sounds\":{";
    tdf::OwnedDocument sound;
    if (parse_file(mounts, "gamedata/sound.tdf", sound)) {
        static constexpr const char* events[] = {
            "select",  "underattack", "activate",       "deactivate", "ok",
            "arrived", "cant",        "unitcomplete",   "build",      "repair",
            "working", "load",        "unload",         "cloak",      "uncloak",
            "capture", "count5",      "count4",         "count3",     "count2",
            "count1",  "count0",      "canceldestruct",
        };
        bool first_category = true;
        std::unordered_set<std::string> named;
        for (uint32_t i = 0; i < tdf::child_count(sound.root()); ++i) {
            const tdf::Block* section = tdf::child_at(sound.root(), i);
            if (section->name == nullptr || !named.insert(lower(section->name)).second)
                continue;
            if (!first_category)
                out += ',';
            first_category = false;
            json_string(out, lower(section->name));
            out += ":{";
            bool first_event = true;
            for (const char* event : events) {
                std::vector<std::string> choices;
                if (const char* value = tdf::find_value(section, event))
                    choices.emplace_back(value);
                for (int32_t n = 1; n < 1024; ++n) {
                    const std::string key = event + std::to_string(n);
                    const char* value = tdf::find_value(section, key.c_str());
                    if (value == nullptr)
                        break;
                    choices.emplace_back(value);
                }
                if (choices.empty())
                    continue;
                if (!first_event)
                    out += ',';
                first_event = false;
                json_string(out, event);
                out += ":[";
                for (std::size_t c = 0; c < choices.size(); ++c) {
                    if (c != 0)
                        out += ',';
                    json_string(out, choices[c]);
                }
                out += ']';
            }
            out += '}';
        }
    }

    // The wrecks and what they leave in turn.
    out += "},\"features\":{";
    const std::vector<tdf::OwnedDocument> documents = feature_documents(mounts);
    std::unordered_set<std::string> written;
    first = true;
    for (uint32_t round = 0; round < corpse_chain_limit && !corpses.empty(); ++round) {
        std::vector<std::string> next;
        for (const std::string& name : corpses) {
            if (!written.insert(name).second)
                continue;
            const tdf::Block* section = feature_section(documents, name);
            if (section == nullptr)
                continue;
            if (!first)
                out += ',';
            first = false;
            json_string(out, name);
            out += ":{";
            json_fields(out, section, feature_fields, false);
            out += '}';
            if (const char* dead = tdf::find_value(section, "featuredead"))
                next.push_back(lower(dead));
        }
        corpses = std::move(next);
    }

    // The interface colours and the palette.
    std::vector<uint8_t> palette(1024, 0);
    if (const auto bytes = read_whole(mounts, "palettes/palette.pal", 1024);
        bytes && bytes->size() == 1024)
        palette = *bytes;
    std::vector<uint8_t> gui = palette;
    if (const auto bytes = read_whole(mounts, "palettes/guipal.pal", 1024);
        bytes && bytes->size() == 1024)
        gui = *bytes;
    // remap_palette of src/formats/hpi/assets.cpp: each GUI colour to the
    // first game colour nearest it in summed channel differences.
    out += "},\"colours\":[";
    for (uint32_t colour = 0; colour < 256; ++colour) {
        uint32_t best = 3 * 255 + 1;
        uint32_t chosen = 0;
        for (uint32_t candidate = 0; candidate < 256; ++candidate) {
            uint32_t distance = 0;
            for (uint32_t c = 0; c < 3; ++c) {
                const uint32_t a = gui[colour * 4 + c], b = palette[candidate * 4 + c];
                distance += a > b ? a - b : b - a;
            }
            if (distance < best) {
                best = distance;
                chosen = candidate;
            }
        }
        if (colour != 0)
            out += ',';
        out += '[';
        for (uint32_t c = 0; c < 3; ++c) {
            if (c != 0)
                out += ',';
            json_number(out, palette[chosen * 4 + c]);
        }
        out += ']';
    }
    out += "],\"palette\":[";
    for (uint32_t colour = 0; colour < 256; ++colour) {
        if (colour != 0)
            out += ',';
        out += '[';
        for (uint32_t c = 0; c < 3; ++c) {
            if (c != 0)
                out += ',';
            json_number(out, palette[colour * 4 + c]);
        }
        out += ']';
    }
    out += "]}";
    return out;
}

void SheetPainter::forget() noexcept {
    loaded_ = false;
    palette_.clear();
    archives_.clear();
}

base::bytes::Decoded<Sheet>
SheetPainter::paint(const Mounts& mounts, std::string_view archive, std::string_view sequence) {
    if (!plain_name(archive) || sequence.empty() || sequence.size() > 64)
        return DecodeError{DecodeCode::not_found, 0, "not a sequence name"};
    if (!loaded_) {
        loaded_ = true;
        palette_.assign(1024, 0);
        if (const auto bytes = read_whole(mounts, "palettes/palette.pal", 1024);
            bytes && bytes->size() == 1024)
            palette_ = *bytes;
    }
    const std::string key = lower(archive);
    auto held = archives_.find(key);
    if (held == archives_.end()) {
        std::optional<gaf::Archive> parsed;
        if (const auto bytes = read_whole(mounts, "anims/" + key + ".gaf", binary_byte_limit)) {
            auto result = gaf::parse(*bytes);
            if (result.ok())
                parsed = std::move(*result.archive);
        }
        held = archives_.emplace(key, std::move(parsed)).first;
    }
    if (!held->second)
        return DecodeError{DecodeCode::not_found, 0, "the archive is absent or does not parse"};
    const gaf::Sequence* found = nullptr;
    for (const gaf::Sequence& entry : held->second->sequences)
        if (lower(entry.name) == lower(sequence)) {
            found = &entry;
            break;
        }
    if (found == nullptr || found->frames.empty())
        return DecodeError{DecodeCode::not_found, 0, "no such sequence"};
    if (found->frames.size() > sheet_frame_limit)
        return DecodeError{DecodeCode::limit_exceeded, 0, "the sequence has too many frames"};

    // Every frame drawn, and the box round all of them about the origin.
    std::vector<gaf::RenderedFrame> frames;
    int32_t left = 0, top = 0, right = 1, bottom = 1;
    for (const gaf::Frame& frame : found->frames) {
        const gaf::RenderResult rendered = gaf::render_normal(frame);
        if (!rendered.ok())
            return DecodeError{DecodeCode::malformed, 0, "a frame does not draw"};
        const gaf::RenderedFrame& drawn = *rendered.frame;
        left = std::min<int32_t>(left, -drawn.origin_x);
        top = std::min<int32_t>(top, -drawn.origin_y);
        right = std::max<int32_t>(right, drawn.width - drawn.origin_x);
        bottom = std::max<int32_t>(bottom, drawn.height - drawn.origin_y);
        frames.push_back(*rendered.frame);
    }
    const auto cell_width = static_cast<uint32_t>(right - left);
    const auto cell_height = static_cast<uint32_t>(bottom - top);
    if (static_cast<uint64_t>(cell_width) * cell_height * frames.size() > sheet_pixel_limit)
        return DecodeError{DecodeCode::limit_exceeded, 0, "the frames are too large"};
    Sheet sheet;
    sheet.frames = static_cast<uint32_t>(frames.size());
    sheet.image.width = cell_width;
    sheet.image.height = cell_height * sheet.frames;
    sheet.image.origin_x = -left;
    sheet.image.origin_y = -top;
    sheet.image.rgba.assign(
        static_cast<std::size_t>(sheet.image.width) * sheet.image.height * 4, 0
    );
    for (std::size_t f = 0; f < frames.size(); ++f) {
        const gaf::RenderedFrame& frame = frames[f];
        sheet.duration.push_back(found->frames[f].duration);
        const int32_t x0 = -left - frame.origin_x;
        const int32_t y0 = static_cast<int32_t>(f * cell_height) - top - frame.origin_y;
        for (uint32_t y = 0; y < frame.height; ++y)
            for (uint32_t x = 0; x < frame.width; ++x) {
                const std::size_t from = static_cast<std::size_t>(y) * frame.width + x;
                const uint8_t index = frame.pixels[from];
                const bool shown =
                    frame.coverage.size() == frame.pixels.size()
                        ? frame.coverage[from] != 0 && index != frame.transparency_index
                        : index != frame.transparency_index;
                if (!shown)
                    continue;
                const std::size_t to =
                    (static_cast<std::size_t>(y0 + static_cast<int32_t>(y)) * cell_width +
                     static_cast<std::size_t>(x0 + static_cast<int32_t>(x))) *
                    4;
                sheet.image.rgba[to] = palette_[index * 4];
                sheet.image.rgba[to + 1] = palette_[index * 4 + 1];
                sheet.image.rgba[to + 2] = palette_[index * 4 + 2];
                sheet.image.rgba[to + 3] = 255;
            }
    }
    return sheet;
}

base::bytes::Decoded<Sound> sound(const Mounts& mounts, std::string_view name) {
    std::string stem = lower(name);
    if (stem.ends_with(".wav"))
        stem.resize(stem.size() - 4);
    if (!plain_name(stem))
        return DecodeError{DecodeCode::not_found, 0, "not a sound name"};
    const auto bytes = read_whole(mounts, "sounds/" + stem + ".wav", sound_byte_limit);
    if (!bytes)
        return DecodeError{DecodeCode::not_found, 0, "no such sound"};
    audio::WaveCursor cursor =
        audio::wave_cursor(bytes->data(), static_cast<uint32_t>(bytes->size()));
    audio::WaveLayout layout;
    if (!audio::describe_wave(cursor, layout))
        return DecodeError{DecodeCode::malformed, 0, "the sound's format is refused"};
    const auto& format = layout.format;
    if ((format.bits != 8 && format.bits != 16) || format.channels < 1 || format.channels > 2 ||
        format.sample_rate < 1000 || format.sample_rate > 192000)
        return DecodeError{DecodeCode::malformed, 0, "the sound is not 8 or 16-bit PCM"};
    // The consumer rejects a short read (WaveLayout::data_bytes).
    if (layout.data_offset > bytes->size() ||
        layout.data_bytes > bytes->size() - layout.data_offset)
        return DecodeError{DecodeCode::malformed, 0, "the sound's samples are cut short"};
    Sound out;
    out.rate = format.sample_rate;
    out.bits = format.bits;
    out.channels = format.channels;
    out.samples.assign(
        bytes->begin() + layout.data_offset, bytes->begin() + layout.data_offset + layout.data_bytes
    );
    return out;
}

} // namespace oa::coop::web
