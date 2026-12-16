// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

// The browser worker's side of the reader: the calls a page's worker makes
// into the WebAssembly module. One module serves one worker, which holds one
// set of mounts and one map picture at a time. Every archive byte comes from
// the worker through local.read; nothing is fetched or kept here but the
// archives' directories and the last picture.

#include "battlefield.hpp"
#include "hud_art.hpp"
#include "map_picture.hpp"
#include "menu_art.hpp"
#include "mounts.hpp"
#include "units.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

#define OA_WEB_IMPORT(name) __attribute__((import_module("local"), import_name(name)))
#define OA_WEB_EXPORT(name) __attribute__((export_name(name)))

extern "C" {

/// Copies bytes of one of the worker's local files.
///
/// @param file the number the file was offered under
/// @param offset first byte wanted
/// @param[out] dest receives the bytes
/// @param count bytes wanted
/// @return bytes copied
OA_WEB_IMPORT("read")
uint32_t local_read(uint32_t file, uint32_t offset, uint8_t* dest, uint32_t count);

// The module is built without the C++ runtime's unwinder, so a throw has
// nowhere to land: it stops the module, the worker's call fails, and the
// worker reports the archive as unreadable and makes a new module. The
// calls below allocate only what they have bounded first.
void* __cxa_allocate_exception(std::size_t) noexcept {
    __builtin_trap();
}

void __cxa_throw(void*, std::type_info*, void (*)(void*)) {
    __builtin_trap();
}

} // extern "C"

namespace {

using oa::coop::web::Candidate;
using oa::coop::web::MapPicture;
using oa::coop::web::Mounts;

/// Most bytes one read call copies; the worker asks again for the rest.
constexpr uint32_t read_call_limit = 16U * 1024U * 1024U;
/// Most characters of a path or name a call accepts.
constexpr uint32_t name_limit = 1024;

class LocalArchive final : public oa::ArchiveSource {
  public:

    LocalArchive(uint32_t file, uint32_t bytes) noexcept : file_(file), length_(bytes) {}

    uint64_t size() const noexcept override { return length_; }

    std::size_t read_at(uint64_t pos, std::span<uint8_t> out) override {
        if (pos >= length_)
            return 0;
        const auto count = static_cast<uint32_t>(
            std::min<uint64_t>(length_ - pos, std::min<uint64_t>(out.size(), UINT32_MAX))
        );
        return local_read(file_, static_cast<uint32_t>(pos), out.data(), count);
    }

  private:

    uint32_t file_;
    uint32_t length_;
};

std::vector<Candidate> offered;
std::optional<Mounts> mounts;
std::optional<MapPicture> picture;
// The units reader's state: the catalog text, the last image and the
// textures the model painter keeps between calls.
std::optional<std::string> catalog;
std::optional<oa::coop::web::Rgba> image;
oa::coop::web::ModelPainter painter;
std::string menu_lines;
std::vector<uint8_t> menu_pixels;
// The battlefield reader's state: the last text asked for, by its call,
// the last sheet or sound, and the archives the sheet painter keeps.
std::string field_key;
std::string field_text;
std::string field_head;
std::vector<uint8_t> field_bytes;
oa::coop::web::SheetPainter sheets;
const char* last_error = "";

std::optional<std::string_view> text(const char* at, uint32_t length) noexcept {
    if (at == nullptr || length > name_limit)
        return std::nullopt;
    return std::string_view(at, length);
}

/// Copies a text into the worker's buffer.
///
/// @return the text's length, whether or not it fitted
int32_t give(std::string_view value, char* dest, uint32_t room) noexcept {
    if (dest != nullptr && value.size() <= room)
        std::memcpy(dest, value.data(), value.size());
    return static_cast<int32_t>(value.size());
}

} // namespace

extern "C" {

OA_WEB_EXPORT("alloc") void* reader_alloc(uint32_t bytes) {
    return std::malloc(bytes);
}

OA_WEB_EXPORT("release") void reader_release(void* at) {
    std::free(at);
}

/// Offers one local file for the next mount.
///
/// @return 0, or -1 for a name the call refuses
OA_WEB_EXPORT("offer")

int32_t reader_offer(uint32_t file, const char* name, uint32_t name_length, uint32_t bytes) {
    const auto named = text(name, name_length);
    if (!named)
        return -1;
    offered.push_back({std::string(*named), std::make_unique<LocalArchive>(file, bytes)});
    return 0;
}

/// Mounts the offered files in the engine's order and forgets the offer.
///
/// @return the number mounted
OA_WEB_EXPORT("mount") int32_t reader_mount() {
    picture.reset();
    catalog.reset();
    image.reset();
    painter.forget();
    menu_lines.clear();
    menu_pixels.clear();
    sheets.forget();
    field_key.clear();
    field_head.clear();
    field_bytes.clear();
    mounts = Mounts::open(std::exchange(offered, {}));
    return static_cast<int32_t>(mounts->names().size());
}

/// @return the outcome of the offer's `index`-th file as an
///         oa::coop::web::Outcome, or -1
OA_WEB_EXPORT("outcome") int32_t reader_outcome(uint32_t index) {
    if (!mounts || index >= mounts->outcomes().size())
        return -1;
    return static_cast<int32_t>(mounts->outcomes()[index]);
}

/// @return the `index`-th mount's name length, or -1
OA_WEB_EXPORT("mounted_name") int32_t reader_mounted_name(uint32_t index, char* dest, uint32_t room) {
    if (!mounts || index >= mounts->names().size())
        return -1;
    return give(mounts->names()[index], dest, room);
}

OA_WEB_EXPORT("file_records") uint32_t reader_file_records() {
    return mounts ? mounts->file_records() : 0;
}

/// @return the decoded size of the file at a path, or -1 when no mount
///         holds one
OA_WEB_EXPORT("find") int32_t reader_find(const char* path, uint32_t path_length) {
    const auto named = text(path, path_length);
    if (!mounts || !named)
        return -1;
    const auto found = mounts->find(*named);
    return found ? static_cast<int32_t>(found->size) : -1;
}

/// Copies part of the file at a path.
///
/// @return bytes copied, at most read_call_limit, or -1
OA_WEB_EXPORT("read")

int32_t reader_read(
    const char* path, uint32_t path_length, uint32_t position, uint8_t* dest, uint32_t count
) {
    const auto named = text(path, path_length);
    if (!mounts || !named || dest == nullptr)
        return -1;
    const auto found = mounts->find(*named);
    if (!found)
        return -1;
    const auto read = mounts->read(*found, position, {dest, std::min(count, read_call_limit)});
    if (!read.ok()) {
        last_error = read.error.message;
        return -1;
    }
    return static_cast<int32_t>(*read.value);
}

/// Lists a folder's files matching a pattern, one name a line.
///
/// @return the listing's length, whether or not it fitted, or -1
OA_WEB_EXPORT("list")

int32_t reader_list(
    const char* folder,
    uint32_t folder_length,
    const char* pattern,
    uint32_t pattern_length,
    char* dest,
    uint32_t room
) {
    const auto in = text(folder, folder_length);
    const auto matching = text(pattern, pattern_length);
    if (!mounts || !in || !matching)
        return -1;
    std::string lines;
    for (const auto& name : mounts->list(*in, *matching)) {
        lines += name;
        lines += '\n';
    }
    return give(lines, dest, room);
}

/// Loads a map's picture, replacing the last one.
///
/// @return 0, or the oa::base::bytes::DecodeCode of what was wrong
OA_WEB_EXPORT("picture") int32_t reader_picture(const char* map, uint32_t map_length) {
    picture.reset();
    const auto named = text(map, map_length);
    if (!mounts || !named)
        return static_cast<int32_t>(oa::base::bytes::DecodeCode::not_found);
    auto loaded = oa::coop::web::load_map_picture(*mounts, *named);
    if (!loaded.ok()) {
        last_error = loaded.error.message;
        return static_cast<int32_t>(loaded.error.code);
    }
    picture = std::move(*loaded.value);
    return 0;
}

OA_WEB_EXPORT("picture_width") uint32_t reader_picture_width() {
    return picture ? picture->width : 0;
}

OA_WEB_EXPORT("picture_height") uint32_t reader_picture_height() {
    return picture ? picture->height : 0;
}

OA_WEB_EXPORT("picture_squares_wide") int32_t reader_picture_squares_wide() {
    return picture ? picture->squares_wide : 0;
}

OA_WEB_EXPORT("picture_squares_high") int32_t reader_picture_squares_high() {
    return picture ? picture->squares_high : 0;
}

/// @return width x height x 4 bytes, valid until the next picture or mount
OA_WEB_EXPORT("picture_rgba") const uint8_t* reader_picture_rgba() {
    return picture ? picture->rgba.data() : nullptr;
}

/// @return width x height palette indices, valid until the next picture or mount
OA_WEB_EXPORT("picture_indices") const uint8_t* reader_picture_indices() {
    return picture ? picture->indices.data() : nullptr;
}

/// Gives the picture's mission name, planet and size text, one a line.
///
/// @return the text's length, whether or not it fitted, or -1
OA_WEB_EXPORT("picture_text") int32_t reader_picture_text(char* dest, uint32_t room) {
    if (!picture)
        return -1;
    return give(
        picture->mission_name + '\n' + picture->planet + '\n' + picture->map_size, dest, room
    );
}

/// Gives the mounted units' catalog, oa::coop::web::unit_catalog's JSON,
/// made on the first call after a mount.
///
/// @return the text's length, whether or not it fitted, or -1
OA_WEB_EXPORT("unit_catalog") int32_t reader_unit_catalog(char* dest, uint32_t room) {
    if (!mounts)
        return -1;
    if (!catalog)
        catalog = oa::coop::web::unit_catalog(*mounts);
    return give(*catalog, dest, room);
}

namespace {

/// Keeps a decoded image for the image_ calls.
///
/// @return 0, or the oa::base::bytes::DecodeCode of what was wrong
int32_t keep_image(oa::base::bytes::Decoded<oa::coop::web::Rgba> decoded) {
    image.reset();
    if (!decoded.ok()) {
        last_error = decoded.error.message;
        return static_cast<int32_t>(decoded.error.code);
    }
    image = std::move(*decoded.value);
    return 0;
}

} // namespace

/// Loads a unit's build picture as the image.
///
/// @return 0, or the oa::base::bytes::DecodeCode of what was wrong
OA_WEB_EXPORT("unit_picture") int32_t reader_unit_picture(const char* unit, uint32_t unit_length) {
    const auto named = text(unit, unit_length);
    if (!mounts || !named)
        return static_cast<int32_t>(oa::base::bytes::DecodeCode::not_found);
    return keep_image(oa::coop::web::unit_picture(*mounts, *named));
}

/// Draws a model in its headings as the image.
///
/// @return 0, or the oa::base::bytes::DecodeCode of what was wrong
OA_WEB_EXPORT("unit_model")

int32_t reader_unit_model(
    const char* object, uint32_t object_length, uint32_t team, uint32_t headings, uint32_t samples
) {
    const auto named = text(object, object_length);
    if (!mounts || !named || team > 9)
        return static_cast<int32_t>(oa::base::bytes::DecodeCode::not_found);
    return keep_image(
        painter.paint(*mounts, *named, static_cast<uint8_t>(team), headings, samples)
    );
}

/// Draws a model in one pose as the image (ModelPainter::paint_posed).
///
/// @param pieces piece_count records of oa::coop::web::pose_piece_words words
/// @return 0, or the oa::base::bytes::DecodeCode of what was wrong
OA_WEB_EXPORT("unit_pose")

int32_t reader_unit_pose(
    const char* object,
    uint32_t object_length,
    uint32_t team,
    uint32_t samples,
    int32_t bank,
    int32_t heading,
    int32_t pitch,
    const int32_t* pieces,
    uint32_t piece_count
) {
    const auto named = text(object, object_length);
    if (!mounts || !named || team > 9 || piece_count > oa::coop::web::pose_piece_limit ||
        (pieces == nullptr && piece_count != 0))
        return static_cast<int32_t>(oa::base::bytes::DecodeCode::not_found);
    return keep_image(painter.paint_posed(
        *mounts,
        *named,
        static_cast<uint8_t>(team),
        samples,
        {static_cast<int16_t>(bank), static_cast<int16_t>(heading), static_cast<int16_t>(pitch)},
        std::span<const int32_t>(pieces, piece_count * oa::coop::web::pose_piece_words)
    ));
}

/// Draws one of the game's pointers as the image.
///
/// @return 0, or the oa::base::bytes::DecodeCode of what was wrong
OA_WEB_EXPORT("pointer") int32_t reader_pointer(const char* name, uint32_t name_length) {
    const auto named = text(name, name_length);
    if (!mounts || !named)
        return static_cast<int32_t>(oa::base::bytes::DecodeCode::not_found);
    return keep_image(oa::coop::web::cursor_picture(*mounts, *named));
}

OA_WEB_EXPORT("image_width") uint32_t reader_image_width() {
    return image ? image->width : 0;
}

OA_WEB_EXPORT("image_height") uint32_t reader_image_height() {
    return image ? image->height : 0;
}

OA_WEB_EXPORT("image_origin_x") int32_t reader_image_origin_x() {
    return image ? image->origin_x : 0;
}

OA_WEB_EXPORT("image_origin_y") int32_t reader_image_origin_y() {
    return image ? image->origin_y : 0;
}

/// @return width x height x 4 bytes, valid until the next image or mount
OA_WEB_EXPORT("image_rgba") const uint8_t* reader_image_rgba() {
    return image ? image->rgba.data() : nullptr;
}

/// Reads the main menu's art, replacing the last.
///
/// @return 0, or -1 before a mount
OA_WEB_EXPORT("menu_art") int32_t reader_menu_art() {
    menu_pixels.clear();
    menu_lines.clear();
    if (!mounts)
        return -1;
    menu_lines =
        oa::coop::web::describe_menu_art(oa::coop::web::load_menu_art(*mounts), menu_pixels);
    return 0;
}

/// Gives the menu art's lines (see oa::coop::web::describe_menu_art).
///
/// @return the text's length, whether or not it fitted
OA_WEB_EXPORT("menu_art_text") int32_t reader_menu_art_text(char* dest, uint32_t room) {
    return give(menu_lines, dest, room);
}

/// @return the menu art's pixels, valid until the next menu art or mount
OA_WEB_EXPORT("menu_art_pixels") const uint8_t* reader_menu_art_pixels() {
    return menu_pixels.data();
}

OA_WEB_EXPORT("menu_art_pixel_bytes") uint32_t reader_menu_art_pixel_bytes() {
    return static_cast<uint32_t>(menu_pixels.size());
}

/// Gives a battlefield text: kind 0 is the map's features and metal
/// (oa::coop::web::battlefield_map), kind 1 the effects catalog
/// (oa::coop::web::effects_catalog, name ignored). The last one asked is
/// kept, so the length and the copy are made once.
///
/// @return the text's length, whether or not it fitted, or -1
OA_WEB_EXPORT("field_text")

int32_t reader_field_text(
    uint32_t kind, const char* name, uint32_t name_length, char* dest, uint32_t room
) {
    const auto named = text(name, name_length);
    if (!mounts || !named || kind > 1)
        return -1;
    const std::string key = std::to_string(kind) + ":" + std::string(*named);
    if (key != field_key) {
        field_text = kind == 0 ? oa::coop::web::battlefield_map(*mounts, *named)
                               : oa::coop::web::effects_catalog(*mounts);
        field_key = key;
    }
    return give(field_text, dest, room);
}

/// Loads a battlefield blob: kind 0 a GAF sequence's frames, named
/// "<archive>\n<sequence>" (oa::coop::web::SheetPainter); kind 1 a
/// sound's samples (oa::coop::web::sound). Its description is field_head's
/// JSON and its bytes field_bytes'.
///
/// @return 0, or the oa::base::bytes::DecodeCode of what was wrong
OA_WEB_EXPORT("field_blob")

int32_t reader_field_blob(uint32_t kind, const char* name, uint32_t name_length) {
    field_head.clear();
    field_bytes.clear();
    const auto named = text(name, name_length);
    if (!mounts || !named || kind > 1)
        return static_cast<int32_t>(oa::base::bytes::DecodeCode::not_found);
    if (kind == 0) {
        const auto split = named->find('\n');
        if (split == std::string_view::npos)
            return static_cast<int32_t>(oa::base::bytes::DecodeCode::not_found);
        auto sheet = sheets.paint(*mounts, named->substr(0, split), named->substr(split + 1));
        if (!sheet.ok()) {
            last_error = sheet.error.message;
            return static_cast<int32_t>(sheet.error.code);
        }
        const auto& image = sheet.value->image;
        field_head = "{\"width\":" + std::to_string(image.width) +
                     ",\"height\":" + std::to_string(image.height) +
                     ",\"originX\":" + std::to_string(image.origin_x) +
                     ",\"originY\":" + std::to_string(image.origin_y) +
                     ",\"frames\":" + std::to_string(sheet.value->frames) + ",\"duration\":[";
        for (std::size_t i = 0; i < sheet.value->duration.size(); ++i)
            field_head += (i ? "," : "") + std::to_string(sheet.value->duration[i]);
        field_head += "]}";
        field_bytes = std::move(sheet.value->image.rgba);
        return 0;
    }
    auto sound = oa::coop::web::sound(*mounts, *named);
    if (!sound.ok()) {
        last_error = sound.error.message;
        return static_cast<int32_t>(sound.error.code);
    }
    field_head = "{\"rate\":" + std::to_string(sound.value->rate) +
                 ",\"bits\":" + std::to_string(sound.value->bits) +
                 ",\"channels\":" + std::to_string(sound.value->channels) + "}";
    field_bytes = std::move(sound.value->samples);
    return 0;
}

/// @return the last blob's description's length, whether or not it fitted
OA_WEB_EXPORT("field_head") int32_t reader_field_head(char* dest, uint32_t room) {
    return give(field_head, dest, room);
}

/// @return the last blob's bytes, valid until the next blob or mount
OA_WEB_EXPORT("field_bytes") const uint8_t* reader_field_bytes() {
    return field_bytes.data();
}

OA_WEB_EXPORT("field_size") uint32_t reader_field_size() {
    return static_cast<uint32_t>(field_bytes.size());
}

/// The last side's in-game interface art (hud_art.hpp): its lines and
/// the pixels they point into, kept until the next call.
static std::string hud_lines;
static std::vector<uint8_t> hud_pixels;

/// Reads one side's in-game interface art, replacing the last.
///
/// @return 0, or -1 before a mount or for a name that is not text
OA_WEB_EXPORT("hud_art") int32_t reader_hud_art(const char* side, uint32_t side_length) {
    hud_lines.clear();
    hud_pixels.clear();
    const auto named = text(side, side_length);
    if (!mounts || !named)
        return -1;
    hud_lines =
        oa::coop::web::describe_hud_art(oa::coop::web::load_hud_art(*mounts, *named), hud_pixels);
    return 0;
}

/// Gives the HUD art's lines (see oa::coop::web::describe_hud_art).
///
/// @return the text's length, whether or not it fitted
OA_WEB_EXPORT("hud_art_text") int32_t reader_hud_art_text(char* dest, uint32_t room) {
    return give(hud_lines, dest, room);
}

/// @return the HUD art's pixels, valid until the next HUD art
OA_WEB_EXPORT("hud_art_pixels") const uint8_t* reader_hud_art_pixels() {
    return hud_pixels.data();
}

OA_WEB_EXPORT("hud_art_pixel_bytes") uint32_t reader_hud_art_pixel_bytes() {
    return static_cast<uint32_t>(hud_pixels.size());
}

/// Gives what was wrong with the last failed read or picture.
///
/// @return the text's length, whether or not it fitted
OA_WEB_EXPORT("error_text") int32_t reader_error_text(char* dest, uint32_t room) {
    return give(last_error, dest, room);
}

} // extern "C"
