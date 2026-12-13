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

# borealis: only its log is used for now. Its other parts either have Switch
# replacements in Alek's fork that have not been brought over yet, or are not
# needed on the console.
foreach(_feature IN ITEMS CLI HTTP WEBSOCKET NET SOCKET UPDATE CRASH DATA IO CONFIG
                          FILE_SELECT DISC UI SENTRY DISCORD)
  set(BOREALIS_ENABLE_${_feature} OFF CACHE BOOL "" FORCE)
endforeach()
unset(_feature)

# Aurora: nod (Rust) has no Switch build, so disc access goes through
# platforms/switch/source/iso_nod_shim.cpp, which platforms/switch/CMakeLists.txt
# builds into an aurora_dvd of its own. This keeps Aurora from building its
# nod-backed one.
set(AURORA_ENABLE_DVD OFF CACHE BOOL "No nod (Rust) here; see platforms/switch" FORCE)

# Dawn and SDL3, patched and pinned for Horizon.
include(${CMAKE_CURRENT_LIST_DIR}/SwitchDeps.cmake)

add_compile_definitions(VK_USE_PLATFORM_VI_NN)

# Optimisation flags the Switch targets add to what the build type gives them.
set(CF_SWITCH_OPT_FLAGS
  -O3
  -ffunction-sections
  -fdata-sections
  -fomit-frame-pointer
  -fno-math-errno
  -fno-trapping-math
)
