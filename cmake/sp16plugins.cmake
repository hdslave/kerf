# SPDX-License-Identifier: MIT
#
# sp16plugins_add_plugin(<target> <source>...)
#
# Builds <target>.clap from the sources: a loadable module that exports only clap_entry (SPEC 1, Format and binary).
#   - Linux and the unit: one ELF file, <target>.clap, with a version script that hides every other symbol.
#   - macOS: a bundle, <target>.clap/Contents/MacOS/<target>, as desktop hosts on macOS expect.
# For the unit, configure with -DCMAKE_TOOLCHAIN_FILE=cmake/sp16plugins-unit.cmake: it adds the CPU, float ABI and static
# C++ runtime flags (SPEC 1, Format and binary).

set(SP16PLUGINS_TEMPLATE_CMAKE_DIR "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(_project_dir "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# The headers: CLAP 1.2 and the sp16plugins extensions. A copied project keeps them in external/ (getting-started.md);
# inside the sp16plugins repository the template uses the repository's own copies.
if(EXISTS "${_project_dir}/external/clap/include/clap/clap.h")
  set(_clap_default "${_project_dir}/external/clap/include")
else()
  set(_clap_default "${_project_dir}/../third_party/clap/include")
endif()
if(EXISTS "${_project_dir}/external/sp16plugins/sixteen/screen.h")
  set(_sp16plugins_default "${_project_dir}/external/sp16plugins")
else()
  set(_sp16plugins_default "${_project_dir}/../include")
endif()
set(CLAP_INCLUDE_DIR "${_clap_default}" CACHE PATH "Folder that holds clap/clap.h (CLAP 1.2)")
set(SP16PLUGINS_INCLUDE_DIR "${_sp16plugins_default}" CACHE PATH "Folder that holds sixteen/screen.h")
if(NOT EXISTS "${CLAP_INCLUDE_DIR}/clap/clap.h")
  message(FATAL_ERROR "CLAP headers not found in ${CLAP_INCLUDE_DIR}: "
                      "set -DCLAP_INCLUDE_DIR=<folder with clap/clap.h>")
endif()
if(NOT EXISTS "${SP16PLUGINS_INCLUDE_DIR}/sixteen/screen.h")
  message(FATAL_ERROR "sp16plugins headers not found in ${SP16PLUGINS_INCLUDE_DIR}: "
                      "set -DSP16PLUGINS_INCLUDE_DIR=<folder with sixteen/screen.h>")
endif()

function(sp16plugins_add_plugin target)
  add_library(${target} MODULE ${ARGN})
  target_include_directories(${target} SYSTEM PRIVATE "${CLAP_INCLUDE_DIR}")
  target_include_directories(${target} PRIVATE "${SP16PLUGINS_INCLUDE_DIR}")
  # Hidden by default: only clap_entry (marked CLAP_EXPORT in clap/entry.h) stays visible.
  set_target_properties(${target} PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden
                        VISIBILITY_INLINES_HIDDEN ON)
  if(APPLE)
    set_target_properties(${target} PROPERTIES BUNDLE TRUE BUNDLE_EXTENSION clap SUFFIX ""
                          MACOSX_BUNDLE_INFO_PLIST "${SP16PLUGINS_TEMPLATE_CMAKE_DIR}/Info.plist.in"
                          MACOSX_BUNDLE_BUNDLE_NAME ${target}
                          MACOSX_BUNDLE_GUI_IDENTIFIER "com.hdslave.${target}"
                          MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
    target_link_options(${target} PRIVATE "LINKER:-exported_symbols_list,${SP16PLUGINS_TEMPLATE_CMAKE_DIR}/exports.txt")
  else()
    set_target_properties(${target} PROPERTIES SUFFIX ".clap")
    # --exclude-libs keeps the static C++ runtime's symbols out of the export table; --no-undefined makes a symbol
    # missing from the allowed libraries a link error here instead of a load error on the unit.
    target_link_options(${target} PRIVATE "LINKER:--version-script=${SP16PLUGINS_TEMPLATE_CMAKE_DIR}/exports.map"
                        "LINKER:--exclude-libs,ALL" "LINKER:--no-undefined" "LINKER:--as-needed")
    target_link_libraries(${target} PRIVATE m)
  endif()
endfunction()
