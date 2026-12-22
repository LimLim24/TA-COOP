#!/usr/bin/env bash
# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
#
# Builds the game itself, the oa-game target with its own renderer, screens,
# menus and input, for WebAssembly, and puts it beside the page that starts
# it in build-web/engine-app/site: index.html, app.js, open-annihilation.js,
# open-annihilation.wasm and open-annihilation.data, the files that travel
# with the game (its fonts, registries and licences). The player's archives
# are not part of the build: the page reads them from the player's own
# folder. tools/coop/web/engine-app/serve.py serves the folder with the
# headers the game's threads need, and check.py plays it in headless Chrome.
#
# What the build takes, each pinned and fetched from GitHub or PyPI alone:
# - Emscripten 4.0.0 over the distribution's LLVM 20, with Binaryen 121; an
#   emcc 4.0.0 on PATH, or named by EMCC, is used instead.
# - SDL 3.4.16 with the engine's patches (tools/sdl-patches), its release
#   archive from GitHub, checked against the pin in tools/bootstrap_sdl.py.
# - zlib 1.3.1, the engine's pinned source.
# - The text fonts tools/bootstrap_text_fonts.py makes, each download
#   checked against its pin, and FreeType 2.13.2 from Ubuntu's source
#   archive, pinned here by its SHA-256, since FreeType's own release host
#   is not on GitHub. HarfBuzz is left out.
#
#   bash tools/coop/web/engine-app/build.sh
#
# JOBS sets the compile jobs (default: the processors). The first build of
# the whole game takes about two hours on two cores.
set -eu
cd "$(dirname "$0")/../../../.."
root=$(pwd)
page_dir=tools/coop/web/engine-app
deps=$root/local/deps
python=${PYTHON:-python3}
jobs=${JOBS:-$(nproc 2>/dev/null || echo 2)}
emscripten_version=4.0.0
binaryen_version=121
sdl_version=3.4.16
llvm_root=${LLVM_ROOT:-/usr/lib/llvm-20/bin}
build=$root/build-web/engine-app
site=$build/site
# The WebAssembly builds of SDL, zlib and FreeType are kept apart from the
# host's: the engine's configuration looks for FreeType in
# local/deps/freetype-install-*.
wasm_deps=$deps/wasm
mkdir -p "$deps" "$wasm_deps" "$build"

# Emscripten.
emcc=${EMCC:-$(command -v emcc || true)}
if [ -n "$emcc" ] && "$emcc" --version 2>/dev/null | head -1 | grep -Fq -e " $emscripten_version " -e " $emscripten_version-git "; then
  emscripten=$(dirname "$(readlink -f "$emcc")")
else
  emscripten=$deps/emscripten-$emscripten_version
  binaryen=$deps/binaryen-version_$binaryen_version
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
  export EM_CONFIG=$deps/emscripten-$emscripten_version.config
  cat >"$EM_CONFIG" <<EOF
LLVM_ROOT = '$llvm_root'
BINARYEN_ROOT = '$binaryen'
NODE_JS = '$(command -v node)'
CACHE = '$deps/emscripten-cache'
EOF
  if [ ! -d "$emscripten/node_modules" ]; then
    (cd "$emscripten" && ./bootstrap >/dev/null)
  fi
fi

# The game's threads share the program's memory, so every object is built
# for threads; C++ exceptions are WebAssembly's own, which the turn's wait
# (JavaScript promise integration) can suspend through. WebAssembly's vector
# instructions let the compiler draw and blend several pixels at once; every
# browser with JSPI has them, and they round as the plain ones do.
web_flags="-pthread -fwasm-exceptions -msimd128"

# SDL from its GitHub release, checked against the pin and patched as
# tools/bootstrap_sdl.py does for every other build.
sdl_archive=$deps/SDL3-$sdl_version.tar.gz
if [ ! -f "$sdl_archive" ]; then
  curl -sSfL -o "$sdl_archive.part" \
    "https://github.com/libsdl-org/SDL/releases/download/release-$sdl_version/SDL3-$sdl_version.tar.gz"
  mv "$sdl_archive.part" "$sdl_archive"
fi
"$python" - "$deps" <<'EOF'
import pathlib, sys
sys.path.insert(0, "tools")
import bootstrap_sdl
bootstrap_sdl.sdl_source(pathlib.Path(sys.argv[1]))
EOF
sdl_install=$wasm_deps/sdl-install
if [ ! -f "$sdl_install/lib/cmake/SDL3/SDL3Config.cmake" ]; then
  "$emscripten/emcmake" cmake -S "$deps/SDL3-$sdl_version" -B "$wasm_deps/sdl-build" \
    -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF \
    -DSDL_TESTS=OFF -DSDL_PTHREADS=ON \
    "-DCMAKE_PROJECT_INCLUDE=$root/tools/sdl_build_options.cmake" \
    "-DCMAKE_INSTALL_PREFIX=$sdl_install" >/dev/null
  cmake --build "$wasm_deps/sdl-build" --parallel "$jobs"
  cmake --install "$wasm_deps/sdl-build" >/dev/null
fi

# The text fonts. Their FreeType and HarfBuzz are Emscripten's, below, so
# only the fonts are made here, each download checked against its pin.
"$python" - "$deps" <<'EOF'
import pathlib, sys
sys.path.insert(0, "tools")
import bootstrap_text_fonts as fonts
deps = pathlib.Path(sys.argv[1])
# github.com/<repo>/raw/<tag>/<file> answers from raw.githubusercontent.com,
# which some networks reach when they do not reach github.com's own paths.
for key, (name, url, sha256) in fonts.DOWNLOADS.items():
    prefix = "https://github.com/"
    if url.startswith(prefix) and "/raw/" in url and not (deps / name).exists():
        owner_repo, rest = url[len(prefix):].split("/raw/", 1)
        try:
            fonts.bootstrap_sdl.fetch_archive(deps / name, url, sha256)
        except Exception:
            fonts.bootstrap_sdl.fetch_archive(
                deps / name, f"https://raw.githubusercontent.com/{owner_repo}/{rest}", sha256
            )
fonts.make_fonts(deps)
EOF

# zlib from the engine's pinned source (tools/bootstrap_windows_deps.py,
# from GitHub), compiled whole for threads.
"$python" -c 'import sys; sys.path.insert(0,"tools"); import bootstrap_windows_deps as d; d.zlib_source(d.ROOT / "local/deps")'
zlib_source=$deps/zlib-1.3.1
zlib_install=$wasm_deps/zlib-install
if [ ! -f "$zlib_install/lib/libz.a" ]; then
  objects=$build/zlib-objects
  mkdir -p "$objects" "$zlib_install/lib" "$zlib_install/include"
  for name in adler32 compress crc32 deflate gzclose gzlib gzread gzwrite infback inffast \
    inflate inftrees trees uncompr zutil; do
    "$emscripten/emcc" -O2 -pthread -DHAVE_UNISTD_H -DHAVE_STDARG_H \
      -c "$zlib_source/$name.c" -o "$objects/$name.o"
  done
  "$emscripten/emar" rcs "$zlib_install/lib/libz.a" "$objects"/*.o
  cp "$zlib_source/zlib.h" "$zlib_source/zconf.h" "$zlib_install/include/"
fi

# FreeType: FreeType's own release host is not on GitHub, so the source is
# Ubuntu 24.04's copy of release 2.13.2, pinned by its SHA-256, built with
# the options tools/bootstrap_text_fonts.py gives FreeType. Its longjmp is
# made with WebAssembly's exceptions, as the game's own are. HarfBuzz is
# left out: the configuration then turns complex text shaping off.
freetype_archive=$deps/freetype_2.13.2+dfsg.orig.tar.xz
freetype_sha256=48c78a4194adfcd15a4d089f3206dab8454c311f5577f3ef7eaef95f777f86e6
freetype_install=$wasm_deps/freetype-install
if [ ! -f "$freetype_install/lib/libfreetype.a" ]; then
  if [ ! -f "$freetype_archive" ]; then
    curl -sSfL -o "$freetype_archive.part" \
      "http://archive.ubuntu.com/ubuntu/pool/main/f/freetype/freetype_2.13.2+dfsg.orig.tar.xz"
    mv "$freetype_archive.part" "$freetype_archive"
  fi
  echo "$freetype_sha256  $freetype_archive" | sha256sum -c --quiet -
  tar -xf "$freetype_archive" -C "$wasm_deps"
  "$emscripten/emcmake" cmake -S "$wasm_deps/freetype-2.13.2" -B "$wasm_deps/freetype-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release "-DCMAKE_C_FLAGS=$web_flags -sSUPPORT_LONGJMP=wasm" \
    "-DCMAKE_INSTALL_PREFIX=$freetype_install" -DBUILD_SHARED_LIBS=OFF -DFT_DISABLE_ZLIB=ON \
    -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON \
    "-DCMAKE_PROJECT_INCLUDE=$root/tools/text-fonts/freetype_build_options.cmake" >/dev/null
  cmake --build "$wasm_deps/freetype-build" --target install >/dev/null
fi

# The program: one page, its threads from a pool started with it, its
# memory growing to the 4 GiB WebAssembly allows, and the files that
# travel with the game packed at the root of its file system, where
# SDL_GetBasePath() names them. app.js starts it once the player's
# archives are in place.
link_flags="-pthread -fwasm-exceptions -sJSPI -sPTHREAD_POOL_SIZE=16 -sALLOW_MEMORY_GROWTH=1"
link_flags="$link_flags -sINITIAL_MEMORY=512MB -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=8MB"
link_flags="$link_flags -sDEFAULT_PTHREAD_STACK_SIZE=2MB -sENVIRONMENT=web,worker -sMAX_WEBGL_VERSION=2"
link_flags="$link_flags -sINVOKE_RUN=0 -sEXIT_RUNTIME=1 -sFORCE_FILESYSTEM=1"
link_flags="$link_flags -sEXPORTED_RUNTIME_METHODS=FS,callMain,ENV"
link_flags="$link_flags --preload-file $build/game-files@/"
mkdir -p "$build/game-files"
# The first link comes before the game's own files are staged, and some
# Emscripten releases refuse to pack an empty folder.
: >"$build/game-files/placeholder"

# Emscripten's C library has the threads (-pthread, above). CMake's own
# test for them fails under some CMake releases, so it is told.
"$emscripten/emcmake" cmake -S . -B "$build/cmake" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DOA_SELF_CHECKS=OFF -DOA_SCREEN_READER=OFF \
  -DOA_BONEYARDS=OFF -DOA_PROCESS_SPAWNING=OFF -DOA_NATIVE_FOLDER_DIALOG=OFF -DOA_SELF_UPDATE=OFF \
  "-DOA_PACKAGER_NAME=a web browser" \
  -DCMAKE_HAVE_LIBC_PTHREAD=1 \
  "-DCMAKE_C_FLAGS=$web_flags" "-DCMAKE_CXX_FLAGS=$web_flags" \
  "-DCMAKE_EXE_LINKER_FLAGS=$link_flags" \
  "-DCMAKE_PREFIX_PATH=$sdl_install;$freetype_install" \
  "-DCMAKE_FIND_ROOT_PATH=$sdl_install;$freetype_install;$zlib_install" \
  "-DZLIB_INCLUDE_DIR=$zlib_install/include" "-DZLIB_LIBRARY=$zlib_install/lib/libz.a" \
  "-DOA_TEXT_FONTS_DIR=$deps/text-fonts" >"$build/configure.log" ||
  { tail -40 "$build/configure.log" >&2; exit 1; }

# The files that travel with the game, staged beside it by its own build
# steps, are packed into open-annihilation.data at the next link.
cmake --build "$build/cmake" --target oa-game --parallel "$jobs"
game_dir=$build/cmake
rm -rf "$build/game-files"
mkdir -p "$build/game-files"
for entry in fonts registries brains licenses LICENSE ATTRIBUTIONS.md; do
  if [ -e "$game_dir/$entry" ]; then cp -a "$game_dir/$entry" "$build/game-files/"; fi
done
# Relink with the staged files packed.
rm -f "$game_dir/open-annihilation.js"
cmake --build "$build/cmake" --target oa-game --parallel "$jobs"

rm -rf "$site"
mkdir -p "$site"
cp "$game_dir/open-annihilation.js" "$game_dir/open-annihilation.wasm" \
  "$game_dir/open-annihilation.data" "$site/"
cp "$page_dir/index.html" "$page_dir/app.js" "$site/"
echo "The game is in $site; serve it with python3 $page_dir/serve.py"
