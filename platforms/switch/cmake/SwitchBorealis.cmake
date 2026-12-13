# SwitchBorealis
#
# borealis::io for Horizon. Included from the root CMakeLists after Aurora is added
# and before borealis, so that borealis' config and http, which need an io target,
# find this one: cmake/SwitchOptions.cmake turns borealis' own io off.
#
# The source is Alek's Ultimate NX Edition's (platforms/switch/source, CC0):
# borealis' io.cpp reads with pread(), which devkitA64's libc lacks, and replaces
# files with a plain rename(), which Horizon refuses when the target exists.

if(TARGET borealis_io)
  return()
endif()

add_library(borealis_io STATIC "${CMAKE_CURRENT_LIST_DIR}/../source/borealis_io_switch.cpp")
add_library(borealis::io ALIAS borealis_io)
target_include_directories(borealis_io PUBLIC "${PROJECT_SOURCE_DIR}/extern/borealis/include")
target_compile_features(borealis_io PUBLIC cxx_std_20)
# borealis_core is defined by borealis, which is added next; CMake resolves the name
# once everything is configured
target_link_libraries(borealis_io PUBLIC borealis_core PRIVATE ${AURORA_SDL3_TARGET})
target_compile_options(borealis_io PRIVATE ${CF_SWITCH_OPT_FLAGS})
