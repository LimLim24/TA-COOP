#!/usr/bin/env bash
# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds the browser's archive reader, build-web/reader.wasm, from the
# engine's own sources with Zig's C++ compiler (pip install ziglang==0.14.1).
# With --native it also builds, for this machine, build-web/reader-native
# (the same reader), build-web/reader-engine (the engine's asset store) and
# build-web/reader-fixture (a fixture writer), which
# tools/coop/web/check_reader.py compares the module against, and the
# units and battlefield readers and fixture writers their checks use.
set -eu
cd "$(dirname "$0")/../../.."
web=tools/coop/web
out=build-web
python=${PYTHON:-python}
mkdir -p "$out"
"$python" -c 'import sys; sys.path.insert(0,"tools"); import bootstrap_windows_deps as d; d.zlib_source(d.ROOT / "local/deps")'
zlib=local/deps/zlib-1.3.1
cp "$zlib/zconf.h.in" "$out/zconf.h"

includes="-I$web/reader -Isrc/base/bytes/include -Isrc/formats/hpi/include -Isrc/formats/sqsh/include
  -Isrc/formats/tnt/include -Isrc/formats/ota/include -I$out -I$zlib"
# The units reader's parsers: TDF and FBI text, 3DO models, GAF textures
# and PCX pictures.
includes="$includes -Isrc/formats/tdf/include -Isrc/formats/gaf/include -Isrc/formats/objects3d/include
  -Isrc/present/include -Isrc/core/include -Isrc/base/game-math/include -Isrc/base/text/include"
# The battlefield reader's: the engine's map preparation and wave loader.
includes="$includes -Isrc/sim/map-runtime/include -Isrc/data/unit-definitions/include
  -Isrc/sim/visibility-state/include -Isrc/audio/include -Isrc/data/defs/include
  -Isrc/data/limits/include -Isrc/data/match-rules/include"
# The posed models' transforms: the engine's model instance.
includes="$includes -Isrc/sim/model-runtime/include"
# The reader and the engine sources it is made of: the archive reader, its
# two decoders, and the map and description parsers.
reader="$web/reader/mounts.cpp $web/reader/map_picture.cpp
  src/formats/hpi/archive.cpp src/formats/sqsh/src/sqsh.cpp src/base/bytes/src/bytes.cpp
  src/formats/tnt/src/tnt.cpp src/formats/ota/src/ota.cpp
  $web/reader/units.cpp src/formats/tdf/src/tdf.cpp src/formats/tdf/src/number.cpp
  src/formats/gaf/src/gaf.cpp src/formats/objects3d/src/three_do.cpp src/present/src/pcx.cpp
  src/present/src/surface.cpp src/base/game-math/src/math.cpp src/base/game-math/src/extended.cpp
  src/sim/model-runtime/src/instance.cpp"
# The main menu's art: its layout, sprites, background and caption font,
# with the parsers the units reader already brings.
includes="$includes -Isrc/formats/fnt/include"
reader="$reader $web/reader/menu_art.cpp src/formats/fnt/src/font.cpp"
# The battlefield: features, metal, effects and sounds.
reader="$reader $web/reader/battlefield.cpp src/sim/map-runtime/src/map_runtime.cpp
  src/sim/map-runtime/src/feature_defs.cpp src/audio/src/wave_chunks.cpp"
# The in-game interface's art (reader/hud_art.cpp): the side's bars, pages,
# buttons and FNT fonts. The FNT reader is added once, whichever part of
# the reader brought it first.
hud="$web/reader/hud_art.cpp"
case "$reader" in *src/formats/fnt/src/font.cpp*) ;; *) hud="$hud src/formats/fnt/src/font.cpp" ;; esac
inflate="$zlib/adler32.c $zlib/crc32.c $zlib/inffast.c $zlib/inflate.c $zlib/inftrees.c
  $zlib/zutil.c $zlib/uncompr.c"

# zlib is C and the rest C++, so its files are compiled apart, one a call,
# and linked in.
compile_c() { # folder, compiler arguments..., then the sources after --
  folder=$1
  shift
  mkdir -p "$folder"
  flags=
  while [ "$1" != "--" ]; do
    flags="$flags $1"
    shift
  done
  shift
  for source in "$@"; do
    "$python" -m ziglang cc $flags -I"$out" -c "$source" -o "$folder/$(basename "$source" .c).o"
  done
}
compile_c "$out/zlib-wasm" -target wasm32-wasi -Oz -- $inflate
# $web/single stands in for the engine's lock, which one worker never
# contends for; it is on no native build's include path.
# No product and sum is fused, so that every build places and draws a posed
# model's points alike.
"$python" -m ziglang c++ -target wasm32-wasi -mexec-model=reactor -std=c++20 -Oz -ffp-contract=off \
  -Wl,--strip-all \
  -I"$web/single" $includes "$web/reader/wasm.cpp" $reader $hud "$out"/zlib-wasm/*.o -o "$out/reader.wasm"

if [ "${1:-}" = "--native" ]; then
  compile_c "$out/zlib-native" -O2 -- $inflate $zlib/deflate.c $zlib/trees.c $zlib/compress.c
  # The native programs take the engine's own lock. Sections no call reaches
  # are dropped, such as the font and picture loaders that need the engine's
  # whole asset store and screen.
  native="-std=c++20 -O2 -ffp-contract=off -pthread -ffunction-sections -Wl,--gc-sections -Isrc/base/threads/include -Isrc/base/float-precision/include $includes"
  threads="src/base/threads/src/threads.cpp src/base/float-precision/src/float_precision.cpp"
  "$python" -m ziglang c++ $native "$web/reader/native.cpp" $reader $threads \
    "$out"/zlib-native/*.o -o "$out/reader-native"
  "$python" -m ziglang c++ $native "$web/reader/fixture.cpp" src/formats/hpi/archive.cpp \
    src/formats/hpi/hpi_writer.cpp src/formats/sqsh/src/sqsh.cpp src/formats/sqsh/src/lz77_encoder.cpp \
    src/base/bytes/src/bytes.cpp src/present/src/pcx.cpp $threads "$out"/zlib-native/*.o \
    -o "$out/reader-fixture"
  # The HUD art for this machine, for tools/coop/web/check_hud.py. Sections
  # no call reaches are dropped: the FNT loaders that need the engine's
  # whole asset store.
  "$python" -m ziglang c++ $native -ffunction-sections -Wl,--gc-sections "$web/reader/hud_native.cpp" \
    $reader $hud $threads "$out"/zlib-native/*.o -o "$out/reader-hud"
  "$python" -m ziglang c++ $native "$web/reader/hud_fixture.cpp" src/formats/hpi/archive.cpp \
    src/formats/hpi/hpi_writer.cpp src/formats/sqsh/src/sqsh.cpp src/formats/sqsh/src/lz77_encoder.cpp \
    src/base/bytes/src/bytes.cpp $threads "$out"/zlib-native/*.o -o "$out/reader-hud-fixture"
  # The units reader for this machine, for tools/coop/web/check_units.py.
  "$python" -m ziglang c++ $native "$web/reader/units_native.cpp" $reader $threads \
    "$out"/zlib-native/*.o -o "$out/reader-units"
  # The posed models for this machine, for tools/coop/web/check_animation.py.
  "$python" -m ziglang c++ $native "$web/reader/poses_native.cpp" $reader $threads \
    "$out"/zlib-native/*.o -o "$out/reader-poses"
  "$python" -m ziglang c++ $native "$web/reader/units_fixture.cpp" src/formats/hpi/archive.cpp \
    src/formats/hpi/hpi_writer.cpp src/formats/sqsh/src/sqsh.cpp src/formats/sqsh/src/lz77_encoder.cpp \
    src/base/bytes/src/bytes.cpp src/present/src/pcx.cpp src/present/src/surface.cpp $threads \
    "$out"/zlib-native/*.o -o "$out/reader-units-fixture"
  # The battlefield reader for this machine and its made-up archive, for
  # tools/coop/web/check_battlefield.py.
  "$python" -m ziglang c++ $native "$web/reader/battlefield_native.cpp" $reader $threads \
    "$out"/zlib-native/*.o -o "$out/reader-battlefield"
  "$python" -m ziglang c++ $native "$web/reader/battlefield_fixture.cpp" src/formats/hpi/archive.cpp \
    src/formats/hpi/hpi_writer.cpp src/formats/sqsh/src/sqsh.cpp src/formats/sqsh/src/lz77_encoder.cpp \
    src/base/bytes/src/bytes.cpp $threads "$out"/zlib-native/*.o -o "$out/reader-battlefield-fixture"
  # The engine's whole asset store, for the order and the bytes it gives.
  "$python" -m ziglang c++ $native -Isrc/formats/zip/include "$web/reader/engine.cpp" \
    src/formats/hpi/archive.cpp src/formats/hpi/asset_store.cpp src/formats/hpi/assets.cpp \
    src/formats/sqsh/src/sqsh.cpp src/base/bytes/src/bytes.cpp src/formats/zip/src/common.cpp \
    src/formats/zip/src/inflater.cpp src/formats/zip/src/read.cpp src/formats/zip/src/stream.cpp \
    $threads "$out"/zlib-native/*.o -o "$out/reader-engine"
fi
