# vimp.asi: build against a built ViceHook (larp-support branch of ACDevkit/vicehook).
#   cmake -S client -B build/client -A x64 -DVICEHOOK_DIR=C:/vicehook
#   cmake --build build/client --config Release
cmake_minimum_required(VERSION 3.21)
project(vimp C CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
# No path of this PC in what we hand out: __FILE__ (asserts, libopus) starts at the repository.
get_filename_component(VIMP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
file(TO_NATIVE_PATH "${VIMP_ROOT}/" VIMP_ROOT_NATIVE)
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/d1trimfile:${VIMP_ROOT_NATIVE}>")
# The commit this vimp.asi comes from, for its log's first lines (taken when cmake configures).
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE VIMP_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain --untracked-files=no WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE VIMP_DIRTY OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT VIMP_COMMIT)
  set(VIMP_COMMIT "unknown")
endif()
if(VIMP_DIRTY)
  set(VIMP_COMMIT "${VIMP_COMMIT}+changes")
endif()
add_compile_definitions(VIMP_COMMIT="${VIMP_COMMIT}")

set(VICEHOOK_DIR "" CACHE PATH "ViceHook source folder (with sdk/inc and build/Release/ViceHook.lib)")
if(NOT EXISTS "${VICEHOOK_DIR}/sdk/inc/main.h")
  message(FATAL_ERROR "set -DVICEHOOK_DIR to the ViceHook source folder")
endif()
find_library(VICEHOOK_LIB ViceHook PATHS "${VICEHOOK_DIR}/build/Release" "${VICEHOOK_DIR}/build" NO_DEFAULT_PATH REQUIRED)

# The resources' client scripts run on CfxLua (MIT): Lua 5.4 with FiveM's syntax and vectors, the
# `luaglm-548` branch of citizenfx/lua, built with FiveM's options (as third_party/mlua-sys/build does
# for the server). It is C++; cfxlua_c.cpp gives its API C linkage.
set(CFXLUA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/cfxlua")
add_library(lua54 STATIC "${CFXLUA_DIR}/cfxlua_c.cpp")
target_include_directories(lua54 PUBLIC "${CFXLUA_DIR}")
target_include_directories(lua54 PRIVATE "${CFXLUA_DIR}/libs/glm")
target_compile_definitions(lua54 PUBLIC LUA_USE_LONGJMP LUA_COMPAT_MATHLIB LUA_SANDBOX LUA_C99_MATHLIB
  GRIT_POWER_COMPOUND GRIT_POWER_INTABLE GRIT_POWER_TABINIT GRIT_POWER_SAFENAV GRIT_POWER_CCOMMENT GRIT_POWER_DEFER_OLD
  GRIT_POWER_JOAAT GRIT_POWER_EACH GRIT_POWER_WOW GRIT_POWER_CHRONO GRIT_COMPAT_IPAIRS GRIT_POWER_BLOB)
target_compile_definitions(lua54 PRIVATE MAKE_LIB GLM_ENABLE_EXPERIMENTAL GLM_FORCE_INLINE GLM_FORCE_Z_UP
  GLM_FORCE_DEFAULT_ALIGNED_GENTYPES GLM_FORCE_SSE2)
target_compile_options(lua54 PRIVATE /W0 /bigobj /EHsc)

# The scripts' preludes are the server's (server/src/prelude.lua, then prelude_compat.lua), each
# embedded as a string: kPreludeLua and kPreludeCompatLua.
function(embed_lua SRC NAME VAR)
  set(OUT_H "${CMAKE_CURRENT_BINARY_DIR}/gen/${NAME}.h")
  file(READ "${SRC}" TEXT)
  string(LENGTH "${TEXT}" LEN)
  set(OUT "// Generated from ${SRC} by CMake. Do not edit.
#pragma once
static const char ${VAR}[] =
")
  set(POS 0)
  while(POS LESS LEN)
    string(SUBSTRING "${TEXT}" ${POS} 8000 PIECE)
    string(APPEND OUT "R\"VIMPLUA(${PIECE})VIMPLUA\"
")
    math(EXPR POS "${POS} + 8000")
  endwhile()
  string(APPEND OUT ";
")
  file(WRITE "${OUT_H}.tmp" "${OUT}")
  configure_file("${OUT_H}.tmp" "${OUT_H}" COPYONLY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SRC}")
endfunction()
embed_lua("${CMAKE_CURRENT_SOURCE_DIR}/../server/src/vehicles.lua" vehicles_lua kVehiclesLua)
embed_lua("${CMAKE_CURRENT_SOURCE_DIR}/../server/src/prelude.lua" prelude_lua kPreludeLua)
embed_lua("${CMAKE_CURRENT_SOURCE_DIR}/../server/src/prelude_compat.lua" prelude_compat_lua kPreludeCompatLua)
embed_lua("${CMAKE_CURRENT_SOURCE_DIR}/../data/interiors.json" interiors_json kInteriorsJson)

# libopus (BSD-3-Clause) for the voice chat, built from source: tools/fetch-opus.ps1 puts it in
# third_party/opus.
set(OPUS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/opus" CACHE PATH "libopus 1.5 source folder")
if(NOT EXISTS "${OPUS_DIR}/include/opus.h")
  message(FATAL_ERROR "libopus not found in ${OPUS_DIR}: run tools/fetch-opus.ps1 (or set -DOPUS_DIR)")
endif()
set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_STATIC_RUNTIME ON CACHE BOOL "" FORCE)
add_subdirectory("${OPUS_DIR}" opus EXCLUDE_FROM_ALL)

# phone: a Bluetooth phone's sound (phone.cpp); C++20, as the Windows Runtime headers want their coroutines.
add_library(phone STATIC phone.cpp)
set_target_properties(phone PROPERTIES CXX_STANDARD 20)
target_compile_options(phone PRIVATE /W4 /EHsc /utf-8)

add_library(vimp SHARED vimp.cpp scripts.cpp scripts_target.cpp prompts_bridge.cpp nui.cpp voice.cpp ui_fonts.rc)
target_include_directories(vimp PRIVATE "${VICEHOOK_DIR}/sdk/inc" "${CMAKE_CURRENT_BINARY_DIR}/gen")
target_link_libraries(vimp PRIVATE "${VICEHOOK_LIB}" ws2_32 lua54 opus winmm phone)
target_compile_options(vimp PRIVATE /W4 /EHsc /utf-8)
set_target_properties(vimp PROPERTIES SUFFIX ".asi")

# wire_test: the C++ protocol (wire.h) against a real vimp-server, no game (see wire_test.cpp).
add_executable(wire_test wire_test.cpp)
target_link_libraries(wire_test PRIVATE ws2_32)
target_compile_options(wire_test PRIVATE /W4 /EHsc /utf-8)

# ride_test: how a car's height over the ground is learned (ride.h), no game.
add_executable(ride_test ride_test.cpp)
target_compile_options(ride_test PRIVATE /W4 /EHsc /utf-8)

# aim_order_test: when a copy is told to raise its gun (aim_order.h), no game.
add_executable(aim_order_test aim_order_test.cpp)
target_compile_options(aim_order_test PRIVATE /W4 /EHsc /utf-8)

# held_test: who gives up here when another player holds someone (held.h), no game.
add_executable(held_test held_test.cpp)
target_compile_options(held_test PRIVATE /W4 /EHsc /utf-8)

# mood_test: what the game's people do about a blow or a gun (mood.h), no game.
add_executable(mood_test mood_test.cpp)
target_compile_options(mood_test PRIVATE /W4 /EHsc /utf-8)
# pedals_test: the pedals of a car's copy (pedals.h), no game.
add_executable(pedals_test pedals_test.cpp)
target_compile_options(pedals_test PRIVATE /W4 /EHsc /utf-8)
# look_test: clothes and paint as they are sent, and the steps of dressing a copy (look.h), no game.
add_executable(look_test look_test.cpp)
target_compile_options(look_test PRIVATE /W4 /EHsc /utf-8)

add_executable(world_sync_test world_sync_test.cpp)
target_compile_options(world_sync_test PRIVATE /W4 /EHsc /utf-8)
# parking_test: when a car's copy stands still (parking.h), no game.
add_executable(parking_test parking_test.cpp)
target_compile_options(parking_test PRIVATE /W4 /EHsc /utf-8)

# combat_test: PvP hit blame, health tracking and hurt fallback (combat.h), no game.
add_executable(combat_test combat_test.cpp)
target_compile_options(combat_test PRIVATE /W4 /EHsc /utf-8)

# follow_test: replays a recording through follow.h (how a remote ped follows its poses), no game.
add_executable(follow_test follow_test.cpp)
target_compile_options(follow_test PRIVATE /W4 /EHsc /utf-8)

# ui_preview: the in-game interface (ui_kit.h) drawn on a picture, no game (see ui_preview.cpp).
add_executable(ui_preview ui_preview.cpp ui_fonts.rc)
target_compile_options(ui_preview PRIVATE /W4 /EHsc /utf-8)
# nui_test: the NUI pipe frames (as cli/src/nui/proto.rs reads them) and the focus rules.
add_executable(nui_test nui_test.cpp nui.cpp)
target_compile_definitions(nui_test PRIVATE VICEHOOK_BUILDING)
target_include_directories(nui_test PRIVATE "${VICEHOOK_DIR}/sdk/inc")
target_compile_options(nui_test PRIVATE /W4 /EHsc /utf-8)

# scripts_test: the client scripts (scripts.cpp) against a real vimp-server, natives stubbed, no game.
# scripts_test --math: the targeting maths (target.h) alone, no server.
add_executable(resmon_test resmon_test.cpp)
# Run: vimp-server --bind 127.0.0.1:<port> --cfg testdata/clientchecks/server.cfg
#      build/client/Release/scripts_test.exe 127.0.0.1:<port> [seconds] [chatCommand]
# Phase builtins: testdata/phase-test/server.cfg (longer timeout, e.g. 30s).
add_executable(scripts_test scripts_test.cpp scripts.cpp scripts_target.cpp prompts_bridge.cpp nui.cpp voice.cpp)
target_compile_definitions(scripts_test PRIVATE VICEHOOK_BUILDING)
target_include_directories(scripts_test PRIVATE "${VICEHOOK_DIR}/sdk/inc" "${CMAKE_CURRENT_BINARY_DIR}/gen")
target_link_libraries(scripts_test PRIVATE ws2_32 lua54 opus winmm)
target_link_options(scripts_test PRIVATE "LINKER:/STACK:8388608")
target_compile_options(scripts_test PRIVATE /W4 /EHsc /utf-8)

# voice_test: the voice chat (voice.cpp) through a real vimp-server, no game, no devices (see voice_test.cpp).
add_executable(voice_test voice_test.cpp voice.cpp)
target_link_libraries(voice_test PRIVATE ws2_32 opus winmm)
target_compile_options(voice_test PRIVATE /W4 /EHsc /utf-8)

# music_record: what a friend in our car hears of our music, as a WAV file (see music_record.cpp).
add_executable(music_record music_record.cpp voice.cpp)
target_link_libraries(music_record PRIVATE ws2_32 opus winmm)
target_compile_options(music_record PRIVATE /W4 /EHsc /utf-8)

# shared_stars_test: which stars are passed on to the crew (shared_stars.h), no game.
add_executable(shared_stars_test shared_stars_test.cpp)
target_compile_options(shared_stars_test PRIVATE /W4 /EHsc /utf-8)

# probes_test: developer pillar probes gating, order, stop cleanup and timeouts (probes.h), no game.
add_executable(probes_test probes_test.cpp)
target_compile_options(probes_test PRIVATE /W4 /EHsc /utf-8)

add_executable(selftest_test selftest_test.cpp)
target_compile_options(selftest_test PRIVATE /W4 /EHsc /utf-8)

add_executable(autoplace_test autoplace_test.cpp)
target_compile_options(autoplace_test PRIVATE /W4 /EHsc /utf-8)

add_executable(prompts_test prompts_test.cpp)
target_compile_options(prompts_test PRIVATE /W4 /EHsc /utf-8)
# interiors_test: interior catalogue JSON parser, enter/exit state machine, door locks, and /interior parser (interiors.h), no game.
add_executable(interiors_test interiors_test.cpp)
target_compile_options(interiors_test PRIVATE /W4 /EHsc /utf-8)
# gphone_test: the /gphone research probe for the game's own phone (gphone.h): commands, trace windows, no game.
add_executable(gphone_test gphone_test.cpp)
target_compile_options(gphone_test PRIVATE /W4 /EHsc /utf-8)

add_executable(menu_test menu_test.cpp)
target_compile_options(menu_test PRIVATE /W4 /EHsc /utf-8)

# radar_test: defensive radar visibility guard, establishing-cam gate, and /radar command parser (radar.h), no game.
add_executable(radar_test radar_test.cpp)
target_compile_options(radar_test PRIVATE /W4 /EHsc /utf-8)

# phone_rules_test: which program's sound is taken, whose mute is undone (phone_rules.h), no phone and no game.
add_executable(phone_rules_test phone_rules_test.cpp)
target_compile_options(phone_rules_test PRIVATE /W4 /EHsc /utf-8)

# phone_test: a paired phone's music (phone.cpp), no game.
add_executable(phone_test phone_test.cpp)
target_link_libraries(phone_test PRIVATE phone)
target_compile_options(phone_test PRIVATE /W4 /EHsc /utf-8)

# heistrec: a recorder for one robbery in the normal game (see heistrec.cpp). Not part of VI:MP: loaded without vimp.asi.
add_library(heistrec SHARED heistrec.cpp)
target_include_directories(heistrec PRIVATE "${VICEHOOK_DIR}/sdk/inc")
target_link_libraries(heistrec PRIVATE "${VICEHOOK_LIB}")
target_compile_options(heistrec PRIVATE /W4 /EHsc /utf-8)
set_target_properties(heistrec PROPERTIES SUFFIX ".asi")
