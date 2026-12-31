cmake_minimum_required(VERSION 3.20)
project(aether_lumina_rhi_android_example LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Locate the prebuilt RHI shared library (built for Android with the NDK
# toolchain). Adjust RHI_LIBRARY / RHI_INCLUDE to your actual paths.
# ---------------------------------------------------------------------------
if(NOT DEFINED RHI_PROJECT_ROOT)
    set(RHI_PROJECT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." CACHE PATH "Repo root")
endif()

if(NOT DEFINED RHI_LIBRARY)
    set(RHI_LIBRARY "${RHI_PROJECT_ROOT}/build/android/libaether_lumina_rhi.so"
        CACHE PATH "Prebuilt libaether_lumina_rhi.so for Android")
endif()
if(NOT DEFINED RHI_INCLUDE)
    set(RHI_INCLUDE "${RHI_PROJECT_ROOT}/include" CACHE PATH "RHI public headers")
endif()
if(NOT DEFINED RHI_SOURCE)
    set(RHI_SOURCE "${RHI_PROJECT_ROOT}/source" CACHE PATH "RHI source directory")
endif()

find_library(ANDROID_EGL NAMES EGL REQUIRED)
find_library(ANDROID_GLESv2 NAMES GLESv2 REQUIRED)
find_library(ANDROID_LOG log REQUIRED)
find_library(ANDROID_NATIVE_WINDOW android REQUIRED)

add_library(native-render SHARED
    native-render.cpp
)

target_include_directories(native-render PRIVATE
    ${RHI_INCLUDE}
    ${RHI_SOURCE}
)

target_link_libraries(native-render PRIVATE
    ${RHI_LIBRARY}
    ${ANDROID_EGL}
    ${ANDROID_GLESv2}
    ${ANDROID_LOG}
    ${ANDROID_NATIVE_WINDOW}
)

# On Android the GLES backend loads libEGL/libGLESv2 at runtime via dlopen,
# so we do not need to link them directly here. They are found above only to
# verify the NDK provides them.

set_target_properties(native-render PROPERTIES
    LIBRARY_OUTPUT_NAME "aether_lumina_rhi_example"
)
