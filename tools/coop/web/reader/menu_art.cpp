// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_art.hpp"

#include "oa/formats/fnt.hpp"
#include "oa/formats/gaf.hpp"
#include "oa/formats/tdf.hpp"
#include "oa/present/pcx.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <utility>

namespace oa::coop::web {
namespace {

namespace gaf = formats::gaf;
namespace tdf = formats::tdf;

/// FrontendX's colours: 256 red, green and blue triples.
using MenuPalette = std::array<uint8_t, present::pcx_color_map_size>;

/// The shared button art a button without a sequence of its own takes.
constexpr std::string_view shared_button_sequence = "BUTTONS0";
/// A scroll bar's step arrows (attributes 0x800 and 0x1000) take no art.
constexpr uint32_t scroll_step_attributes = 0x1800U;
/// The group of a shared button's four frames: up, held, and two grayed.
constexpr std::size_t button_group_frames = 4;
/// A button record's type in a GUI file.
constexpr int32_t button_type = 1;
/// The section a sound table names each sound's file under.
constexpr const char* sound_key = "sound";

/// Reads the file `found` names, else the first mount's at `path`, at most
/// menu_file_byte_limit bytes, or notes why it could not.
std::optional<std::vector<uint8_t>> read_file(
    const Mounts& mounts, std::string_view path, MenuArt& art, std::optional<Found> found = {}
) {
    if (!found)
        found = mounts.find(path);
    if (!found) {
        art.problems.push_back(std::string(path) + "\tabsent");
        return std::nullopt;
    }
    if (found->size > menu_file_byte_limit) {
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

/// Colours palette indices; a pixel `coverage` leaves unset is clear.
MenuPicture colour(
    uint32_t width,
    uint32_t height,
    std::span<const uint8_t> indices,
    std::span<const uint8_t> coverage,
    const MenuPalette& palette
) {
    MenuPicture picture{0, 0, width, height, {}};
    picture.rgba.resize(static_cast<std::size_t>(width) * height * 4U);
    for (std::size_t at = 0; at < indices.size() && at * 4U < picture.rgba.size(); ++at) {
        if (!coverage.empty() && coverage[at] == 0)
            continue;
        const std::size_t entry = static_cast<std::size_t>(indices[at]) * 3U;
        picture.rgba[at * 4U] = palette[entry];
        picture.rgba[at * 4U + 1U] = palette[entry + 1U];
        picture.rgba[at * 4U + 2U] = palette[entry + 2U];
        picture.rgba[at * 4U + 3U] = 255;
    }
    return picture;
}

std::optional<MenuPicture>
render(const gaf::Sequence& sequence, std::size_t index, const MenuPalette& palette) {
    const auto* frame = gaf::frame_at(&sequence, static_cast<int32_t>(index));
    if (frame == nullptr)
        return std::nullopt;
    const auto drawn = gaf::render_normal(*frame);
    if (!drawn.ok())
        return std::nullopt;
    return colour(
        drawn.frame->width, drawn.frame->height, drawn.frame->pixels, drawn.frame->coverage, palette
    );
}

const gaf::Sequence*
sequence_named(const std::optional<gaf::Archive>& sprites, std::string_view name) {
    if (!sprites)
        return nullptr;
    for (const auto& sequence : sprites->sequences)
        if (sequence.name.size() == name.size() &&
            std::equal(name.begin(), name.end(), sequence.name.begin(), [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) ==
                       std::tolower(static_cast<unsigned char>(b));
            }))
            return &sequence;
    return nullptr;
}

std::optional<gaf::Archive>
parse_sprites(const Mounts& mounts, std::string_view path, MenuArt& art) {
    auto bytes = read_file(mounts, path, art);
    if (!bytes)
        return std::nullopt;
    auto parsed = gaf::parse(*bytes);
    if (!parsed.ok()) {
        art.problems.push_back(std::string(path) + "\t" + parsed.error->message);
        return std::nullopt;
    }
    return std::move(parsed.archive);
}

/// The layout the game takes with no overlay over the menu: the first copy
/// whose archive also holds FrontendX, else the first copy.
std::optional<Found> layout_file(const Mounts& mounts) {
    const auto top = mounts.find(menu_layout_path);
    for (auto found = top; found; found = mounts.find(menu_layout_path, found->mount + 1U)) {
        const auto background = mounts.find(menu_background_path, found->mount);
        if (background && background->mount == found->mount)
            return found;
    }
    return top;
}

std::string field(const tdf::Block* block, const char* key) {
    const char* value = tdf::find_value(block, key);
    return value != nullptr ? std::string(value) : std::string();
}

/// Keeps a text to one field of a described line.
std::string one_field(std::string text) {
    std::replace_if(
        text.begin(), text.end(), [](char c) { return c == '\t' || c == '\n' || c == '\r'; }, ' '
    );
    return text;
}

void read_layout(const Mounts& mounts, MenuArt& art) {
    const auto bytes = read_file(mounts, menu_layout_path, art, layout_file(mounts));
    if (!bytes)
        return;
    tdf::OwnedDocument document;
    tdf::ParseError error;
    if (!document.parse(
            std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()), &error
        )) {
        art.problems.push_back(std::string(menu_layout_path) + "\t" + tdf::describe(error));
        return;
    }
    for (uint32_t index = 0; index < tdf::child_count(document.root()); ++index) {
        const auto* gadget = tdf::child_at(document.root(), index);
        const auto* common = tdf::find_child(gadget, "common");
        if (common == nullptr || tdf::get_int(common, "id", -1) != button_type)
            continue;
        if ((static_cast<uint32_t>(tdf::get_int(common, "attribs", 0)) & scroll_step_attributes) !=
            0)
            continue;
        MenuButton button;
        button.name = one_field(field(common, "name"));
        button.caption = one_field(field(gadget, "text"));
        button.x = tdf::get_int(common, "xpos", 0);
        button.y = tdf::get_int(common, "ypos", 0);
        button.width = tdf::get_int(common, "width", 0);
        button.height = tdf::get_int(common, "height", 0);
        button.quick_key = tdf::get_int(gadget, "quickkey", 0);
        art.buttons.push_back(std::move(button));
    }
}

/// Gives each button its frames: its own sequence's first two, else the
/// shared BUTTONS0 group closest to its size, and fits it to them.
void bind_buttons(
    MenuArt& art,
    const std::optional<gaf::Archive>& own,
    const std::optional<gaf::Archive>& shared,
    const MenuPalette& palette
) {
    const auto* fallback = sequence_named(shared, shared_button_sequence);
    if (fallback == nullptr || fallback->frames.empty())
        fallback = sequence_named(own, shared_button_sequence);
    for (auto& button : art.buttons) {
        const auto* sequence = sequence_named(own, button.name);
        if (sequence == nullptr)
            sequence = sequence_named(shared, button.name);
        std::size_t base = 0;
        if (sequence == nullptr && fallback != nullptr && !fallback->frames.empty()) {
            sequence = fallback;
            int32_t best = 1000;
            for (std::size_t index = 0; index < fallback->frames.size();
                 index += button_group_frames) {
                const auto& frame = fallback->frames[index];
                const int32_t difference =
                    std::abs(button.width - frame.width) + std::abs(button.height - frame.height);
                if (difference < best) {
                    best = difference;
                    base = index;
                }
            }
        }
        if (sequence == nullptr)
            continue;
        button.resting = render(*sequence, base, palette);
        if (button.resting && base + 1U < sequence->frames.size())
            button.pressed = render(*sequence, base + 1U, palette);
        for (auto* picture : {&button.resting, &button.pressed})
            if (*picture) {
                (*picture)->left = button.x;
                (*picture)->top = button.y;
            }
        if (button.resting) {
            button.width = static_cast<int32_t>(button.resting->width);
            button.height = static_cast<int32_t>(button.resting->height);
        }
    }
}

void read_font(const Mounts& mounts, MenuArt& art, const MenuPalette& palette) {
    const auto bytes = read_file(mounts, caption_font_path, art);
    if (!bytes)
        return;
    const auto font = formats::fnt::parse_gaf(*bytes);
    if (!font.ok()) {
        art.problems.push_back(std::string(caption_font_path) + "\t" + font.error.message);
        return;
    }
    art.line_height = formats::fnt::line_height(*font.value);
    for (std::size_t code = 0; code < art.glyphs.size(); ++code) {
        const auto& glyph = font.value->glyphs[code];
        if (!glyph)
            continue;
        art.glyphs[code] = MenuGlyph{
            glyph->origin_x,
            glyph->origin_y,
            colour(glyph->width, glyph->height, glyph->pixels, glyph->coverage, palette)
        };
    }
}

/// The file a sound table names for a sound, as the game resolves it:
/// under sounds/, its extension replaced by .wav.
std::string sound_file(const tdf::Block* table, const char* name) {
    std::string value = field(tdf::find_child(table, name), sound_key);
    if (value.empty())
        return {};
    std::replace(value.begin(), value.end(), '\\', '/');
    std::string path = "sounds/" + value;
    const auto slash = path.find_last_of('/');
    const auto dot = path.find_last_of('.');
    if (dot != std::string::npos && dot > slash)
        path.resize(dot);
    return path + ".wav";
}

void read_sounds(const Mounts& mounts, MenuArt& art) {
    const auto bytes = read_file(mounts, sound_table_path, art);
    if (!bytes)
        return;
    tdf::OwnedDocument document;
    if (!document.parse(
            std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size())
        )) {
        art.problems.push_back(std::string(sound_table_path) + "\tdoes not parse");
        return;
    }
    for (auto [name, path] :
         {std::pair{"BigButton", &art.click_sound}, std::pair{"smlButton", &art.back_sound}}) {
        auto file = sound_file(document.root(), name);
        if (file.empty())
            art.problems.push_back(std::string(sound_table_path) + "\tnames no " + name);
        else if (const auto found = mounts.find(file); !found || found->size > menu_file_byte_limit)
            art.problems.push_back(file + "\tabsent");
        else
            *path = std::move(file);
    }
}

void describe_picture(
    std::string& lines, std::vector<uint8_t>& pixels, const MenuPicture& picture
) {
    lines += '\t' + std::to_string(picture.left) + '\t' + std::to_string(picture.top) + '\t' +
             std::to_string(picture.width) + '\t' + std::to_string(picture.height) + '\t' +
             std::to_string(pixels.size()) + '\n';
    pixels.insert(pixels.end(), picture.rgba.begin(), picture.rgba.end());
}

} // namespace

MenuArt load_menu_art(const Mounts& mounts) {
    MenuArt art;
    read_layout(mounts, art);
    read_sounds(mounts, art);
    const auto background = read_file(mounts, menu_background_path, art);
    if (!background)
        return art;
    present::MemoryReader source{*background};
    auto stream = present::memory_reader_stream(source);
    present::PcxImage image;
    const auto status = present::load_pcx_image(stream, image);
    if (status != present::PcxStatus::ok) {
        art.problems.push_back(
            std::string(menu_background_path) + "\t" + present::pcx_status_text(status)
        );
        return art;
    }
    if (image.width != static_cast<int32_t>(menu_width) ||
        image.height != static_cast<int32_t>(menu_height)) {
        art.problems.push_back(std::string(menu_background_path) + "\tnot 640x480");
        return art;
    }
    MenuPalette palette{};
    std::copy(std::begin(image.color_map), std::end(image.color_map), palette.begin());
    art.background = colour(menu_width, menu_height, image.pixels, {}, palette);
    const auto own = parse_sprites(mounts, menu_sprites_path, art);
    const auto shared = parse_sprites(mounts, shared_sprites_path, art);
    bind_buttons(art, own, shared, palette);
    read_font(mounts, art, palette);
    return art;
}

std::string describe_menu_art(const MenuArt& art, std::vector<uint8_t>& pixels) {
    std::string lines;
    for (const auto& problem : art.problems)
        lines += "problem\t" + problem + '\n';
    if (art.background) {
        lines += "background";
        describe_picture(lines, pixels, *art.background);
    }
    for (const auto& button : art.buttons) {
        lines += "button\t" + button.name + '\t' + std::to_string(button.x) + '\t' +
                 std::to_string(button.y) + '\t' + std::to_string(button.width) + '\t' +
                 std::to_string(button.height) + '\t' + std::to_string(button.quick_key) + '\t' +
                 button.caption + '\n';
        if (button.resting) {
            lines += "resting\t" + button.name;
            describe_picture(lines, pixels, *button.resting);
        }
        if (button.pressed) {
            lines += "pressed\t" + button.name;
            describe_picture(lines, pixels, *button.pressed);
        }
    }
    if (art.line_height > 0)
        lines += "font\t" + std::to_string(art.line_height) + '\n';
    for (std::size_t code = 0; code < art.glyphs.size(); ++code)
        if (art.glyphs[code]) {
            lines += "glyph\t" + std::to_string(code) + '\t' +
                     std::to_string(art.glyphs[code]->origin_x) + '\t' +
                     std::to_string(art.glyphs[code]->origin_y);
            describe_picture(lines, pixels, art.glyphs[code]->picture);
        }
    if (!art.click_sound.empty())
        lines += "sound\tclick\t" + art.click_sound + '\n';
    if (!art.back_sound.empty())
        lines += "sound\tback\t" + art.back_sound + '\n';
    return lines;
}

} // namespace oa::coop::web
