#!/usr/bin/env bash
# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds the engine's simulation twice from the same sources and build files
# (tools/coop/web/engine/CMakeLists.txt): for WebAssembly with Emscripten,
# into build-web/engine-wasm, and for this machine with its C++ compiler,
# into build-web/engine-native. Each build makes oa-web-match (a scripted
# match with no game data) and oa-web-mission (a campaign mission from a
# game folder). tools/coop/web/engine/check.py runs and compares them.
#
# Emscripten: an emcc already on PATH, or named by EMCC, is used when it is
# 4.0.0. Otherwise the script sets one up in local/deps from GitHub alone:
# Emscripten 4.0.0's source, Binaryen 121's release and the npm packages
# Emscripten needs, over the system's LLVM 20 (clang-20, lld-20 and llvm-20
# from the distribution). The official emsdk installs the same version
# where its download host is reachable: emsdk install 4.0.0.
#
#   bash tools/coop/web/engine/build.sh [--native-only | --wasm-only]
set -eu
cd "$(dirname "$0")/../../../.."
root=$(pwd)
source_dir=tools/coop/web/engine
deps=local/deps
python=${PYTHON:-python3}
jobs=${JOBS:-$(nproc 2>/dev/null || echo 2)}
emscripten_version=4.0.0
binaryen_version=121
llvm_root=${LLVM_ROOT:-/usr/lib/llvm-20/bin}
mode=${1:-both}

# The pinned zlib the reader's build takes, from GitHub.
"$python" -c 'import sys; sys.path.insert(0,"tools"); import bootstrap_windows_deps as d; d.zlib_source(d.ROOT / "local/deps")'

if [ "$mode" != "--wasm-only" ]; then
  cmake -S "$source_dir" -B build-web/engine-native -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build build-web/engine-native --target oa-web-match oa-web-mission oa-web-bridge \
    oa-web-campaign-fixture oa-web-animation --parallel "$jobs"
fi
[ "$mode" = "--native-only" ] && exit 0

emcc=${EMCC:-$(command -v emcc || true)}
if [ -n "$emcc" ] && "$emcc" --version 2>/dev/null | head -1 | grep -Fq -e " $emscripten_version " -e " $emscripten_version-git "; then
  emscripten=$(dirname "$(readlink -f "$emcc")")
else
  emscripten=$root/$deps/emscripten-$emscripten_version
  binaryen=$root/$deps/binaryen-version_$binaryen_version
  if [ ! -x "$llvm_root/clang" ] || [ ! -x "$llvm_root/wasm-ld" ]; then
    echo "error: Emscripten $emscripten_version needs LLVM 20 at $llvm_root" >&2
    echo "  (apt-get install clang-20 lld-20 llvm-20, or set LLVM_ROOT)" >&2
    exit 1
  fi
  if [ ! -d "$emscripten" ]; then
    git clone --quiet --depth 1 --branch "$emscripten_version" \
      https://github.com/emscripten-core/emscripten.git "$emscripten"
  fi
  if [ ! -d "$binaryen" ]; then
    archive=$deps/binaryen-version_$binaryen_version.tar.gz
    curl -sSfL -o "$archive" "https://github.com/WebAssembly/binaryen/releases/download/version_$binaryen_version/binaryen-version_$binaryen_version-x86_64-linux.tar.gz"
    tar -xzf "$archive" -C "$deps"
  fi
  export EM_CONFIG=$root/$deps/emscripten-$emscripten_version.config
  cat >"$EM_CONFIG" <<EOF
LLVM_ROOT = '$llvm_root'
BINARYEN_ROOT = '$binaryen'
NODE_JS = '$(command -v node)'
CACHE = '$root/$deps/emscripten-cache'
EOF
  (cd "$emscripten" && ./bootstrap >/dev/null)
fi

"$emscripten/emcmake" cmake -S "$source_dir" -B build-web/engine-wasm -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build build-web/engine-wasm --target oa-web-match oa-web-mission oa-web-bridge --parallel "$jobs"
