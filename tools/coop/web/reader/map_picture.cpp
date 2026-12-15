// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "map_picture.hpp"

#include "oa/formats/ota.hpp"
#include "oa/formats/tnt.hpp"

#include <optional>
#include <span>
#include <utility>

namespace oa::coop::web {
namespace {

using base::bytes::Decoded;
using base::bytes::DecodeCode;
using base::bytes::DecodeError;

/// Reads the whole of a found file whose size the caller has bounded.
Decoded<std::vector<uint8_t>> read_whole(const Mounts& mounts, const Found& file) {
    std::vector<uint8_t> bytes(file.size);
    const auto read = mounts.read(file, 0, bytes);
    if (!read.ok())
        return read.error;
    if (*read.value != file.size)
        return DecodeError{DecodeCode::truncated, *read.value, "the file ends before its size"};
    return bytes;
}

/// A map file open for load_radar_picture's reads.
struct OpenMap {
    const Mounts* mounts{};
    Found file{};
    std::optional<DecodeError> failure{};
};

bool read_map(void* context, uint32_t offset, void* out, uint32_t size) {
    auto& open = *static_cast<OpenMap*>(context);
    if (offset > open.file.size || size > open.file.size - offset)
        return false;
    const auto read =
        open.mounts->read(open.file, offset, std::span(static_cast<uint8_t*>(out), size));
    if (!read.ok()) {
        open.failure = read.error;
        return false;
    }
    return *read.value == size;
}

} // namespace

Decoded<MapPicture> load_map_picture(const Mounts& mounts, std::string_view map) {
    const std::string stem = std::string(maps_folder) + "/" + std::string(map);
    const auto description = mounts.find(stem + ".ota");
    if (!description)
        return DecodeError{DecodeCode::not_found, 0, "the map has no description file"};
    if (description->size > description_byte_limit)
        return DecodeError{
            DecodeCode::limit_exceeded, description->size, "the map's description is too large"
        };
    const auto text = read_whole(mounts, *description);
    if (!text.ok())
        return text.error;
    const auto parsed = formats::ota::parse(
        std::string_view(reinterpret_cast<const char*>(text.value->data()), text.value->size())
    );
    if (!parsed.metadata)
        return DecodeError{
            DecodeCode::malformed,
            parsed.error ? parsed.error->offset : 0,
            "the map's description does not parse"
        };

    const auto terrain = mounts.find(stem + ".tnt");
    if (!terrain)
        return DecodeError{DecodeCode::not_found, 0, "the map has no map file"};
    OpenMap open{&mounts, *terrain, std::nullopt};
    formats::tnt::RadarPicture radar;
    MapPicture picture;
    if (!formats::tnt::load_radar_picture(
            {&open, read_map}, radar, &picture.squares_wide, &picture.squares_high
        )) {
        if (open.failure)
            return *open.failure;
        return DecodeError{DecodeCode::not_found, 0, "the map file stores no minimap"};
    }

    const auto palette_file = mounts.find(palette_path);
    if (!palette_file || palette_file->size < palette_bytes)
        return DecodeError{DecodeCode::not_found, 0, "the game's palette is absent or short"};
    std::vector<uint8_t> palette(palette_bytes);
    const auto palette_read = mounts.read(*palette_file, 0, palette);
    if (!palette_read.ok())
        return palette_read.error;
    if (*palette_read.value != palette_bytes)
        return DecodeError{DecodeCode::truncated, *palette_read.value, "the palette ends early"};

    picture.mission_name = parsed.metadata->mission_name;
    picture.planet = parsed.metadata->planet;
    picture.map_size = parsed.metadata->map_size;
    picture.width = static_cast<uint32_t>(radar.width);
    picture.height = static_cast<uint32_t>(radar.height);
    picture.indices = std::move(radar.pixels);
    picture.rgba.resize(picture.indices.size() * 4);
    for (std::size_t i = 0; i < picture.indices.size(); ++i) {
        const uint8_t* colour = palette.data() + std::size_t{picture.indices[i]} * 4;
        picture.rgba[i * 4 + 0] = colour[0];
        picture.rgba[i * 4 + 1] = colour[1];
        picture.rgba[i * 4 + 2] = colour[2];
        picture.rgba[i * 4 + 3] = 0xff;
    }
    return picture;
}

} // namespace oa::coop::web
