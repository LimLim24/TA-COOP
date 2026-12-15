// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "hud_art.hpp"

#include "oa/formats/fnt.hpp"
#include "oa/formats/gaf.hpp"
#include "oa/formats/tdf.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace oa::coop::web {
namespace {

namespace gaf = formats::gaf;
namespace tdf = formats::tdf;

/// A GUI record's type for the page itself, a button and a font resource
/// (src/ui/gui-layout/README.md).
constexpr int32_t panel_type = 0;
constexpr int32_t button_type = 1;
constexpr int32_t font_type = 7;

std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) ==
                      std::tolower(static_cast<unsigned char>(y));
           });
}

/// Keeps a text to one field of a described line.
std::string one_field(std::string text) {
    std::replace_if(
        text.begin(), text.end(), [](char c) { return c == '\t' || c == '\n' || c == '\r'; }, ' '
    );
    return text;
}

/// Reads a whole file of at most hud_file_byte_limit bytes, or notes why
/// it could not; a missing file is noted only when `required`.
std::optional<std::vector<uint8_t>>
read_file(const Mounts& mounts, std::string_view path, HudArt& art, bool required = true) {
    const auto found = mounts.find(path);
    if (!found) {
        if (required)
            art.problems.push_back(std::string(path) + "\tabsent");
        return std::nullopt;
    }
    if (found->size > hud_file_byte_limit) {
        art.problems.push_back(std::string(path) + "\ttoo large");
        return std::nullopt;
    }
    std::vector<uint8_t> bytes(found->size);
    const auto read = mounts.read(*found, 0, bytes);
    if (!read.ok() || *read.value != found->size) {
        art.problems.push_back(
            std::string(path) + "\t" + (read.ok() ? "ends early" : read.error.message)
        );
        return std::nullopt;
    }
    return bytes;
}

std::optional<std::array<uint8_t, hud_palette_bytes>>
read_palette(const Mounts& mounts, std::string_view path, HudArt& art) {
    const auto bytes = read_file(mounts, path, art);
    if (!bytes)
        return std::nullopt;
    if (bytes->size() != hud_palette_bytes) {
        art.problems.push_back(std::string(path) + "\tnot 1024 bytes");
        return std::nullopt;
    }
    std::array<uint8_t, hud_palette_bytes> palette{};
    std::copy(bytes->begin(), bytes->end(), palette.begin());
    return palette;
}

std::optional<gaf::Archive>
parse_sprites(const Mounts& mounts, std::string_view path, HudArt& art, bool required = true) {
    auto bytes = read_file(mounts, path, art, required);
    if (!bytes)
        return std::nullopt;
    auto parsed = gaf::parse(*bytes);
    if (!parsed.ok()) {
        art.problems.push_back(std::string(path) + "\t" + parsed.error->message);
        return std::nullopt;
    }
    return std::move(parsed.archive);
}

const gaf::Sequence*
sequence_named(const std::optional<gaf::Archive>& sprites, std::string_view name) {
    if (!sprites)
        return nullptr;
    for (const auto& sequence : sprites->sequences)
        if (same_name(sequence.name, name))
            return &sequence;
    return nullptr;
}

/// Colours a frame through the game's palette; a pixel the frame does not
/// cover is clear. Without a palette nothing is coloured.
std::optional<HudPicture> render(
    const gaf::Sequence& sequence,
    std::size_t index,
    const std::optional<std::array<uint8_t, hud_palette_bytes>>& palette
) {
    const auto* frame = gaf::frame_at(&sequence, static_cast<int32_t>(index));
    if (frame == nullptr || !palette)
        return std::nullopt;
    const auto drawn = gaf::render_normal(*frame);
    if (!drawn.ok())
        return std::nullopt;
    const auto& image = *drawn.frame;
    HudPicture picture{image.width, image.height, {}};
    picture.rgba.resize(static_cast<std::size_t>(image.width) * image.height * 4U);
    for (std::size_t at = 0; at < image.pixels.size() && at * 4U < picture.rgba.size(); ++at) {
        if (at < image.coverage.size() && image.coverage[at] == 0)
            continue;
        const std::size_t entry = static_cast<std::size_t>(image.pixels[at]) * 4U;
        picture.rgba[at * 4U] = (*palette)[entry];
        picture.rgba[at * 4U + 1U] = (*palette)[entry + 1U];
        picture.rgba[at * 4U + 2U] = (*palette)[entry + 2U];
        picture.rgba[at * 4U + 3U] = 255;
    }
    return picture;
}

std::string field(const tdf::Block* block, const char* key) {
    const char* value = tdf::find_value(block, key);
    return value != nullptr ? std::string(value) : std::string();
}

/// Reads the side's SIDEDATA section: names, colours and rectangles.
const tdf::Block*
read_side(const tdf::OwnedDocument& document, std::string_view side, HudArt& art) {
    const tdf::Block* chosen = nullptr;
    for (uint32_t index = 0; index < tdf::child_count(document.root()); ++index) {
        const auto* section = tdf::child_at(document.root(), index);
        if (chosen == nullptr)
            chosen = section;
        if (same_name(field(section, "name"), side)) {
            chosen = section;
            break;
        }
    }
    if (chosen == nullptr)
        return nullptr;
    art.side = one_field(field(chosen, "name"));
    art.prefix = one_field(field(chosen, "nameprefix"));
    art.commander = one_field(field(chosen, "commander"));
    art.panel_gaf = one_field(field(chosen, "intgaf"));
    art.energy_color = tdf::get_int(chosen, "energycolor", 0);
    art.metal_color = tdf::get_int(chosen, "metalcolor", 0);
    for (uint32_t index = 0; index < tdf::child_count(chosen); ++index) {
        const auto* rect = tdf::child_at(chosen, index);
        if (rect == nullptr || rect->name == nullptr)
            continue;
        art.rects.push_back(
            {one_field(lower(rect->name)),
             tdf::get_int(rect, "x1", 0),
             tdf::get_int(rect, "y1", 0),
             tdf::get_int(rect, "x2", 0),
             tdf::get_int(rect, "y2", 0)}
        );
    }
    return chosen;
}

void read_font(const Mounts& mounts, std::string_view role, const std::string& name, HudArt& art) {
    if (name.empty())
        return;
    const std::string path = "fonts/" + name + ".fnt";
    const auto bytes = read_file(mounts, path, art);
    if (!bytes)
        return;
    const auto parsed = formats::fnt::parse_fnt(*bytes);
    if (!parsed.ok()) {
        art.problems.push_back(path + "\t" + parsed.error.message);
        return;
    }
    HudFont font;
    font.role = std::string(role);
    font.file = path;
    font.line_height = formats::fnt::line_height(*parsed.value);
    font.lift = formats::fnt::row_lift(*parsed.value);
    for (std::size_t code = 0; code < font.glyphs.size(); ++code) {
        const auto& glyph = parsed.value->glyphs[code];
        if (!glyph)
            continue;
        HudGlyph out{glyph->origin_x, glyph->origin_y, {glyph->width, glyph->height, {}}};
        out.picture.rgba.resize(static_cast<std::size_t>(glyph->width) * glyph->height * 4U);
        for (std::size_t at = 0; at < glyph->coverage.size() && at * 4U < out.picture.rgba.size();
             ++at)
            if (glyph->coverage[at] != 0)
                for (std::size_t c = 0; c < 4; ++c)
                    out.picture.rgba[at * 4U + c] = 255;
        font.glyphs[code] = std::move(out);
    }
    art.fonts.push_back(std::move(font));
}

/// Reads a page: its records placed on the screen, the root's panel art
/// and each button's frames, looked up in the page's own GAF, then
/// COMMONGUI.GAF, then the side's GAF (load_match_hud_layout in
/// src/app/runtime_match_menus.cpp).
void read_page(
    const Mounts& mounts,
    std::string_view role,
    const std::string& stem,
    const std::optional<gaf::Archive>& shared,
    const std::optional<gaf::Archive>& side,
    HudArt& art
) {
    if (stem.empty())
        return;
    const std::string path = "guis/" + stem + ".gui";
    const auto bytes = read_file(mounts, path, art);
    if (!bytes)
        return;
    tdf::OwnedDocument document;
    tdf::ParseError error;
    if (!document.parse(
            std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()), &error
        )) {
        art.problems.push_back(path + "\t" + tdf::describe(error));
        return;
    }
    const auto own = parse_sprites(mounts, "anims/" + stem + ".gaf", art, false);
    HudPage page;
    page.role = std::string(role);
    page.file = path;
    int32_t origin_x = 0;
    int32_t origin_y = 0;
    const uint32_t count = std::min(tdf::child_count(document.root()), hud_gadget_limit);
    for (uint32_t index = 0; index < count; ++index) {
        const auto* record = tdf::child_at(document.root(), index);
        const auto* common = tdf::find_child(record, "common");
        if (common == nullptr)
            continue;
        HudGadget gadget;
        gadget.name = one_field(field(common, "name"));
        gadget.type = tdf::get_int(common, "id", -1);
        gadget.x = tdf::get_int(common, "xpos", 0);
        gadget.y = tdf::get_int(common, "ypos", 0);
        gadget.width = tdf::get_int(common, "width", 0);
        gadget.height = tdf::get_int(common, "height", 0);
        gadget.attributes = tdf::get_int(common, "attribs", 0);
        gadget.common_attributes = tdf::get_int(common, "commonattribs", 0);
        gadget.active = tdf::get_int(common, "active", 1);
        gadget.quick_key = tdf::get_int(record, "quickkey", 0);
        gadget.text = one_field(field(record, "text"));
        if (page.gadgets.empty()) {
            // The root: its origin places every other record, and its
            // panel names the art drawn under the page's controls.
            origin_x = gadget.x;
            origin_y = gadget.y;
            page.panel = one_field(field(record, "panel"));
        } else if (gadget.type != panel_type) {
            gadget.x += origin_x;
            gadget.y += origin_y;
        }
        if (gadget.type == button_type) {
            const auto* sequence = sequence_named(own, gadget.name);
            if (sequence == nullptr)
                sequence = sequence_named(shared, gadget.name);
            if (sequence == nullptr)
                sequence = sequence_named(side, gadget.name);
            if (sequence != nullptr)
                for (std::size_t frame = 0; frame < sequence->frames.size(); ++frame)
                    if (auto picture = render(*sequence, frame, art.game_palette))
                        gadget.art.push_back(std::move(*picture));
            // A button is as large as its art (load_match_hud_layout).
            if (!gadget.art.empty()) {
                gadget.width = static_cast<int32_t>(gadget.art.front().width);
                gadget.height = static_cast<int32_t>(gadget.art.front().height);
            }
        } else if (gadget.type == font_type && role != "idle") {
            const std::string file = field(record, "filename");
            if (!file.empty() &&
                std::none_of(art.fonts.begin(), art.fonts.end(), [](const auto& f) {
                    return f.role == "page";
                }))
                read_font(mounts, "page", file, art);
        }
        page.gadgets.push_back(std::move(gadget));
    }
    if (!page.panel.empty()) {
        const auto* sequence = sequence_named(own, page.panel);
        if (sequence == nullptr)
            sequence = sequence_named(shared, page.panel);
        if (sequence == nullptr)
            sequence = sequence_named(side, page.panel);
        if (sequence != nullptr)
            page.panel_art = render(*sequence, 0, art.game_palette);
    }
    art.pages.push_back(std::move(page));
}

void describe_picture(std::string& lines, std::vector<uint8_t>& pixels, const HudPicture& picture) {
    lines += '\t' + std::to_string(picture.width) + '\t' + std::to_string(picture.height) + '\t' +
             std::to_string(pixels.size()) + '\n';
    pixels.insert(pixels.end(), picture.rgba.begin(), picture.rgba.end());
}

} // namespace

HudArt load_hud_art(const Mounts& mounts, std::string_view side) {
    HudArt art;
    art.game_palette = read_palette(mounts, hud_game_palette_path, art);
    art.gui_palette = read_palette(mounts, hud_gui_palette_path, art);
    const auto table = read_file(mounts, hud_side_table_path, art);
    if (!table)
        return art;
    tdf::OwnedDocument document;
    tdf::ParseError error;
    if (!document.parse(
            std::string_view(reinterpret_cast<const char*>(table->data()), table->size()), &error
        )) {
        art.problems.push_back(std::string(hud_side_table_path) + "\t" + tdf::describe(error));
        return art;
    }
    const auto* section = read_side(document, side, art);
    if (section == nullptr) {
        art.problems.push_back(std::string(hud_side_table_path) + "\tnames no side");
        return art;
    }
    const auto shared = parse_sprites(mounts, hud_shared_sprites_path, art);
    std::optional<gaf::Archive> panels;
    if (!art.panel_gaf.empty())
        panels = parse_sprites(mounts, "anims/" + art.panel_gaf + ".gaf", art);
    // The bars and the column: PANELTOP, PANELBOT and PANELSIDE
    // (draw_match_bars and load_match_hud_layout).
    for (auto [name, picture] :
         {std::pair{"PANELTOP", &art.panel_top},
          std::pair{"PANELBOT", &art.panel_bottom},
          std::pair{"PANELSIDE", &art.panel_side}})
        if (const auto* sequence = sequence_named(panels, name))
            *picture = render(*sequence, 0, art.game_palette);
    read_font(mounts, "side", field(section, "font"), art);
    read_page(mounts, "orders", art.prefix.empty() ? "" : art.prefix + "GEN", shared, panels, art);
    read_page(
        mounts, "build", art.commander.empty() ? "" : art.commander + "1", shared, panels, art
    );
    read_page(mounts, "idle", art.prefix.empty() ? "" : art.prefix + "MAIN2", shared, panels, art);
    return art;
}

std::string describe_hud_art(const HudArt& art, std::vector<uint8_t>& pixels) {
    std::string lines;
    for (const auto& problem : art.problems)
        lines += "problem\t" + problem + '\n';
    if (!art.side.empty())
        lines += "side\t" + art.side + '\t' + art.prefix + '\t' + art.commander + '\t' +
                 art.panel_gaf + '\t' + std::to_string(art.energy_color) + '\t' +
                 std::to_string(art.metal_color) + '\n';
    for (const auto& rect : art.rects)
        lines += "rect\t" + rect.name + '\t' + std::to_string(rect.x1) + '\t' +
                 std::to_string(rect.y1) + '\t' + std::to_string(rect.x2) + '\t' +
                 std::to_string(rect.y2) + '\n';
    for (auto [name, palette] :
         {std::pair{"game", &art.game_palette}, std::pair{"gui", &art.gui_palette}})
        if (*palette) {
            lines += std::string("palette\t") + name + '\t' + std::to_string(pixels.size()) + '\n';
            pixels.insert(pixels.end(), (*palette)->begin(), (*palette)->end());
        }
    for (auto [name, picture] :
         {std::pair{"PANELTOP", &art.panel_top},
          std::pair{"PANELBOT", &art.panel_bottom},
          std::pair{"PANELSIDE", &art.panel_side}})
        if (*picture) {
            lines += std::string("bar\t") + name;
            describe_picture(lines, pixels, **picture);
        }
    for (const auto& font : art.fonts) {
        lines += "font\t" + font.role + '\t' + font.file + '\t' + std::to_string(font.line_height) +
                 '\t' + std::to_string(font.lift) + '\n';
        for (std::size_t code = 0; code < font.glyphs.size(); ++code)
            if (font.glyphs[code]) {
                const auto& glyph = *font.glyphs[code];
                lines += "glyph\t" + font.role + '\t' + std::to_string(code) + '\t' +
                         std::to_string(glyph.origin_x) + '\t' + std::to_string(glyph.origin_y);
                describe_picture(lines, pixels, glyph.picture);
            }
    }
    for (const auto& page : art.pages) {
        lines += "page\t" + page.role + '\t' + page.file + '\t' + page.panel + '\n';
        if (page.panel_art) {
            lines += "panel\t" + page.role;
            describe_picture(lines, pixels, *page.panel_art);
        }
        for (std::size_t index = 0; index < page.gadgets.size(); ++index) {
            const auto& gadget = page.gadgets[index];
            lines += "gadget\t" + page.role + '\t' + std::to_string(index) + '\t' + gadget.name +
                     '\t' + std::to_string(gadget.type) + '\t' + std::to_string(gadget.x) + '\t' +
                     std::to_string(gadget.y) + '\t' + std::to_string(gadget.width) + '\t' +
                     std::to_string(gadget.height) + '\t' + std::to_string(gadget.attributes) +
                     '\t' + std::to_string(gadget.common_attributes) + '\t' +
                     std::to_string(gadget.quick_key) + '\t' + std::to_string(gadget.active) +
                     '\t' + gadget.text + '\n';
            for (std::size_t frame = 0; frame < gadget.art.size(); ++frame) {
                lines += "frame\t" + page.role + '\t' + std::to_string(index) + '\t' +
                         std::to_string(frame);
                describe_picture(lines, pixels, gadget.art[frame]);
            }
        }
    }
    return lines;
}

} // namespace oa::coop::web
