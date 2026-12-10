# SPDX-License-Identifier: MIT
#
# CMake toolchain file for the unit, the TORAIZ SP-16 (SPEC 1, Format and binary): 32-bit ARMv7-A, Cortex-A9 with
# NEON, the soft-float calling convention (softfp), glibc 2.13, the C++ runtime linked in statically.
#
#   cmake -S . -B build-unit -DCMAKE_TOOLCHAIN_FILE=cmake/sp16plugins-unit.cmake
#
# It expects a GCC cross toolchain with the prefix arm-linux-gnueabi- in /opt/sp16/toolchain and a glibc 2.13
# sysroot in /opt/sp16/sysroot (toolchain/Dockerfile builds both). Other places:
#   -DSP16PLUGINS_TOOLCHAIN_DIR=<dir with bin/arm-linux-gnueabi-gcc> -DSP16PLUGINS_SYSROOT=<dir>
# or the environment variables of the same names.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

if(NOT SP16PLUGINS_TOOLCHAIN_DIR)
  if(DEFINED ENV{SP16PLUGINS_TOOLCHAIN_DIR})
    set(SP16PLUGINS_TOOLCHAIN_DIR "$ENV{SP16PLUGINS_TOOLCHAIN_DIR}")
  else()
    set(SP16PLUGINS_TOOLCHAIN_DIR /opt/sp16/toolchain)
  endif()
endif()
if(NOT SP16PLUGINS_SYSROOT)
  if(DEFINED ENV{SP16PLUGINS_SYSROOT})
    set(SP16PLUGINS_SYSROOT "$ENV{SP16PLUGINS_SYSROOT}")
  else()
    set(SP16PLUGINS_SYSROOT /opt/sp16/sysroot)
  endif()
endif()
# CMake reads this file again for its compiler checks; these two must reach them.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES SP16PLUGINS_TOOLCHAIN_DIR SP16PLUGINS_SYSROOT)

set(CMAKE_C_COMPILER "${SP16PLUGINS_TOOLCHAIN_DIR}/bin/arm-linux-gnueabi-gcc")
set(CMAKE_CXX_COMPILER "${SP16PLUGINS_TOOLCHAIN_DIR}/bin/arm-linux-gnueabi-g++")
set(CMAKE_SYSROOT "${SP16PLUGINS_SYSROOT}")

# The CPU and the float ABI. softfp passes floats in integer registers (the unit's ABI) but still uses the VFP and
# NEON units for the arithmetic; -mfloat-abi=hard would not load on the unit.
set(_cpu "-march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=softfp")
set(CMAKE_C_FLAGS_INIT "${_cpu}")
set(CMAKE_CXX_FLAGS_INIT "${_cpu}")

# The unit has no C++ runtime of the right version: link libstdc++ and libgcc into the .clap (SPEC 1), and into
# programs built with this file (a cross-built sp16plugins-check), so they start under qemu with the sysroot alone. The
# sysroot keeps its libraries in Debian's multiarch folders, which ld does not search for a library's own needs.
set(_link "-static-libstdc++ -static-libgcc -Wl,-rpath-link=${SP16PLUGINS_SYSROOT}/lib/arm-linux-gnueabi:${SP16PLUGINS_SYSROOT}/usr/lib/arm-linux-gnueabi")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_link}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_link}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_link}")

set(CMAKE_FIND_ROOT_PATH "${SP16PLUGINS_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# ctest runs ARM programs (a cross-built sp16plugins-check, tests) under user-mode qemu with the sysroot's glibc.
set(CMAKE_CROSSCOMPILING_EMULATOR qemu-arm -L "${SP16PLUGINS_SYSROOT}")

set(SP16PLUGINS_UNIT ON)
