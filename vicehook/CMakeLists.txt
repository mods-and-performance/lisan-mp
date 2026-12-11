cmake_minimum_required(VERSION 3.21)
project(ViceHook CXX C)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "ViceHook is x64 only")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # no VC++ redist needed

include(FetchContent)
FetchContent_Declare(minhook
  GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
  GIT_TAG v1.3.3)
FetchContent_GetProperties(minhook)
if(NOT minhook_POPULATED)
  FetchContent_Populate(minhook)  # v1.3.3 has no CMake build of its own
endif()
add_library(minhook STATIC
  ${minhook_SOURCE_DIR}/src/buffer.c ${minhook_SOURCE_DIR}/src/hook.c ${minhook_SOURCE_DIR}/src/trampoline.c
  ${minhook_SOURCE_DIR}/src/hde/hde64.c)
target_include_directories(minhook PUBLIC ${minhook_SOURCE_DIR}/include)

# The loader: ViceHook.dll (+ ViceHook.lib, the import library plugins link to)
add_library(ViceHook SHARED src/core.cpp src/overlay.cpp src/console.cpp src/trace.cpp src/input.cpp src/spawn.cpp)
target_link_libraries(ViceHook PRIVATE minhook psapi)
target_compile_options(ViceHook PRIVATE /W4 /EHa)

# The loader for a layer with no mods folder (larp): xinput1_4.dll beside the layer's program hands XInput
# on to the system's and loads ViceHook.dll from the mods folder (loader/xinput1_4.cpp)
add_library(ViceHookLoader SHARED loader/xinput1_4.cpp loader/xinput1_4.def)
set_target_properties(ViceHookLoader PROPERTIES OUTPUT_NAME xinput1_4)
target_compile_options(ViceHookLoader PRIVATE /W4)

# The bundled cheat menu: ViceMenu.asi
add_library(ViceMenu SHARED menu/menu.cpp)
target_link_libraries(ViceMenu PRIVATE ViceHook)
set_target_properties(ViceMenu PROPERTIES SUFFIX ".asi")
target_compile_options(ViceMenu PRIVATE /W4 /bigobj)

# Release zip layout: bin/ (drop-in files) and SDK/ (headers + import library)
install(TARGETS ViceHook RUNTIME DESTINATION bin ARCHIVE DESTINATION SDK/lib)
install(TARGETS ViceMenu RUNTIME DESTINATION bin)
install(TARGETS ViceHookLoader RUNTIME DESTINATION bin/larp)
install(DIRECTORY sdk/inc/ DESTINATION SDK/inc)
install(FILES README.md LICENSE NOTICE.md DESTINATION .)

# Offline check against a game dump: build/Release/selftest.exe <game_scarlett_master.exe>
# (without an argument: the console's argument parser only)
add_executable(selftest tests/selftest.cpp src/overlay.cpp src/console.cpp src/trace.cpp src/input.cpp src/spawn.cpp)
target_link_libraries(selftest PRIVATE minhook psapi)
target_compile_options(selftest PRIVATE /EHa)

# Plugin loading and hot reload with a stand-in plugin: build/Release/reloadtest.exe build/Release/testplugin.asi
add_library(testplugin SHARED tests/testplugin.cpp)
set_target_properties(testplugin PROPERTIES SUFFIX ".asi")
add_executable(reloadtest tests/reloadtest.cpp src/overlay.cpp src/console.cpp src/trace.cpp src/input.cpp src/spawn.cpp)
target_link_libraries(reloadtest PRIVATE minhook psapi)
target_compile_options(reloadtest PRIVATE /EHa)

# Spawning experiments in game (docs/SPAWNING.md): copy build/Release/SpawnLab.asi into the mods folder, then reload
add_library(SpawnLab SHARED tests/spawnlab.cpp)
target_link_libraries(SpawnLab PRIVATE ViceHook)
set_target_properties(SpawnLab PROPERTIES SUFFIX ".asi")

# Renders a sample draw list (rects, text, an image, notifications) to overlaytest.png
add_executable(overlaytest tests/overlaytest.cpp)
target_compile_options(overlaytest PRIVATE /EHa)
