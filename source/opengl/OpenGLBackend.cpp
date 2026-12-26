// Copyright (c) 2026 bgzsdzzl
// OpenGL backend implementation (OpenGL 4.5 core profile).
// Uses WGL on Windows / GLX on Linux for context creation.
// Shader source: ALSL (unified) translated to GLSL via ALSLTranslator, then
// compiled with the OpenGL shading-language compiler built into the driver.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include <GL/gl.h>
#include <GL/glext.h>
#if defined(_WIN32)
#include <GL/wglext.h>
#else
// <GL/glx.h> pulls in X11 headers whose macros (None/True/False/Always)
// clash with project enumerators; declare the one GLX entry point used here
// directly (it is exported by libGL, not libOpenGL).
extern "C" void (*glXGetProcAddressARB(const unsigned char* procName))(void);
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
#include <vector>

#include <aether_lumina_rhi/Core.h>
#include <aether_lumina_rhi/HighLevel.h>
#include <aether_lumina_rhi/ALSL.h>
#include <aether_lumina_rhi/Memory.h>

#include "OpenGLMemory.h"
#include "memory/MemoryAllocator.h"
#include "memory/MemoryTypes.h"

using namespace aether_lumina_rhi;

namespace aether_lumina_rhi::opengl {
namespace {

// ===========================================================================
// OpenGL function-pointer loading (dependency-free, no GLEW/glad)
// ===========================================================================

#if defined(_WIN32)
typedef PROC(WINAPI *wglGetProcAddress_t)(LPCSTR);
typedef BOOL(WINAPI *wglChoosePixelFormatARB_t)(HDC, const int*, const FLOAT*,
                                                UINT, int*, UINT*);
typedef HGLRC(WINAPI *wglCreateContextAttribsARB_t)(HDC, HGLRC, const int*);
typedef int(WINAPI *wglGetSwapIntervalEXT_t)();
typedef BOOL(WINAPI *wglSwapIntervalEXT_t)(int);

// WGL extension function pointers (loaded once per instance).
static wglChoosePixelFormatARB_t wglChoosePixelFormatARB_fn = nullptr;
static wglCreateContextAttribsARB_t wglCreateContextAttribsARB_fn = nullptr;
#endif

template <typename T>
static T glProc(const char* name) noexcept {
#if defined(_WIN32)
    auto p = (T)wglGetProcAddress(name);
    if (!p) {
        HMODULE h = GetModuleHandleA("opengl32.dll");
        if (h) p = (T)GetProcAddress(h, name);
    }
    return p;
#else
    return (T)glXGetProcAddressARB((const GLubyte*)name);
#endif
}

// Raw loader returning void* (avoids template-return-type deduction issues in macros).
static void* glProcRaw(const char* name) noexcept {
#if defined(_WIN32)
    auto p = (void*)wglGetProcAddress(name);
    if (!p) {
        HMODULE h = GetModuleHandleA("opengl32.dll");
        if (h) p = (void*)GetProcAddress(h, name);
    }
    return p;
#else
    return (void*)glXGetProcAddressARB((const GLubyte*)name);
#endif
}

// Core function pointers we actually use. Declared via a macro list so the
// declaration and loading stay in sync.
#define RHI_OGL_PROCS(V)                                                  \
    V(void, Enable, (GLenum cap))                                         \
    V(void, Disable, (GLenum cap))                                        \
    V(void, Finish, (void))                                               \
    V(void, ClearDepth, (GLdouble depth))                                 \
    V(void, ClearStencil, (GLint s))                                      \
    V(void, CullFace, (GLenum mode))                                      \
    V(void, FrontFace, (GLenum mode))                                     \
    V(void, PolygonMode, (GLenum face, GLenum mode))                      \
    V(void, LineWidth, (GLfloat width))                                   \
    V(void, DepthFunc, (GLenum func))                                     \
    V(void, DepthMask, (GLboolean flag))                                  \
    V(void, BlendFuncSeparate, (GLenum srcRGB, GLenum dstRGB,             \
                                GLenum srcAlpha, GLenum dstAlpha))        \
    V(void, BlendEquationSeparate, (GLenum modeRGB, GLenum modeAlpha))    \
    V(void, BlendColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a))     \
    V(void, ColorMask, (GLboolean r, GLboolean g, GLboolean b,            \
                        GLboolean a))                                     \
    V(void, Viewport, (GLint x, GLint y, GLsizei w, GLsizei h))           \
    V(void, Scissor, (GLint x, GLint y, GLsizei w, GLsizei h))            \
    V(void, UseProgram, (GLuint program))                                 \
    V(void, BindVertexArray, (GLuint vao))                                \
    V(void, BindBuffer, (GLenum target, GLuint buffer))                   \
    V(void, BindBufferBase, (GLenum target, GLuint index, GLuint buffer)) \
    V(void, BindBufferRange, (GLenum target, GLuint index, GLuint buffer, \
                              GLintptr offset, GLsizeiptr size))          \
    V(void, BindTextures, (GLuint first, GLsizei count,                   \
                           const GLuint* textures))                       \
    V(void, BindSamplers, (GLuint first, GLsizei count,                   \
                           const GLuint* samplers))                       \
    V(void, BindImageTextures, (GLuint first, GLsizei count,              \
                                const GLuint* textures))                  \
    /* Buffers */                                                          \
    V(void, CreateBuffers, (GLsizei n, GLuint* buffers))                  \
    V(void, NamedBufferStorage, (GLuint buffer, GLsizeiptr size,          \
                                 const void* data, GLbitfield flags))     \
    V(void, NamedBufferSubData, (GLuint buffer, GLintptr offset,          \
                                 GLsizeiptr size, const void* data))      \
    V(void*, MapNamedBufferRange, (GLuint buffer, GLintptr offset,        \
                                   GLsizeiptr length, GLbitfield access)) \
    V(GLboolean, UnmapNamedBuffer, (GLuint buffer))                       \
    V(void, DeleteBuffers, (GLsizei n, const GLuint* buffers))            \
    /* Textures */                                                         \
    V(void, CreateTextures, (GLenum target, GLsizei n, GLuint* textures)) \
    V(void, TextureStorage2D, (GLuint texture, GLsizei levels,            \
                               GLenum internalformat, GLsizei width,      \
                               GLsizei height))                           \
    V(void, TextureStorage3D, (GLuint texture, GLsizei levels,            \
                               GLenum internalformat, GLsizei width,      \
                               GLsizei height, GLsizei depth))            \
    V(void, TextureSubImage2D, (GLuint texture, GLint level,              \
                                GLint xoffset, GLint yoffset,             \
                                GLsizei width, GLsizei height,            \
                                GLenum format, GLenum type,               \
                                const void* pixels))                      \
    V(void, GenerateTextureMipmap, (GLuint texture))                      \
    V(void, DeleteTextures, (GLsizei n, const GLuint* textures))          \
    /* Texture views */                                                    \
    V(void, CreateTextureViews, (GLuint texture, GLenum target,           \
                                 GLuint numViews, GLuint* views))         \
    /* Samplers */                                                         \
    V(void, CreateSamplers, (GLsizei n, GLuint* samplers))                \
    V(void, SamplerParameteri, (GLuint sampler, GLenum pname, GLint param))\
    V(void, SamplerParameterf, (GLuint sampler, GLenum pname,              \
                                GLfloat param))                           \
    V(void, DeleteSamplers, (GLsizei n, const GLuint* samplers))          \
    /* Shaders / programs */                                               \
    V(GLuint, CreateShader, (GLenum type))                                \
    V(void, ShaderSource, (GLuint shader, GLsizei count,                  \
                           const GLchar* const* string,                   \
                           const GLint* length))                          \
    V(void, CompileShader, (GLuint shader))                               \
    V(void, GetShaderiv, (GLuint shader, GLenum pname, GLint* params))    \
    V(void, GetShaderInfoLog, (GLuint shader, GLsizei bufSize,            \
                               GLsizei* length, GLchar* infoLog))         \
    V(GLuint, CreateProgram, (void))                                      \
    V(void, AttachShader, (GLuint program, GLuint shader))                \
    V(void, LinkProgram, (GLuint program))                                \
    V(void, GetProgramiv, (GLuint program, GLenum pname, GLint* params))  \
    V(void, GetProgramInfoLog, (GLuint program, GLsizei bufSize,          \
                                GLsizei* length, GLchar* infoLog))        \
    V(void, DeleteShader, (GLuint shader))                                \
    V(void, DeleteProgram, (GLuint program))                              \
    /* Vertex input */                                                     \
    V(void, CreateVertexArrays, (GLsizei n, GLuint* arrays))              \
    V(void, VertexArrayAttribBinding, (GLuint vaobj, GLuint attribindex,   \
                                       GLuint bindingindex))              \
    V(void, VertexArrayAttribFormat, (GLuint vaobj, GLuint attribindex,    \
                                      GLint size, GLenum type,             \
                                      GLboolean normalized,                \
                                      GLuint relativeoffset))              \
    V(void, VertexArrayBindingDivisor, (GLuint vaobj, GLuint bindingindex, \
                                        GLuint divisor))                  \
    V(void, VertexArrayElementBuffer, (GLuint vaobj, GLuint buffer))      \
    V(void, EnableVertexArrayAttrib, (GLuint vaobj, GLuint attribindex))   \
    V(void, DisableVertexArrayAttrib, (GLuint vaobj, GLuint attribindex))  \
    V(void, DeleteVertexArrays, (GLsizei n, const GLuint* arrays))        \
    /* Draw / dispatch */                                                  \
    V(void, DrawArrays, (GLenum mode, GLint first, GLsizei count))        \
    V(void, DrawElements, (GLenum mode, GLsizei count, GLenum type,       \
                           const void* indices))                          \
    V(void, DrawArraysInstanced, (GLenum mode, GLint first, GLsizei count, \
                                  GLsizei instanceCount))                 \
    V(void, DrawElementsInstanced, (GLenum mode, GLsizei count,           \
                                    GLenum type, const void* indices,     \
                                    GLsizei instanceCount))               \
    V(void, DispatchCompute, (GLuint num_groups_x, GLuint num_groups_y,    \
                              GLuint num_groups_z))                       \
    /* Indirect draw / dispatch (reads from GL_DRAW_INDIRECT_BUFFER or      \
       GL_DISPATCH_INDIRECT_BUFFER binding) */                              \
    V(void, MultiDrawArraysIndirect, (GLenum mode, const void* indirect,   \
                                      GLsizei drawcount, GLsizei stride))  \
    V(void, MultiDrawElementsIndirect, (GLenum mode, GLenum type,          \
                                        const void* indirect,              \
                                        GLsizei drawcount, GLsizei stride))\
    V(void, DispatchComputeIndirect, (const void* indirect))               \
    /* Fences */                                                           \
    V(GLsync, FenceSync, (GLenum condition, GLbitfield flags))            \
    V(GLenum, ClientWaitSync, (GLsync sync, GLbitfield flags,             \
                               GLuint64 timeout))                         \
    V(void, DeleteSync, (GLsync sync))                                    \
    /* Queries */                                                          \
    V(void, GenQueries, (GLsizei n, GLuint* ids))                         \
    V(void, DeleteQueries, (GLsizei n, const GLuint* ids))                \
    V(void, BeginQuery, (GLenum target, GLuint id))                       \
    V(void, EndQuery, (GLenum target))                                    \
    V(void, QueryCounter, (GLuint id, GLenum target))                     \
    V(void, GetQueryObjectui64v, (GLuint id, GLenum pname,                \
                                  GLuint64* params))

#define RHI_OGL_DECL(ret, name, params) static ret(APIENTRY *gl_##name) params = nullptr;
RHI_OGL_PROCS(RHI_OGL_DECL)
#undef RHI_OGL_DECL

static bool loadGLProcs() noexcept {
#define RHI_OGL_LOAD(ret, name, params)                                       \
    do {                                                                      \
        gl_##name = (ret(*)params)glProcRaw(#name);                           \
        if (!gl_##name) return false;                                         \
    } while (0);
    RHI_OGL_PROCS(RHI_OGL_LOAD)
#undef RHI_OGL_LOAD
    return true;
}


#if defined(_WIN32)
static bool loadWglProcs(HDC hDC) noexcept {
    wglChoosePixelFormatARB_fn =
        (wglChoosePixelFormatARB_t)wglGetProcAddress("wglChoosePixelFormatARB");
    wglCreateContextAttribsARB_fn =
        (wglCreateContextAttribsARB_t)wglGetProcAddress(
            "wglCreateContextAttribsARB");
    return wglChoosePixelFormatARB_fn != nullptr &&
           wglCreateContextAttribsARB_fn != nullptr;
}
#endif

// ===========================================================================
// Enum conversions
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

static GLenum toGlGlType(Format f) noexcept {
    switch (f) {
        case Format::R8Unorm: case Format::RGBA8Unorm:
        case Format::RGBA8UnormSrgb: case Format::BGRA8Unorm:
        case Format::BGRA8UnormSrgb: return GL_UNSIGNED_BYTE;
        case Format::R32Float: case Format::RGBA32Float: return GL_FLOAT;
        default: return GL_UNSIGNED_BYTE;
    }
}

static GLenum toGl(Flags<BufferUsage> u) noexcept {
    GLenum g = 0;
    if (u.hasAll(BufferUsage::TransferDst | BufferUsage::Uniform |
                 BufferUsage::Vertex | BufferUsage::Index))
        g |= GL_DYNAMIC_STORAGE_BIT;
    if (u.has(BufferUsage::Storage)) g |= GL_DYNAMIC_STORAGE_BIT;
    if ((u & (BufferUsage::TransferDst | BufferUsage::Uniform |
              BufferUsage::Vertex | BufferUsage::Index | BufferUsage::Storage))
            .empty() &&
        u.has(BufferUsage::TransferSrc))
        g |= GL_MAP_READ_BIT;
    return g;
}

static GLenum toGl(ShaderStage s) noexcept {
    switch (s) {
        case ShaderStage::Vertex: return GL_VERTEX_SHADER;
        case ShaderStage::Fragment: return GL_FRAGMENT_SHADER;
        case ShaderStage::Compute: return GL_COMPUTE_SHADER;
        default: return GL_VERTEX_SHADER;
    }
}

static GLenum toGl(PrimitiveTopology t) noexcept {
    switch (t) {
        case PrimitiveTopology::TriangleList: return GL_TRIANGLES;
        case PrimitiveTopology::TriangleStrip: return GL_TRIANGLE_STRIP;
        case PrimitiveTopology::PointList: return GL_POINTS;
        case PrimitiveTopology::LineList: return GL_LINES;
        default: return GL_TRIANGLES;
    }
}

static GLenum toGl(CullMode c) noexcept {
    switch (c) {
        case CullMode::Back: return GL_BACK;
        case CullMode::Front: return GL_FRONT;
        case CullMode::FrontAndBack: return GL_FRONT_AND_BACK;
        default: return GL_BACK;
    }
}

static GLenum toGl(FrontFace f) noexcept {
    return f == FrontFace::Clockwise ? GL_CW : GL_CCW;
}

static GLenum toGl(CompareOp o) noexcept {
    switch (o) {
        case CompareOp::Never: return GL_NEVER;
        case CompareOp::Less: return GL_LESS;
        case CompareOp::Equal: return GL_EQUAL;
        case CompareOp::LessEqual: return GL_LEQUAL;
        case CompareOp::Greater: return GL_GREATER;
        case CompareOp::NotEqual: return GL_NOTEQUAL;
        case CompareOp::GreaterEqual: return GL_GEQUAL;
        default: return GL_ALWAYS;
    }
}

static GLenum toGl(StencilOp o) noexcept {
    switch (o) {
        case StencilOp::Keep: return GL_KEEP;
        case StencilOp::Zero: return GL_ZERO;
        case StencilOp::Replace: return GL_REPLACE;
        case StencilOp::IncrementSaturate: return GL_INCR;
        case StencilOp::DecrementSaturate: return GL_DECR;
        case StencilOp::Invert: return GL_INVERT;
        default: return GL_KEEP;
    }
}

static GLenum toGl(BlendFactor f) noexcept {
    switch (f) {
        case BlendFactor::Zero: return GL_ZERO;
        case BlendFactor::One: return GL_ONE;
        case BlendFactor::SrcColor: return GL_SRC_COLOR;
        case BlendFactor::OneMinusSrcColor: return GL_ONE_MINUS_SRC_COLOR;
        case BlendFactor::DstColor: return GL_DST_COLOR;
        case BlendFactor::OneMinusDstColor: return GL_ONE_MINUS_DST_COLOR;
        case BlendFactor::SrcAlpha: return GL_SRC_ALPHA;
        case BlendFactor::OneMinusSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
        case BlendFactor::DstAlpha: return GL_DST_ALPHA;
        case BlendFactor::OneMinusDstAlpha: return GL_ONE_MINUS_DST_ALPHA;
        case BlendFactor::ConstantColor: return GL_CONSTANT_COLOR;
        case BlendFactor::OneMinusConstantColor:
            return GL_ONE_MINUS_CONSTANT_COLOR;
        default: return GL_ONE;
    }
}

static GLenum toGl(BlendOp o) noexcept {
    switch (o) {
        case BlendOp::Add: return GL_FUNC_ADD;
        case BlendOp::Subtract: return GL_FUNC_SUBTRACT;
        case BlendOp::ReverseSubtract: return GL_FUNC_REVERSE_SUBTRACT;
        case BlendOp::Min: return GL_MIN;
        case BlendOp::Max: return GL_MAX;
        default: return GL_FUNC_ADD;
    }
}

static GLenum toGl(Filter f) noexcept {
    return f == Filter::Nearest ? GL_NEAREST : GL_LINEAR;
}

static GLenum toGl(AddressMode a) noexcept {
    switch (a) {
        case AddressMode::Repeat: return GL_REPEAT;
        case AddressMode::MirroredRepeat: return GL_MIRRORED_REPEAT;
        case AddressMode::ClampToEdge: return GL_CLAMP_TO_EDGE;
        case AddressMode::ClampToBorder: return GL_CLAMP_TO_BORDER;
        default: return GL_CLAMP_TO_EDGE;
    }
}

static GLenum toGl(ImageLayout) noexcept { return 0; }  // no-op for now

static GLenum bindPointFor(DescriptorType t) noexcept {
    switch (t) {
        case DescriptorType::UniformBuffer:
        case DescriptorType::UniformBufferDynamic: return GL_UNIFORM_BUFFER;
        case DescriptorType::StorageBuffer:
        case DescriptorType::StorageBufferDynamic: return GL_SHADER_STORAGE_BUFFER;
        default: return GL_UNIFORM_BUFFER;
    }
}

// ===========================================================================
// Device state
// ===========================================================================

struct DeviceState {
#if defined(_WIN32)
    HDC hDC = nullptr;
    HGLRC hRC = nullptr;
    HWND hWnd = nullptr;
#endif
    bool initialized = false;
    DeviceInfo info{};
    uint32_t maxUniformBlockSize = 16 * 1024;
    uint32_t maxStorageBlockSize = 128 * 1024;
    std::unique_ptr<OpenGLMemory> backendMemory = std::make_unique<OpenGLMemory>();
    std::shared_ptr<mem::ISubAllocator> allocator;
};

using DeviceStatePtr = std::shared_ptr<DeviceState>;

struct ObjectTracker {
    std::mutex mutex;
    std::unordered_set<GLuint> buffers;
    std::unordered_set<GLuint> textures;
    std::unordered_set<GLuint> samplers;
    std::unordered_set<GLuint> programs;
    std::unordered_set<GLuint> shaders;
    std::unordered_set<GLuint> vaos;
    std::unordered_set<GLsync> syncs;
    std::unordered_set<GLuint> queries;
};

// ===========================================================================
// Shader (OpenGL program object)
// ===========================================================================

class OpenGLShader final : public IShader {
public:
    OpenGLShader(DeviceStatePtr state, const ShaderDesc& desc, GLuint program)
        : state_(std::move(state)), desc_(desc), program_(program) {}
    ~OpenGLShader() override {
        if (program_ && state_) gl_DeleteProgram(program_);
    }
    ShaderStage stage() const noexcept override { return desc_.stage; }
    ShaderLanguage shaderLanguage() const noexcept override {
        return desc_.language;
    }
    const char* entryPoint() const noexcept override {
        return desc_.entryPoint ? desc_.entryPoint : "main";
    }
    size_t codeSize() const noexcept override { return desc_.codeSize; }
    const void* code() const noexcept override { return desc_.code; }
    void* nativeHandle() const noexcept override {
        return reinterpret_cast<void*>(program_);
    }
    GLuint program() const noexcept { return program_; }

private:
    DeviceStatePtr state_;
    ShaderDesc desc_{};
    GLuint program_ = 0;
};

// ===========================================================================
// Buffer
// ===========================================================================

class OpenGLBuffer final : public IBuffer {
public:
    OpenGLBuffer(DeviceStatePtr state, const BufferDesc& desc, GLuint buffer,
                 mem::SubAllocation placement)
        : state_(std::move(state)), desc_(desc), buffer_(buffer),
          placement_(std::move(placement)) {}
    ~OpenGLBuffer() override {
        if (mapped_) gl_UnmapNamedBuffer(buffer_);
        if (buffer_ && state_) gl_DeleteBuffers(1, &buffer_);
        if (state_ && placement_.heap) {
            state_->allocator->free(placement_);
        }
    }
    const BufferDesc& desc() const noexcept override { return desc_; }
    uint64_t size() const noexcept override { return desc_.size; }
    void* map() noexcept override {
        if (!buffer_) return nullptr;
        if (!mapped_) {
            mapped_ = gl_MapNamedBufferRange(
                buffer_, 0, (GLsizeiptr)desc_.size,
                GL_MAP_READ_BIT | GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
            if (!mapped_) return nullptr;
        }
        return mapped_;
    }
    void unmap() noexcept override {
        if (mapped_) {
            gl_UnmapNamedBuffer(buffer_);
            mapped_ = nullptr;
        }
    }
    void flushMappedRange(uint64_t, uint64_t) noexcept override {}
    uint64_t deviceAddress() const noexcept override { return 0; }
    void* nativeHandle() const noexcept override {
        return reinterpret_cast<void*>(buffer_);
    }
    GLuint buffer() const noexcept { return buffer_; }

private:
    DeviceStatePtr state_;
    BufferDesc desc_{};
    GLuint buffer_ = 0;
    void* mapped_ = nullptr;
    mem::SubAllocation placement_;
};

// ===========================================================================
// Texture
// ===========================================================================

class OpenGLTexture final : public ITexture {
public:
    OpenGLTexture(DeviceStatePtr state, const TextureDesc& desc,
                  GLuint texture)
        : state_(std::move(state)), desc_(desc), texture_(texture) {}
    ~OpenGLTexture() override {
        if (texture_ && state_) gl_DeleteTextures(1, &texture_);
    }
    const TextureDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override {
        return reinterpret_cast<void*>(texture_);
    }
    GLuint texture() const noexcept { return texture_; }

private:
    DeviceStatePtr state_;
    TextureDesc desc_{};
    GLuint texture_ = 0;
};

// ===========================================================================
// TextureView
// ===========================================================================

class OpenGLTextureView final : public ITextureView {
public:
    OpenGLTextureView(DeviceStatePtr state, ITexture* texture,
                      const TextureViewDesc& desc, GLuint view)
        : state_(std::move(state)), texture_(texture), desc_(desc),
          view_(view) {}
    ~OpenGLTextureView() override {
        if (view_ && state_) gl_DeleteTextures(1, &view_);
    }
    ITexture* texture() const noexcept override { return texture_; }
    const TextureViewDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override {
        return reinterpret_cast<void*>(view_);
    }
    GLuint view() const noexcept { return view_; }

private:
    DeviceStatePtr state_;
    ITexture* texture_ = nullptr;
    TextureViewDesc desc_{};
    GLuint view_ = 0;
};

// ===========================================================================
// Sampler
// ===========================================================================

class OpenGLSampler final : public ISampler {
public:
    OpenGLSampler(DeviceStatePtr state, const SamplerDesc& desc,
                  GLuint sampler)
        : state_(std::move(state)), desc_(desc), sampler_(sampler) {}
    ~OpenGLSampler() override {
        if (sampler_ && state_) gl_DeleteSamplers(1, &sampler_);
    }
    const SamplerDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override {
        return reinterpret_cast<void*>(sampler_);
    }
    GLuint sampler() const noexcept { return sampler_; }

private:
    DeviceStatePtr state_;
    SamplerDesc desc_{};
    GLuint sampler_ = 0;
};

// ===========================================================================
// BindGroupLayout / BindGroup
// ===========================================================================

class OpenGLBindGroupLayout final : public IBindGroupLayout {
public:
    OpenGLBindGroupLayout(const BindGroupLayoutDesc& desc) : desc_(desc) {}
    ~OpenGLBindGroupLayout() override = default;
    const BindGroupLayoutDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    BindGroupLayoutDesc desc_{};
};

class OpenGLBindGroup final : public IBindGroup {
public:
    OpenGLBindGroup(IBindGroupLayout* layout) : layout_(layout) {}
    ~OpenGLBindGroup() override = default;
    IBindGroupLayout* layout() const noexcept override { return layout_; }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    IBindGroupLayout* layout_ = nullptr;
};

// ===========================================================================
// QueryPool
// ===========================================================================

class OpenGLQueryPool final : public IQueryPool {
public:
    OpenGLQueryPool(QueryType type, uint32_t count)
        : type_(type), count_(count) {
        if (count_ > 0 && gl_GenQueries) {
            queries_.resize(count_);
            gl_GenQueries(count_, queries_.data());
        }
    }
    ~OpenGLQueryPool() override {
        if (!queries_.empty() && gl_DeleteQueries)
            gl_DeleteQueries(static_cast<GLsizei>(queries_.size()), queries_.data());
    }
    QueryType type() const noexcept override { return type_; }
    uint32_t count() const noexcept override { return count_; }
    GLuint queryId(uint32_t index) const noexcept {
        return index < queries_.size() ? queries_[index] : 0;
    }
    bool getResults(uint64_t* out, uint32_t n) noexcept override {
        if (!out || n > count_) return false;
        for (uint32_t i = 0; i < n; ++i) {
            GLuint64 value = 0;
            gl_GetQueryObjectui64v(queries_[i], GL_QUERY_RESULT, &value);
            out[i] = static_cast<uint64_t>(value);
        }
        return true;
    }
    void reset(uint32_t first, uint32_t count) noexcept override {
        // OpenGL timestamp queries are overwritten on each glQueryCounter call;
        // nothing to reset explicitly. Keep signature for API compatibility.
        (void)first;
        (void)count;
    }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    QueryType type_;
    uint32_t count_;
    std::vector<GLuint> queries_;
};

// ===========================================================================
// Pipeline
// ===========================================================================

class OpenGLPipeline final : public IPipeline {
public:
    OpenGLPipeline(bool compute, GLuint program,
                   std::vector<BindGroupLayoutPtr> layouts,
                   uint32_t pushConstantSize)
        : compute_(compute), program_(program),
          bindGroupLayouts_(std::move(layouts)),
          pushConstantSize_(pushConstantSize) {}
    ~OpenGLPipeline() override = default;
    bool isCompute() const noexcept override { return compute_; }
    bool isRayTracing() const noexcept override { return false; }
    const std::vector<BindGroupLayoutPtr>& bindGroupLayouts() const noexcept {
        return bindGroupLayouts_;
    }
    uint32_t pushConstantSize() const noexcept override {
        return pushConstantSize_;
    }
    void* nativeHandle() const noexcept override {
        return reinterpret_cast<void*>(program_);
    }
    void* layoutHandle() const noexcept override { return nullptr; }
    GLuint program() const noexcept { return program_; }

private:
    bool compute_ = false;
    GLuint program_ = 0;
    std::vector<BindGroupLayoutPtr> bindGroupLayouts_;
    uint32_t pushConstantSize_ = 0;
};

// ===========================================================================
// Queue
// ===========================================================================

class OpenGLQueue final : public IQueue {
public:
    OpenGLQueue(QueueType type, DeviceStatePtr state)
        : type_(type), state_(std::move(state)) {}
    ~OpenGLQueue() override = default;
    QueueType type() const noexcept override { return type_; }
    uint32_t familyIndex() const noexcept override { return 0; }
    void submit(const SubmitDesc& desc) noexcept override {
        // OpenGL is immediate mode; command buffer already executed its calls.
        // Semaphores/fences are no-ops on a single-threaded context.
        (void)desc;
    }
    void waitIdle() noexcept override {
        if (state_ && gl_Finish) gl_Finish();
    }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    QueueType type_;
    DeviceStatePtr state_;
};

// ===========================================================================
// Command buffer
// ===========================================================================

class OpenGLCommandBuffer final : public ICommandBuffer {
public:
    OpenGLCommandBuffer(DeviceStatePtr state, QueueType queueType)
        : state_(std::move(state)), queueType_(queueType) {}
    ~OpenGLCommandBuffer() override = default;

    void begin(Flags<CommandBufferUsage> usage = CommandBufferUsage::None) noexcept override {
        recording_ = true;
        (void)usage;
    }
    void end() noexcept override { recording_ = false; }
    bool isRecording() const noexcept override { return recording_; }
    void reset() noexcept override { recording_ = false; }

    void beginRenderPass(IRenderPass*, IFramebuffer*, const Rect2D&,
                         std::span<const Color4f>, float clearDepth = 1.f,
                         uint32_t clearStencil = 0) noexcept override {
        currentRenderPass_ = true;
        gl_ClearDepth(clearDepth);
        gl_ClearStencil(clearStencil);
    }
    void nextSubpass() noexcept override {}
    void endRenderPass() noexcept override { currentRenderPass_ = false; }

    void bindPipeline(IPipeline* pipeline) noexcept override {
        if (!pipeline) return;
        currentPipeline_ = static_cast<OpenGLPipeline*>(pipeline);
        gl_UseProgram(currentPipeline_->program());
    }
    void bindVertexBuffers(uint32_t firstBinding,
                           std::span<IBuffer* const> buffers,
                           std::span<const uint64_t> offsets) noexcept override {
        for (size_t i = 0; i < buffers.size(); ++i) {
            auto* oglBuf = static_cast<OpenGLBuffer*>(buffers[i]);
            gl_BindBufferBase(GL_ARRAY_BUFFER, firstBinding + (uint32_t)i,
                              oglBuf ? oglBuf->buffer() : 0);
        }
    }
    void bindIndexBuffer(IBuffer* buffer, uint64_t offset,
                         IndexType indexType) noexcept override {
        (void)buffer;
        (void)offset;
        (void)indexType;
    }
    void bindBindGroup(uint32_t set, IPipeline* pipeline,
                       IBindGroup* group) noexcept override {
        (void)set;
        (void)pipeline;
        (void)group;
    }
    void bindDescriptorArray(uint32_t set, IPipeline*,
                             IDescriptorArray*) noexcept override {
        (void)set;
    }
    void pushConstants(IPipeline*, ShaderStage, uint32_t,
                       std::span<const std::byte>) noexcept override {}

    void setViewport(uint32_t first, std::span<const Viewport> viewports) noexcept override {
        for (size_t i = 0; i < viewports.size(); ++i) {
            const auto& v = viewports[i];
            gl_Viewport((GLint)(v.x + (first + i) * 0), (GLint)v.y,
                        (GLsizei)v.width, (GLsizei)v.height);
        }
    }
    void setScissor(uint32_t first, std::span<const Rect2D> scissors) noexcept override {
        for (size_t i = 0; i < scissors.size(); ++i) {
            const auto& s = scissors[i];
            gl_Scissor((GLint)s.offset.x, (GLint)s.offset.y, (GLsizei)s.extent.width,
                       (GLsizei)s.extent.height);
        }
    }

    void draw(uint32_t vertexCount, uint32_t instanceCount,
              uint32_t firstVertex, uint32_t firstInstance) noexcept override {
        if (instanceCount == 0) instanceCount = 1;
        if (currentPipeline_ && !currentPipeline_->isCompute()) {
            gl_DrawArraysInstanced(GL_TRIANGLES, (GLint)firstVertex,
                                   (GLsizei)vertexCount,
                                   (GLsizei)instanceCount);
        }
    }
    void drawIndexed(uint32_t indexCount, uint32_t instanceCount,
                     uint32_t firstIndex, int32_t vertexOffset,
                     uint32_t firstInstance) noexcept override {
        (void)indexCount;
        (void)instanceCount;
        (void)firstIndex;
        (void)vertexOffset;
        (void)firstInstance;
    }
    void drawIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount,
                      uint32_t stride) noexcept override {
        if (!buffer || !gl_MultiDrawArraysIndirect) return;
        gl_BindBuffer(GL_DRAW_INDIRECT_BUFFER, static_cast<GLuint>(reinterpret_cast<uintptr_t>(buffer->nativeHandle())));
        gl_MultiDrawArraysIndirect(GL_TRIANGLES, reinterpret_cast<const void*>(offset),
                                   (GLsizei)drawCount, (GLsizei)stride);
    }
    void drawIndexedIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount,
                             uint32_t stride) noexcept override {
        if (!buffer || !gl_MultiDrawElementsIndirect) return;
        gl_BindBuffer(GL_DRAW_INDIRECT_BUFFER, static_cast<GLuint>(reinterpret_cast<uintptr_t>(buffer->nativeHandle())));
        gl_MultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT,
                                     reinterpret_cast<const void*>(offset),
                                     (GLsizei)drawCount, (GLsizei)stride);
    }
    void dispatch(uint32_t groupX, uint32_t groupY,
                  uint32_t groupZ) noexcept override {
        if (currentPipeline_ && currentPipeline_->isCompute()) {
            gl_DispatchCompute(groupX, groupY, groupZ);
        }
    }
    void dispatchIndirect(IBuffer* buffer, uint64_t offset) noexcept override {
        if (!buffer || !gl_DispatchComputeIndirect) return;
        gl_BindBuffer(GL_DISPATCH_INDIRECT_BUFFER,
                      static_cast<GLuint>(reinterpret_cast<uintptr_t>(buffer->nativeHandle())));
        gl_DispatchComputeIndirect(reinterpret_cast<const void*>(offset));
    }

    void traceRays(IRayTracingPipeline*, IShaderBindingTable*,
                   IShaderBindingTable*, IShaderBindingTable*,
                   IShaderBindingTable*, uint32_t, uint32_t,
                   uint32_t) noexcept override {}
    void buildAccelerationStructure(IAccelerationStructure*, IBuffer*,
                                    uint64_t = 0,
                                    IAccelerationStructure* = nullptr) noexcept override {}

    void copyBuffer(IBuffer*, IBuffer*, std::span<const BufferCopy>) noexcept override {}
    void copyBufferToImage(IBuffer*, ITexture*, ImageLayout,
                           std::span<const BufferImageCopy>) noexcept override {}
    void copyImageToBuffer(ITexture*, ImageLayout, IBuffer*,
                           std::span<const BufferImageCopy>) noexcept override {}

    void pipelineBarrier(std::span<const TextureBarrier>,
                         std::span<const BufferBarrier>) noexcept override {}

    void writeTimestamp(IQueryPool* pool, uint32_t index) noexcept override {
        if (!pool || !gl_QueryCounter) return;
        auto* oglPool = static_cast<OpenGLQueryPool*>(pool);
        gl_QueryCounter(oglPool->queryId(index), GL_TIMESTAMP);
    }
    void resetQueryPool(IQueryPool*, uint32_t, uint32_t) noexcept override {
        // OpenGL timestamp queries are overwritten on each glQueryCounter call;
        // nothing to reset explicitly. Kept for API compatibility.
    }
    void executeCmds(std::span<ICommandBuffer* const>) noexcept override {}

    void* nativeHandle() const noexcept override { return nullptr; }

private:
    DeviceStatePtr state_;
    QueueType queueType_ = QueueType::Graphics;
    bool recording_ = false;
    bool currentRenderPass_ = false;
    OpenGLPipeline* currentPipeline_ = nullptr;
};

// ===========================================================================
// Swapchain (WGL)
// ===========================================================================

class OpenGLSwapchain final : public ISwapchain {
public:
    OpenGLSwapchain(DeviceStatePtr state, void* windowHandle,
                    const Extent2D& size, Format format, uint32_t imageCount)
        : state_(std::move(state)), size_(size), format_(format),
          imageCount_(imageCount) {}
    ~OpenGLSwapchain() override = default;
    Expected<AcquireResult> acquireNextImage(ISemaphore*, IFence* = nullptr) noexcept override {
        AcquireResult r{};
        r.imageIndex = 0;
        return r;
    }
    void present(uint32_t, std::span<ISemaphore* const>) noexcept override {}
    ITextureView* getImageView(uint32_t) noexcept override { return nullptr; }
    ITexture* getImage(uint32_t) noexcept override { return nullptr; }
    uint32_t imageCount() const noexcept override { return imageCount_; }
    Extent2D extent() const noexcept override { return size_; }
    Format format() const noexcept override { return format_; }
    Expected<void> resize(uint32_t width, uint32_t height) noexcept override {
        size_ = {width, height};
        return {};
    }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    DeviceStatePtr state_;
    Extent2D size_;
    Format format_;
    uint32_t imageCount_;
};

// ===========================================================================
// RenderPass / Framebuffer (trivial wrappers)
// ===========================================================================

class OpenGLRenderPass final : public IRenderPass {
public:
    explicit OpenGLRenderPass(const RenderPassDesc& desc) : desc_(desc) {}
    ~OpenGLRenderPass() override = default;
    const RenderPassDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    RenderPassDesc desc_{};
};

class OpenGLFramebuffer final : public IFramebuffer {
public:
    explicit OpenGLFramebuffer(const FramebufferDesc& desc) : desc_(desc) {}
    ~OpenGLFramebuffer() override = default;
    const FramebufferDesc& desc() const noexcept override { return desc_; }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    FramebufferDesc desc_{};
};

// ===========================================================================
// Fence / Semaphore
// ===========================================================================

class OpenGLFence final : public IFence {
public:
    explicit OpenGLFence(bool signaled) : signaled_(signaled) {}
    ~OpenGLFence() override = default;
    bool isSignaled() noexcept override { return signaled_; }
    void reset() noexcept override { signaled_ = false; }
    bool wait(uint64_t) noexcept override { return signaled_; }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    bool signaled_ = false;
};

class OpenGLSemaphore final : public ISemaphore {
public:
    ~OpenGLSemaphore() override = default;
    void* nativeHandle() const noexcept override { return nullptr; }
};

// ===========================================================================
// Device
// ===========================================================================

class OpenGLDevice final : public IDevice {
public:
    OpenGLDevice(DeviceStatePtr state) : state_(std::move(state)) {
        state_->allocator = mem::makeSubAllocator(state_->backendMemory->platformHeap(),
                                                  DeviceDesc{}.allocator);
    }
    ~OpenGLDevice() override = default;

    Expected<BufferPtr> createBuffer(const BufferDesc& desc) override {
        clearLastError();
        if (!desc.size) {
            fail(Error::InvalidArgument, "createBuffer", "zero size");
            return unexpected(Error::InvalidArgument);
        }
        uint32_t type = desc.memory == MemoryUsage::CpuToGpu ? 1
                         : desc.memory == MemoryUsage::GpuToCpu ? 2 : 0;
        // Allocate through the unified sub-allocator (dedicated path, since
        // each OpenGL buffer is a standalone GL object). The placement is a
        // bookkeeping record for allocation statistics.
        mem::SubAllocation placement =
            state_->allocator->allocateDedicated(type, desc.size, 256);
        if (!placement.heap) {
            // Allocator cannot serve this request; fall back to a raw GL
            // buffer with no placement tracking.
            placement = {};
        }

        GLuint buffer = 0;
        gl_CreateBuffers(1, &buffer);
        if (!buffer) {
            if (placement.heap) state_->allocator->free(placement);
            fail(Error::OutOfMemory, "createBuffer", "glCreateBuffers failed");
            return unexpected(Error::OutOfMemory);
        }
        GLbitfield flags = 0;
        if (desc.usage.hasAll(BufferUsage::TransferDst | BufferUsage::Uniform |
                              BufferUsage::Vertex | BufferUsage::Index |
                              BufferUsage::Storage))
            flags |= GL_DYNAMIC_STORAGE_BIT;
        gl_NamedBufferStorage(buffer, (GLsizeiptr)desc.size, desc.initialData,
                              flags);
        return std::make_shared<OpenGLBuffer>(state_, desc, buffer,
                                              std::move(placement));
    }

    Expected<TexturePtr> createTexture(const TextureDesc& desc) override {
        clearLastError();
        GLenum target = GL_TEXTURE_2D;
        if (desc.type == TextureType::Texture3D) target = GL_TEXTURE_3D;
        GLuint texture = 0;
        gl_CreateTextures(target, 1, &texture);
        if (!texture) {
            fail(Error::OutOfMemory, "createTexture", "glCreateTextures failed");
            return unexpected(Error::OutOfMemory);
        }
        if (desc.type == TextureType::Texture3D) {
            gl_TextureStorage3D(texture, (GLsizei)desc.mipLevels, toGl(desc.format),
                                (GLsizei)desc.extent.width, (GLsizei)desc.extent.height,
                                (GLsizei)desc.extent.depth);
        } else {
            gl_TextureStorage2D(texture, (GLsizei)desc.mipLevels, toGl(desc.format),
                                (GLsizei)desc.extent.width, (GLsizei)desc.extent.height);
        }
        return std::make_shared<OpenGLTexture>(state_, desc, texture);
    }

    Expected<TextureViewPtr> createTextureView(
        ITexture* texture, const TextureViewDesc& desc = {}) override {
        clearLastError();
        auto* oglTex = static_cast<OpenGLTexture*>(texture);
        if (!oglTex) {
            fail(Error::InvalidArgument, "createTextureView", "null texture");
            return unexpected(Error::InvalidArgument);
        }
        GLenum target = GL_TEXTURE_2D;
        GLuint view = 0;
        gl_CreateTextureViews(oglTex->texture(), target, 1, &view);
        if (!view) {
            fail(Error::OutOfMemory, "createTextureView",
                 "glCreateTextureViews failed");
            return unexpected(Error::OutOfMemory);
        }
        return std::make_shared<OpenGLTextureView>(state_, texture, desc, view);
    }

    Expected<SamplerPtr> createSampler(const SamplerDesc& desc) override {
        clearLastError();
        GLuint sampler = 0;
        gl_CreateSamplers(1, &sampler);
        if (!sampler) {
            fail(Error::OutOfMemory, "createSampler", "glCreateSamplers failed");
            return unexpected(Error::OutOfMemory);
        }
        gl_SamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, toGl(desc.minFilter));
        gl_SamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, toGl(desc.magFilter));
        gl_SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, toGl(desc.addressU));
        gl_SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, toGl(desc.addressV));
        gl_SamplerParameteri(sampler, GL_TEXTURE_WRAP_R, toGl(desc.addressW));
        if (desc.compareOp != CompareOp::Always) {
            gl_SamplerParameteri(sampler, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            gl_SamplerParameteri(sampler, GL_TEXTURE_COMPARE_FUNC, toGl(desc.compareOp));
        } else {
            gl_SamplerParameteri(sampler, GL_TEXTURE_COMPARE_MODE, GL_NONE);
        }
        gl_SamplerParameterf(sampler, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                             desc.maxAnisotropy);
        return std::make_shared<OpenGLSampler>(state_, desc, sampler);
    }

    Expected<ShaderPtr> createShader(const ShaderDesc& desc) override {
        clearLastError();
        // Accept pre-compiled bytecode? OpenGL doesn't use DXIL/SPIR-V
        // directly at the API level; we always need source to compile.
        std::string glslSource;
        if (desc.source && desc.sourceSize > 0) {
            glslSource.assign(static_cast<const char*>(desc.source),
                              desc.sourceSize);
        } else {
            fail(Error::InvalidArgument, "createShader",
                 "OpenGL backend requires shader source");
            return unexpected(Error::InvalidArgument);
        }

        // ALSL -> GLSL translation if needed.
        if (desc.language == ShaderLanguage::ALS) {
            std::string log;
            glslSource = alslTranslate(glslSource.c_str(), glslSource.size(),
                                       ALSLTarget::GLSL, desc.entryPoint, log);
            if (glslSource.empty()) {
                fail(Error::ShaderCompilationFailed, "createShader",
                     ("ALSL->GLSL translation failed: " + log).c_str());
                return unexpected(Error::ShaderCompilationFailed);
            }
        }

        GLenum type = toGl(desc.stage);
        GLuint shader = gl_CreateShader(type);
        if (!shader) {
            fail(Error::OutOfMemory, "createShader", "glCreateShader failed");
            return unexpected(Error::OutOfMemory);
        }

        const GLchar* src = glslSource.c_str();
        GLint len = (GLint)glslSource.size();
        gl_ShaderSource(shader, 1, &src, &len);
        gl_CompileShader(shader);

        GLint compiled = 0;
        gl_GetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        if (!compiled) {
            GLchar log[4096] = {};
            gl_GetShaderInfoLog(shader, sizeof(log), nullptr, log);
            std::string msg = "GLSL compile failed: ";
            msg += log;
            gl_DeleteShader(shader);
            fail(Error::ShaderCompilationFailed, "createShader", msg.c_str());
            return unexpected(Error::ShaderCompilationFailed);
        }

        // Link into a program (single-stage programs are valid for draw/dispatch).
        GLuint program = gl_CreateProgram();
        if (!program) {
            gl_DeleteShader(shader);
            fail(Error::OutOfMemory, "createShader", "glCreateProgram failed");
            return unexpected(Error::OutOfMemory);
        }
        gl_AttachShader(program, shader);
        gl_LinkProgram(program);
        gl_DeleteShader(shader);

        GLint linked = 0;
        gl_GetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) {
            GLchar log[4096] = {};
            gl_GetProgramInfoLog(program, sizeof(log), nullptr, log);
            std::string msg = "GLSL link failed: ";
            msg += log;
            gl_DeleteProgram(program);
            fail(Error::ShaderCompilationFailed, "createShader", msg.c_str());
            return unexpected(Error::ShaderCompilationFailed);
        }

        return std::make_shared<OpenGLShader>(state_, desc, program);
    }

    Expected<BindGroupLayoutPtr> createBindGroupLayout(
        const BindGroupLayoutDesc& desc) override {
        clearLastError();
        return std::make_shared<OpenGLBindGroupLayout>(desc);
    }

    Expected<BindGroupPtr> createBindGroup(const BindGroupDesc& desc) override {
        clearLastError();
        if (!desc.layout) {
            fail(Error::InvalidArgument, "createBindGroup", "null layout");
            return unexpected(Error::InvalidArgument);
        }
        return std::make_shared<OpenGLBindGroup>(desc.layout.get());
    }

    Expected<DescriptorArrayPtr> createDescriptorArray(
        const DescriptorArrayDesc&) override {
        clearLastError();
        fail(Error::NotSupported, "createDescriptorArray",
             "descriptor arrays not yet implemented on OpenGL");
        return unexpected(Error::NotSupported);
    }

    Expected<RenderPassPtr> createRenderPass(const RenderPassDesc&) override {
        clearLastError();
        return std::make_shared<OpenGLRenderPass>(RenderPassDesc{});
    }

    Expected<FramebufferPtr> createFramebuffer(
        const FramebufferDesc&) override {
        clearLastError();
        return std::make_shared<OpenGLFramebuffer>(FramebufferDesc{});
    }

    Expected<PipelinePtr> createGraphicsPipeline(
        const GraphicsPipelineDesc& desc) override {
        clearLastError();
        // Link all shaders into one program.
        GLuint program = gl_CreateProgram();
        if (!program) {
            fail(Error::OutOfMemory, "createGraphicsPipeline",
                 "glCreateProgram failed");
            return unexpected(Error::OutOfMemory);
        }
        for (auto& sd : desc.shaders) {
            if (!sd.shader) continue;
            auto* oglShader = static_cast<OpenGLShader*>(sd.shader);
            gl_AttachShader(program, oglShader->program());
        }
        gl_LinkProgram(program);
        GLint linked = 0;
        gl_GetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) {
            GLchar log[4096] = {};
            gl_GetProgramInfoLog(program, sizeof(log), nullptr, log);
            std::string msg = "graphics pipeline link failed: ";
            msg += log;
            gl_DeleteProgram(program);
            fail(Error::ShaderCompilationFailed, "createGraphicsPipeline",
                 msg.c_str());
            return unexpected(Error::ShaderCompilationFailed);
        }
        std::vector<BindGroupLayoutPtr> layouts;
        for (auto& l : desc.bindGroupLayouts) layouts.push_back(l);
        return std::make_shared<OpenGLPipeline>(
            false, program, std::move(layouts), desc.pushConstantSize);
    }

    Expected<PipelinePtr> createComputePipeline(
        const ComputePipelineDesc& desc) override {
        clearLastError();
        GLuint program = gl_CreateProgram();
        if (!program) {
            fail(Error::OutOfMemory, "createComputePipeline",
                 "glCreateProgram failed");
            return unexpected(Error::OutOfMemory);
        }
        if (desc.shader) {
            auto* oglShader = static_cast<OpenGLShader*>(desc.shader);
            gl_AttachShader(program, oglShader->program());
        }
        gl_LinkProgram(program);
        GLint linked = 0;
        gl_GetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) {
            GLchar log[4096] = {};
            gl_GetProgramInfoLog(program, sizeof(log), nullptr, log);
            std::string msg = "compute pipeline link failed: ";
            msg += log;
            gl_DeleteProgram(program);
            fail(Error::ShaderCompilationFailed, "createComputePipeline",
                 msg.c_str());
            return unexpected(Error::ShaderCompilationFailed);
        }
        std::vector<BindGroupLayoutPtr> layouts;
        for (auto& l : desc.bindGroupLayouts) layouts.push_back(l);
        return std::make_shared<OpenGLPipeline>(
            true, program, std::move(layouts), desc.pushConstantSize);
    }

    Expected<CommandBufferPtr> createCommandBuffer(
        QueueType queueType = QueueType::Graphics) override {
        clearLastError();
        return std::make_shared<OpenGLCommandBuffer>(state_, queueType);
    }

    Expected<FencePtr> createFence(bool signaled = false) override {
        clearLastError();
        return std::make_shared<OpenGLFence>(signaled);
    }

    Expected<SemaphorePtr> createSemaphore() override {
        clearLastError();
        return std::make_shared<OpenGLSemaphore>();
    }

    Expected<QueryPoolPtr> createQueryPool(QueryType type,
                                           uint32_t count) override {
        clearLastError();
        return std::make_shared<OpenGLQueryPool>(type, count);
    }

    Expected<SwapchainPtr> createSwapchain(const SwapchainDesc& desc) override {
        clearLastError();
        return std::make_shared<OpenGLSwapchain>(state_, desc.windowHandle,
                                                 desc.size, desc.format,
                                                 desc.imageCount);
    }

    Expected<AccelerationStructurePtr> createAccelerationStructure(
        const BLASDesc&) override {
        clearLastError();
        fail(Error::NotSupported, "createAccelerationStructure",
             "ray tracing not supported on OpenGL backend");
        return unexpected(Error::NotSupported);
    }
    Expected<AccelerationStructurePtr> createAccelerationStructure(
        const TLASDesc&) override {
        clearLastError();
        fail(Error::NotSupported, "createAccelerationStructure",
             "ray tracing not supported on OpenGL backend");
        return unexpected(Error::NotSupported);
    }
    Expected<ShaderBindingTablePtr> createShaderBindingTable(
        const ShaderBindingTableDesc&) override {
        clearLastError();
        fail(Error::NotSupported, "createShaderBindingTable",
             "ray tracing not supported on OpenGL backend");
        return unexpected(Error::NotSupported);
    }
    Expected<RayTracingPipelinePtr> createRayTracingPipeline(
        const RayTracingPipelineDesc&) override {
        clearLastError();
        fail(Error::NotSupported, "createRayTracingPipeline",
             "ray tracing not supported on OpenGL backend");
        return unexpected(Error::NotSupported);
    }

    IQueue* getQueue(QueueType type) noexcept override {
        if (!queues_.contains(type))
            queues_.emplace(type,
                            std::make_shared<OpenGLQueue>(type, state_));
        return queues_.at(type).get();
    }
    const DeviceInfo& info() const noexcept override { return state_->info; }
    MemoryStats memoryStats() const noexcept override {
        return state_->allocator ? state_->allocator->stats() : MemoryStats{};
    }
    MemoryCapabilities memoryCapabilities() const noexcept override {
        return state_->backendMemory ? state_->backendMemory->capabilities() : MemoryCapabilities{};
    }
    // OpenGL resources are driver-managed and cannot be relocated; defrag is
    // a no-op that still reports stats through the unified allocator.
    Expected<DefragResult> defragment(const DefragDesc&) override {
        return DefragResult{};
    }

    Error lastError() const noexcept override { return lastError_; }
    const char* lastErrorDetail() const noexcept override {
        return lastErrorDetail_.c_str();
    }
    void clearLastError() noexcept override {
        lastError_ = Error::None;
        lastErrorDetail_.clear();
    }

    void waitIdle() noexcept override {
        if (gl_Finish) gl_Finish();
    }
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    void fail(Error code, const char* function, const char* detail) noexcept {
        lastError_ = code;
        lastErrorDetail_ = std::string(function) + ": " + detail;
    }

    DeviceStatePtr state_;
    Error lastError_ = Error::None;
    std::string lastErrorDetail_;
    std::unordered_map<QueueType, std::shared_ptr<OpenGLQueue>> queues_;
};

// ===========================================================================
// ===========================================================================
// Adapter / Instance
// ===========================================================================

class OpenGLAdapter final : public IAdapter {
public:
    explicit OpenGLAdapter(const char* name) : name_(name) {}
    ~OpenGLAdapter() override = default;
    const char* name() const noexcept override { return name_.c_str(); }
    bool isDiscrete() const noexcept override { return true; }
    bool isSoftware() const noexcept override { return false; }
    uint32_t apiVersion() const noexcept override { return 0; }  // actual version in DeviceInfo
    void* nativeHandle() const noexcept override { return nullptr; }

private:
    std::string name_;
};

class OpenGLInstance final : public IInstance,
                             public std::enable_shared_from_this<OpenGLInstance> {
public:
    explicit OpenGLInstance(const InstanceDesc& desc) : desc_(desc) {
#if defined(_WIN32)
        // Create a hidden window to obtain an HDC for WGL.
        WNDCLASSA wc{};
        wc.lpfnWndProc = DefWindowProcA;
        wc.hInstance = GetModuleHandleA(nullptr);
        wc.lpszClassName = "AetherLuminaOpenGL";
        if (!RegisterClassA(&wc)) {
            RHI_ERROR("opengl", "RegisterClassA failed");
            return;
        }
        hWnd_ = CreateWindowA("AetherLuminaOpenGL", "AetherLuminaOpenGL", 0, 0, 0,
                              1, 1, nullptr, nullptr, wc.hInstance, nullptr);
        if (!hWnd_) {
            RHI_ERROR("opengl", "CreateWindowA failed");
            return;
        }
        hDC_ = GetDC(hWnd_);
        if (!hDC_) {
            RHI_ERROR("opengl", "GetDC failed");
            return;
        }

        // Temporary context to load wgl extension procs.
        PIXELFORMATDESCRIPTOR pfd{};
        pfd.nSize = sizeof(pfd);
        pfd.nVersion = 1;
        pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType = PFD_TYPE_RGBA;
        pfd.cColorBits = 24;
        pfd.cDepthBits = 24;
        int pf = ChoosePixelFormat(hDC_, &pfd);
        if (pf == 0) {
            RHI_ERROR("opengl", "ChoosePixelFormat failed");
            return;
        }
        if (!SetPixelFormat(hDC_, pf, &pfd)) {
            RHI_ERROR("opengl", "SetPixelFormat failed");
            return;
        }
        HGLRC tempRC = wglCreateContext(hDC_);
        if (!tempRC) {
            RHI_ERROR("opengl", "wglCreateContext failed");
            return;
        }
        if (!wglMakeCurrent(hDC_, tempRC)) {
            RHI_ERROR("opengl", "wglMakeCurrent failed");
            return;
        }
        if (!loadWglProcs(hDC_)) {
            RHI_ERROR("opengl", "wgl extension procs not available");
        }
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(tempRC);

        // Real OpenGL context, with optional version hint from
        // InstanceDesc::openglApiVersion (encoded major*100+minor, 0 = default).
        int reqMajor = 4, reqMinor = 5;
        if (desc_.openglApiVersion != 0) {
            reqMajor = static_cast<int>(desc_.openglApiVersion / 100);
            reqMinor = static_cast<int>(desc_.openglApiVersion % 100);
            if (reqMajor < 3) { reqMajor = 3; reqMinor = 3; }
            if (reqMajor > 4 || (reqMajor == 4 && reqMinor > 6)) {
                reqMajor = 4; reqMinor = 6;
            }
        }
        // Try the requested version first, then fall back downward until a
        // context is created (drivers may not expose every version).
        HGLRC rc = nullptr;
        for (int major = reqMajor; major >= 3 && !rc; --major) {
            int startMinor = (major == reqMajor) ? reqMinor : 9;
            for (int minor = startMinor; minor >= 0 && !rc; --minor) {
                const int attribs[] = {
                    WGL_CONTEXT_MAJOR_VERSION_ARB, major,
                    WGL_CONTEXT_MINOR_VERSION_ARB, minor,
                    WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
                    0,
                };
                rc = wglCreateContextAttribsARB_fn(hDC_, nullptr, attribs);
            }
        }
        if (!rc) {
            RHI_ERROR("opengl", "wglCreateContextAttribsARB failed (no core GL context)");
            return;
        }
        if (!wglMakeCurrent(hDC_, rc)) {
            RHI_ERROR("opengl", "wglMakeCurrent (real) failed");
            return;
        }
        hRC_ = rc;
#endif

        if (!loadGLProcs()) {
            RHI_ERROR("opengl", "failed to load OpenGL core procs");
#if defined(_WIN32)
            if (hRC_) wglDeleteContext(hRC_);
            if (hDC_ && hWnd_) ReleaseDC(hWnd_, hDC_);
            if (hWnd_) DestroyWindow(hWnd_);
#endif
            return;
        }

        state_.reset(new DeviceState());
#if defined(_WIN32)
        state_->hDC = hDC_;
        state_->hRC = hRC_;
        state_->hWnd = hWnd_;
#endif
        state_->initialized = true;

        // Query device info.
        if (glGetString) {
            const GLubyte* renderer = glGetString(GL_RENDERER);
            if (renderer) {
                size_t n = std::strlen((const char*)renderer);
                if (n >= sizeof(state_->info.deviceName)) n = sizeof(state_->info.deviceName) - 1;
                std::memcpy(state_->info.deviceName, renderer, n);
                state_->info.deviceName[n] = '\0';
            }
            const GLubyte* vendor = glGetString(GL_VENDOR);
            if (vendor) {
                size_t n = std::strlen((const char*)vendor);
                if (n >= sizeof(state_->info.vendorName)) n = sizeof(state_->info.vendorName) - 1;
                std::memcpy(state_->info.vendorName, vendor, n);
                state_->info.vendorName[n] = '\0';
            }
            // Query and parse the actual GL version (e.g. "4.6.0 NVIDIA ...").
            state_->info.apiVersion = 0;
            if (glGetString) {
                const GLubyte* version = glGetString(GL_VERSION);
                if (version) {
                    int major = 0, minor = 0;
                    if (std::sscanf((const char*)version, "%d.%d", &major, &minor) == 2) {
                        state_->info.apiVersion = static_cast<uint32_t>(major * 100 + minor);
                    }
                }
            }
        }
        if (glGetIntegerv) {
            glGetIntegerv(GL_MAX_TEXTURE_SIZE, (GLint*)&state_->info.maxTextureSize);
            glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_SIZE,
                          (GLint*)&state_->info.maxComputeWorkGroupSize);
        }
        state_->info.supportsAnisotropy = true;

        if (state_ && state_->info.apiVersion) {
            char name[64];
            std::snprintf(name, sizeof(name), "OpenGL (%d.%d)",
                          state_->info.apiVersion / 100,
                          state_->info.apiVersion % 100);
            backendName_ = name;
        } else {
            backendName_ = "OpenGL";
        }

        initialized_ = true;
    }
    ~OpenGLInstance() override {
#if defined(_WIN32)
        if (hRC_) wglDeleteContext(hRC_);
        if (hDC_ && hWnd_) ReleaseDC(hWnd_, hDC_);
        if (hWnd_) DestroyWindow(hWnd_);
#endif
    }

    Backend backend() const noexcept override { return Backend::OpenGL; }
    const char* backendName() const noexcept override { return backendName_.c_str(); }
    std::vector<AdapterPtr> enumerateAdapters() override {
        std::vector<AdapterPtr> adapters;
        adapters.push_back(std::make_shared<OpenGLAdapter>("OpenGL Adapter"));
        return adapters;
    }
    DevicePtr createDevice(const DeviceDesc& desc) override {
        (void)desc;
        if (!initialized_) {
            return DevicePtr(nullptr);
        }
        return std::make_shared<OpenGLDevice>(state_);
    }
    void* nativeHandle() const noexcept override { return nullptr; }

    bool initialized() const noexcept { return initialized_; }

private:
    InstanceDesc desc_{};
    bool initialized_ = false;
    std::string backendName_ = "OpenGL";
#if defined(_WIN32)
    HWND hWnd_ = nullptr;
    HDC hDC_ = nullptr;
    HGLRC hRC_ = nullptr;
#endif
    DeviceStatePtr state_;
};

}  // namespace

Expected<InstancePtr> createOpenGLInstance(const InstanceDesc& desc) {
    auto inst = std::make_shared<OpenGLInstance>(desc);
    if (!inst->initialized()) {
        return unexpected(Error::InitializationFailed);
    }
    return inst;
}


}  // namespace aether_lumina_rhi::opengl
