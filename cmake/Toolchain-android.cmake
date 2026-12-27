# Android NDK toolchain for CMake.
# Usage:
#   cmake -S . -B build/android \
#     -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
#     -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-21 \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/Toolchain-android.cmake
#
# If ANDROID_NDK is set, this file prefers the NDK's official android.toolchain.cmake
# and only adds RHI-specific tweaks on top. Set ANDROID_NDK to your NDK root.

if(NOT DEFINED ANDROID_NDK)
    message(FATAL_ERROR "ANDROID_NDK is not defined. Point it at your Android NDK root.")
endif()

# Use the official NDK toolchain as the base so CMake knows the compiler, sysroot,
# and ABI flags. This file only layers AetherLuminaRHI-specific settings.
set(ANDROID_TOOLCHAIN "${ANDROID_NDK}/build/cmake/android.toolchain.cmake" CACHE PATH "NDK android.toolchain.cmake")
if(EXISTS "${ANDROID_TOOLCHAIN}")
    include("${ANDROID_TOOLCHAIN}")
else()
    message(FATAL_ERROR "android.toolchain.cmake not found at ${ANDROID_TOOLCHAIN}")
endif()

# RHI does not link libEGL/libGLESv2 at build time; GLES loads them at runtime via dlopen.
# On Android the system libEGL/libGLESv2 are always present, so no extra link flags needed.
set(RHI_Android_SKIP_GL_LINK 1 CACHE INTERNAL "Do not link desktop OpenGL on Android")

# Force a minimal, portable C++ standard library; the library itself is pure C++20.
if(NOT DEFINED ANDROID_STL)
    set(ANDROID_STL c++_shared)
endif()
set(ANDROID_STL ${ANDROID_STL} CACHE STRING "Android STL" FORCE)

# Disable features unavailable/irrelevant on Android for a lean build.
set(RHI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(RHI_BUILD_TESTS OFF CACHE BOOL "" FORCE)

message(STATUS "Android toolchain: ABI=${ANDROID_ABI} platform=${ANDROID_PLATFORM} STL=${ANDROID_STL}")
