cmake_minimum_required(VERSION 3.20)

project(AetherLuminaRHI
    VERSION 0.3.0
    DESCRIPTION "Industrial-grade C++20 rendering hardware interface with Vulkan, D3D12 and OpenGL backends"
    LANGUAGES CXX C
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(RHI_BUILD_TESTS "Build unit and GPU integration tests" ON)
option(RHI_BUILD_EXAMPLES "Build example applications" ON)
option(RHI_SHARED "Build AetherLuminaRHI as a shared library" OFF)
option(RHI_ENABLE_ASSERTIONS "Enable RHI_ASSERT checks" ON)
option(RHI_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(RHI_REQUIRE_SHADER_TOOLS "Fail configuration if glslangValidator/dxc are missing" OFF)

if(MSVC)
    add_compile_options(/W4 /permissive- /EHsc)
    if(RHI_WARNINGS_AS_ERRORS)
        add_compile_options(/WX)
    endif()
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
    if(RHI_WARNINGS_AS_ERRORS)
        add_compile_options(-Werror)
    endif()
endif()

if(RHI_ENABLE_ASSERTIONS)
    add_compile_definitions(RHI_ENABLE_ASSERTIONS)
endif()

# ---------------------------------------------------------------------------
# Dependencies
# ---------------------------------------------------------------------------
find_package(Vulkan REQUIRED)

# ---------------------------------------------------------------------------
# Library
# ---------------------------------------------------------------------------
set(RHI_PUBLIC_HEADERS
    include/aether_lumina_rhi/Core.h
    include/aether_lumina_rhi/capi.h
    include/aether_lumina_rhi/Resources.h
    include/aether_lumina_rhi/Pipeline.h
    include/aether_lumina_rhi/RayTracingPipeline.h
    include/aether_lumina_rhi/AccelerationStructure.h
    include/aether_lumina_rhi/Command.h
    include/aether_lumina_rhi/Memory.h
    include/aether_lumina_rhi/Device.h
    include/aether_lumina_rhi/HighLevel.h
    include/aether_lumina_rhi/SimpleApi.h
    include/aether_lumina_rhi/Reflection.h
    include/aether_lumina_rhi/ShaderCompiler.h
    include/aether_lumina_rhi/ALSL.h
    include/aether_lumina_rhi/alsl/ALSL.h
    include/aether_lumina_rhi/alsl/Ast.h
    include/aether_lumina_rhi/aetherluminarhi.h
)

set(RHI_SOURCES
    source/Core.cpp
    source/CApi.cpp
    source/Factory.cpp
    source/HighLevel.cpp
    source/Reflection.cpp
    source/ShaderCompiler.cpp
    # ALSL subsystem (lexer / AST parser / semantic checker / multi-target emitter)
    source/alsl/Lexer.cpp
    source/alsl/Parser.cpp
    source/alsl/Semantic.cpp
    source/alsl/Emitter.cpp
    source/alsl/ALSLTranslator.cpp
    # Memory abstraction layer (types / platform boundary / strategies)
    source/memory/MemoryTypes.cpp
    source/memory/MemoryPlatform.cpp
    source/memory/MemoryAllocator.cpp
    source/memory/MemoryStrategies.cpp
    source/vulkan/VulkanBackend.cpp
    source/vulkan/VulkanMemory.cpp
    source/vulkan/VulkanRayTracing.cpp
)
if(WIN32)
    list(APPEND RHI_SOURCES source/d3d12/D3D12Backend.cpp source/d3d12/D3D12Memory.cpp)
    if(MSVC)
        list(APPEND RHI_SOURCES source/d3d11/D3D11Backend.cpp source/d3d11/D3D11Memory.cpp)
    endif()
endif()
if(WIN32 OR UNIX)
    list(APPEND RHI_SOURCES source/opengl/OpenGLBackend.cpp source/opengl/OpenGLMemory.cpp)
    list(APPEND RHI_SOURCES source/gles/GLESBackend.cpp)
endif()

if(RHI_SHARED)
    add_library(aether_lumina_rhi SHARED ${RHI_SOURCES} ${RHI_PUBLIC_HEADERS})
    target_compile_definitions(aether_lumina_rhi PRIVATE RHI_SHARED RHI_BUILD_DLL ALR_BUILD_DLL)
    set_target_properties(aether_lumina_rhi PROPERTIES CXX_VISIBILITY_PRESET default)
else()
    add_library(aether_lumina_rhi STATIC ${RHI_SOURCES} ${RHI_PUBLIC_HEADERS})
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # Vulkan C structs are designed for aggregate initialization with designated fields.
    target_compile_options(aether_lumina_rhi PRIVATE -Wno-missing-field-initializers)
    # dxcapi.h uses MSVC __declspec(uuid) which GCC does not understand; harmless here.
    set_source_files_properties(source/Reflection.cpp PROPERTIES COMPILE_OPTIONS "-Wno-attributes;-Wno-cast-function-type")
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # GLESBackend declares the full set of runtime-loaded GLenum constants.
    set_source_files_properties(source/gles/GLESBackend.cpp PROPERTIES COMPILE_OPTIONS "-Wno-unused-const-variable")
endif()

target_include_directories(aether_lumina_rhi
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/source
        ${Vulkan_INCLUDE_DIRS}
)

if(WIN32)
    # The Windows SDK ships GL/gl.h but not GL/glext.h; vendor the Khronos
    # header so MSVC (and MinGW) can compile the OpenGL backend everywhere.
    target_include_directories(aether_lumina_rhi
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/Khronos)
endif()

if(WIN32 AND NOT MSVC)
    # MinGW cannot consume the MSVC-format import library shipped with the SDK.
    find_file(RHI_VULKAN_DLL NAMES vulkan-1.dll
        PATHS "$ENV{VULKAN_SDK}/Bin" "$ENV{WINDIR}/System32" "C:/Windows/System32"
        NO_DEFAULT_PATH)
    if(NOT RHI_VULKAN_DLL)
        find_file(RHI_VULKAN_DLL NAMES vulkan-1.dll)
    endif()
    if(RHI_VULKAN_DLL)
        target_link_libraries(aether_lumina_rhi PUBLIC ${RHI_VULKAN_DLL})
    else()
        target_link_libraries(aether_lumina_rhi PUBLIC Vulkan::Vulkan)
    endif()
else()
    target_link_libraries(aether_lumina_rhi PUBLIC Vulkan::Vulkan)
endif()

if(WIN32)
    target_link_libraries(aether_lumina_rhi PUBLIC user32 d3d11 d3dcompiler d3d12 dxgi dxguid opengl32)
elseif(UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(X11 REQUIRED)
    find_package(OpenGL REQUIRED)
    # OpenGL::GL resolves to libOpenGL on GLVND systems, but
    # glXGetProcAddressARB (used by the OpenGL backend) is exported by
    # libGL, so link that as well.
    find_library(RHI_GL_LIBRARY NAMES GL REQUIRED)
    target_link_libraries(aether_lumina_rhi PUBLIC X11::X11 OpenGL::GL ${RHI_GL_LIBRARY})
endif()
# On Android the GLES backend loads libEGL/libGLESv2 at runtime via dlopen;
# nothing link-time is needed for OpenGL ES here.

set_target_properties(aether_lumina_rhi PROPERTIES OUTPUT_NAME aether_lumina_rhi)

# ---------------------------------------------------------------------------
# Shader compilation
# ---------------------------------------------------------------------------
find_program(RHI_GLSLANG NAMES glslangValidator glslang
    HINTS "$ENV{VULKAN_SDK}/Bin" "${Vulkan_INCLUDE_DIRS}/../Bin")
find_program(RHI_DXC NAMES dxc
    HINTS "$ENV{VULKAN_SDK}/Bin" "${Vulkan_INCLUDE_DIRS}/../Bin")

if(RHI_REQUIRE_SHADER_TOOLS)
    if(NOT RHI_GLSLANG)
        message(FATAL_ERROR "RHI_REQUIRE_SHADER_TOOLS=ON: glslangValidator not found")
    endif()
    if(WIN32 AND NOT RHI_DXC)
        message(FATAL_ERROR "RHI_REQUIRE_SHADER_TOOLS=ON: dxc not found")
    endif()
endif()

set(RHI_SHADER_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${RHI_SHADER_OUTPUT_DIR}")
set(RHI_SHADER_FILES "")

if(RHI_BUILD_TESTS OR RHI_BUILD_EXAMPLES)
    foreach(shader triangle.vert triangle.frag copy.comp raygen.rgen miss.rmiss closesthit.rchit)
        set(src "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}")
        set(dst "${RHI_SHADER_OUTPUT_DIR}/${shader}.spv")
        if(shader MATCHES "rgen|rmiss|rchit")
            set(targetEnv "vulkan1.2")
        else()
            set(targetEnv "vulkan1.1")
        endif()
        if(RHI_GLSLANG)
            add_custom_command(OUTPUT "${dst}"
                COMMAND "${RHI_GLSLANG}" -V --target-env "${targetEnv}" "${src}" -o "${dst}"
                DEPENDS "${src}" COMMENT "Compiling ${shader} to SPIR-V" VERBATIM)
        else()
            add_custom_command(OUTPUT "${dst}"
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}.spv" "${dst}"
                DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}.spv"
                COMMENT "Using committed SPIR-V for ${shader}" VERBATIM)
        endif()
        list(APPEND RHI_SHADER_FILES "${dst}")
    endforeach()
    if(WIN32)
        foreach(name d3d12_triangle_vs.dxil d3d12_triangle_ps.dxil d3d12_copy_cs.dxil d3d12_raytracing.dxil)
            set(src "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${name}")
            set(dst "${RHI_SHADER_OUTPUT_DIR}/${name}")
            if(RHI_DXC)
                set(entry "")
                if(name MATCHES "triangle_vs")
                    set(profile "vs_6_1")
                    set(entry "VSMain")
                    set(hlsl "triangle")
                elseif(name MATCHES "triangle_ps")
                    set(profile "ps_6_1")
                    set(entry "PSMain")
                    set(hlsl "triangle")
                elseif(name MATCHES "raytracing")
                    set(profile "lib_6_3")
                    set(hlsl "raytracing")
                else()
                    set(profile "cs_6_1")
                    set(entry "CSMain")
                    set(hlsl "copy")
                endif()
                if(entry STREQUAL "")
                    add_custom_command(OUTPUT "${dst}"
                        COMMAND "${RHI_DXC}" -T "${profile}" -Fo "${dst}"
                                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${hlsl}.hlsl"
                        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${hlsl}.hlsl"
                        COMMENT "Compiling ${name} with dxc" VERBATIM)
                else()
                    add_custom_command(OUTPUT "${dst}"
                        COMMAND "${RHI_DXC}" -T "${profile}" -E "${entry}" -Fo "${dst}"
                                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${hlsl}.hlsl"
                        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${hlsl}.hlsl"
                        COMMENT "Compiling ${name} with dxc" VERBATIM)
                endif()
            else()
                add_custom_command(OUTPUT "${dst}"
                    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${src}" "${dst}"
                    DEPENDS "${src}" COMMENT "Using committed DXIL ${name}" VERBATIM)
            endif()
            list(APPEND RHI_SHADER_FILES "${dst}")
        endforeach()
    endif()
    add_custom_target(rhi_shaders ALL DEPENDS ${RHI_SHADER_FILES})
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(RHI_BUILD_TESTS)
    enable_testing()

    add_executable(test_core tests/test_core.cpp)
    target_link_libraries(test_core PRIVATE aether_lumina_rhi)
    target_include_directories(test_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/source)
    add_test(NAME core COMMAND test_core)

    add_executable(test_render tests/test_render.cpp tests/embedded_shaders.h tests/embedded_shaders_d3d12.h)
    target_link_libraries(test_render PRIVATE aether_lumina_rhi)
    target_include_directories(test_render PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/source)
    add_test(NAME render COMMAND test_render)

    # Manual benchmark (not part of ctest): run to compare allocator strategies.
    add_executable(bench_memory tests/bench_memory.cpp)
    target_link_libraries(bench_memory PRIVATE aether_lumina_rhi)
    target_include_directories(bench_memory PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/source)
endif()

# ---------------------------------------------------------------------------
# Examples
# ---------------------------------------------------------------------------
if(RHI_BUILD_EXAMPLES)
    add_executable(triangle_example examples/triangle.cpp)
    target_link_libraries(triangle_example PRIVATE aether_lumina_rhi)
    add_dependencies(triangle_example rhi_shaders)

    add_executable(c_api_smoke examples/c_api_smoke.c)
    target_link_libraries(c_api_smoke PRIVATE aether_lumina_rhi)
    set_target_properties(c_api_smoke PROPERTIES LINKER_LANGUAGE CXX)
endif()

# ---------------------------------------------------------------------------
# Installation
# ---------------------------------------------------------------------------
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(TARGETS aether_lumina_rhi
    EXPORT AetherLuminaRHTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/aether_lumina_rhi DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(EXPORT AetherLuminaRHTargets
    FILE AetherLuminaRHTargets.cmake
    NAMESPACE AetherLuminaRHI::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/AetherLuminaRHI)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/AetherLuminaRHIConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/AetherLuminaRHIConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/AetherLuminaRHI
)

write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/AetherLuminaRHIConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion
)

install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/AetherLuminaRHIConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/AetherLuminaRHIConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/AetherLuminaRHI)
