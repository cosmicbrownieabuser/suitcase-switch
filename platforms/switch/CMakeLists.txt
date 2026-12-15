# platforms/switch
#
# What the Nintendo Switch (Horizon) build adds on top of Suitcase and Aurora: a
# small runtime library with the platform shims, the disc reader, and the NRO.
# Added from the root CMakeLists after the suitcase target exists.
#
# Adapted from Alek's Ultimate NX Edition of Dusklight (platforms/switch, CC0),
# without the mod loader, deko3d, networking and update pieces.

if(NOT CF_PLATFORM_SWITCH)
  return()
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake")  # FindNagaVulkan

set(_sw_src "${CMAKE_CURRENT_LIST_DIR}/source")
set(_sw_inc "${CMAKE_CURRENT_LIST_DIR}/include")

# --- Third-party fixes ----------------------------------------------------------
# Tracy arrives with Aurora and is patched here, after it has been configured and
# before anything is compiled: its client is built even with profiling off, and its
# TracySystem.cpp does not know this platform. Dawn's worker threads get an explicit
# stack. (abseil's Horizon patch ships with encounter/dawn and is applied there,
# because DAWN_PLATFORM_SWITCH is on.)
include(${PROJECT_SOURCE_DIR}/cmake/SwitchPatches.cmake)
include(FetchContent)
FetchContent_GetProperties(tracy SOURCE_DIR _tracy_dir)
if(_tracy_dir)
  dusk_switch_apply_patch("${_tracy_dir}" "${CMAKE_CURRENT_LIST_DIR}/patches/tracy-horizon.patch"
    public/common/TracySystem.cpp "__SWITCH__")
endif()
unset(_tracy_dir)
FetchContent_GetProperties(dawn SOURCE_DIR _dawn_dir)
if(_dawn_dir)
  dusk_switch_apply_patch("${_dawn_dir}" "${CMAKE_CURRENT_LIST_DIR}/patches/dawn-worker-stack.patch"
    src/dawn/platform/WorkerThread.cpp "aleks2::dawn_worker")
endif()
unset(_dawn_dir)

# SQLite maps nothing into memory here; said explicitly so that a future SQLite
# that decides otherwise stops the build instead of failing on the console.
if(TARGET sqlite3)
  target_compile_definitions(sqlite3 PRIVATE SQLITE_MAX_MMAP_SIZE=0)
endif()

# Portlibs' freetype was built with HarfBuzz, and HarfBuzz uses freetype back, so
# if anything links freetype the link has to go freetype, harfbuzz, freetype.
if(TARGET Freetype::Freetype)
  set(_portlibs_lib "$ENV{DEVKITPRO}/portlibs/switch/lib")
  if(EXISTS "${_portlibs_lib}/libharfbuzz.a" AND EXISTS "${_portlibs_lib}/libfreetype.a")
    get_target_property(_ft_deps Freetype::Freetype INTERFACE_LINK_LIBRARIES)
    if(NOT _ft_deps OR _ft_deps MATCHES "-NOTFOUND$")
      set(_ft_deps "")
    endif()
    list(APPEND _ft_deps "${_portlibs_lib}/libharfbuzz.a" "${_portlibs_lib}/libfreetype.a")
    if(EXISTS "${_portlibs_lib}/libbz2.a")
      list(APPEND _ft_deps "${_portlibs_lib}/libbz2.a")
    endif()
    set_target_properties(Freetype::Freetype PROPERTIES INTERFACE_LINK_LIBRARIES "${_ft_deps}")
    unset(_ft_deps)
  endif()
  unset(_portlibs_lib)
endif()

# --- The driver -----------------------------------------------------------------
# Mesa for Horizon (NVK), one static archive; see cmake/FindNagaVulkan.cmake.
# Configure with -DNAGA_VULKAN_ROOT=<the SDK's opt/devkitpro/portlibs/switch>.
find_package(NagaVulkan REQUIRED)
message(STATUS "suitcase: Vulkan driver = Mesa for Horizon (${NAGA_VULKAN_LIB})")

# --- Runtime library ------------------------------------------------------------
add_library(suitcase_switch_runtime STATIC
  ${_sw_src}/switch_libc.cpp
  ${_sw_src}/switch_posix_shim.cpp
  ${_sw_src}/switch_profiler.cpp
  ${_sw_src}/switch_startup.cpp
  ${_sw_src}/switch_vulkan.cpp
)
target_include_directories(suitcase_switch_runtime
  PUBLIC ${_sw_inc}
  PRIVATE "${NAGA_VULKAN_INCLUDE_DIR}")
target_compile_features(suitcase_switch_runtime PUBLIC cxx_std_20)
target_compile_options(suitcase_switch_runtime PRIVATE ${CF_SWITCH_OPT_FLAGS})

# --- The disc reader ------------------------------------------------------------
# Aurora's DVD layer wants nod underneath, which is Rust. source/iso_nod_shim.cpp
# implements nod's C entry points over a disc image instead, and Aurora's own
# dvd.cpp and fst.cpp are used as they are. Wii images are read from their game
# partition, which needs the player's own Wii common key (keys.bin) next to them
# in sdmc:/switch/suitcase. RVZ, WIA and GCZ go through source/disc_container.cpp,
# whose codecs come from devkitPro's portlibs.
if(NOT TARGET aurora_dvd)
  set(_portlibs_roots "$ENV{DEVKITPRO}/portlibs/switch" /opt/devkitpro/portlibs/switch)
  set(_codec_libs "")
  set(_codec_missing "")
  foreach(_codec IN ITEMS z zstd bz2 lzma)
    unset(_found)
    foreach(_root IN LISTS _portlibs_roots)
      if(EXISTS "${_root}/lib/lib${_codec}.a")
        set(_found "${_root}/lib/lib${_codec}.a")
        break()
      endif()
    endforeach()
    if(_found)
      list(APPEND _codec_libs "${_found}")
    else()
      list(APPEND _codec_missing ${_codec})
    endif()
  endforeach()
  if(_codec_missing)
    message(FATAL_ERROR
      "suitcase: compressed disc images need these portlibs: ${_codec_missing}. "
      "Install them with: dkp-pacman -S switch-zlib switch-zstd switch-bzip2 switch-xz")
  endif()

  set(_aurora_dir "${PROJECT_SOURCE_DIR}/extern/aurora")
  add_library(aurora_dvd STATIC
    "${_aurora_dir}/lib/dolphin/dvd/dvd.cpp"
    "${_aurora_dir}/lib/dolphin/dvd/fst.cpp"
    ${_sw_src}/iso_nod_shim.cpp
    ${_sw_src}/disc_container.cpp
    ${_sw_src}/wii_crypto.cpp
    ${_sw_src}/wii_crypto_switch.cpp
    ${_sw_src}/disc_header.cpp
    ${_sw_src}/disc_scan.cpp)
  add_library(aurora::dvd ALIAS aurora_dvd)
  target_compile_definitions(aurora_dvd PUBLIC AURORA TARGET_PC=1)
  target_include_directories(aurora_dvd
    PUBLIC
      "${_aurora_dir}/include"
      "${_aurora_dir}/include/dolphin"
      ${_sw_inc}
    PRIVATE
      "${_aurora_dir}/lib"
      "${CMAKE_CURRENT_LIST_DIR}/third_party/nod-c")
  foreach(_root IN LISTS _portlibs_roots)
    target_include_directories(aurora_dvd PRIVATE "${_root}/include")
  endforeach()
  target_link_libraries(aurora_dvd
    PUBLIC aurora::core fmt::fmt ${AURORA_SDL3_TARGET}
    PRIVATE Tracy::TracyClient ${_codec_libs})
  target_compile_features(aurora_dvd PUBLIC cxx_std_20)
  target_compile_options(aurora_dvd PRIVATE ${CF_SWITCH_OPT_FLAGS})
  unset(_aurora_dir)
  unset(_portlibs_roots)
  unset(_codec_libs)
  unset(_codec_missing)
endif()

# --- The program ----------------------------------------------------------------
# The runtime library is linked whole: libnx finds userAppInit and the
# __nx_* settings by name, and the shims have to be there for whoever needs them.
target_link_libraries(suitcase PRIVATE
  "-Wl,--whole-archive" suitcase_switch_runtime "-Wl,--no-whole-archive"
  nx
  Naga::vulkan)
target_link_options(suitcase PRIVATE "-Wl,--gc-sections")
# rename that replaces an existing file, and 1 MiB thread stacks by default (source/switch_libc.cpp)
target_link_options(suitcase PRIVATE "-Wl,--wrap=rename" "-Wl,--wrap=pthread_create")
target_compile_definitions(suitcase PRIVATE CF_PLATFORM_SWITCH=1)

# --- The NRO --------------------------------------------------------------------
# The NACP's author field is what HOME shows under the title (at most 64 bytes).
# The version line says which game version the build is for (one NRO per version), e.g. "0.1.0 RUUP01 Rev 1".
nx_generate_nacp(
  OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/suitcase.nacp"
  NAME "Suitcase"
  AUTHOR "Suitcase contributors"
  VERSION "${PROJECT_VERSION} ${CF_GAME_ID} Rev ${CF_DISC_REVISION}")
# The NRO's romfs: a list of pipelines for Aurora to prepare at the first launch, if one is put in
# romfs/initial_pipeline_cache.db (a pipeline_cache.db from a console or a PC that has played the game; see
# README.md). Copied into the build folder, so that nothing else in romfs/ goes into the NRO.
set(_sw_romfs "${CMAKE_CURRENT_BINARY_DIR}/romfs")
file(REMOVE_RECURSE "${_sw_romfs}")
file(GLOB _sw_romfs_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/romfs/*.db")
if(_sw_romfs_files)
  # configure_file: a changed list makes the build configure again and copy it anew
  foreach(_f IN LISTS _sw_romfs_files)
    get_filename_component(_name "${_f}" NAME)
    configure_file("${_f}" "${_sw_romfs}/${_name}" COPYONLY)
  endforeach()
  message(STATUS "suitcase: the NRO's romfs has ${_sw_romfs_files}")
  nx_create_nro(suitcase
    OUTPUT "${CMAKE_BINARY_DIR}/suitcase.nro"
    NACP "${CMAKE_CURRENT_BINARY_DIR}/suitcase.nacp"
    ICON "${CMAKE_CURRENT_LIST_DIR}/icon.jpg"
    ROMFS "${_sw_romfs}")
else()
  nx_create_nro(suitcase
    OUTPUT "${CMAKE_BINARY_DIR}/suitcase.nro"
    NACP "${CMAKE_CURRENT_BINARY_DIR}/suitcase.nacp"
    ICON "${CMAKE_CURRENT_LIST_DIR}/icon.jpg")
endif()

# --- Optimisation ---------------------------------------------------------------
# With frame records, so the sampling profiler (source/switch_profiler.cpp) can follow calls through
# Aurora's GX functions too.
foreach(_t IN ITEMS suitcase aurora_core aurora_dvd aurora_gd aurora_gx aurora_main aurora_mtx
                    aurora_os aurora_pad aurora_si aurora_vi aurora_wpad aurora_card)
  if(TARGET ${_t})
    target_compile_options(${_t} PRIVATE -O3 -fno-omit-frame-pointer)
  endif()
endforeach()
