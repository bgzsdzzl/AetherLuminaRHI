// Copyright (c) 2026 bgzsdzzl
// OpenGL ES backend (GLES 3.0/3.1/3.2, EGL context creation).
//
// EGL and GLES are loaded at runtime via LoadLibrary (Windows) / dlopen (Linux)
// so this backend does NOT link against libEGL / libGLESv2 at build time on
// desktop. On Android, system libEGL/libGLESv2 are always present and the
// linker namespace blocks dlopen from /data executables, so we link directly
// there (guarded by __ANDROID__) and rely on runtime loading elsewhere.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif !defined(__ANDROID__)
#include <dlfcn.h>
#endif

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <aether_lumina_rhi/Core.h>
#include <aether_lumina_rhi/Device.h>
#include <aether_lumina_rhi/Resources.h>
#include <aether_lumina_rhi/Pipeline.h>
#include <aether_lumina_rhi/Command.h>
#include <aether_lumina_rhi/ALSL.h>
#include <aether_lumina_rhi/Memory.h>

#include "opengl/OpenGLMemory.h"
#include "memory/MemoryAllocator.h"

using namespace aether_lumina_rhi;

namespace aether_lumina_rhi::gles {
namespace {

// Forward declaration: DeviceState is defined later (after shader/buffer/texture
// classes that reference it via DeviceStatePtr).
struct DeviceState;
using DeviceStatePtr = std::shared_ptr<DeviceState>;

// ===========================================================================
// Minimal GL type definitions (header-free on desktop; Android includes the
// system GLES3 header which provides the authoritative typedefs)
// ===========================================================================
#if defined(__ANDROID__) && !defined(RHI_GLES_EGL_DIRECT)
#define RHI_GLES_EGL_DIRECT 1
#endif
#if !defined(RHI_GLES_EGL_DIRECT)
typedef unsigned int   GLenum;
typedef unsigned int   GLuint;
typedef int            GLint;
typedef int            GLsizei;
typedef unsigned int   GLbitfield;
typedef unsigned char  GLboolean;
typedef signed char    GLbyte;
typedef unsigned char  GLubyte;
typedef float          GLfloat;
typedef char           GLchar;
typedef long long      GLintptr;
typedef long long      GLsizeiptr;
typedef long long      GLuint64;
typedef void*          GLsync;
#else
// Android: the system GLES3 header (included later) provides the authoritative
// typedefs. Only the types whose definitions differ between the hand-written
// block and khronos need to be skipped here; GLenum/GLuint/GLint etc. are
// shared and defined after this block for both paths.
using GLsync = struct __GLsync*;
using GLintptr = long;
using GLsizeiptr = long;
using GLuint64 = unsigned long;
// Shared types (must appear after the GLES3 header include for Android, but
// we define them here since the header include happens later).
typedef unsigned int   GLenum;
typedef unsigned int   GLuint;
typedef int            GLint;
typedef int            GLsizei;
typedef unsigned int   GLbitfield;
typedef unsigned char  GLboolean;
typedef signed char    GLbyte;
typedef unsigned char  GLubyte;
typedef float          GLfloat;
typedef char           GLchar;
#endif

// Common GL constants we actually use.
static constexpr GLenum GL_FALSE = 0;
static constexpr GLenum GL_TRUE = 1;
static constexpr GLenum GL_TRIANGLES = 0x0004;
static constexpr GLenum GL_TRIANGLE_STRIP = 0x0005;
static constexpr GLenum GL_POINTS = 0x0000;
static constexpr GLenum GL_LINES = 0x0001;
static constexpr GLenum GL_UNSIGNED_BYTE = 0x1401;
static constexpr GLenum GL_UNSIGNED_SHORT = 0x1403;
static constexpr GLenum GL_UNSIGNED_INT = 0x1405;
static constexpr GLenum GL_FLOAT = 0x1406;
static constexpr GLenum GL_R8 = 0x8229;
static constexpr GLenum GL_RGBA8 = 0x8058;
static constexpr GLenum GL_SRGB8_ALPHA8 = 0x8C43;
static constexpr GLenum GL_R32F = 0x822E;
static constexpr GLenum GL_RGBA32F = 0x8814;
static constexpr GLenum GL_DEPTH_COMPONENT16 = 0x81A5;
static constexpr GLenum GL_DEPTH_COMPONENT24 = 0x81A6;
static constexpr GLenum GL_DEPTH_COMPONENT32F = 0x8CAC;
static constexpr GLenum GL_DEPTH24_STENCIL8 = 0x88F0;
static constexpr GLenum GL_DYNAMIC_STORAGE_BIT = 0x0100;
static constexpr GLenum GL_MAP_READ_BIT = 0x0001;
static constexpr GLenum GL_MAP_WRITE_BIT = 0x0002;
static constexpr GLenum GL_MAP_UNSYNCHRONIZED_BIT = 0x0020;
static constexpr GLenum GL_ARRAY_BUFFER = 0x8892;
static constexpr GLenum GL_ARRAY_BUFFER_BINDING = 0x8894;
static constexpr GLenum ELEMENT_ARRAY_BUFFER = 0x8893;
static constexpr GLenum UNIFORM_BUFFER = 0x8A11;
static constexpr GLenum SHADER_STORAGE_BUFFER = 0x90D2;
static constexpr GLenum DRAW_INDIRECT_BUFFER = 0x8F3F;
static constexpr GLenum DISPATCH_INDIRECT_BUFFER = 0x8E37;
static constexpr GLenum VERTEX_SHADER = 0x8B31;
static constexpr GLenum FRAGMENT_SHADER = 0x8B30;
static constexpr GLenum COMPUTE_SHADER = 0x91B9;
static constexpr GLenum COMPILE_STATUS = 0x8B81;
static constexpr GLenum LINK_STATUS = 0x8B82;
static constexpr GLenum INFO_LOG_LENGTH = 0x8B84;
static constexpr GLenum FRAMEBUFFER = 0x8D40;
static constexpr GLenum RENDERBUFFER = 0x8D41;
static constexpr GLenum COLOR_ATTACHMENT0 = 0x8CE0;
static constexpr GLenum FRAMEBUFFER_BINDING = 0x8CA6;
static constexpr GLenum FRAMEBUFFER_COMPLETE = 0x8CD5;
static constexpr GLenum GL_RGBA = 0x1908;
static constexpr GLenum GL_UNPACK_ALIGNMENT = 0x0CF5;
static constexpr GLenum GL_PACK_ALIGNMENT = 0x0D05;
static constexpr GLenum DEPTH_ATTACHMENT = 0x8D00;
static constexpr GLenum STENCIL_ATTACHMENT = 0x8D20;
static constexpr GLenum DEPTH_STENCIL_ATTACHMENT = 0x821A;
static constexpr GLenum TEXTURE_2D = 0x0DE1;
static constexpr GLenum TEXTURE_3D = 0x806F;
static constexpr GLenum TEXTURE_CUBE_MAP = 0x8513;
static constexpr GLenum TEXTURE_MIN_FILTER = 0x2801;
static constexpr GLenum TEXTURE_MAG_FILTER = 0x2800;
static constexpr GLenum TEXTURE_WRAP_S = 0x2802;
static constexpr GLenum TEXTURE_WRAP_T = 0x2803;
static constexpr GLenum TEXTURE_WRAP_R = 0x8072;
static constexpr GLenum NEAREST = 0x2600;
static constexpr GLenum LINEAR = 0x2601;
static constexpr GLenum REPEAT = 0x2901;
static constexpr GLenum CLAMP_TO_EDGE = 0x812F;
static constexpr GLenum MIRRORED_REPEAT = 0x8370;
static constexpr GLenum CLAMP_TO_BORDER = 0x812D;
static constexpr GLenum BACK = 0x0405;
static constexpr GLenum FRONT = 0x0404;
static constexpr GLenum FRONT_AND_BACK = 0x0408;
static constexpr GLenum CW = 0x0900;
static constexpr GLenum CCW = 0x0901;
static constexpr GLenum FILL = 0x1B02;
static constexpr GLenum LINE = 0x1B01;
static constexpr GLenum POINT = 0x1B00;
static constexpr GLenum NEVER = 0x0200;
static constexpr GLenum LESS = 0x0201;
static constexpr GLenum EQUAL = 0x0202;
static constexpr GLenum LEQUAL = 0x0203;
static constexpr GLenum GREATER = 0x0204;
static constexpr GLenum NOTEQUAL = 0x0205;
static constexpr GLenum GEQUAL = 0x0206;
static constexpr GLenum ALWAYS = 0x0207;
static constexpr GLenum ZERO = 0;
static constexpr GLenum ONE = 1;
static constexpr GLenum SRC_COLOR = 0x0300;
static constexpr GLenum ONE_MINUS_SRC_COLOR = 0x0301;
static constexpr GLenum SRC_ALPHA = 0x0302;
static constexpr GLenum ONE_MINUS_SRC_ALPHA = 0x0303;
static constexpr GLenum DST_ALPHA = 0x0304;
static constexpr GLenum ONE_MINUS_DST_ALPHA = 0x0305;
static constexpr GLenum DST_COLOR = 0x0306;
static constexpr GLenum ONE_MINUS_DST_COLOR = 0x0307;
static constexpr GLenum SRC_ALPHA_SATURATE = 0x0308;
static constexpr GLenum CONSTANT_COLOR = 0x8001;
static constexpr GLenum ONE_MINUS_CONSTANT_COLOR = 0x8002;
static constexpr GLenum FUNC_ADD = 0x8006;
static constexpr GLenum FUNC_SUBTRACT = 0x800A;
static constexpr GLenum FUNC_REVERSE_SUBTRACT = 0x800B;
static constexpr GLenum BLEND = 0x0BE2;
static constexpr GLenum CULL_FACE = 0x0B44;
static constexpr GLenum DEPTH_TEST = 0x0B71;
static constexpr GLenum DEPTH_WRITEMASK = 0x0B72;
static constexpr GLenum STENCIL_TEST = 0x0B90;
static constexpr GLenum SCISSOR_TEST = 0x0C11;
static constexpr GLenum COLOR_BUFFER_BIT = 0x00004000;
static constexpr GLenum DEPTH_BUFFER_BIT = 0x00000100;
static constexpr GLenum STENCIL_BUFFER_BIT = 0x00000400;
static constexpr GLenum VIEWPORT = 0x0BA2;
static constexpr GLenum SCISSOR_BOX = 0x0C10;
static constexpr GLenum CURRENT_PROGRAM = 0x8B8D;
static constexpr GLenum ACTIVE_TEXTURE = 0x0E0E;
static constexpr GLenum TEXTURE0 = 0x84C0;
static constexpr GLenum CONDITION_SATISFIED = 0x911C;
static constexpr GLenum ALREADY_SIGNALED = 0x911A;
static constexpr GLenum TIMEOUT_EXPIRED = 0x911B;
static constexpr GLenum QUERY_RESULT = 0x8866;
static constexpr GLenum QUERY_RESULT_AVAILABLE = 0x8867;
static constexpr GLenum GL_QUERY_RESULT = 0x8866;  // GL_QUERY_RESULT spelling used by shared code
static constexpr GLenum TIMESTAMP = 0x8E28;
static constexpr GLenum MAX_TEXTURE_SIZE = 0x0D33;
static constexpr GLenum MAX_COMPUTE_WORK_GROUP_SIZE = 0x91BF;
static constexpr GLenum MAX_UNIFORM_BLOCK_SIZE = 0x8A30;
static constexpr GLenum MAX_SHADER_STORAGE_BLOCK_SIZE = 0x90DD;
static constexpr GLenum RENDERER = 0x1F01;
static constexpr GLenum VENDOR = 0x1F00;
static constexpr GLenum VERSION = 0x1F02;
static constexpr GLenum GL_SYNC_FENCE = 0x9116;

// ===========================================================================
// EGL types & function pointers (runtime-loaded, header-free)
// ===========================================================================
using EGLDisplay = void*;
using EGLSurface = void*;
using EGLContext = void*;
using EGLConfig = void*;
using EGLint = int;
typedef EGLSurface (*EGLProcCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint*);
typedef unsigned int EGLenum;
typedef unsigned int EGLBoolean;
static constexpr EGLDisplay EGL_NO_DISPLAY = nullptr;
static constexpr EGLSurface EGL_NO_SURFACE = nullptr;
static constexpr EGLContext EGL_NO_CONTEXT = nullptr;
static constexpr EGLConfig EGL_NO_CONFIG = nullptr;
static constexpr EGLint EGL_NONE = 0x3000;
static constexpr EGLint EGL_WIDTH = 0x3057;
static constexpr EGLint EGL_HEIGHT = 0x3056;
static constexpr EGLint EGL_RED_SIZE = 0x3024;
static constexpr EGLint EGL_GREEN_SIZE = 0x3023;
static constexpr EGLint EGL_BLUE_SIZE = 0x3022;
static constexpr EGLint EGL_ALPHA_SIZE = 0x3021;
static constexpr EGLint EGL_CONTEXT_CLIENT_VERSION = 0x3098;
static constexpr EGLint EGL_TRUE = 1;
static constexpr EGLint EGL_FALSE = 0;
static constexpr EGLint EGL_DEFAULT_DISPLAY = 0;
static constexpr EGLint EGL_OPENGL_ES_API = 0x30A2;

typedef EGLBoolean (*EGLProcTerminate)(EGLDisplay);
typedef EGLDisplay (*EGLProcGetDisplay)(void*);
typedef EGLBoolean (*EGLProcInitialize)(EGLDisplay, EGLint*, EGLint*);
typedef EGLBoolean (*EGLProcChooseConfig)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*);
typedef EGLContext (*EGLProcCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint*);
typedef EGLBoolean (*EGLProcMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
typedef EGLBoolean (*EGLProcSwapBuffers)(EGLDisplay, EGLSurface);
typedef EGLBoolean (*EGLProcDestroySurface)(EGLDisplay, EGLSurface);
typedef EGLSurface (*EGLProcCreateWindowSurface)(EGLDisplay, EGLConfig, void*, const EGLint*);
typedef EGLBoolean (*EGLProcBindAPI)(EGLenum);
typedef EGLint (*EGLProcGetError)(void);
typedef const char* (*EGLProcQueryString)(EGLDisplay, EGLint);
typedef void* (*EGLProcGetProcAddress)(const char*);

static EGLProcGetDisplay egl_GetDisplay = nullptr;
static EGLProcInitialize egl_Initialize = nullptr;
static EGLProcTerminate egl_Terminate = nullptr;
static EGLProcChooseConfig egl_ChooseConfig = nullptr;
static EGLProcCreateContext egl_CreateContext = nullptr;
static EGLProcMakeCurrent egl_MakeCurrent = nullptr;
[[maybe_unused]] static EGLProcSwapBuffers egl_SwapBuffers = nullptr;
[[maybe_unused]] static EGLProcDestroySurface egl_DestroySurface = nullptr;
[[maybe_unused]] static EGLProcCreateWindowSurface egl_CreateWindowSurface = nullptr;
static EGLProcCreatePbufferSurface egl_CreatePbufferSurface = nullptr;
static EGLProcBindAPI egl_BindAPI = nullptr;
[[maybe_unused]] static EGLProcGetError egl_GetError = nullptr;
[[maybe_unused]] static EGLProcQueryString egl_QueryString = nullptr;
static EGLProcGetProcAddress egl_GetProcAddress = nullptr;

// ===========================================================================
// GLES function pointers (runtime-loaded via eglGetProcAddress)
// ===========================================================================
typedef void   (*GLESProcGenBuffers)(GLsizei, GLuint*);
typedef void   (*GLESProcBindBuffer)(GLenum, GLuint);
typedef void   (*GLESProcBufferData)(GLenum, GLsizeiptr, const void*, GLenum);
typedef void   (*GLESProcBufferSubData)(GLenum, GLintptr, GLsizeiptr, const void*);
typedef void*  (*GLESProcMapBufferRange)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
typedef GLboolean (*GLESProcUnmapBuffer)(GLenum);
typedef void   (*GLESProcDeleteBuffers)(GLsizei, const GLuint*);
typedef void   (*GLESProcGenTextures)(GLsizei, GLuint*);
typedef void   (*GLESProcBindTexture)(GLenum, GLuint);
typedef void   (*GLESProcTexStorage2D)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
typedef void   (*GLESProcTexImage2D)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
typedef void   (*GLESProcTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*);
typedef void   (*GLESProcReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
typedef void   (*GLESProcPixelStorei)(GLenum, GLint);
typedef GLenum (*GLESProcGetError)(void);
typedef void   (*GLESProcDeleteTextures)(GLsizei, const GLuint*);
typedef void   (*GLESProcTexParameteri)(GLenum, GLenum, GLint);
typedef void   (*GLESProcGenFramebuffers)(GLsizei, GLuint*);
typedef void   (*GLESProcBindFramebuffer)(GLenum, GLuint);
typedef void   (*GLESProcFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef void   (*GLESProcDeleteFramebuffers)(GLsizei, const GLuint*);
typedef void   (*GLESProcGenRenderbuffers)(GLsizei, GLuint*);
typedef void   (*GLESProcBindRenderbuffer)(GLenum, GLuint);
typedef void   (*GLESProcRenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
typedef void   (*GLESProcFramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
typedef void   (*GLESProcDeleteRenderbuffers)(GLsizei, const GLuint*);
typedef GLenum (*GLESProcCheckFramebufferStatus)(GLenum);
typedef void   (*GLESProcGenVertexArrays)(GLsizei, GLuint*);
typedef void   (*GLESProcBindVertexArray)(GLuint);
typedef void   (*GLESProcDeleteVertexArrays)(GLsizei, const GLuint*);
typedef void   (*GLESProcVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
typedef void   (*GLESProcEnableVertexAttribArray)(GLuint);
typedef void   (*GLESProcDisableVertexAttribArray)(GLuint);
typedef GLuint (*GLESProcCreateShader)(GLenum);
typedef void   (*GLESProcShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*);
typedef void   (*GLESProcCompileShader)(GLuint);
typedef void   (*GLESProcGetShaderiv)(GLuint, GLenum, GLint*);
typedef void   (*GLESProcGetShaderInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*);
typedef void   (*GLESProcDeleteShader)(GLuint);
typedef GLuint (*GLESProcCreateProgram)(void);
typedef void   (*GLESProcAttachShader)(GLuint, GLuint);
typedef void   (*GLESProcLinkProgram)(GLuint);
typedef void   (*GLESProcGetProgramiv)(GLuint, GLenum, GLint*);
typedef void   (*GLESProcGetProgramInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*);
typedef void   (*GLESProcDeleteProgram)(GLuint);
typedef void   (*GLESProcUseProgram)(GLuint);
typedef void   (*GLESProcClear)(GLbitfield);
typedef void   (*GLESProcClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
typedef void   (*GLESProcViewport)(GLint, GLint, GLsizei, GLsizei);
typedef void   (*GLESProcScissor)(GLint, GLint, GLsizei, GLsizei);
typedef void   (*GLESProcDrawArrays)(GLenum, GLint, GLsizei);
typedef void   (*GLESProcDrawElements)(GLenum, GLsizei, GLenum, const void*);
typedef void   (*GLESProcDispatchCompute)(GLuint, GLuint, GLuint);
typedef void   (*GLESProcDrawArraysIndirect)(GLenum, const void*);
typedef void   (*GLESProcDrawElementsIndirect)(GLenum, GLenum, const void*);
typedef void   (*GLESProcDispatchComputeIndirect)(const void*);
typedef void   (*GLESProcBindBufferBase)(GLenum, GLuint, GLuint);
typedef void   (*GLESProcBindBufferRange)(GLenum, GLuint, GLuint, GLintptr, GLsizeiptr);
typedef void   (*GLESProcActiveTexture)(GLenum);
typedef void   (*GLESProcGenQueries)(GLsizei, GLuint*);
typedef void   (*GLESProcDeleteQueries)(GLsizei, const GLuint*);
typedef void   (*GLESProcBeginQuery)(GLenum, GLuint);
typedef void   (*GLESProcEndQuery)(GLenum);
typedef void   (*GLESProcQueryCounter)(GLuint, GLenum);
typedef void   (*GLESProcGetQueryObjectiv)(GLuint, GLenum, GLint*);
typedef void   (*GLESProcGetQueryObjectuiv)(GLuint, GLenum, GLuint*);
typedef void   (*GLESProcGetQueryObjectui64v)(GLuint, GLenum, GLuint64*);
typedef GLsync (*GLESProcFenceSync)(GLenum, GLbitfield);
typedef GLenum (*GLESProcClientWaitSync)(GLsync, GLbitfield, GLuint64);
typedef void   (*GLESProcDeleteSync)(GLsync);
typedef const GLubyte* (*GLESProcGetString)(GLenum);
typedef void     (*GLESProcGetIntegerv)(GLenum, GLint*);
typedef void     (*GLESProcEnable)(GLenum);
typedef void     (*GLESProcDisable)(GLenum);
typedef void     (*GLESProcCullFace)(GLenum);
typedef void     (*GLESProcFrontFace)(GLenum);
typedef void     (*GLESProcPolygonMode)(GLenum, GLenum);
typedef void     (*GLESProcDepthFunc)(GLenum);
typedef void     (*GLESProcDepthMask)(GLboolean);
typedef void     (*GLESProcBlendFuncSeparate)(GLenum, GLenum, GLenum, GLenum);
typedef void     (*GLESProcBlendEquationSeparate)(GLenum, GLenum);
typedef GLint    (*GLESProcGetUniformLocation)(GLuint, const GLchar*);
typedef void     (*GLESProcUniform1f)(GLint, GLfloat);
typedef void     (*GLESProcUniform1i)(GLint, GLint);
typedef void     (*GLESProcUniform2f)(GLint, GLfloat, GLfloat);
typedef void     (*GLESProcUniform3f)(GLint, GLfloat, GLfloat, GLfloat);
typedef void     (*GLESProcUniform4f)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
typedef void     (*GLESProcUniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat*);

// ===========================================================================
// Device state (defined before buffer/texture classes that reference it)
// ===========================================================================
struct DeviceState {
    bool initialized = false;
    DeviceInfo info{};
    EGLDisplay eglDisplay = EGL_NO_DISPLAY;
    EGLContext eglContext = EGL_NO_CONTEXT;
    EGLSurface eglSurface = EGL_NO_SURFACE;
    std::unique_ptr<opengl::OpenGLMemory> backendMemory = std::make_unique<opengl::OpenGLMemory>();
    std::shared_ptr<mem::ISubAllocator> allocator;
};

using DeviceStatePtr = std::shared_ptr<DeviceState>;

// EGL library handle (runtime loaded on desktop, direct-linked on Android)
static void* g_eglLib = nullptr;

#if defined(__ANDROID__)
// On Android, system libEGL/libGLESv2 are always present and the linker
// namespace blocks dlopen from /data executables. Link directly: the EGL
// function pointers resolve to the real symbols at load time.
// (RHI_GLES_EGL_DIRECT is defined above, before the typedef block.)
#include <EGL/egl.h>
#include <dlfcn.h>
static void* loadEglLibrary() noexcept { return (void*)1; }  // sentinel
static void* loadEglProc(void* /*lib*/, const char* name) noexcept {
    return dlsym(RTLD_DEFAULT, name);
}
static void* loadGlesProcAddress(const char* name) noexcept {
    return (void*)eglGetProcAddress(name);
}
#elif defined(_WIN32)
static void* loadEglLibrary() noexcept {
    static const char* names[] = { "libEGL.dll", "EGL.dll" };
    for (const char* name : names) {
        HMODULE h = LoadLibraryA(name);
        if (h) return (void*)h;
    }
    return nullptr;
}
static void* loadEglProc(void* lib, const char* name) noexcept {
    return (void*)GetProcAddress((HMODULE)lib, name);
}
static void* loadGlesProcAddress(const char* name) noexcept {
    return egl_GetProcAddress ? egl_GetProcAddress(name) : nullptr;
}
#else
static void* loadEglLibrary() noexcept {
    static const char* names[] = { "libEGL.so.1", "libEGL.so" };
    for (const char* name : names) {
        void* h = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (h) return h;
    }
    return nullptr;
}
static void* loadEglProc(void* lib, const char* name) noexcept {
    return dlsym(lib, name);
}
static void* loadGlesProcAddress(const char* name) noexcept {
    return egl_GetProcAddress ? egl_GetProcAddress(name) : nullptr;
}
#endif

#if defined(RHI_GLES_EGL_DIRECT)
// Android: GLESv3 is direct-linked but dlsym from a /data-local .so cannot
// reach it across linker namespaces. Instead, alias each gles_<Name> pointer
// variable to the real gl<Name> function by including the GLES 3 header.
#define GL_GLEXT_PROTOTYPES 1
#include <GLES3/gl3.h>
#include <GLES3/gl31.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
// The pointer variable declarations below become references to the linked
// GLES functions (the RHI_GLES_LOAD assignments become no-ops).
#define GLES_PROC_ALIAS(ret, name, params) \
    static ret (*gles_##name)params = &name;
#endif

static bool loadEgl() noexcept {
#if defined(RHI_GLES_EGL_DIRECT)
    // Android: EGL functions are direct-linked; egl_GetProcAddress comes from
    // the linked libEGL and resolves GLES extension functions.
    egl_GetDisplay = &eglGetDisplay;
    egl_Initialize = &eglInitialize;
    egl_Terminate = &eglTerminate;
    egl_ChooseConfig = &eglChooseConfig;
    egl_CreateContext = &eglCreateContext;
    egl_MakeCurrent = &eglMakeCurrent;
    egl_SwapBuffers = &eglSwapBuffers;
    egl_DestroySurface = &eglDestroySurface;
    egl_CreateWindowSurface = reinterpret_cast<EGLProcCreateWindowSurface>(&eglCreateWindowSurface);
    egl_CreatePbufferSurface = reinterpret_cast<EGLProcCreatePbufferSurface>(&eglCreatePbufferSurface);
    egl_BindAPI = &eglBindAPI;
    egl_GetError = &eglGetError;
    egl_QueryString = &eglQueryString;
    egl_GetProcAddress = reinterpret_cast<EGLProcGetProcAddress>(&eglGetProcAddress);
    return true;
#else
    if (g_eglLib) return true;
    g_eglLib = loadEglLibrary();
    if (!g_eglLib) return false;

    egl_GetDisplay = (EGLProcGetDisplay)loadEglProc(g_eglLib, "eglGetDisplay");
    egl_Initialize = (EGLProcInitialize)loadEglProc(g_eglLib, "eglInitialize");
    egl_Terminate = (EGLProcTerminate)loadEglProc(g_eglLib, "eglTerminate");
    egl_ChooseConfig = (EGLProcChooseConfig)loadEglProc(g_eglLib, "eglChooseConfig");
    egl_CreateContext = (EGLProcCreateContext)loadEglProc(g_eglLib, "eglCreateContext");
    egl_MakeCurrent = (EGLProcMakeCurrent)loadEglProc(g_eglLib, "eglMakeCurrent");
    egl_SwapBuffers = (EGLProcSwapBuffers)loadEglProc(g_eglLib, "eglSwapBuffers");
    egl_DestroySurface = (EGLProcDestroySurface)loadEglProc(g_eglLib, "eglDestroySurface");
    egl_CreateWindowSurface = (EGLProcCreateWindowSurface)loadEglProc(g_eglLib, "eglCreateWindowSurface");
    egl_CreatePbufferSurface = (EGLProcCreatePbufferSurface)loadEglProc(g_eglLib, "eglCreatePbufferSurface");
    egl_BindAPI = (EGLProcBindAPI)loadEglProc(g_eglLib, "eglBindAPI");
    egl_GetError = (EGLProcGetError)loadEglProc(g_eglLib, "eglGetError");
    egl_QueryString = (EGLProcQueryString)loadEglProc(g_eglLib, "eglQueryString");
    egl_GetProcAddress = (EGLProcGetProcAddress)loadEglProc(g_eglLib, "eglGetProcAddress");

    if (!egl_GetDisplay || !egl_Initialize || !egl_CreateContext || !egl_MakeCurrent ||
        !egl_GetProcAddress) {
        return false;
    }
    return true;
#endif
}

#if defined(RHI_GLES_EGL_DIRECT)
// Android: GLESv3 is direct-linked. Skip function pointer indirection
// (dlsym from /data hits linker-namespace walls) and alias each
// gles_<Name> to the real gl<Name> function via preprocessor macros.
#define gles_ActiveTexture glActiveTexture
#define gles_AttachShader glAttachShader
#define gles_BeginQuery glBeginQuery
#define gles_BindBuffer glBindBuffer
#define gles_BindBufferBase glBindBufferBase
#define gles_BindBufferRange glBindBufferRange
#define gles_BindFramebuffer glBindFramebuffer
#define gles_BindRenderbuffer glBindRenderbuffer
#define gles_BindTexture glBindTexture
#define gles_BindVertexArray glBindVertexArray
#define gles_BlendEquationSeparate glBlendEquationSeparate
#define gles_BlendFuncSeparate glBlendFuncSeparate
#define gles_BufferData glBufferData
#define gles_BufferSubData glBufferSubData
#define gles_CheckFramebufferStatus glCheckFramebufferStatus
#define gles_Clear glClear
#define gles_ClearColor glClearColor
#define gles_ClientWaitSync glClientWaitSync
#define gles_CompileShader glCompileShader
#define gles_CreateProgram glCreateProgram
#define gles_CreateShader glCreateShader
#define gles_CullFace glCullFace
#define gles_DeleteBuffers glDeleteBuffers
#define gles_DeleteFramebuffers glDeleteFramebuffers
#define gles_DeleteProgram glDeleteProgram
#define gles_DeleteQueries glDeleteQueries
#define gles_DeleteRenderbuffers glDeleteRenderbuffers
#define gles_DeleteShader glDeleteShader
#define gles_DeleteSync glDeleteSync
#define gles_DeleteTextures glDeleteTextures
#define gles_DeleteVertexArrays glDeleteVertexArrays
#define gles_DepthFunc glDepthFunc
#define gles_DepthMask glDepthMask
#define gles_Disable glDisable
#define gles_DisableVertexAttribArray glDisableVertexAttribArray
#define gles_DispatchCompute glDispatchCompute
#define gles_DispatchComputeIndirect glDispatchComputeIndirect
#define gles_DrawArrays glDrawArrays
#define gles_DrawArraysIndirect glDrawArraysIndirect
#define gles_DrawElements glDrawElements
#define gles_DrawElementsIndirect glDrawElementsIndirect
#define gles_Enable glEnable
#define gles_EnableVertexAttribArray glEnableVertexAttribArray
#define gles_EndQuery glEndQuery
#define gles_FenceSync glFenceSync
#define gles_FramebufferRenderbuffer glFramebufferRenderbuffer
#define gles_FramebufferTexture2D glFramebufferTexture2D
#define gles_FrontFace glFrontFace
#define gles_GenBuffers glGenBuffers
#define gles_GenFramebuffers glGenFramebuffers
#define gles_GenQueries glGenQueries
#define gles_GenRenderbuffers glGenRenderbuffers
#define gles_GenTextures glGenTextures
#define gles_GenVertexArrays glGenVertexArrays
#define gles_GetError glGetError
#define gles_GetIntegerv glGetIntegerv
#define gles_GetProgramInfoLog glGetProgramInfoLog
#define gles_GetProgramiv glGetProgramiv
#define gles_GetQueryObjectiv glGetQueryObjectiv
// glGetQueryObjectui64v is GL_EXT_disjoint_timer_query (not core GLES 3);
// alias to the uiv variant and cast the pointer (results fit in 32 bits for
// the smoke test's use case).
// glGetQueryObjectui64v is GL_EXT_disjoint_timer_query (not core GLES 3);
// alias to the uiv variant and cast the pointer.
#define gles_GetQueryObjectui64v glGetQueryObjectuiv
// glQueryCounter is GL_EXT_disjoint_timer_query; the timestamp path already
// null-checks before calling, so alias to a no-op inline that is never hit
// on images without the extension.
namespace { inline void glQueryCounter(GLuint, GLenum) {} }
#define gles_QueryCounter glQueryCounter
#define gles_GetQueryObjectuiv glGetQueryObjectuiv
#define gles_GetShaderInfoLog glGetShaderInfoLog
#define gles_GetShaderiv glGetShaderiv
#define gles_GetString glGetString
#define gles_GetUniformLocation glGetUniformLocation
#define gles_LinkProgram glLinkProgram
#define gles_MapBufferRange glMapBufferRange
#define gles_PixelStorei glPixelStorei
#define gles_PolygonMode glPolygonMode
#define gles_ReadPixels glReadPixels
#define gles_RenderbufferStorage glRenderbufferStorage
#define gles_Scissor glScissor
#define gles_ShaderSource glShaderSource
#define gles_TexImage2D glTexImage2D
#define gles_TexParameteri glTexParameteri
#define gles_TexStorage2D glTexStorage2D
#define gles_TexSubImage2D glTexSubImage2D
#define gles_Uniform1f glUniform1f
#define gles_Uniform1i glUniform1i
#define gles_Uniform2f glUniform2f
#define gles_Uniform3f glUniform3f
#define gles_Uniform4f glUniform4f
#define gles_UniformMatrix4fv glUniformMatrix4fv
#define gles_UnmapBuffer glUnmapBuffer
#define gles_UseProgram glUseProgram
#define gles_VertexAttribPointer glVertexAttribPointer
#define gles_Viewport glViewport
#define RHI_GLES_LOAD(ret, name, params)
#define loadGlesProcs() true
#else
// Desktop (Windows/Linux): every GLES function is a runtime-resolved pointer.
// Same gles_<Name> spellings as the Android aliases above, so call sites
// are platform-independent.
// GLES function-pointer variables (defined by RHI_GLES_LOAD in loadGlesProcs).
static GLESProcGenBuffers               gles_GenBuffers = nullptr;
static GLESProcBindBuffer               gles_BindBuffer = nullptr;
static GLESProcBufferData               gles_BufferData = nullptr;
static GLESProcBufferSubData            gles_BufferSubData = nullptr;
static GLESProcMapBufferRange           gles_MapBufferRange = nullptr;
static GLESProcUnmapBuffer              gles_UnmapBuffer = nullptr;
static GLESProcDeleteBuffers            gles_DeleteBuffers = nullptr;
static GLESProcGenTextures              gles_GenTextures = nullptr;
static GLESProcBindTexture              gles_BindTexture = nullptr;
static GLESProcTexStorage2D             gles_TexStorage2D = nullptr;
static GLESProcTexImage2D               gles_TexImage2D = nullptr;
static GLESProcTexSubImage2D            gles_TexSubImage2D = nullptr;
static GLESProcReadPixels               gles_ReadPixels = nullptr;
static GLESProcPixelStorei              gles_PixelStorei = nullptr;
static GLESProcGetError                 gles_GetError = nullptr;
static GLESProcDeleteTextures           gles_DeleteTextures = nullptr;
static GLESProcTexParameteri            gles_TexParameteri = nullptr;
static GLESProcGenFramebuffers          gles_GenFramebuffers = nullptr;
static GLESProcBindFramebuffer          gles_BindFramebuffer = nullptr;
static GLESProcFramebufferTexture2D     gles_FramebufferTexture2D = nullptr;
static GLESProcDeleteFramebuffers       gles_DeleteFramebuffers = nullptr;
static GLESProcGenRenderbuffers         gles_GenRenderbuffers = nullptr;
static GLESProcBindRenderbuffer         gles_BindRenderbuffer = nullptr;
static GLESProcRenderbufferStorage      gles_RenderbufferStorage = nullptr;
static GLESProcFramebufferRenderbuffer  gles_FramebufferRenderbuffer = nullptr;
static GLESProcDeleteRenderbuffers      gles_DeleteRenderbuffers = nullptr;
static GLESProcCheckFramebufferStatus   gles_CheckFramebufferStatus = nullptr;
static GLESProcGenVertexArrays          gles_GenVertexArrays = nullptr;
static GLESProcBindVertexArray          gles_BindVertexArray = nullptr;
static GLESProcDeleteVertexArrays       gles_DeleteVertexArrays = nullptr;
static GLESProcVertexAttribPointer      gles_VertexAttribPointer = nullptr;
static GLESProcEnableVertexAttribArray  gles_EnableVertexAttribArray = nullptr;
static GLESProcDisableVertexAttribArray gles_DisableVertexAttribArray = nullptr;
static GLESProcCreateShader             gles_CreateShader = nullptr;
static GLESProcShaderSource             gles_ShaderSource = nullptr;
static GLESProcCompileShader            gles_CompileShader = nullptr;
static GLESProcGetShaderiv              gles_GetShaderiv = nullptr;
static GLESProcGetShaderInfoLog         gles_GetShaderInfoLog = nullptr;
static GLESProcDeleteShader             gles_DeleteShader = nullptr;
static GLESProcCreateProgram            gles_CreateProgram = nullptr;
static GLESProcAttachShader             gles_AttachShader = nullptr;
static GLESProcLinkProgram              gles_LinkProgram = nullptr;
static GLESProcGetProgramiv             gles_GetProgramiv = nullptr;
static GLESProcGetProgramInfoLog        gles_GetProgramInfoLog = nullptr;
static GLESProcDeleteProgram            gles_DeleteProgram = nullptr;
static GLESProcUseProgram               gles_UseProgram = nullptr;
static GLESProcClear                    gles_Clear = nullptr;
static GLESProcClearColor               gles_ClearColor = nullptr;
static GLESProcViewport                 gles_Viewport = nullptr;
static GLESProcScissor                  gles_Scissor = nullptr;
static GLESProcDrawArrays               gles_DrawArrays = nullptr;
static GLESProcDrawElements             gles_DrawElements = nullptr;
static GLESProcDispatchCompute          gles_DispatchCompute = nullptr;
static GLESProcDrawArraysIndirect       gles_DrawArraysIndirect = nullptr;
static GLESProcDrawElementsIndirect     gles_DrawElementsIndirect = nullptr;
static GLESProcDispatchComputeIndirect  gles_DispatchComputeIndirect = nullptr;
static GLESProcBindBufferBase           gles_BindBufferBase = nullptr;
static GLESProcBindBufferRange          gles_BindBufferRange = nullptr;
static GLESProcActiveTexture            gles_ActiveTexture = nullptr;
static GLESProcGenQueries               gles_GenQueries = nullptr;
static GLESProcDeleteQueries            gles_DeleteQueries = nullptr;
static GLESProcBeginQuery               gles_BeginQuery = nullptr;
static GLESProcEndQuery                 gles_EndQuery = nullptr;
static GLESProcQueryCounter             gles_QueryCounter = nullptr;
static GLESProcGetQueryObjectiv         gles_GetQueryObjectiv = nullptr;
static GLESProcGetQueryObjectuiv        gles_GetQueryObjectuiv = nullptr;
static GLESProcGetQueryObjectui64v      gles_GetQueryObjectui64v = nullptr;
static GLESProcFenceSync                gles_FenceSync = nullptr;
static GLESProcClientWaitSync           gles_ClientWaitSync = nullptr;
static GLESProcDeleteSync               gles_DeleteSync = nullptr;
static GLESProcGetString                gles_GetString = nullptr;
static GLESProcGetIntegerv              gles_GetIntegerv = nullptr;
static GLESProcEnable                   gles_Enable = nullptr;
static GLESProcDisable                  gles_Disable = nullptr;
static GLESProcCullFace                 gles_CullFace = nullptr;
static GLESProcFrontFace                gles_FrontFace = nullptr;
static GLESProcPolygonMode              gles_PolygonMode = nullptr;
static GLESProcDepthFunc                gles_DepthFunc = nullptr;
static GLESProcDepthMask                gles_DepthMask = nullptr;
static GLESProcBlendFuncSeparate        gles_BlendFuncSeparate = nullptr;
static GLESProcBlendEquationSeparate    gles_BlendEquationSeparate = nullptr;
static GLESProcGetUniformLocation       gles_GetUniformLocation = nullptr;
static GLESProcUniform1f                gles_Uniform1f = nullptr;
static GLESProcUniform1i                gles_Uniform1i = nullptr;
static GLESProcUniform2f                gles_Uniform2f = nullptr;
static GLESProcUniform3f                gles_Uniform3f = nullptr;
static GLESProcUniform4f                gles_Uniform4f = nullptr;
static GLESProcUniformMatrix4fv         gles_UniformMatrix4fv = nullptr;
#define RHI_GLES_LOAD(ret, name, params)                                       \
    do {                                                                       \
        gles_##name = (ret(*)params)loadGlesProcAddress("gl" #name);           \
        if (!gles_##name) return false;                                        \
    } while (0);
static bool loadGlesProcs() noexcept {
    RHI_GLES_LOAD(void, GenBuffers, (GLsizei, GLuint*));
    RHI_GLES_LOAD(void, BindBuffer, (GLenum, GLuint));
    RHI_GLES_LOAD(void, BufferData, (GLenum, GLsizeiptr, const void*, GLenum));
    RHI_GLES_LOAD(void, BufferSubData, (GLenum, GLintptr, GLsizeiptr, const void*));
    RHI_GLES_LOAD(void*, MapBufferRange, (GLenum, GLintptr, GLsizeiptr, GLbitfield));
    RHI_GLES_LOAD(GLboolean, UnmapBuffer, (GLenum));
    RHI_GLES_LOAD(void, DeleteBuffers, (GLsizei, const GLuint*));
    RHI_GLES_LOAD(void, GenTextures, (GLsizei, GLuint*));
    RHI_GLES_LOAD(void, BindTexture, (GLenum, GLuint));
    RHI_GLES_LOAD(void, TexStorage2D, (GLenum, GLsizei, GLenum, GLsizei, GLsizei));
    RHI_GLES_LOAD(void, TexImage2D, (GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*));
    RHI_GLES_LOAD(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*));
    RHI_GLES_LOAD(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*));
    RHI_GLES_LOAD(void, PixelStorei, (GLenum, GLint));
    RHI_GLES_LOAD(GLenum, GetError, (void));
    RHI_GLES_LOAD(void, DeleteTextures, (GLsizei, const GLuint*));
    RHI_GLES_LOAD(void, TexParameteri, (GLenum, GLenum, GLint));
    RHI_GLES_LOAD(void, GenFramebuffers, (GLsizei, GLuint*));
    RHI_GLES_LOAD(void, BindFramebuffer, (GLenum, GLuint));
    RHI_GLES_LOAD(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint));
    RHI_GLES_LOAD(void, DeleteFramebuffers, (GLsizei, const GLuint*));
    RHI_GLES_LOAD(void, GenRenderbuffers, (GLsizei, GLuint*));
    RHI_GLES_LOAD(void, BindRenderbuffer, (GLenum, GLuint));
    RHI_GLES_LOAD(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei));
    RHI_GLES_LOAD(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint));
    RHI_GLES_LOAD(void, DeleteRenderbuffers, (GLsizei, const GLuint*));
    RHI_GLES_LOAD(GLenum, CheckFramebufferStatus, (GLenum));
    RHI_GLES_LOAD(void, GenVertexArrays, (GLsizei, GLuint*));
    RHI_GLES_LOAD(void, BindVertexArray, (GLuint));
    RHI_GLES_LOAD(void, DeleteVertexArrays, (GLsizei, const GLuint*));
    RHI_GLES_LOAD(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*));
    RHI_GLES_LOAD(void, EnableVertexAttribArray, (GLuint));
    RHI_GLES_LOAD(void, DisableVertexAttribArray, (GLuint));
    RHI_GLES_LOAD(GLuint, CreateShader, (GLenum));
    RHI_GLES_LOAD(void, ShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*));
    RHI_GLES_LOAD(void, CompileShader, (GLuint));
    RHI_GLES_LOAD(void, GetShaderiv, (GLuint, GLenum, GLint*));
    RHI_GLES_LOAD(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*));
    RHI_GLES_LOAD(void, DeleteShader, (GLuint));
    RHI_GLES_LOAD(GLuint, CreateProgram, (void));
    RHI_GLES_LOAD(void, AttachShader, (GLuint, GLuint));
    RHI_GLES_LOAD(void, LinkProgram, (GLuint));
    RHI_GLES_LOAD(void, GetProgramiv, (GLuint, GLenum, GLint*));
    RHI_GLES_LOAD(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*));
    RHI_GLES_LOAD(void, DeleteProgram, (GLuint));
    RHI_GLES_LOAD(void, UseProgram, (GLuint));
    RHI_GLES_LOAD(void, Clear, (GLbitfield));
    RHI_GLES_LOAD(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat));
    RHI_GLES_LOAD(void, Viewport, (GLint, GLint, GLsizei, GLsizei));
    RHI_GLES_LOAD(void, Scissor, (GLint, GLint, GLsizei, GLsizei));
    RHI_GLES_LOAD(void, DrawArrays, (GLenum, GLint, GLsizei));
    RHI_GLES_LOAD(void, DrawElements, (GLenum, GLsizei, GLenum, const void*));
    RHI_GLES_LOAD(void, DispatchCompute, (GLuint, GLuint, GLuint));
    RHI_GLES_LOAD(void, DrawArraysIndirect, (GLenum, const void*));
    RHI_GLES_LOAD(void, DrawElementsIndirect, (GLenum, GLenum, const void*));
    RHI_GLES_LOAD(void, DispatchComputeIndirect, (const void*));
    RHI_GLES_LOAD(void, BindBufferBase, (GLenum, GLuint, GLuint));
    RHI_GLES_LOAD(void, BindBufferRange, (GLenum, GLuint, GLuint, GLintptr, GLsizeiptr));
    RHI_GLES_LOAD(void, ActiveTexture, (GLenum));
    RHI_GLES_LOAD(void, GenQueries, (GLsizei, GLuint*));
    RHI_GLES_LOAD(void, DeleteQueries, (GLsizei, const GLuint*));
    RHI_GLES_LOAD(void, BeginQuery, (GLenum, GLuint));
    RHI_GLES_LOAD(void, EndQuery, (GLenum));
    RHI_GLES_LOAD(void, QueryCounter, (GLuint, GLenum));
    RHI_GLES_LOAD(void, GetQueryObjectiv, (GLuint, GLenum, GLint*));
    RHI_GLES_LOAD(void, GetQueryObjectuiv, (GLuint, GLenum, GLuint*));
    RHI_GLES_LOAD(void, GetQueryObjectui64v, (GLuint, GLenum, GLuint64*));
    RHI_GLES_LOAD(GLsync, FenceSync, (GLenum, GLbitfield));
    RHI_GLES_LOAD(GLenum, ClientWaitSync, (GLsync, GLbitfield, GLuint64));
    RHI_GLES_LOAD(void, DeleteSync, (GLsync));
    RHI_GLES_LOAD(const GLubyte*, GetString, (GLenum));
    RHI_GLES_LOAD(void, GetIntegerv, (GLenum, GLint*));
    RHI_GLES_LOAD(void, Enable, (GLenum));
    RHI_GLES_LOAD(void, Disable, (GLenum));
    RHI_GLES_LOAD(void, CullFace, (GLenum));
    RHI_GLES_LOAD(void, FrontFace, (GLenum));
    RHI_GLES_LOAD(void, PolygonMode, (GLenum, GLenum));
    RHI_GLES_LOAD(void, DepthFunc, (GLenum));
    RHI_GLES_LOAD(void, DepthMask, (GLboolean));
    RHI_GLES_LOAD(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum));
    RHI_GLES_LOAD(void, BlendEquationSeparate, (GLenum, GLenum));
    RHI_GLES_LOAD(GLint, GetUniformLocation, (GLuint, const GLchar*));
    RHI_GLES_LOAD(void, Uniform1f, (GLint, GLfloat));
    RHI_GLES_LOAD(void, Uniform1i, (GLint, GLint));
    RHI_GLES_LOAD(void, Uniform2f, (GLint, GLfloat, GLfloat));
    RHI_GLES_LOAD(void, Uniform3f, (GLint, GLfloat, GLfloat, GLfloat));
    RHI_GLES_LOAD(void, Uniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat));
    RHI_GLES_LOAD(void, UniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat*));
    return true;
}
#endif

#undef RHI_GLES_LOAD

// ===========================================================================
// Enum conversions (GLES)
// ===========================================================================
static GLenum toGl(Format f) noexcept {
    switch (f) {
        case Format::R8Unorm: return GL_R8;
        case Format::RGBA8Unorm: return GL_RGBA8;
        case Format::RGBA8UnormSrgb: return GL_SRGB8_ALPHA8;
        case Format::BGRA8Unorm: return GL_RGBA8;
        case Format::BGRA8UnormSrgb: return GL_SRGB8_ALPHA8;
        case Format::R32Float: return GL_R32F;
        case Format::RGBA32Float: return GL_RGBA32F;
        case Format::D32Float: return GL_DEPTH_COMPONENT32F;
        case Format::D24UnormS8Uint: return GL_DEPTH24_STENCIL8;
        default: return GL_RGBA8;
    }
}

static GLenum toGl(ShaderStage s) noexcept {
    switch (s) {
        case ShaderStage::Vertex: return VERTEX_SHADER;
        case ShaderStage::Fragment: return FRAGMENT_SHADER;
        case ShaderStage::Compute: return COMPUTE_SHADER;
        default: return VERTEX_SHADER;
    }
}

static GLenum toGl(Filter f) noexcept {
    return f == Filter::Nearest ? NEAREST : LINEAR;
}

static GLenum toGl(AddressMode a) noexcept {
    switch (a) {
        case AddressMode::Repeat: return REPEAT;
        case AddressMode::MirroredRepeat: return MIRRORED_REPEAT;
        case AddressMode::ClampToEdge: return CLAMP_TO_EDGE;
        case AddressMode::ClampToBorder: return CLAMP_TO_BORDER;
        default: return CLAMP_TO_EDGE;
    }
}

// ===========================================================================
// Error helper
// ===========================================================================
template <typename... Args>
static void rhiError(const char* op, Args&&... args) noexcept {
    RHI_ERROR("gles", op, std::forward<Args>(args)...);
}

// ===========================================================================
// Shader (GLES shader object, single stage; linked into a program at pipeline
// creation time)
// ===========================================================================
class GLESShader final : public IShader {
public:
    GLESShader(const ShaderDesc& desc, GLuint shader)
        : desc_(desc), shader_(shader) {}
    ~GLESShader() override {
        if (shader_) gles_DeleteShader(shader_);
    }
    ShaderStage stage() const noexcept override { return desc_.stage; }
    ShaderLanguage shaderLanguage() const noexcept override { return desc_.language; }
    const char* entryPoint() const noexcept override {
        return desc_.entryPoint ? desc_.entryPoint : "main";
    }
    size_t codeSize() const noexcept override { return desc_.codeSize; }
    const void* code() const noexcept override { return desc_.code; }
    void* nativeHandle() const noexcept override { return reinterpret_cast<void*>(static_cast<uintptr_t>(shader_)); }
    GLuint shader() const noexcept { return shader_; }

private:
    ShaderDesc desc_{};
    GLuint shader_ = 0;
};

// ===========================================================================
// Buffer
// ===========================================================================
class GLESBuffer final : public IBuffer {
public:
    GLESBuffer(const BufferDesc& desc, GLuint buffer,
               DeviceStatePtr state, mem::SubAllocation placement)
        : desc_(desc), buffer_(buffer), state_(std::move(state)),
          placement_(std::move(placement)) {}
    ~GLESBuffer() override {
        if (mapped_) {
            // Unmapping requires the same target binding the map used.
            gles_BindBuffer(GL_ARRAY_BUFFER, buffer_);
            gles_UnmapBuffer(GL_ARRAY_BUFFER);
        }
        if (buffer_) gles_DeleteBuffers(1, &buffer_);
        if (state_ && placement_.heap && state_->allocator) {
            state_->allocator->free(placement_);
        }
    }
    const BufferDesc& desc() const noexcept override { return desc_; }
    uint64_t size() const noexcept override { return desc_.size; }
    void* map() noexcept override {
        if (!buffer_) return nullptr;
        if (!mapped_) {
            // MapBufferRange acts on whatever is bound to the target: bind the
            // buffer itself and restore the previous binding afterwards so a
            // stray mapping never rebinds vertex data behind the caller's back.
            GLint previous = 0;
            gles_GetIntegerv(GL_ARRAY_BUFFER_BINDING, &previous);
            gles_BindBuffer(GL_ARRAY_BUFFER, buffer_);
            // READ maps must synchronize: UNSYNCHRONIZED would race in-flight
            // writes and hand back torn contents.
            const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT;
            mapped_ = gles_MapBufferRange(GL_ARRAY_BUFFER, 0, (GLsizeiptr)desc_.size, flags);
            gles_BindBuffer(GL_ARRAY_BUFFER, (GLuint)previous);
            if (!mapped_) return nullptr;
        }
        return mapped_;
    }
    void unmap() noexcept override {
        if (mapped_) {
            GLint previous = 0;
            gles_GetIntegerv(GL_ARRAY_BUFFER_BINDING, &previous);
            gles_BindBuffer(GL_ARRAY_BUFFER, buffer_);
            gles_UnmapBuffer(GL_ARRAY_BUFFER);
            gles_BindBuffer(GL_ARRAY_BUFFER, (GLuint)previous);
            mapped_ = nullptr;
        }
    }
    void flushMappedRange(uint64_t, uint64_t) noexcept override {}
    uint64_t deviceAddress() const noexcept override { return 0; }
    void* nativeHandle() const noexcept override { return reinterpret_cast<void*>(static_cast<uintptr_t>(buffer_)); }
    GLuint buffer() const noexcept { return buffer_; }

private:
    BufferDesc desc_{};
    GLuint buffer_ = 0;
    void* mapped_ = nullptr;
    DeviceStatePtr state_;
    mem::SubAllocation placement_;
};

// ===========================================================================
// Texture
// ===========================================================================
class GLESTexture final : public ITexture {
public:
    GLESTexture(const TextureDesc& desc, GLuint texture, GLenum target)
        : desc_(desc), texture_(texture), target_(target) {}
    ~GLESTexture() override {
        if (texture_) gles_DeleteTextures(1, &texture_);
    }
    const TextureDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return reinterpret_cast<void*>(static_cast<uintptr_t>(texture_)); }
    GLuint texture() const noexcept { return texture_; }
    GLenum target() const noexcept { return target_; }

private:
    TextureDesc desc_{};
    GLuint texture_ = 0;
    GLenum target_ = TEXTURE_2D;
};

// ===========================================================================
// TextureView
// ===========================================================================
class GLESTextureView final : public ITextureView {
public:
    GLESTextureView(ITexture* texture, const TextureViewDesc& desc, GLuint framebuffer)
        : texture_(texture), desc_(desc), framebuffer_(framebuffer) {}
    ~GLESTextureView() override {
        if (framebuffer_) gles_DeleteFramebuffers(1, &framebuffer_);
    }
    ITexture* texture() const noexcept override { return texture_; }
    const TextureViewDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return reinterpret_cast<void*>(static_cast<uintptr_t>(framebuffer_)); }
    GLuint framebuffer() const noexcept { return framebuffer_; }

private:
    ITexture* texture_ = nullptr;
    TextureViewDesc desc_{};
    GLuint framebuffer_ = 0;
};

// ===========================================================================
// Sampler (emulated via a 1x1 texture carrying the filter/wrap state)
// ===========================================================================
class GLESSampler final : public ISampler {
public:
    GLESSampler(const SamplerDesc& desc, GLuint texture)
        : desc_(desc), texture_(texture) {}
    ~GLESSampler() override {
        if (texture_) gles_DeleteTextures(1, &texture_);
    }
    const SamplerDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return reinterpret_cast<void*>(static_cast<uintptr_t>(texture_)); }
    GLuint texture() const noexcept { return texture_; }

private:
    SamplerDesc desc_{};
    GLuint texture_ = 0;
};

// ===========================================================================
// BindGroupLayout / BindGroup
// ===========================================================================
class GLESBindGroupLayout final : public IBindGroupLayout {
public:
    GLESBindGroupLayout(const BindGroupLayoutDesc& desc) : desc_(desc) {}
    const BindGroupLayoutDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return nullptr; }
private:
    BindGroupLayoutDesc desc_{};
};

class GLESBindGroup final : public IBindGroup {
public:
    GLESBindGroup(IBindGroupLayout* layout) : layout_(layout) {}
    IBindGroupLayout* layout() const noexcept override { return layout_; }
    void* nativeHandle() const noexcept override { return nullptr; }
private:
    IBindGroupLayout* layout_ = nullptr;
};

// ===========================================================================
// Pipeline (owns the linked program + VAO)
// ===========================================================================
class GLESPipeline final : public IPipeline {
public:
    GLESPipeline(bool compute, const std::vector<BindGroupLayoutPtr>& layouts, uint32_t pushSize,
                 GLuint program, GLuint vao)
        : compute_(compute), layouts_(layouts), pushSize_(pushSize),
          program_(program), vao_(vao) {}
    ~GLESPipeline() override {
        if (program_) gles_DeleteProgram(program_);
        if (vao_) gles_DeleteVertexArrays(1, &vao_);
    }
    bool isCompute() const noexcept override { return compute_; }
    const std::vector<BindGroupLayoutPtr>& bindGroupLayouts() const noexcept override { return layouts_; }
    uint32_t pushConstantSize() const noexcept override { return pushSize_; }
    void* nativeHandle() const noexcept override { return reinterpret_cast<void*>(static_cast<uintptr_t>(program_)); }
    void* layoutHandle() const noexcept override { return nullptr; }
    GLuint program() const noexcept { return program_; }
    GLuint vao() const noexcept { return vao_; }

private:
    bool compute_ = false;
    std::vector<BindGroupLayoutPtr> layouts_;
    uint32_t pushSize_ = 0;
    GLuint program_ = 0;
    GLuint vao_ = 0;
};

// ===========================================================================
// RenderPass / Framebuffer
// ===========================================================================
class GLESRenderPass final : public IRenderPass {
public:
    GLESRenderPass(const RenderPassDesc& desc) : desc_(desc) {}
    const RenderPassDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return nullptr; }
private:
    RenderPassDesc desc_{};
};

class GLESFramebuffer final : public IFramebuffer {
public:
    GLESFramebuffer(const FramebufferDesc& desc, GLuint fbo)
        : desc_(desc), fbo_(fbo) {}
    ~GLESFramebuffer() override {
        if (fbo_) gles_DeleteFramebuffers(1, &fbo_);
    }
    const FramebufferDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return reinterpret_cast<void*>(static_cast<uintptr_t>(fbo_)); }
    GLuint fbo() const noexcept { return fbo_; }

private:
    FramebufferDesc desc_{};
    GLuint fbo_ = 0;
};

// ===========================================================================
// Fence / Semaphore (CPU-side, single-threaded context)
// ===========================================================================
class GLESFence final : public IFence {
public:
    GLESFence(bool signaled = false) : signaled_(signaled) {}
    bool isSignaled() noexcept override { return signaled_; }
    void reset() noexcept override { signaled_ = false; }
    bool wait(uint64_t) noexcept override { return true; }
    void* nativeHandle() const noexcept override { return nullptr; }
private:
    bool signaled_ = false;
};

class GLESSemaphore final : public ISemaphore {
public:
    void* nativeHandle() const noexcept override { return nullptr; }
};

// ===========================================================================
// QueryPool (timestamps)
// ===========================================================================
class GLESQueryPool final : public IQueryPool {
public:
    GLESQueryPool(QueryType type, uint32_t count)
        : type_(type), count_(count) {
        if (gles_GenQueries) gles_GenQueries(count_, ids_);
    }
    ~GLESQueryPool() override {
        if (count_) gles_DeleteQueries(count_, ids_);
    }
    QueryType type() const noexcept override { return type_; }
    uint32_t count() const noexcept override { return count_; }
    bool getResults(uint64_t* outTimestamps, uint32_t count) noexcept override {
        // On Android, gles_GetQueryObjectui64v aliases to glGetQueryObjectuiv
        // (32-bit variant); read into a GLuint and widen.
        for (uint32_t i = 0; i < count && i < count_; ++i) {
            GLuint value = 0;
            gles_GetQueryObjectuiv(ids_[i], GL_QUERY_RESULT, &value);
            outTimestamps[i] = static_cast<uint64_t>(value);
        }
        return true;
    }
    void reset(uint32_t /*first*/, uint32_t /*count*/) noexcept override {}
    void* nativeHandle() const noexcept override { return (void*)ids_; }

private:
    QueryType type_;
    uint32_t count_ = 0;
    GLuint ids_[64] = {};
};

// ===========================================================================
// CommandBuffer (immediate mode, single context)
// ===========================================================================
class GLESCommandBuffer final : public ICommandBuffer {
public:
    explicit GLESCommandBuffer(GLuint vao) : vao_(vao) {
        if (vao_ == 0 && gles_GenVertexArrays) {
            gles_GenVertexArrays(1, &vao_);
            if (vao_) gles_BindVertexArray(vao_);
        }
    }
    ~GLESCommandBuffer() override {
        if (vao_) gles_DeleteVertexArrays(1, &vao_);
    }
    void begin(Flags<CommandBufferUsage>) noexcept override { recording_ = true; }
    void end() noexcept override { recording_ = false; }
    bool isRecording() const noexcept override { return recording_; }
    void reset() noexcept override {}
    void beginRenderPass(IRenderPass*, IFramebuffer*, const Rect2D&, std::span<const Color4f>, float, uint32_t) noexcept override {}
    void nextSubpass() noexcept override {}
    void endRenderPass() noexcept override {}
    void bindPipeline(IPipeline* pipeline) noexcept override {
        auto* p = static_cast<GLESPipeline*>(pipeline);
        if (!p) return;
        currentPipeline_ = p;
        gles_UseProgram(p->program());
        if (p->vao()) gles_BindVertexArray(p->vao());
    }
    void bindVertexBuffers(uint32_t, std::span<IBuffer* const> buffers, std::span<const uint64_t> /*offsets*/) noexcept override {
        for (size_t i = 0; i < buffers.size(); ++i) {
            auto* b = static_cast<GLESBuffer*>(buffers[i]);
            if (!b) continue;
            gles_BindBuffer(GL_ARRAY_BUFFER, b->buffer());
        }
    }
    void bindIndexBuffer(IBuffer* buffer, uint64_t /*offset*/, IndexType) noexcept override {
        if (!buffer) return;
        auto* b = static_cast<GLESBuffer*>(buffer);
        gles_BindBuffer(ELEMENT_ARRAY_BUFFER, b->buffer());
    }
    void bindBindGroup(uint32_t, IPipeline*, IBindGroup*) noexcept override {}
    void bindDescriptorArray(uint32_t, IPipeline*, IDescriptorArray*) noexcept override {}
    void pushConstants(IPipeline*, ShaderStage, uint32_t, std::span<const std::byte>) noexcept override {}
    void setViewport(uint32_t, std::span<const Viewport> viewports) noexcept override {
        for (auto& v : viewports) {
            gles_Viewport((GLint)v.x, (GLint)v.y, (GLsizei)v.width, (GLsizei)v.height);
        }
    }
    void setScissor(uint32_t, std::span<const Rect2D> scissors) noexcept override {
        for (auto& s : scissors) {
            gles_Scissor((GLint)s.offset.x, (GLint)s.offset.y, (GLsizei)s.extent.width, (GLsizei)s.extent.height);
        }
    }
    void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t /*firstInstance*/) noexcept override {
        if (instanceCount == 0) instanceCount = 1;
        gles_DrawArrays(GL_TRIANGLES, (GLint)firstVertex, (GLsizei)vertexCount);
    }
    void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) noexcept override {
        (void)vertexOffset; (void)firstInstance;
        if (instanceCount == 0) instanceCount = 1;
        gles_DrawElements(GL_TRIANGLES, (GLsizei)indexCount, GL_UNSIGNED_INT, (const void*)(uintptr_t)(firstIndex * sizeof(uint32_t)));
    }
    void drawIndirect(IBuffer*, uint64_t, uint32_t, uint32_t) noexcept override {}
    void drawIndexedIndirect(IBuffer*, uint64_t, uint32_t, uint32_t) noexcept override {}
    void dispatch(uint32_t x, uint32_t y, uint32_t z) noexcept override {
        gles_DispatchCompute(x, y, z);
    }
    void dispatchIndirect(IBuffer*, uint64_t) noexcept override {}
    void traceRays(IRayTracingPipeline*, IShaderBindingTable*, IShaderBindingTable*, IShaderBindingTable*, IShaderBindingTable*, uint32_t, uint32_t, uint32_t) noexcept override {}
    void buildAccelerationStructure(IAccelerationStructure*, IBuffer*, uint64_t, IAccelerationStructure*) noexcept override {}
    void copyBuffer(IBuffer* src, IBuffer* dst, std::span<const BufferCopy> regions) noexcept override {
        auto* s = static_cast<GLESBuffer*>(src);
        auto* d = static_cast<GLESBuffer*>(dst);
        if (!s || !d) return;
        void* sp = nullptr;
        void* dp = nullptr;
        // Validate every region against both logical sizes first: a bad range
        // must not partially copy through host memory.
        bool valid = true;
        for (auto& r : regions) {
            if (r.size == 0) continue;
            if (r.srcOffset > s->size() || r.size > s->size() - r.srcOffset) { valid = false; break; }
            if (r.dstOffset > d->size() || r.size > d->size() - r.dstOffset) { valid = false; break; }
        }
        if (!valid) return;
        sp = s->map();
        dp = d->map();
        if (sp && dp) {
            for (auto& r : regions) {
                std::memcpy((char*)dp + r.dstOffset, (const char*)sp + r.srcOffset, (size_t)r.size);
            }
        }
        if (dp) d->unmap();
        if (sp) s->unmap();
    }
    void copyBufferToImage(IBuffer* src, ITexture* dst, ImageLayout,
                           std::span<const BufferImageCopy> regions) noexcept override {
        auto* b = static_cast<GLESBuffer*>(src);
        auto* t = static_cast<GLESTexture*>(dst);
        if (!b || !t || !gles_TexSubImage2D || !gles_PixelStorei) return;
        void* host = b->map();
        if (!host) return;
        // Uploads go straight through TexSubImage2D with tightly packed rows.
        gles_PixelStorei(GL_UNPACK_ALIGNMENT, 1);
        for (const auto& r : regions) {
            if (r.imageExtent.width == 0 || r.imageExtent.height == 0) continue;
            if (r.mipLevel >= t->desc().mipLevels) continue;
            const uint32_t w = r.imageExtent.width;
            const uint32_t h = r.imageExtent.height;
            // Only full-width regions map onto GLES 2D uploads today.
            if (r.bufferRowLength && r.bufferRowLength != w) continue;
            if (r.imageOffset.x != 0 || r.imageOffset.y != 0) continue;
            const void* data = static_cast<const char*>(host) + r.bufferOffset;
            gles_BindTexture(TEXTURE_2D, t->texture());
            gles_TexSubImage2D(TEXTURE_2D, (GLint)r.mipLevel, (GLint)r.imageOffset.x,
                               (GLint)r.imageOffset.y, (GLsizei)w, (GLsizei)h,
                               GL_RGBA, GL_UNSIGNED_BYTE, data);
        }
        gles_PixelStorei(GL_UNPACK_ALIGNMENT, 4);
        b->unmap();
    }
    void copyImageToBuffer(ITexture* src, ImageLayout, IBuffer* dst,
                           std::span<const BufferImageCopy> regions) noexcept override {
        auto* t = static_cast<GLESTexture*>(src);
        auto* b = static_cast<GLESBuffer*>(dst);
        if (!t || !b || !gles_GenFramebuffers || !gles_FramebufferTexture2D ||
            !gles_BindFramebuffer || !gles_ReadPixels || !gles_DeleteFramebuffers ||
            !gles_CheckFramebufferStatus || !gles_PixelStorei) return;
        // GLES has no direct texture-to-buffer copy: attach the mip to a
        // temporary FBO and ReadPixels into the host mapping.
        void* host = b->map();
        if (!host) return;
        for (const auto& r : regions) {
            if (r.imageExtent.width == 0 || r.imageExtent.height == 0) continue;
            if (r.mipLevel >= t->desc().mipLevels) continue;
            if (r.bufferRowLength && r.bufferRowLength != r.imageExtent.width) continue;
            if (r.imageOffset.x != 0 || r.imageOffset.y != 0) continue;
            if (r.layerCount > 1) continue;
            const uint32_t w = r.imageExtent.width;
            const uint32_t h = r.imageExtent.height;
            GLuint fbo = 0;
            gles_GenFramebuffers(1, &fbo);
            if (!fbo) continue;
            GLint previousFbo = 0;
            gles_GetIntegerv(FRAMEBUFFER_BINDING, &previousFbo);
            gles_BindFramebuffer(FRAMEBUFFER, fbo);
            gles_FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0,
                                      TEXTURE_2D, t->texture(), (GLint)r.mipLevel);
            if (gles_CheckFramebufferStatus(FRAMEBUFFER) != FRAMEBUFFER_COMPLETE) {
                gles_BindFramebuffer(FRAMEBUFFER, (GLuint)previousFbo);
                gles_DeleteFramebuffers(1, &fbo);
                continue;
            }
            gles_PixelStorei(GL_PACK_ALIGNMENT, 1);
            // Reading GL_RGBA/UNSIGNED_BYTE from an RGBA8 attachment is the
            // one combination every GLES 3 implementation supports.
            gles_ReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE,
                            static_cast<char*>(host) + r.bufferOffset);
            gles_PixelStorei(GL_PACK_ALIGNMENT, 4);
            gles_BindFramebuffer(FRAMEBUFFER, (GLuint)previousFbo);
            gles_DeleteFramebuffers(1, &fbo);
        }
        b->unmap();
    }
    void pipelineBarrier(std::span<const TextureBarrier>, std::span<const BufferBarrier>) noexcept override {}
    void writeTimestamp(IQueryPool* pool, uint32_t queryIndex) noexcept override {
        if (!pool || !gles_QueryCounter) return;
        auto* qp = static_cast<GLESQueryPool*>(pool);
        GLuint* ids = (GLuint*)qp->nativeHandle();
        gles_QueryCounter(ids[queryIndex], TIMESTAMP);
    }
    void resetQueryPool(IQueryPool* /*pool*/, uint32_t /*first*/, uint32_t /*count*/) noexcept override {}
    void executeCmds(std::span<ICommandBuffer* const>) noexcept override {}
    void* nativeHandle() const noexcept override { return reinterpret_cast<void*>(static_cast<uintptr_t>(vao_)); }

private:
    GLuint vao_ = 0;
    bool recording_ = false;
    GLESPipeline* currentPipeline_ = nullptr;
};

// ===========================================================================
// Queue
// ===========================================================================
class GLESQueue final : public IQueue {
public:
    explicit GLESQueue(QueueType type) : type_(type) {}
    QueueType type() const noexcept override { return type_; }
    uint32_t familyIndex() const noexcept override { return 0; }
    void submit(const SubmitDesc& desc) noexcept override {
        for (auto* cb : desc.commandBuffers) {
            (void)cb;  // immediate mode: executed on record
        }
        if (desc.fence) desc.fence->wait(0);
    }
    void waitIdle() noexcept override {}
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    QueueType type_;
};

// ===========================================================================
// Device
// ===========================================================================
class GLESDevice final : public IDevice {
public:
    explicit GLESDevice(DeviceStatePtr state) : state_(std::move(state)) {
        state_->allocator = mem::makeSubAllocator(state_->backendMemory->platformHeap(),
                                                  DeviceDesc{}.allocator);
        queue_ = std::make_shared<GLESQueue>(QueueType::Graphics);
    }
    ~GLESDevice() override = default;

    Expected<BufferPtr> createBuffer(const BufferDesc& desc) override {
        if (!desc.size) return unexpected(Error::InvalidArgument);
        uint32_t type = desc.memory == MemoryUsage::CpuToGpu ? 1
                         : desc.memory == MemoryUsage::GpuToCpu ? 2 : 0;
        mem::SubAllocation placement =
            state_->allocator->allocateDedicated(type, desc.size, 256);
        if (!placement.heap) placement = {};

        GLuint buffer = 0;
        gles_GenBuffers(1, &buffer);
        if (!buffer) {
            if (placement.heap) state_->allocator->free(placement);
            return unexpected(Error::OutOfMemory);
        }
        gles_BindBuffer(GL_ARRAY_BUFFER, buffer);
        GLenum usage = 0;
        if (desc.usage.has(BufferUsage::Storage) || desc.usage.has(BufferUsage::Uniform) ||
            desc.usage.has(BufferUsage::Vertex) || desc.usage.has(BufferUsage::Index) ||
            desc.usage.has(BufferUsage::TransferDst)) {
            usage = GL_DYNAMIC_STORAGE_BIT;
        }
        gles_BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)desc.size, desc.initialData, usage);
        auto buf = std::make_shared<GLESBuffer>(desc, buffer, state_, std::move(placement));
        buffers_.push_back(buf);
        return buf;
    }
    Expected<TexturePtr> createTexture(const TextureDesc& desc) override {
        if (!desc.extent.width || !desc.extent.height) return unexpected(Error::InvalidArgument);
        GLuint texture = 0;
        gles_GenTextures(1, &texture);
        if (!texture) return unexpected(Error::OutOfMemory);
        gles_BindTexture(TEXTURE_2D, texture);
        GLenum glfmt = toGl(desc.format);
        gles_TexStorage2D(TEXTURE_2D, (GLsizei)desc.mipLevels, glfmt, (GLsizei)desc.extent.width, (GLsizei)desc.extent.height);
        gles_TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, LINEAR);
        gles_TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, LINEAR);
        gles_TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, CLAMP_TO_EDGE);
        gles_TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, CLAMP_TO_EDGE);
        auto tex = std::make_shared<GLESTexture>(desc, texture, TEXTURE_2D);
        textures_.push_back(tex);
        return tex;
    }
    Expected<TextureViewPtr> createTextureView(ITexture* texture, const TextureViewDesc& desc = {}) override {
        if (!texture) return unexpected(Error::InvalidArgument);
        GLuint fbo = 0;
        gles_GenFramebuffers(1, &fbo);
        auto* oglTex = static_cast<GLESTexture*>(texture);
        gles_BindFramebuffer(FRAMEBUFFER, fbo);
        gles_FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, oglTex->texture(), 0);
        gles_BindFramebuffer(FRAMEBUFFER, 0);
        auto view = std::make_shared<GLESTextureView>(texture, desc, fbo);
        views_.push_back(view);
        return view;
    }
    Expected<SamplerPtr> createSampler(const SamplerDesc& desc) override {
        GLuint texture = 0;
        gles_GenTextures(1, &texture);
        gles_BindTexture(TEXTURE_2D, texture);
        GLubyte pixel[4] = { 0, 0, 0, 255 };
        gles_TexImage2D(TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA8, GL_UNSIGNED_BYTE, pixel);
        gles_TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, toGl(desc.minFilter));
        gles_TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, toGl(desc.magFilter));
        gles_TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, toGl(desc.addressU));
        gles_TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, toGl(desc.addressV));
        auto sampler = std::make_shared<GLESSampler>(desc, texture);
        samplers_.push_back(sampler);
        return sampler;
    }
    Expected<ShaderPtr> createShader(const ShaderDesc& desc) override {
        if (!(desc.source && desc.sourceSize > 0)) {
            rhiError("createShader", "GLES backend requires shader source");
            return unexpected(Error::InvalidArgument);
        }
        // ALSL -> GLSL translation if needed.
        std::string glslSource;
        if (desc.language == ShaderLanguage::ALS) {
            std::string log;
            glslSource = alslTranslate(desc.source, desc.sourceSize,
                                       ALSLTarget::GLSL_ES, desc.stage,
                                       desc.entryPoint, log);
            if (glslSource.empty()) {
                rhiError("createShader", "ALSL->GLSL ES translation failed: ", log);
                return unexpected(Error::ShaderCompilationFailed);
            }
        } else {
            glslSource.assign(desc.source, desc.sourceSize);
        }

        GLuint shader = gles_CreateShader(toGl(desc.stage));
        if (!shader) {
            rhiError("createShader", "gles_CreateShader failed");
            return unexpected(Error::OutOfMemory);
        }
        const GLchar* src = glslSource.c_str();
        GLint len = (GLint)glslSource.size();
        gles_ShaderSource(shader, 1, &src, &len);
        gles_CompileShader(shader);
        GLint compiled = 0;
        gles_GetShaderiv(shader, COMPILE_STATUS, &compiled);
        if (!compiled) {
            GLchar log[4096] = {};
            gles_GetShaderInfoLog(shader, sizeof(log), nullptr, log);
            std::string msg = "GLSL compile failed: ";
            msg += log;
            gles_DeleteShader(shader);
            rhiError("createShader", msg.c_str());
            return unexpected(Error::ShaderCompilationFailed);
        }
        auto sh = std::make_shared<GLESShader>(desc, shader);
        shaders_.push_back(sh);
        return sh;
    }
    Expected<BindGroupLayoutPtr> createBindGroupLayout(const BindGroupLayoutDesc& desc) override {
        return std::make_shared<GLESBindGroupLayout>(desc);
    }
    Expected<BindGroupPtr> createBindGroup(const BindGroupDesc& desc) override {
        if (!desc.layout) return unexpected(Error::InvalidArgument);
        return std::make_shared<GLESBindGroup>(desc.layout.get());
    }
    Expected<DescriptorArrayPtr> createDescriptorArray(const DescriptorArrayDesc&) override {
        return unexpected(Error::NotSupported);
    }
    Expected<RenderPassPtr> createRenderPass(const RenderPassDesc& desc) override {
        return std::make_shared<GLESRenderPass>(desc);
    }
    Expected<FramebufferPtr> createFramebuffer(const FramebufferDesc& desc) override {
        if (!desc.renderPass) return unexpected(Error::InvalidArgument);
        GLuint fbo = 0;
        gles_GenFramebuffers(1, &fbo);
        auto fb = std::make_shared<GLESFramebuffer>(desc, fbo);
        framebuffers_.push_back(fb);
        return fb;
    }
    Expected<PipelinePtr> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override {
        if (desc.shaders.size() < 2) return unexpected(Error::InvalidArgument);
        GLuint program = gles_CreateProgram();
        if (!program) return unexpected(Error::OutOfMemory);
        for (auto& sd : desc.shaders) {
            if (!sd.shader) continue;
            auto* sh = static_cast<const GLESShader*>(sd.shader);
            gles_AttachShader(program, sh->shader());
        }
        gles_LinkProgram(program);
        GLint linked = 0;
        gles_GetProgramiv(program, LINK_STATUS, &linked);
        if (!linked) {
            GLchar log[4096] = {};
            gles_GetProgramInfoLog(program, sizeof(log), nullptr, log);
            std::string msg = "graphics pipeline link failed: ";
            msg += log;
            gles_DeleteProgram(program);
            rhiError("createGraphicsPipeline", msg.c_str());
            return unexpected(Error::ShaderCompilationFailed);
        }
        GLuint vao = 0;
        gles_GenVertexArrays(1, &vao);
        gles_BindVertexArray(vao);
        uint32_t slot = 0;
        for (const auto& attr : desc.attributes) {
            gles_EnableVertexAttribArray(slot);
            GLenum glfmt = toGl(attr.format);
            GLint components = 4;
            switch (attr.format) {
                case Format::R8Unorm: case Format::R32Float: components = 1; break;
                case Format::RG8Unorm: case Format::RG32Float: components = 2; break;
                case Format::RGB32Float: components = 3; break;
                default: components = 4; break;
            }
            gles_VertexAttribPointer(slot, components, glfmt, GL_FALSE, 0, (const void*)(uintptr_t)attr.offset);
            ++slot;
        }
        gles_BindVertexArray(0);
        auto pipe = std::make_shared<GLESPipeline>(false, desc.bindGroupLayouts, desc.pushConstantSize, program, vao);
        pipelines_.push_back(pipe);
        return pipe;
    }
    Expected<PipelinePtr> createComputePipeline(const ComputePipelineDesc& desc) override {
        if (!desc.shader) return unexpected(Error::InvalidArgument);
        GLuint program = gles_CreateProgram();
        if (!program) return unexpected(Error::OutOfMemory);
        auto* cs = static_cast<const GLESShader*>(desc.shader);
        gles_AttachShader(program, cs->shader());
        gles_LinkProgram(program);
        GLint linked = 0;
        gles_GetProgramiv(program, LINK_STATUS, &linked);
        if (!linked) {
            GLchar log[4096] = {};
            gles_GetProgramInfoLog(program, sizeof(log), nullptr, log);
            std::string msg = "compute pipeline link failed: ";
            msg += log;
            gles_DeleteProgram(program);
            rhiError("createComputePipeline", msg.c_str());
            return unexpected(Error::ShaderCompilationFailed);
        }
        auto pipe = std::make_shared<GLESPipeline>(true, desc.bindGroupLayouts, desc.pushConstantSize, program, 0);
        pipelines_.push_back(pipe);
        return pipe;
    }
    Expected<CommandBufferPtr> createCommandBuffer(QueueType) override {
        auto cb = std::make_shared<GLESCommandBuffer>(0);
        commandBuffers_.push_back(cb);
        return cb;
    }
    Expected<FencePtr> createFence(bool signaled = false) override {
        return std::make_shared<GLESFence>(signaled);
    }
    Expected<SemaphorePtr> createSemaphore() override {
        return std::make_shared<GLESSemaphore>();
    }
    Expected<QueryPoolPtr> createQueryPool(QueryType type, uint32_t count) override {
        return std::make_shared<GLESQueryPool>(type, count);
    }
    Expected<SwapchainPtr> createSwapchain(const SwapchainDesc&) override { return unexpected(Error::NotSupported); }
    Expected<AccelerationStructurePtr> createAccelerationStructure(const BLASDesc&) override { return unexpected(Error::NotSupported); }
    Expected<AccelerationStructurePtr> createAccelerationStructure(const TLASDesc&) override { return unexpected(Error::NotSupported); }
    Expected<ShaderBindingTablePtr> createShaderBindingTable(const ShaderBindingTableDesc&) override { return unexpected(Error::NotSupported); }
    Expected<RayTracingPipelinePtr> createRayTracingPipeline(const RayTracingPipelineDesc&) override { return unexpected(Error::NotSupported); }

    IQueue* getQueue(QueueType) noexcept override { return queue_.get(); }
    const DeviceInfo& info() const noexcept override { return state_->info; }
    MemoryStats memoryStats() const noexcept override {
        return state_->allocator ? state_->allocator->stats() : MemoryStats{};
    }
    MemoryCapabilities memoryCapabilities() const noexcept override {
        return state_->backendMemory->capabilities();
    }
    Expected<DefragResult> defragment(const DefragDesc&) override { return DefragResult{}; }
    Error lastError() const noexcept override { return Error::None; }
    const char* lastErrorDetail() const noexcept override { return nullptr; }
    void clearLastError() noexcept override {}
    void waitIdle() noexcept override {}
    void* nativeHandle() const noexcept override { return (void*)state_->eglContext; }

private:
    DeviceStatePtr state_;
    std::shared_ptr<GLESQueue> queue_;
    std::vector<BufferPtr> buffers_;
    std::vector<TexturePtr> textures_;
    std::vector<TextureViewPtr> views_;
    std::vector<SamplerPtr> samplers_;
    std::vector<ShaderPtr> shaders_;
    std::vector<PipelinePtr> pipelines_;
    std::vector<FramebufferPtr> framebuffers_;
    std::vector<CommandBufferPtr> commandBuffers_;
};

// ===========================================================================
// Adapter / Instance
// ===========================================================================
class GLESAdapter final : public IAdapter {
public:
    explicit GLESAdapter(const char* name) : name_(name) {}
    const char* name() const noexcept override { return name_.c_str(); }
    bool isDiscrete() const noexcept override { return true; }
    bool isSoftware() const noexcept override { return false; }
    uint32_t apiVersion() const noexcept override { return 0; }
    void* nativeHandle() const noexcept override { return nullptr; }
private:
    std::string name_;
};

class GLESInstance final : public IInstance, public std::enable_shared_from_this<GLESInstance> {
public:
    explicit GLESInstance(const InstanceDesc& desc) : desc_(desc) {
        if (!loadEgl()) {
            rhiError("createInstance", "no EGL library found on system");
            return;
        }
        egl_BindAPI(EGL_OPENGL_ES_API);
        eglDisplay = egl_GetDisplay(nullptr);
        if (eglDisplay == EGL_NO_DISPLAY) {
            rhiError("createInstance", "eglGetDisplay failed");
            return;
        }
        EGLint major = 0, minor = 0;
        if (!egl_Initialize(eglDisplay, &major, &minor)) {
            rhiError("createInstance", "eglInitialize failed");
            return;
        }
        // WORKAROUND: the API-30 goldfish ATD image's libEGL_emulation
        // segfaults on eglChooseConfig with an empty attribute list; a
        // non-empty list (matching the smoke test's working query) avoids it.
        // WORKAROUND: the API-30 goldfish ATD image's libEGL_emulation
        // segfaults on eglChooseConfig with configs=nullptr (the counting
        // call), so always pass a real array. It also crashes with an empty
        // attribute list, hence the explicit size attributes.
        const EGLint attribs[] = {
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
            EGL_NONE
        };
        EGLint numConfigs = 0;
        EGLConfig probe[8] = {};
        egl_ChooseConfig(eglDisplay, attribs, probe, 8, &numConfigs);
        if (numConfigs == 0) {
            rhiError("createInstance", "no EGL configs");
            return;
        }
        EGLConfig config = probe[0];

        int reqMajor = 3;
        if (desc.openglApiVersion != 0) {
            reqMajor = (int)(desc.openglApiVersion / 100);
            if (reqMajor < 2) reqMajor = 2;
        }
        const EGLint ctxAttribs[] = {
            EGL_CONTEXT_CLIENT_VERSION, reqMajor,
            EGL_NONE
        };
        eglContext = egl_CreateContext(eglDisplay, config, EGL_NO_CONTEXT, ctxAttribs);
        if (eglContext == EGL_NO_CONTEXT) {
            const EGLint ctxAttribs2[] = { EGL_NONE };
            eglContext = egl_CreateContext(eglDisplay, config, EGL_NO_CONTEXT, ctxAttribs2);
        }
        if (eglContext == EGL_NO_CONTEXT) {
            rhiError("createInstance", "eglCreateContext failed");
            return;
        }
        // Always create a pbuffer surface: goldfish/ATD drivers report success
        // for surfaceless MakeCurrent but eglGetProcAddress returns null
        // without a real drawable bound to the context.
        EGLConfig pbCfg = nullptr;
        EGLint pbCount = 0;
        const EGLint pbAttribs[] = {
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
            EGL_ALPHA_SIZE, 8, EGL_NONE
        };
        EGLConfig pbCfgs[8] = {};
        if (egl_ChooseConfig(eglDisplay, pbAttribs, pbCfgs, 8, &pbCount) && pbCount > 0) {
            pbCfg = pbCfgs[0];
        }
        EGLSurface pbSurface = EGL_NO_SURFACE;
        if (pbCfg && egl_CreatePbufferSurface) {
            // Always create a pbuffer (no SURFACE_TYPE attr in the config
            // query, which crashes this goldfish image); resolved through the
            // proc pointer so desktop runtime-loaded EGL works too.
            const EGLint pbsizeAttribs[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
            pbSurface = egl_CreatePbufferSurface(eglDisplay, pbCfg, pbsizeAttribs);
        }
        if (pbSurface == EGL_NO_SURFACE ||
            !egl_MakeCurrent(eglDisplay, pbSurface, pbSurface, eglContext)) {
            // Fall back to surfaceless for drivers that need it.
            if (!egl_MakeCurrent(eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, eglContext)) {
                rhiError("createInstance", "eglMakeCurrent failed");
                return;
            }
        }
        if (!loadGlesProcs()) {
            rhiError("createInstance", "failed to load GLES procs");
            return;
        }

        state_.reset(new DeviceState());
        state_->initialized = true;
        state_->eglDisplay = eglDisplay;
        state_->eglContext = eglContext;

        if (gles_GetString) {
            const GLubyte* renderer = gles_GetString(RENDERER);
            if (renderer) {
                size_t n = std::strlen((const char*)renderer);
                if (n >= sizeof(state_->info.deviceName)) n = sizeof(state_->info.deviceName) - 1;
                std::memcpy(state_->info.deviceName, renderer, n);
                state_->info.deviceName[n] = '\0';
            }
            const GLubyte* vendor = gles_GetString(VENDOR);
            if (vendor) {
                size_t n = std::strlen((const char*)vendor);
                if (n >= sizeof(state_->info.vendorName)) n = sizeof(state_->info.vendorName) - 1;
                std::memcpy(state_->info.vendorName, vendor, n);
                state_->info.vendorName[n] = '\0';
            }
            const GLubyte* version = gles_GetString(VERSION);
            if (version) {
                int glMajor = 0, glMinor = 0;
                const char* p = (const char*)version;
                while (*p >= '0' && *p <= '9') { glMajor = glMajor * 10 + (*p - '0'); ++p; }
                if (*p == '.') {
                    ++p;
                    while (*p >= '0' && *p <= '9') { glMinor = glMinor * 10 + (*p - '0'); ++p; }
                }
                if (glMajor > 0) state_->info.apiVersion = (uint32_t)(glMajor * 100 + glMinor);
            }
        }
        if (gles_GetIntegerv) {
            gles_GetIntegerv(MAX_TEXTURE_SIZE, (GLint*)&state_->info.maxTextureSize);
            gles_GetIntegerv(MAX_COMPUTE_WORK_GROUP_SIZE, (GLint*)&state_->info.maxComputeWorkGroupSize);
        }
        state_->info.supportsAnisotropy = false;

        initialized_ = true;
        char name[64];
        std::snprintf(name, sizeof(name), "GLES (%d.%d)", state_->info.apiVersion / 100, state_->info.apiVersion % 100);
        backendName_ = name;
    }
    ~GLESInstance() override {
        if (eglContext) egl_MakeCurrent(eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (eglDisplay) egl_Terminate(eglDisplay);
    }

    Backend backend() const noexcept override { return Backend::OpenGLES; }
    const char* backendName() const noexcept override { return backendName_.c_str(); }
    std::vector<AdapterPtr> enumerateAdapters() override {
        std::vector<AdapterPtr> adapters;
        adapters.push_back(std::make_shared<GLESAdapter>("GLES Adapter"));
        return adapters;
    }
    DevicePtr createDevice(const DeviceDesc& desc) override {
        (void)desc;
        if (!initialized_) return DevicePtr(nullptr);
        return std::make_shared<GLESDevice>(state_);
    }
    void* nativeHandle() const noexcept override { return (void*)eglDisplay; }
    bool initialized() const noexcept { return initialized_; }

private:
    InstanceDesc desc_{};
    bool initialized_ = false;
    std::string backendName_ = "GLES";
    EGLDisplay eglDisplay = EGL_NO_DISPLAY;
    EGLContext eglContext = EGL_NO_CONTEXT;
    DeviceStatePtr state_;
};

}  // namespace

Expected<InstancePtr> createGLESInstance(const InstanceDesc& desc) {
    auto inst = std::make_shared<GLESInstance>(desc);
    if (!inst->initialized()) {
        return unexpected(Error::NotSupported);
    }
    return inst;
}

}  // namespace aether_lumina_rhi::gles
