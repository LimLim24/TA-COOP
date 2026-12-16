// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "units.hpp"

#include "oa/formats/objects3d.hpp"
#include "oa/formats/tdf.hpp"
#include "oa/present/pcx.hpp"
#include "oa/sim/model_runtime/instance.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>

// Every build draws the same pixels: no product and sum is fused.
#pragma clang fp contract(off)

namespace oa::coop::web {
namespace {

namespace tdf = oa::formats::tdf;
namespace gaf = oa::formats::gaf;
namespace objects3d = oa::formats::objects3d;
using base::bytes::DecodeCode;
using base::bytes::DecodeError;

/// The [UNITINFO] keys the battle reads, as the engine's FBI loader names
/// them (src/data/defs/src/unit_def_loader.cpp).
constexpr const char* unit_fields[] = {
    "unitname",
    "name",
    "description",
    "side",
    "objectname",
    "buildcostmetal",
    "buildcostenergy",
    "buildtime",
    "workertime",
    "builddistance",
    "maxdamage",
    "maxvelocity",
    "acceleration",
    "turnrate",
    "sightdistance",
    "radardistance",
    "bmcode",
    "builder",
    "canmove",
    "canfly",
    "canattack",
    "canguard",
    "canpatrol",
    "canstop",
    "canreclamate",
    "candgun",
    "cancapture",
    "canload",
    "commander",
    "energymake",
    "metalmake",
    "energyuse",
    "energystorage",
    "metalstorage",
    "extractsmetal",
    "makesmetal",
    "windgenerator",
    "tidalgenerator",
    "footprintx",
    "footprintz",
    "weapon1",
    "weapon2",
    "weapon3",
    "standingfireorder",
    "standingmoveorder",
    "firestandorders",
    "mobilestandorders",
    "category",
    "maneuverleashlength",
    "onoffable",
    "activatewhenbuilt",
    "isairbase",
    "floater",
    "canhover",
    "upright",
    "healtime",
};

/// The weapon keys the battle reads (src/data/defs/src/weapons.cpp).
constexpr const char* weapon_fields[] = {
    "name",         "range",          "reloadtime",  "areaofeffect", "burst",
    "toairweapon",  "weaponvelocity", "commandfire", "rendertype",   "color",
    "color2",       "beamweapon",     "ballistic",   "dropped",      "energypershot",
    "metalpershot", "stockpile",      "interceptor", "paralyzer",
};

/// Gadget index a download entry's BUTTON 0 names on a build page
/// (kFirstBuildButtonGadget of src/ui/hud).
constexpr uint32_t first_build_button_gadget = 4;
/// Sections a download file is read for (download_menu_entries).
constexpr uint32_t download_menu_entries = 5;
/// Highest gadget type a player can press (the hot-surface type).
constexpr uint8_t highest_pressable_gadget_type = 6;

/// The cosine and sine of each of heading_limit headings, a turn each
/// divided evenly: written out, so every build draws the same pixels.
constexpr double heading_turns[heading_limit][2] = {
    {1, 0},
    {0.98078528040323043, 0.19509032201612825},
    {0.92387953251128674, 0.38268343236508978},
    {0.83146961230254524, 0.55557023301960218},
    {0.70710678118654757, 0.70710678118654746},
    {0.55557023301960229, 0.83146961230254524},
    {0.38268343236508984, 0.92387953251128674},
    {0.19509032201612833, 0.98078528040323043},
    {6.123233995736766e-17, 1},
    {-0.19509032201612819, 0.98078528040323043},
    {-0.38268343236508973, 0.92387953251128674},
    {-0.55557023301960196, 0.83146961230254546},
    {-0.70710678118654746, 0.70710678118654757},
    {-0.83146961230254535, 0.55557023301960218},
    {-0.92387953251128674, 0.38268343236508989},
    {-0.98078528040323043, 0.19509032201612861},
    {-1, 1.2246467991473532e-16},
    {-0.98078528040323043, -0.19509032201612836},
    {-0.92387953251128685, -0.38268343236508967},
    {-0.83146961230254546, -0.55557023301960196},
    {-0.70710678118654768, -0.70710678118654746},
    {-0.55557023301960218, -0.83146961230254524},
    {-0.38268343236509034, -0.92387953251128652},
    {-0.19509032201612866, -0.98078528040323032},
    {-1.8369701987210297e-16, -1},
    {0.1950903220161283, -0.98078528040323043},
    {0.38268343236509, -0.92387953251128663},
    {0.55557023301960184, -0.83146961230254546},
    {0.70710678118654735, -0.70710678118654768},
    {0.83146961230254524, -0.55557023301960218},
    {0.92387953251128652, -0.38268343236509039},
    {0.98078528040323032, -0.19509032201612872},
};

/// Shade of a face turned straight to the light, of 256.
constexpr int32_t lit_shade = 256;
/// Shade of a face turned away from the light, of 256.
constexpr int32_t unlit_shade = 150;
/// The colour of a face whose texture is missing (missing_texture_color of
/// src/present/model).
constexpr uint8_t missing_texture_colour = 0xd1;

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::string upper(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    return out;
}

/// The whole file at a path, when it is at most `limit` bytes.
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

/// Parses a text file with the engine's TDF parser.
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
            // The game's texts are Windows-1252; the two-byte UTF-8 form
            // of Latin-1 keeps the JSON valid, and the page shows them.
            out += static_cast<char>(0xc0 | (byte >> 6));
            out += static_cast<char>(0x80 | (byte & 0x3f));
        } else {
            out += c;
        }
    }
    out += '"';
}

/// Writes a block's listed fields that it holds, as "key":"value" pairs.
void json_fields(std::string& out, const tdf::Block* block, std::span<const char* const> keys) {
    bool first = true;
    for (const char* key : keys) {
        const char* value = tdf::find_value(block, key);
        if (value == nullptr)
            continue;
        if (!first)
            out += ',';
        first = false;
        json_string(out, key);
        out += ':';
        json_string(out, value);
    }
}

struct Side {
    std::string name;
    std::string prefix;
    std::string commander;
};

std::vector<Side> read_sides(const Mounts& mounts) {
    std::vector<Side> sides;
    tdf::OwnedDocument document;
    if (!parse_file(mounts, "gamedata/sidedata.tdf", document))
        return sides;
    for (uint32_t index = 0; index < 16; ++index) {
        char section[16];
        std::snprintf(section, sizeof section, "SIDE%u", index);
        const tdf::Block* block = tdf::find_child(document.root(), section);
        if (block == nullptr)
            break;
        const auto text = [&](const char* key) {
            const char* value = tdf::find_value(block, key);
            return std::string(value != nullptr ? value : "");
        };
        sides.push_back({text("name"), text("nameprefix"), text("commander")});
    }
    return sides;
}

struct UnitEntry {
    std::string name; ///< UnitName as written
    std::string side;
};

/// One gadget of a build page as load_build_menus weighs it.
struct PageGadget {
    uint8_t type{};
    int32_t active{};
    int32_t width{};
    int32_t height{};
    bool grayed{};
    std::string name;
};

int32_t low_i8(int32_t value) noexcept {
    return static_cast<int8_t>(static_cast<uint8_t>(static_cast<uint32_t>(value) & 0xffU));
}

int32_t low_i16(int32_t value) noexcept {
    return static_cast<int16_t>(static_cast<uint16_t>(static_cast<uint32_t>(value) & 0xffffU));
}

/// Reads a GUI page's gadgets in file order, as the HUD's page loader
/// does (src/ui/gui-layout): GADGET0, GADGET1, ... each with its [COMMON].
std::optional<std::vector<PageGadget>> read_page(const Mounts& mounts, const std::string& path) {
    tdf::OwnedDocument document;
    if (!parse_file(mounts, path, document))
        return std::nullopt;
    std::vector<PageGadget> gadgets;
    for (uint32_t index = 0; index < tdf::child_count(document.root()); ++index) {
        const tdf::Block* gadget = tdf::child_at(document.root(), index);
        const tdf::Block* common = tdf::find_child(gadget, "COMMON");
        if (common == nullptr)
            continue;
        PageGadget out;
        out.type = static_cast<uint8_t>(tdf::get_int(common, "id", 0));
        out.active = low_i8(tdf::get_int(common, "active", 0));
        out.width = low_i16(tdf::get_int(common, "width", 0));
        out.height = low_i16(tdf::get_int(common, "height", 0));
        out.grayed = (static_cast<uint32_t>(tdf::get_int(gadget, "grayedout", 0)) & 1U) != 0;
        const char* name = tdf::find_value(common, "name");
        out.name = name != nullptr ? name : "";
        gadgets.push_back(std::move(out));
    }
    if (gadgets.empty())
        return std::nullopt;
    return gadgets;
}

/// build_page_unit_gadget of src/data/defs: active, pressable, sized, not
/// greyed, and not a page control (PREV, NEXT, ORDERS or BUILD).
bool unit_button(const PageGadget& gadget) {
    if (gadget.active == 0 || gadget.type > highest_pressable_gadget_type || gadget.width <= 0 ||
        gadget.height <= 0 || gadget.grayed || gadget.name.empty())
        return false;
    for (const char* word : {"PREV", "NEXT", "ORDERS", "BUILD"})
        if (gadget.name.find(word) != std::string::npos)
            return false;
    return true;
}

/// Whether a GUI page file has bytes: a zero-size file is missing.
bool page_exists(const Mounts& mounts, const std::string& path) {
    const auto found = mounts.find(path);
    return found && found->size != 0;
}

struct DownloadEntry {
    std::string builder; ///< lower-case UNITMENU
    int32_t menu{};
    int32_t button{};
    std::string unit; ///< UNITNAME
};

} // namespace

bool plain_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 32)
        return false;
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-';
    });
}

std::string unit_catalog(const Mounts& mounts) {
    std::string out = "{\"sides\":[";
    const std::vector<Side> sides = read_sides(mounts);
    for (std::size_t i = 0; i < sides.size(); ++i) {
        if (i != 0)
            out += ',';
        out += "{\"name\":";
        json_string(out, sides[i].name);
        out += ",\"prefix\":";
        json_string(out, sides[i].prefix);
        out += ",\"commander\":";
        json_string(out, lower(sides[i].commander));
        out += '}';
    }

    // Units: every FBI's [UNITINFO], keyed by its UnitName; the first file
    // listed with a name keeps it.
    out += "],\"units\":{";
    std::vector<std::string> files = mounts.list("units", "*.fbi");
    if (files.size() > unit_limit)
        files.resize(unit_limit);
    std::unordered_map<std::string, UnitEntry> units;
    std::vector<std::string> unit_order;
    for (const std::string& file : files) {
        tdf::OwnedDocument document;
        if (!parse_file(mounts, "units/" + file, document))
            continue;
        const tdf::Block* info = tdf::find_child(document.root(), "UNITINFO");
        const char* name = info != nullptr ? tdf::find_value(info, "unitname") : nullptr;
        if (name == nullptr || !plain_name(name) || units.contains(lower(name)))
            continue;
        const char* side = tdf::find_value(info, "side");
        units[lower(name)] = {name, side != nullptr ? side : ""};
        unit_order.push_back(lower(name));
        if (unit_order.size() != 1)
            out += ',';
        json_string(out, lower(name));
        out += ":{";
        json_fields(out, info, unit_fields);
        out += '}';
    }

    // Weapons: each top-level block of every weapons/*.tdf, the first of a
    // name kept, with its [DAMAGE] default.
    out += "},\"weapons\":{";
    bool first_weapon = true;
    std::unordered_map<std::string, bool> weapons;
    for (const std::string& file : mounts.list("weapons", "*.tdf")) {
        tdf::OwnedDocument document;
        if (!parse_file(mounts, "weapons/" + file, document))
            continue;
        for (uint32_t index = 0; index < tdf::child_count(document.root()); ++index) {
            const tdf::Block* weapon = tdf::child_at(document.root(), index);
            if (weapon->name == nullptr || !plain_name(weapon->name) ||
                weapons.contains(lower(weapon->name)))
                continue;
            weapons[lower(weapon->name)] = true;
            if (!first_weapon)
                out += ',';
            first_weapon = false;
            json_string(out, lower(weapon->name));
            out += ":{";
            json_fields(out, weapon, weapon_fields);
            const tdf::Block* damage = tdf::find_child(weapon, "DAMAGE");
            if (const char* value =
                    damage != nullptr ? tdf::find_value(damage, "default") : nullptr) {
                if (out.back() != '{')
                    out += ',';
                out += "\"damage\":";
                json_string(out, value);
            }
            out += '}';
        }
    }

    // The download menus, in listing order, five sections a file.
    std::vector<DownloadEntry> downloads;
    for (const std::string& file : mounts.list("download", "*.tdf")) {
        tdf::OwnedDocument document;
        if (!parse_file(mounts, "download/" + file, document))
            continue;
        const uint32_t count = std::min(tdf::child_count(document.root()), download_menu_entries);
        for (uint32_t section = 0; section < count; ++section) {
            const tdf::Block* entry = tdf::child_at(document.root(), section);
            const char* builder = tdf::find_value(entry, "UNITMENU");
            if (builder == nullptr || !units.contains(lower(builder)))
                continue;
            const char* unit = tdf::find_value(entry, "UNITNAME");
            downloads.push_back(
                {lower(builder),
                 tdf::get_int(entry, "MENU", 0),
                 tdf::get_int(entry, "BUTTON", 0),
                 unit != nullptr ? unit : ""}
            );
        }
    }

    // Each unit's menu, from the pages a player sees.
    out += "},\"menus\":{";
    bool first_menu = true;
    for (const std::string& key : unit_order) {
        const UnitEntry& unit = units[key];
        const std::string stem = "guis/" + unit.name;
        const bool page_zero = page_exists(mounts, stem + "0.gui");
        uint32_t page = 1;
        while (page <= page_limit && page_exists(mounts, stem + std::to_string(page) + ".gui"))
            ++page;
        int32_t page_count = page > 1 ? static_cast<int32_t>(page) : (page_zero ? 1 : 0);
        for (const DownloadEntry& entry : downloads)
            if (entry.builder == key && page_count < entry.menu)
                page_count = std::min<int32_t>(entry.menu, page_limit);
        const int32_t pages = page_count > 1 ? page_count - 1 : page_count;
        if (pages == 0)
            continue;
        std::string prefix = unit.side;
        for (const Side& side : sides)
            if (!unit.side.empty() &&
                (lower(unit.side) == lower(side.name) || lower(unit.side) == lower(side.prefix))) {
                if (!side.prefix.empty())
                    prefix = side.prefix;
                break;
            }
        std::vector<std::vector<std::string>> menu;
        std::unordered_map<std::string, bool> offered;
        for (int32_t at = 1; at <= pages; ++at) {
            std::string path = stem + std::to_string(at) + ".gui";
            if (!page_exists(mounts, path))
                path = "guis/" + prefix + "DL.gui";
            auto gadgets = read_page(mounts, path);
            std::vector<std::string> shown;
            if (gadgets) {
                for (const DownloadEntry& entry : downloads) {
                    const auto index =
                        static_cast<int64_t>(entry.button) + first_build_button_gadget;
                    if (entry.builder != key || entry.menu - 1 != at || index < 0 ||
                        index >= static_cast<int64_t>(gadgets->size()))
                        continue;
                    PageGadget& linked = (*gadgets)[static_cast<std::size_t>(index)];
                    linked.grayed = false;
                    linked.name = entry.unit;
                }
                for (std::size_t index = 1; index < gadgets->size(); ++index) {
                    const PageGadget& gadget = (*gadgets)[index];
                    if (!unit_button(gadget) || !units.contains(lower(gadget.name)) ||
                        offered.contains(lower(gadget.name)))
                        continue;
                    offered[lower(gadget.name)] = true;
                    shown.push_back(lower(gadget.name));
                }
            }
            menu.push_back(std::move(shown));
        }
        while (!menu.empty() && menu.back().empty())
            menu.pop_back();
        if (menu.empty())
            continue;
        if (!first_menu)
            out += ',';
        first_menu = false;
        json_string(out, key);
        out += ":[";
        for (std::size_t p = 0; p < menu.size(); ++p) {
            if (p != 0)
                out += ',';
            out += '[';
            for (std::size_t u = 0; u < menu[p].size(); ++u) {
                if (u != 0)
                    out += ',';
                json_string(out, menu[p][u]);
            }
            out += ']';
        }
        out += ']';
    }
    out += "}}";
    return out;
}

base::bytes::Decoded<Rgba> unit_picture(const Mounts& mounts, std::string_view unit) {
    if (!plain_name(unit))
        return DecodeError{DecodeCode::not_found, 0, "not a unit name"};
    const auto bytes =
        read_whole(mounts, "unitpics/" + std::string(unit) + ".pcx", binary_byte_limit);
    if (!bytes)
        return DecodeError{DecodeCode::not_found, 0, "the unit has no build picture"};
    present::MemoryReader reader{*bytes, 0};
    present::ByteStream stream = present::memory_reader_stream(reader);
    present::PcxImage image;
    if (present::load_pcx_image(stream, image) != present::PcxStatus::ok || image.width <= 0 ||
        image.height <= 0 || image.width > 1024 || image.height > 1024)
        return DecodeError{DecodeCode::malformed, 0, "the build picture does not decode"};
    Rgba out;
    out.width = static_cast<uint32_t>(image.width);
    out.height = static_cast<uint32_t>(image.height);
    out.rgba.resize(static_cast<std::size_t>(out.width) * out.height * 4);
    for (std::size_t i = 0; i < image.pixels.size() && i * 4 < out.rgba.size(); ++i) {
        const uint8_t index = image.pixels[i];
        out.rgba[i * 4] = image.color_map[index * 3];
        out.rgba[i * 4 + 1] = image.color_map[index * 3 + 1];
        out.rgba[i * 4 + 2] = image.color_map[index * 3 + 2];
        out.rgba[i * 4 + 3] = 255;
    }
    return out;
}

base::bytes::Decoded<Rgba> cursor_picture(const Mounts& mounts, std::string_view sequence) {
    auto bytes = read_whole(mounts, "anims/cursors.gaf", binary_byte_limit);
    const auto palette = read_whole(mounts, "palettes/palette.pal", 1024);
    if (!bytes || !palette || palette->size() != 1024)
        return DecodeError{DecodeCode::not_found, 0, "the pointer pictures are absent"};
    const gaf::ParseResult parsed = gaf::parse(*bytes);
    if (!parsed.ok())
        return DecodeError{DecodeCode::malformed, 0, "the pointer pictures do not parse"};
    for (const gaf::Sequence& entry : parsed.archive->sequences) {
        if (lower(entry.name) != lower(sequence) || entry.frames.empty())
            continue;
        const gaf::RenderResult rendered = gaf::render_normal(entry.frames.front());
        if (!rendered.ok())
            break;
        const gaf::RenderedFrame& frame = *rendered.frame;
        Rgba out;
        out.width = frame.width;
        out.height = frame.height;
        out.origin_x = frame.origin_x;
        out.origin_y = frame.origin_y;
        out.rgba.resize(static_cast<std::size_t>(frame.width) * frame.height * 4);
        for (std::size_t i = 0; i < frame.pixels.size(); ++i) {
            const uint8_t index = frame.pixels[i];
            const bool shown = frame.coverage.size() == frame.pixels.size()
                                   ? frame.coverage[i] != 0 && index != frame.transparency_index
                                   : index != frame.transparency_index;
            out.rgba[i * 4] = (*palette)[index * 4];
            out.rgba[i * 4 + 1] = (*palette)[index * 4 + 1];
            out.rgba[i * 4 + 2] = (*palette)[index * 4 + 2];
            out.rgba[i * 4 + 3] = shown ? 255 : 0;
        }
        return out;
    }
    return DecodeError{DecodeCode::not_found, 0, "no such pointer"};
}

void ModelPainter::forget() noexcept {
    loaded_ = false;
    sequences_.clear();
    posed_.clear();
}

void ModelPainter::load(const Mounts& mounts) {
    loaded_ = true;
    sequences_.clear();
    if (const auto palette = read_whole(mounts, "palettes/palette.pal", 1024);
        palette && palette->size() == palette_.size())
        std::copy(palette->begin(), palette->end(), palette_.begin());
    // Every textures/*.gaf in listing order, logos.gaf last; a name binds to
    // the first archive that has it (load_texture_library of src/present).
    std::vector<std::string> files = mounts.list("textures", "*.gaf");
    std::stable_partition(files.begin(), files.end(), [](const std::string& name) {
        return lower(name) != "logos.gaf";
    });
    for (const std::string& file : files) {
        const bool logos = lower(file) == "logos.gaf";
        const auto bytes = read_whole(mounts, "textures/" + file, binary_byte_limit);
        if (!bytes)
            continue;
        const gaf::ParseResult parsed = gaf::parse(*bytes);
        if (!parsed.ok())
            continue;
        for (const gaf::Sequence& entry : parsed.archive->sequences) {
            const std::string key = lower(entry.name);
            if (key.empty() || sequences_.contains(key))
                continue;
            Sequence sequence;
            sequence.team = logos && entry.frames.size() == 10;
            for (const gaf::Frame& frame : entry.frames) {
                Texture texture;
                const gaf::RenderResult rendered = gaf::render_normal(frame);
                if (rendered.ok()) {
                    texture.width = rendered.frame->width;
                    texture.height = rendered.frame->height;
                    texture.transparency = rendered.frame->transparency_index;
                    texture.pixels = rendered.frame->pixels;
                }
                sequence.frames.push_back(std::move(texture));
                if (!sequence.team)
                    break; // an animated texture shows its first frame
            }
            sequences_.emplace(key, std::move(sequence));
        }
    }
}

namespace {

struct Point {
    double x{};     ///< image column
    double y{};     ///< image row
    double depth{}; ///< larger is nearer the viewer
    double u{};
    double v{};
};

/// Fills one triangle, keeping the nearer pixel, sampling a texture or one
/// colour, at a shade of 256.
template <typename Colour>
void fill_triangle(
    const Point& a,
    const Point& b,
    const Point& c,
    uint32_t width,
    uint32_t height,
    std::vector<float>& depth,
    std::vector<uint8_t>& rgba,
    Colour&& colour
) {
    const double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::fabs(area) < 1e-9)
        return;
    const int32_t left = std::max(0, static_cast<int32_t>(std::floor(std::min({a.x, b.x, c.x}))));
    const int32_t right = std::min(
        static_cast<int32_t>(width) - 1, static_cast<int32_t>(std::ceil(std::max({a.x, b.x, c.x})))
    );
    const int32_t top = std::max(0, static_cast<int32_t>(std::floor(std::min({a.y, b.y, c.y}))));
    const int32_t bottom = std::min(
        static_cast<int32_t>(height) - 1, static_cast<int32_t>(std::ceil(std::max({a.y, b.y, c.y})))
    );
    for (int32_t y = top; y <= bottom; ++y)
        for (int32_t x = left; x <= right; ++x) {
            const double px = x + 0.5;
            const double py = y + 0.5;
            const double w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
            const double w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
            const double w2 = 1.0 - w0 - w1;
            if (w0 < -1e-6 || w1 < -1e-6 || w2 < -1e-6)
                continue;
            const double z = w0 * a.depth + w1 * b.depth + w2 * c.depth;
            const std::size_t at =
                static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x);
            if (z < depth[at])
                continue;
            uint8_t pixel[4];
            if (!colour(w0 * a.u + w1 * b.u + w2 * c.u, w0 * a.v + w1 * b.v + w2 * c.v, pixel))
                continue;
            depth[at] = static_cast<float>(z);
            std::memcpy(&rgba[at * 4], pixel, 4);
        }
}

/// Fills one triangle as fill_triangle does, faster: the edge weights are
/// stepped along each row rather than worked out again for every pixel, and
/// the area is divided once. For posed models, drawn many times a second.
template <typename Colour>
void fill_triangle_stepped(
    const Point& a,
    const Point& b,
    const Point& c,
    uint32_t width,
    uint32_t height,
    std::vector<float>& depth,
    std::vector<uint8_t>& rgba,
    Colour&& colour
) {
    const double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::fabs(area) < 1e-9)
        return;
    const double inverse = 1.0 / area;
    const int32_t left = std::max(0, static_cast<int32_t>(std::floor(std::min({a.x, b.x, c.x}))));
    const int32_t right = std::min(
        static_cast<int32_t>(width) - 1, static_cast<int32_t>(std::ceil(std::max({a.x, b.x, c.x})))
    );
    const int32_t top = std::max(0, static_cast<int32_t>(std::floor(std::min({a.y, b.y, c.y}))));
    const int32_t bottom = std::min(
        static_cast<int32_t>(height) - 1, static_cast<int32_t>(std::ceil(std::max({a.y, b.y, c.y})))
    );
    if (left > right || top > bottom)
        return;
    // Each weight is linear in the pixel's column: w = start + column * step.
    const double step0 = (b.y - c.y) * inverse;
    const double step1 = (c.y - a.y) * inverse;
    for (int32_t y = top; y <= bottom; ++y) {
        const double py = y + 0.5;
        const double px = left + 0.5;
        double w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) * inverse;
        double w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) * inverse;
        std::size_t at = static_cast<std::size_t>(y) * width + static_cast<std::size_t>(left);
        for (int32_t x = left; x <= right; ++x, ++at, w0 += step0, w1 += step1) {
            const double w2 = 1.0 - w0 - w1;
            if (w0 < -1e-6 || w1 < -1e-6 || w2 < -1e-6)
                continue;
            const double z = w0 * a.depth + w1 * b.depth + w2 * c.depth;
            if (z < depth[at])
                continue;
            uint8_t pixel[4];
            if (!colour(w0 * a.u + w1 * b.u + w2 * c.u, w0 * a.v + w1 * b.v + w2 * c.v, pixel))
                continue;
            depth[at] = static_cast<float>(z);
            std::memcpy(&rgba[at * 4], pixel, 4);
        }
    }
}

/// Whether a piece is one a unit's script hides when the unit is made: a
/// weapon's muzzle flash (flare, flash, flsh, fire), or a builder's spray.
bool hidden_piece(std::string_view name) {
    const std::string folded = lower(name);
    for (const char* word : {"flare", "flash", "flsh", "fire", "spray"})
        if (folded.find(word) != std::string::npos)
            return true;
    return false;
}

} // namespace

base::bytes::Decoded<Rgba> ModelPainter::paint(
    const Mounts& mounts, std::string_view object, uint8_t team, uint32_t headings, uint32_t samples
) {
    if (!plain_name(object))
        return DecodeError{DecodeCode::not_found, 0, "not a model name"};
    headings = std::clamp<uint32_t>(headings, 1, heading_limit);
    if (heading_limit % headings != 0)
        return DecodeError{DecodeCode::out_of_range, 0, "the headings do not divide a turn"};
    samples = std::clamp<uint32_t>(samples, 1, sample_limit);
    const auto bytes =
        read_whole(mounts, "objects3d/" + std::string(object) + ".3do", binary_byte_limit);
    if (!bytes)
        return DecodeError{DecodeCode::not_found, 0, "the unit has no model"};
    auto model = objects3d::load_3do(std::as_bytes(std::span(*bytes)));
    if (!model.ok())
        return DecodeError{DecodeCode::malformed, 0, "the model does not load"};
    auto flat = objects3d::flatten_for_render(*model.value);
    if (!flat.ok())
        return DecodeError{DecodeCode::malformed, 0, "the model's pieces do not fit"};
    if (!loaded_)
        load(mounts);

    // Hidden pieces and their children are left out.
    const auto& objects = model.value->objects;
    std::vector<bool> hidden(objects.size(), false);
    for (std::size_t i = 0; i < objects.size(); ++i)
        hidden[i] =
            hidden_piece(objects[i].name) || (objects[i].parent < i && hidden[objects[i].parent]);

    struct Face {
        std::vector<std::array<double, 3>> points; ///< map pixels
        const Texture* texture{};
        uint8_t colour{};
    };

    std::vector<Face> faces;
    double reach = 1.0;
    double highest = 0.0;
    double lowest = 0.0;
    for (const objects3d::RenderPrimitive& primitive : *flat.value) {
        if (primitive.is_selection_primitive || primitive.object_index >= hidden.size() ||
            hidden[primitive.object_index] || primitive.vertices.size() < 3)
            continue;
        Face face;
        bool coloured = primitive.is_colored != 0;
        if (!primitive.texture_name.empty()) {
            const auto found = sequences_.find(lower(primitive.texture_name));
            if (found == sequences_.end() || found->second.frames.empty()) {
                coloured = true;
                face.colour = 0xd1; // missing_texture_color of src/present/model
            } else {
                const Sequence& sequence = found->second;
                const Texture& frame =
                    sequence.frames
                        [sequence.team ? std::min<std::size_t>(team, sequence.frames.size() - 1)
                                       : 0];
                if (frame.pixels.empty() || primitive.vertices.size() != 4)
                    continue;
                face.texture = &frame;
                coloured = false;
            }
        } else if (!coloured) {
            continue;
        } else {
            face.colour = static_cast<uint8_t>(primitive.color_index);
        }
        if (!coloured && face.texture == nullptr)
            continue;
        for (const auto& v : primitive.vertices) {
            const double x = static_cast<double>(v.x) / objects3d::kThreeDoUnitsPerWorldUnit;
            const double y = static_cast<double>(v.y) / objects3d::kThreeDoUnitsPerWorldUnit;
            const double z = static_cast<double>(v.z) / objects3d::kThreeDoUnitsPerWorldUnit;
            face.points.push_back({x, y, z});
            reach = std::max(reach, std::sqrt(x * x + z * z));
            highest = std::max(highest, y);
            lowest = std::min(lowest, y);
        }
        faces.push_back(std::move(face));
    }
    if (reach > 512 || highest - lowest > 1024)
        return DecodeError{DecodeCode::limit_exceeded, 0, "the model is too large to draw"};

    // One frame holds every heading: the model turned about its origin
    // reaches at most `reach` across, and its height lifts it by half.
    const double scale = samples;
    const auto frame_width = static_cast<uint32_t>(std::ceil(reach * 2 * scale)) + 2;
    const auto frame_height =
        static_cast<uint32_t>(std::ceil((reach * 2 + (highest - lowest) / 2) * scale)) + 2;
    Rgba out;
    out.width = frame_width;
    out.height = frame_height * headings;
    out.origin_x = static_cast<int32_t>(frame_width / 2);
    out.origin_y = static_cast<int32_t>(std::ceil((reach + highest / 2) * scale)) + 1;
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height * 4, 0);
    std::vector<float> depth(static_cast<std::size_t>(frame_width) * frame_height);
    std::vector<uint8_t> frame(depth.size() * 4);
    // The light comes from the upper left, above the viewer.
    const double light[3] = {-0.45, 0.8, 0.4};
    for (uint32_t heading = 0; heading < headings; ++heading) {
        std::fill(depth.begin(), depth.end(), -std::numeric_limits<float>::infinity());
        std::fill(frame.begin(), frame.end(), 0);
        // Frame k shows the model as the engine's projection shows it at
        // heading k (paint_posed): turned by half a turn less the heading.
        const uint32_t turn =
            (heading_limit + heading_limit / 2 - heading * (heading_limit / headings)) %
            heading_limit;
        const double cosine = heading_turns[turn][0];
        const double sine = heading_turns[turn][1];
        for (const Face& face : faces) {
            std::vector<std::array<double, 3>> turned;
            for (const auto& p : face.points)
                turned.push_back({p[0] * cosine - p[2] * sine, p[1], p[0] * sine + p[2] * cosine});
            // The face's normal, for its shade.
            const auto& p0 = turned[0];
            const auto& p1 = turned[1];
            const auto& p2 = turned[2];
            const double ax = p1[0] - p0[0], ay = p1[1] - p0[1], az = p1[2] - p0[2];
            const double bx = p2[0] - p0[0], by = p2[1] - p0[1], bz = p2[2] - p0[2];
            double nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
            const double length = std::sqrt(nx * nx + ny * ny + nz * nz);
            int32_t shade = lit_shade;
            if (length > 1e-9) {
                nx /= length;
                ny /= length;
                nz /= length;
                // Faces are lit on either side, as a quad may wind either way.
                const double lit = std::fabs(nx * light[0] + ny * light[1] + nz * light[2]);
                shade = unlit_shade + static_cast<int32_t>((lit_shade - unlit_shade) * lit);
            }
            std::vector<Point> points;
            for (std::size_t i = 0; i < turned.size(); ++i) {
                const auto& p = turned[i];
                Point q;
                q.x = out.origin_x + p[0] * scale;
                q.y = out.origin_y + (p[2] - p[1] / 2) * scale;
                q.depth = p[2] + 2 * p[1];
                if (face.texture != nullptr) {
                    const double right = face.texture->width - 1;
                    const double bottom = face.texture->height - 1;
                    q.u = (i == 1 || i == 2) ? right : 0;
                    q.v = (i == 2 || i == 3) ? bottom : 0;
                }
                points.push_back(q);
            }
            const auto colour = [&](double u, double v, uint8_t* pixel) {
                uint8_t index = face.colour;
                if (face.texture != nullptr) {
                    const auto tu = static_cast<uint32_t>(
                        std::clamp(u + 0.5, 0.0, static_cast<double>(face.texture->width - 1))
                    );
                    const auto tv = static_cast<uint32_t>(
                        std::clamp(v + 0.5, 0.0, static_cast<double>(face.texture->height - 1))
                    );
                    index = face.texture->pixels[tv * face.texture->width + tu];
                }
                for (int c = 0; c < 3; ++c)
                    pixel[c] = static_cast<uint8_t>(
                        std::min(255, palette_[index * 4 + c] * shade / lit_shade)
                    );
                pixel[3] = 255;
                return true;
            };
            for (std::size_t i = 1; i + 1 < points.size(); ++i)
                fill_triangle(
                    points[0],
                    points[i],
                    points[i + 1],
                    frame_width,
                    frame_height,
                    depth,
                    frame,
                    colour
                );
        }
        std::copy(
            frame.begin(),
            frame.end(),
            out.rgba.begin() + static_cast<std::ptrdiff_t>(heading) * frame_width * frame_height * 4
        );
    }
    return out;
}

// A model's pieces as paint_posed draws them. The instance is the engine's
// own (src/sim/model-runtime), made in the model file's piece order; a pose
// names its pieces by model object, so the engine's script order does not
// matter here.
struct ModelPainter::Posed {
    /// One face the model draws: a texture over four corners, or a colour.
    struct Face {
        std::vector<uint16_t> corners; ///< the object's vertex indices
        const Sequence* texture{};     ///< null for a coloured face
        uint8_t colour{};
    };

    std::shared_ptr<const objects3d::Model> model;
    sim::model_runtime::Instance instance;
    std::vector<std::vector<Face>> faces; ///< by model object
    std::vector<uint32_t> piece_of;       ///< the instance's piece of each object
    std::vector<uint16_t> rest_flags;     ///< each piece's flags as made
    DecodeCode failure{};                 ///< why it cannot be drawn, when model is null
};

base::bytes::Decoded<Rgba> ModelPainter::paint_posed(
    const Mounts& mounts,
    std::string_view object,
    uint8_t team,
    uint32_t samples,
    std::array<int16_t, 3> root,
    std::span<const int32_t> pieces
) {
    if (!plain_name(object))
        return DecodeError{DecodeCode::not_found, 0, "not a model name"};
    if (pieces.size() % pose_piece_words != 0 ||
        pieces.size() / pose_piece_words > pose_piece_limit)
        return DecodeError{DecodeCode::out_of_range, 0, "the pose's pieces do not fit"};
    samples = std::clamp<uint32_t>(samples, 1, sample_limit);
    if (!loaded_)
        load(mounts);

    const std::string key = lower(object);
    auto found = posed_.find(key);
    if (found == posed_.end()) {
        if (posed_.size() >= posed_model_limit)
            posed_.clear();
        auto posed = std::make_shared<Posed>();
        const auto bytes = read_whole(mounts, "objects3d/" + key + ".3do", binary_byte_limit);
        auto model = objects3d::load_3do(
            bytes ? std::as_bytes(std::span(*bytes)) : std::span<const std::byte>()
        );
        if (!bytes) {
            posed->failure = DecodeCode::not_found;
        } else if (!model.ok()) {
            posed->failure = DecodeCode::malformed;
        } else {
            std::shared_ptr<const objects3d::Model> shared =
                std::make_shared<objects3d::Model>(std::move(*model.value));
            if (sim::model_runtime::model_hierarchy_error(shared) != nullptr) {
                posed->failure = DecodeCode::malformed;
            } else {
                posed->model = shared;
                posed->instance = sim::model_runtime::make_instance(shared, 0, {});
            }
        }
        if (posed->model) {
            const auto& objects = posed->model->objects;
            posed->faces.resize(objects.size());
            posed->piece_of.assign(objects.size(), sim::model_runtime::kNoPiece);
            const auto states = posed->instance.pieces();
            for (uint32_t piece = 0; piece < states.size(); ++piece) {
                if (states[piece].object_index < objects.size())
                    posed->piece_of[states[piece].object_index] = piece;
                posed->rest_flags.push_back(states[piece].flags);
            }
            for (std::size_t o = 0; o < objects.size(); ++o) {
                const auto& primitives = objects[o].primitives;
                // The engine leaves out an object's selection primitive, or its
                // first primitive when the one named is not there
                // (prepare_model of src/present/model).
                std::size_t skipped = primitives.size();
                const int32_t selection = objects[o].selection_primitive;
                if (selection != -1 && !primitives.empty())
                    skipped =
                        selection >= 0 && static_cast<std::size_t>(selection) < primitives.size()
                            ? static_cast<std::size_t>(selection)
                            : 0;
                for (std::size_t i = 0; i < primitives.size(); ++i) {
                    const auto& primitive = primitives[i];
                    if (i == skipped || primitive.vertex_indices.size() < 3)
                        continue;
                    Posed::Face face;
                    face.corners = primitive.vertex_indices;
                    if (!primitive.texture_name.empty()) {
                        const auto texture = sequences_.find(lower(primitive.texture_name));
                        if (texture == sequences_.end() || texture->second.frames.empty())
                            face.colour = missing_texture_colour;
                        else if (primitive.vertex_indices.size() != 4)
                            continue;
                        else
                            face.texture = &texture->second;
                    } else if (primitive.is_colored != 0) {
                        face.colour = static_cast<uint8_t>(primitive.color_index);
                    } else {
                        continue;
                    }
                    posed->faces[o].push_back(std::move(face));
                }
            }
        }
        found = posed_.emplace(key, std::move(posed)).first;
    }
    Posed& posed = *found->second;
    if (!posed.model)
        return DecodeError{posed.failure, 0, "the model cannot be drawn"};

    // The pose: every piece as the model file places it, then the pieces
    // the pose names, by their model object.
    const auto states = posed.instance.pieces();
    for (std::size_t piece = 0; piece < states.size(); ++piece) {
        states[piece].translation = {};
        states[piece].rotation = {};
        states[piece].flags = posed.rest_flags[piece];
    }
    for (std::size_t at = 0; at < pieces.size(); at += pose_piece_words) {
        const auto object_index = static_cast<uint32_t>(pieces[at + 7]);
        if (object_index >= posed.piece_of.size() ||
            posed.piece_of[object_index] == sim::model_runtime::kNoPiece)
            continue;
        auto& state = states[posed.piece_of[object_index]];
        state.translation = {pieces[at], pieces[at + 1], pieces[at + 2]};
        state.rotation = {
            static_cast<int16_t>(pieces[at + 3]),
            static_cast<int16_t>(pieces[at + 4]),
            static_cast<int16_t>(pieces[at + 5])
        };
        state.flags = static_cast<uint16_t>(pieces[at + 6]);
    }
    // The root turns by the unit's bank, heading and pitch, as
    // update_model_transforms of src/present/model turns it.
    posed.instance.rebuild_transforms({root[0], root[1], root[2]});

    // The picture's extent: the visible pieces' points, projected.
    const double scale = static_cast<double>(samples) / 65536.0;
    const auto column = [&](const objects3d::FixedVector3& v) { return v.x * scale; };
    const auto row = [&](const objects3d::FixedVector3& v) {
        return (-static_cast<double>(v.z) - static_cast<double>(v.y) / 2) * scale;
    };
    double left = 0, right = 0, top = 0, bottom = 0;
    for (const auto& state : states) {
        if ((state.flags & static_cast<uint16_t>(sim::model_runtime::PieceFlag::visible)) == 0)
            continue;
        for (const auto& v : state.transformed_vertices) {
            left = std::min(left, column(v));
            right = std::max(right, column(v));
            top = std::min(top, row(v));
            bottom = std::max(bottom, row(v));
        }
    }
    const double reach = static_cast<double>(posed_reach_limit) * samples;
    if (-left > reach || right > reach || -top > reach || bottom > reach)
        return DecodeError{DecodeCode::limit_exceeded, 0, "the model is too large to draw"};
    Rgba out;
    out.origin_x = static_cast<int32_t>(std::ceil(-left)) + 1;
    out.origin_y = static_cast<int32_t>(std::ceil(-top)) + 1;
    out.width = static_cast<uint32_t>(out.origin_x + static_cast<int32_t>(std::ceil(right)) + 2);
    out.height = static_cast<uint32_t>(out.origin_y + static_cast<int32_t>(std::ceil(bottom)) + 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height * 4, 0);
    std::vector<float> depth(
        static_cast<std::size_t>(out.width) * out.height, -std::numeric_limits<float>::infinity()
    );

    // The light comes from the upper left, above the viewer: up the map is
    // +z in the model's space here, and the viewer looks from -z.
    const double light[3] = {-0.45, 0.8, -0.4};
    std::vector<Point> points;
    for (const auto& state : states) {
        if ((state.flags & static_cast<uint16_t>(sim::model_runtime::PieceFlag::visible)) == 0 ||
            state.object_index >= posed.faces.size())
            continue;
        const auto& vertices = state.transformed_vertices;
        for (const Posed::Face& face : posed.faces[state.object_index]) {
            bool inside = true;
            for (const uint16_t corner : face.corners)
                inside = inside && corner < vertices.size();
            if (!inside)
                continue;
            const auto& p0 = vertices[face.corners[0]];
            const auto& p1 = vertices[face.corners[1]];
            const auto& p2 = vertices[face.corners[2]];
            const double ax = (static_cast<double>(p1.x) - p0.x) / 65536.0;
            const double ay = (static_cast<double>(p1.y) - p0.y) / 65536.0;
            const double az = (static_cast<double>(p1.z) - p0.z) / 65536.0;
            const double bx = (static_cast<double>(p2.x) - p0.x) / 65536.0;
            const double by = (static_cast<double>(p2.y) - p0.y) / 65536.0;
            const double bz = (static_cast<double>(p2.z) - p0.z) / 65536.0;
            double nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
            const double length = std::sqrt(nx * nx + ny * ny + nz * nz);
            int32_t shade = lit_shade;
            if (length > 1e-9) {
                nx /= length;
                ny /= length;
                nz /= length;
                // Faces are lit on either side, as a quad may wind either way.
                const double lit = std::fabs(nx * light[0] + ny * light[1] + nz * light[2]);
                shade = unlit_shade + static_cast<int32_t>((lit_shade - unlit_shade) * lit);
            }
            const Texture* texture = nullptr;
            if (face.texture != nullptr) {
                const auto& frames = face.texture->frames;
                texture =
                    &frames
                        [face.texture->team ? std::min<std::size_t>(team, frames.size() - 1) : 0];
                if (texture->pixels.empty())
                    continue;
            }
            points.clear();
            for (std::size_t i = 0; i < face.corners.size(); ++i) {
                const auto& v = vertices[face.corners[i]];
                Point q;
                q.x = out.origin_x + column(v);
                q.y = out.origin_y + row(v);
                // Nearer the viewer is higher: every point of one pixel lies
                // on one line of sight, along which the height grows.
                q.depth = static_cast<double>(v.y) / 65536.0;
                if (texture != nullptr) {
                    q.u = (i == 1 || i == 2) ? texture->width - 1 : 0;
                    q.v = (i == 2 || i == 3) ? texture->height - 1 : 0;
                }
                points.push_back(q);
            }
            const auto colour = [&](double u, double v, uint8_t* pixel) {
                uint8_t index = face.colour;
                if (texture != nullptr) {
                    const auto tu = static_cast<uint32_t>(
                        std::clamp(u + 0.5, 0.0, static_cast<double>(texture->width - 1))
                    );
                    const auto tv = static_cast<uint32_t>(
                        std::clamp(v + 0.5, 0.0, static_cast<double>(texture->height - 1))
                    );
                    index = texture->pixels[tv * texture->width + tu];
                }
                for (int c = 0; c < 3; ++c)
                    pixel[c] = static_cast<uint8_t>(
                        std::min(255, palette_[index * 4 + c] * shade / lit_shade)
                    );
                pixel[3] = 255;
                return true;
            };
            for (std::size_t i = 1; i + 1 < points.size(); ++i)
                fill_triangle_stepped(
                    points[0],
                    points[i],
                    points[i + 1],
                    out.width,
                    out.height,
                    depth,
                    out.rgba,
                    colour
                );
        }
    }
    return out;
}

} // namespace oa::coop::web
