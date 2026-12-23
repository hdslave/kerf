# SPDX-License-Identifier: MIT
#
# hdslave Kerf, a subtractive instrument for sp16plugins.
#
#   Desktop:  cmake -S . -B build && cmake --build build
#   The unit: cmake -S . -B build-unit -DCMAKE_TOOLCHAIN_FILE=cmake/sp16plugins-unit.cmake && cmake --build build-unit
#   Its ZIP:  cmake --build build-unit --target sp16-zip
cmake_minimum_required(VERSION 3.16)
project(Kerf VERSION 0.7.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(cmake/sp16plugins.cmake)

# The file name is part of what a project may store (SPEC 1). Keep Kerf.clap.
sp16plugins_add_plugin(Kerf
  src/entry.cpp
  src/plugin_base.cpp
  src/canvas.cpp
  src/engine.cpp
  src/engine_warp.cpp
  src/synth.cpp
  src/synth_features.cpp
  src/stereo.cpp
  src/synth_screen.cpp
  src/presets.cpp)

# The sample kernel must not contract multiplies into a fused add. That would move the last bit off the scalar path.
set_source_files_properties(src/engine.cpp src/engine_warp.cpp src/stereo.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(Kerf PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(SP16PLUGINS_UNIT)
  # Leave the full symbol table out of the release: clap_entry is in the dynamic one.
  target_link_options(Kerf PRIVATE "LINKER:--strip-all")
  # The release ZIP (SPEC 2.5), named after the file and this project's version.
  add_custom_target(sp16-zip
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/package.sh" --name "hdslave Kerf" "$<TARGET_FILE:Kerf>"
            "${CMAKE_CURRENT_SOURCE_DIR}/release-docs" "${CMAKE_CURRENT_BINARY_DIR}/Kerf-${PROJECT_VERSION}-SP-16.zip"
    VERBATIM)
  add_dependencies(sp16-zip Kerf)
endif()

add_executable(kerf-engine-test tests/engine_test.cpp src/engine.cpp src/engine_warp.cpp)
target_include_directories(kerf-engine-test PRIVATE src)
target_compile_features(kerf-engine-test PRIVATE cxx_std_17)
# Fixed load address so a QEMU plugin can mark the bench by the symbol's file address.
if(UNIX AND NOT APPLE)
  target_link_options(kerf-engine-test PRIVATE -no-pie)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(kerf-engine-test PRIVATE -Wall -Wextra -Wno-unused-parameter -ffp-contract=off)
endif()

set(SP16PLUGINS_CHECK "" CACHE FILEPATH "The conformance kit's sp16plugins-check, to run it with ctest")
enable_testing()
add_test(NAME engine COMMAND kerf-engine-test)
if(SP16PLUGINS_CHECK)
  if(APPLE)
    set(_clap "$<TARGET_BUNDLE_DIR:Kerf>")
  else()
    set(_clap "$<TARGET_FILE:Kerf>")
  endif()
  add_test(NAME sp16plugins-check COMMAND ${SP16PLUGINS_CHECK} -j 3 ${_clap})
endif()

if(UNIX)
  add_executable(kerf-plugin-test tests/plugin_test.cpp)
  target_include_directories(kerf-plugin-test PRIVATE src "${CLAP_INCLUDE_DIR}" "${SP16PLUGINS_INCLUDE_DIR}")
  target_link_libraries(kerf-plugin-test PRIVATE ${CMAKE_DL_LIBS})
  if(SP16PLUGINS_UNIT)
    target_compile_definitions(kerf-plugin-test PRIVATE SP16PLUGINS_UNIT=1)
  endif()
  add_dependencies(kerf-plugin-test Kerf)
  add_test(NAME plugin COMMAND kerf-plugin-test $<TARGET_FILE:Kerf>)
endif()
