# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only

# The engine's simulation, built on its own for the browser and for this
# machine from the engine's unchanged sources and module build files. Only
# the modules a match's tick and its state digest need are added: no SDL, no
# window, no sound, no fonts and no game data. tools/coop/web/engine/build.sh
# configures it twice, once with Emscripten and once with the host compiler,
# and check.py compares the two.
cmake_minimum_required(VERSION 3.24)
project(oa_web_engine LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No module adds its tests, its game-data checks or its tools here.
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OA_WEB_ENGINE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.." CACHE PATH "The engine's source tree")
get_filename_component(oa_root "${OA_WEB_ENGINE_ROOT}" ABSOLUTE)
set(OA_ZLIB_SOURCE "${oa_root}/local/deps/zlib-1.3.1" CACHE PATH "The pinned zlib source")

# The compile options every engine target takes: strict floating point
# among them, on which the simulation's results depend. Emscripten's
# toolchain names the processor x86, which those options would take for a
# 32-bit x86 build and give SSE options WebAssembly refuses; WebAssembly
# rounds each float and double operation as written already.
if(EMSCRIPTEN)
  set(CMAKE_SYSTEM_PROCESSOR wasm32)
endif()
include("${oa_root}/cmake/OaOptions.cmake")

# zlib, compiled from the pinned source, stands in for the system's.
set(oa_web_zlib_sources adler32.c compress.c crc32.c deflate.c inffast.c inflate.c inftrees.c
  trees.c uncompr.c zutil.c)
list(TRANSFORM oa_web_zlib_sources PREPEND "${OA_ZLIB_SOURCE}/")
add_library(oa-web-zlib STATIC ${oa_web_zlib_sources})
target_include_directories(oa-web-zlib PUBLIC "${OA_ZLIB_SOURCE}")
add_library(ZLIB::ZLIB ALIAS oa-web-zlib)

# The modules, each with its own build file: the formats before the data,
# whose build files add the archive readers' parts only when the archive
# format is there. Their targets are built only when a program below
# links them.
set(oa_web_modules
  base/bytes base/float-precision base/game-loop base/game-math base/geometry base/sha256
  base/text base/threads core
  formats/cob formats/gaf formats/hpi formats/oamod formats/objects3d formats/ota formats/sqsh
  formats/tdf formats/tnt formats/zip
  platform platform/steady-clock platform/win95-runtime platform/xp-runtime
  data/campaign data/content-bundles data/content-shims data/defs data/enhanced-mode
  data/languages data/limits data/map-pack data/match-rules data/mission-types data/mod-profile
  data/persist data/unit-definitions
  sim/ai sim/air sim/ballistics sim/combat-state sim/detection sim/effect-particles
  sim/feature-runtime sim/gameplay-input sim/ground-orders sim/map-runtime sim/match-runtime
  sim/mission-units sim/model-runtime sim/scenario sim/script-state sim/session sim/script-vm sim/selection
  sim/simulation-state sim/spatial-state sim/sprite-animation sim/state-hash sim/trace
  sim/unit-activation sim/unit-health sim/unit-movement sim/unit-script sim/unit-spawn
  sim/visibility-state sim/weapon-execution sim/world-environment)
foreach(module IN LISTS oa_web_modules)
  add_subdirectory("${oa_root}/src/${module}" "modules/${module}" EXCLUDE_FROM_ALL)
endforeach()

# The scripted match: a builder, a tank and a factory on a flat map, given
# move, stop and build orders on fixed ticks, digested every tick.
add_executable(oa-web-match match.cpp)
target_link_libraries(oa-web-match PRIVATE oa-sim-match-runtime oa-sim-state-hash oa-core-types
  oa-options)
if(EMSCRIPTEN)
  # One file for Node and the browser; the match needs more than the default
  # 16 MiB and C++ exceptions stay caught inside the engine's loaders.
  target_link_options(oa-web-match PRIVATE -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT=node,web
    -sEXIT_RUNTIME=1 -fexceptions)
  target_compile_options(oa-options INTERFACE -fexceptions)
endif()
target_include_directories(oa-web-match PRIVATE "${oa_root}/tests/support/include")

# A campaign mission from the player's own game folder, the same orders,
# digested every tick (mission.cpp). It reads the folder's archives as the
# game does; Node runs the browser build over the folder in place.
# The player records a mission start seats and funds, from the heads-up
# display's module, whose other parts draw.
add_library(oa-web-player-records STATIC "${oa_root}/src/ui/hud/src/player_records.cpp")
target_include_directories(oa-web-player-records PUBLIC "${oa_root}/src/ui/hud/include")
target_link_libraries(oa-web-player-records PUBLIC oa-core-types oa-data-campaign oa-data-defs
  oa-data-persist oa-options)
add_executable(oa-web-mission mission.cpp)
target_include_directories(oa-web-mission PRIVATE "${oa_root}/tests/support/include")
target_link_libraries(oa-web-mission PRIVATE oa-sim-match-runtime-mission-units oa-sim-state-hash
  oa-sim-map-runtime oa-data-defs-assets oa-data-campaign-assets oa-formats-hpi oa-formats-gaf
  oa-web-player-records oa-core-types oa-options)
if(EMSCRIPTEN)
  # The folder is read through Node's own file system, in place.
  target_link_options(oa-web-mission PRIVATE -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT=node
    -sNODERAWFS=1 -sEXIT_RUNTIME=1 -sSTACK_SIZE=4MB -fexceptions)
endif()

# The simulation behind a small C interface for the browser page
# (bridge.cpp): a skirmish or a campaign mission from the player's archives,
# or match.cpp's scene, ordered, stepped and read back each frame, with the
# built-in computer player. In the browser it runs in the page's reader
# worker, whose files the page's own read function serves (engine_host.js);
# under Node it mounts a folder in place.
# The campaign's unit restrictions and briefing text, from the campaign
# screens' module, whose other parts draw.
add_library(oa-web-campaign-ui STATIC "${oa_root}/src/ui/campaign/campaign.cpp"
  "${oa_root}/src/ui/campaign/briefing_text.cpp")
target_include_directories(oa-web-campaign-ui PUBLIC "${oa_root}/src/ui/campaign/include"
  PRIVATE "${oa_root}/src/ui/gui-layout/include")
target_link_libraries(oa-web-campaign-ui PUBLIC oa-core-types oa-data-campaign oa-base-text
  oa-options)
add_library(oa-web-bridge-objects OBJECT bridge.cpp campaign.cpp saves.cpp animation_scene.cpp)
# The animation scene's walker is the units fixture's (../reader).
target_include_directories(oa-web-bridge-objects PRIVATE "${oa_root}/tests/support/include"
  "${CMAKE_CURRENT_LIST_DIR}/../reader")
target_link_libraries(oa-web-bridge-objects PUBLIC oa-sim-match-runtime-mission-units
  oa-sim-state-hash oa-sim-map-runtime oa-sim-ai oa-data-defs-assets oa-data-campaign-assets
  oa-data-mission-types oa-formats-hpi oa-formats-gaf oa-formats-ota oa-web-player-records
  oa-web-campaign-ui oa-sim-session oa-sim-scenario oa-data-persist oa-core-types oa-options)
if(EMSCRIPTEN)
  add_executable(oa-web-bridge bridge_main.cpp)
  target_link_libraries(oa-web-bridge PRIVATE oa-web-bridge-objects)
  # One module for the page's worker and for Node. MODULARIZE gives a
  # factory, so a worker can make a new module for every match; the
  # file systems are the ones the archives reach it through. No eval, as
  # the page's content security policy allows none.
  target_link_options(oa-web-bridge PRIVATE -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT=worker,node
    -sMODULARIZE=1 -sEXPORT_NAME=OaWebEngine -sEXIT_RUNTIME=0 -sSTACK_SIZE=4MB -fexceptions
    -sDYNAMIC_EXECUTION=0 -sINVOKE_RUN=0 -lworkerfs.js -lnodefs.js
    "-sEXPORTED_RUNTIME_METHODS=['FS','WORKERFS','NODEFS','ccall','cwrap','UTF8ToString','HEAP32','HEAPU8','HEAPU32','HEAPF32']"
    -sEXPORTED_FUNCTIONS=['_main','_malloc','_free'])
else()
  # The same interface on this machine, driven by the same scripted runs
  # (bridge_main.cpp), so the Wasm build can be held to it.
  add_executable(oa-web-bridge bridge_main.cpp)
  target_link_libraries(oa-web-bridge PRIVATE oa-web-bridge-objects)
  # The animation scene's pieces each tick (animation_main.cpp), which the
  # Wasm build's must equal (check_animation.cjs).
  add_executable(oa-web-animation animation_main.cpp)
  target_link_libraries(oa-web-animation PRIVATE oa-web-bridge-objects)
endif()

# A made-up campaign of two missions that the bridge starts with no game
# data (campaign_fixture.cpp), for check_campaign.py. Built for this
# machine only.
if(NOT EMSCRIPTEN)
  add_executable(oa-web-campaign-fixture campaign_fixture.cpp)
  target_link_libraries(oa-web-campaign-fixture PRIVATE oa-formats-hpi oa-formats-gaf
    oa-sim-script-vm oa-base-bytes oa-options)
endif()
