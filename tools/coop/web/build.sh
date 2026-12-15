#!/usr/bin/env bash
# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
set -eu
cd "$(dirname "$0")/../../.."
web=tools/coop/web
mkdir -p build-web
python -c 'import sys; sys.path.insert(0,"tools"); import bootstrap_windows_deps as d; d.zlib_source(d.ROOT / "local/deps")'
grep -q 'HpiArchive::read_node(uint32_t index) const {' src/formats/hpi/archive.cpp
cp local/deps/zlib-1.3.1/zconf.h.in build-web/zconf.h
# Only the directory reader is needed. The later full-file reader requires C++ exceptions.
sed '/HpiArchive::read_node(uint32_t index) const {/,$d' src/formats/hpi/archive.cpp > build-web/catalog.cpp
echo "} // namespace oa" >> build-web/catalog.cpp
python -m ziglang c++ -target wasm32-wasi -mexec-model=reactor -std=c++20 -fno-exceptions -Oz -Wl,--strip-all \
  -I"$web/single" -Isrc/base/bytes/include -Isrc/formats/hpi/include -Isrc/formats/sqsh/include -Ibuild-web -Ilocal/deps/zlib-1.3.1 \
  "$web/reader.cpp" build-web/catalog.cpp -o build-web/reader.wasm
