# SwitchOptions
#
# Build choices for the Nintendo Switch (Horizon) target. Included from the root
# CMakeLists right after project() when the toolchain file has set SWITCH, before
# Aurora and borealis are added, so their options are decided here.
#
# Adapted from Alek's Ultimate NX Edition of Dusklight (cmake/SwitchOptions.cmake,
# CC0): the mod, deko3d and networking choices are left out.

set(CF_PLATFORM_SWITCH ON CACHE BOOL "" FORCE)

# CMake's platform module for this system sets CMAKE_DL_LIBS to "dl" as a normal
# variable, and Horizon's newlib has no libdl. Dawn and Tracy link ${CMAKE_DL_LIBS}.
set(CMAKE_DL_LIBS "")

# SQLite: plain POSIX file access, no write-ahead log (it needs shared memory
# mappings), no extension loading (it needs dlopen).
add_compile_definitions(
  SQLITE_OS_UNIX=1
  SQLITE_OMIT_WAL=1
  SQLITE_OMIT_LOAD_EXTENSION=1
)

# borealis: the game uses its log, config (settings in config.json), socket and
# http. Its file layer, io, is replaced with a Horizon one (cmake/SwitchBorealis.cmake
# under platforms/switch, added between Aurora and borealis), so borealis' own stays
# off. Its socket code reports sockets as unavailable on Switch, and http has no
# backend here, so the online features stay off for now. The rest is not needed on
# the console.
foreach(_feature IN ITEMS CLI WEBSOCKET NET UPDATE CRASH DATA IO FILE_SELECT DISC UI
                          SENTRY DISCORD)
  set(BOREALIS_ENABLE_${_feature} OFF CACHE BOOL "" FORCE)
endforeach()
unset(_feature)
foreach(_feature IN ITEMS CONFIG SOCKET HTTP)
  set(BOREALIS_ENABLE_${_feature} ON CACHE BOOL "" FORCE)
endforeach()
unset(_feature)
set(BOREALIS_HTTP_BACKEND "none" CACHE STRING "No HTTP backend on Switch yet" FORCE)

# Aurora: nod (Rust) has no Switch build, so disc access goes through
# platforms/switch/source/iso_nod_shim.cpp, which platforms/switch/CMakeLists.txt
# builds into an aurora_dvd of its own. This keeps Aurora from building its
# nod-backed one.
set(AURORA_ENABLE_DVD OFF CACHE BOOL "No nod (Rust) here; see platforms/switch" FORCE)

# Dawn and SDL3, patched and pinned for Horizon.
include(${CMAKE_CURRENT_LIST_DIR}/SwitchDeps.cmake)

add_compile_definitions(VK_USE_PLATFORM_VI_NN)

# Optimisation flags the Switch targets add to what the build type gives them. Frame records stay, so the
# sampling profiler (platforms/switch/source/switch_profiler.cpp) can follow the calls.
set(CF_SWITCH_OPT_FLAGS
  -O3
  -ffunction-sections
  -fdata-sections
  -fno-omit-frame-pointer
  -fno-math-errno
  -fno-trapping-math
)
