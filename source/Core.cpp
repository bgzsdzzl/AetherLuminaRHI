// Copyright (c) 2026 bgzsdzzl
#include "aether_lumina_rhi/aether_lumina_rhi.h"

#include <cstdio>
#include <mutex>

namespace aether_lumina_rhi {
namespace {

LogSink& globalSink() {
    static LogSink sink = [](Severity sev, const char* category, std::string_view msg) {
        FILE* out = (sev >= Severity::Warning) ? stderr : stdout;
        std::fprintf(out, "[AetherLuminaRHI][%s][%s] %.*s\n", severityToString(sev), category,
                     static_cast<int>(msg.size()), msg.data());
    };
    return sink;
}
std::mutex& sinkMutex() {
    static std::mutex m;
    return m;
}

}  // namespace

const char* severityToString(Severity s) noexcept {
    switch (s) {
        case Severity::Trace: return "trace";
        case Severity::Debug: return "debug";
        case Severity::Info: return "info";
        case Severity::Warning: return "warning";
        case Severity::Error: return "error";
        case Severity::Fatal: return "fatal";
    }
    return "unknown";
}

const char* shaderLanguageName(ShaderLanguage language) noexcept {
    switch (language) {
        case ShaderLanguage::GLSL: return "GLSL";
        case ShaderLanguage::HLSL: return "HLSL";
        case ShaderLanguage::ALS: return "ALSL";
        case ShaderLanguage::SPIRV: return "SPIR-V";
        case ShaderLanguage::DXIL: return "DXIL";
    }
    return "unknown";
}

const char* errorToString(Error e) noexcept {
    switch (e) {
        case Error::None: return "success";
        case Error::InvalidArgument: return "invalid argument";
        case Error::OutOfMemory: return "out of memory";
        case Error::NotSupported: return "not supported";
        case Error::InitializationFailed: return "initialization failed";
        case Error::DeviceLost: return "device lost";
        case Error::OutOfDate: return "out of date";
        case Error::Timeout: return "timeout";
        case Error::ShaderCompilationFailed: return "shader compilation failed";
        case Error::ValidationFailed: return "validation failed";
        case Error::Unknown: return "unknown error";
    }
    return "unknown error";
}

void setLogSink(LogSink sink) {
    std::lock_guard<std::mutex> lock(sinkMutex());
    globalSink() = std::move(sink);
}

void logMessage(Severity severity, const char* category, std::string_view message) {
    std::lock_guard<std::mutex> lock(sinkMutex());
    globalSink()(severity, category ? category : "aether_lumina_rhi", message);
}

uint32_t formatBlockSize(Format f) noexcept {
    switch (f) {
        case Format::R8Unorm: case Format::R8Snorm: case Format::R8Uint: case Format::R8Sint:
        case Format::S8Uint: return 1;
        case Format::RG8Unorm: case Format::RG8Snorm: case Format::RG8Uint: case Format::RG8Sint: return 2;
        case Format::RGBA8Unorm: case Format::RGBA8UnormSrgb: case Format::RGBA8Snorm:
        case Format::RGBA8Uint: case Format::RGBA8Sint:
        case Format::BGRA8Unorm: case Format::BGRA8UnormSrgb: return 4;
        case Format::RGB10A2Unorm: return 4;
        case Format::R16Unorm: case Format::R16Snorm: case Format::R16Uint: case Format::R16Sint:
        case Format::R16Float: case Format::D16Unorm: return 2;
        case Format::RG16Unorm: case Format::RG16Snorm: case Format::RG16Uint:
        case Format::RG16Sint: case Format::RG16Float: return 4;
        case Format::RGBA16Unorm: case Format::RGBA16Snorm: case Format::RGBA16Uint:
        case Format::RGBA16Sint: case Format::RGBA16Float: return 8;
        case Format::R32Uint: case Format::R32Sint: case Format::R32Float: case Format::D32Float: return 4;
        case Format::RG32Uint: case Format::RG32Sint: case Format::RG32Float: return 8;
        case Format::RGB32Uint: case Format::RGB32Sint: case Format::RGB32Float: return 12;
        case Format::RGBA32Uint: case Format::RGBA32Sint: case Format::RGBA32Float:
        case Format::D32FloatS8Uint: return 16;
        case Format::D24UnormS8Uint: return 4;
        default: return 0;
    }
}

uint32_t formatChannelCount(Format f) noexcept {
    switch (f) {
        case Format::R8Unorm: case Format::R8Snorm: case Format::R8Uint: case Format::R8Sint:
        case Format::R16Unorm: case Format::R16Snorm: case Format::R16Uint: case Format::R16Sint:
        case Format::R16Float: case Format::R32Uint: case Format::R32Sint: case Format::R32Float:
        case Format::D16Unorm: case Format::D32Float: case Format::S8Uint: return 1;
        case Format::RG8Unorm: case Format::RG8Snorm: case Format::RG8Uint: case Format::RG8Sint:
        case Format::RG16Unorm: case Format::RG16Snorm: case Format::RG16Uint: case Format::RG16Sint:
        case Format::RG16Float: case Format::RG32Uint: case Format::RG32Sint: case Format::RG32Float: return 2;
        case Format::RGB32Uint: case Format::RGB32Sint: case Format::RGB32Float: return 3;
        default: return 4;
    }
}

uint32_t formatBitsPerBlock(Format f) noexcept { return formatBlockSize(f) * 8; }

bool formatIsDepth(Format f) noexcept {
    return f == Format::D16Unorm || f == Format::D32Float ||
           f == Format::D24UnormS8Uint || f == Format::D32FloatS8Uint;
}
bool formatIsStencil(Format f) noexcept {
    return f == Format::S8Uint || f == Format::D24UnormS8Uint || f == Format::D32FloatS8Uint;
}
bool formatIsDepthStencil(Format f) noexcept { return formatIsDepth(f) || formatIsStencil(f); }
bool formatIsSRGB(Format f) noexcept {
    return f == Format::RGBA8UnormSrgb || f == Format::BGRA8UnormSrgb;
}

const char* formatToString(Format f) noexcept {
    switch (f) {
        case Format::Undefined: return "Undefined";
        case Format::R8Unorm: return "R8Unorm";
        case Format::R8Snorm: return "R8Snorm";
        case Format::R8Uint: return "R8Uint";
        case Format::R8Sint: return "R8Sint";
        case Format::RG8Unorm: return "RG8Unorm";
        case Format::RG8Snorm: return "RG8Snorm";
        case Format::RG8Uint: return "RG8Uint";
        case Format::RG8Sint: return "RG8Sint";
        case Format::RGBA8Unorm: return "RGBA8Unorm";
        case Format::RGBA8UnormSrgb: return "RGBA8UnormSrgb";
        case Format::RGBA8Snorm: return "RGBA8Snorm";
        case Format::RGBA8Uint: return "RGBA8Uint";
        case Format::RGBA8Sint: return "RGBA8Sint";
        case Format::BGRA8Unorm: return "BGRA8Unorm";
        case Format::BGRA8UnormSrgb: return "BGRA8UnormSrgb";
        case Format::RGB10A2Unorm: return "RGB10A2Unorm";
        case Format::R16Unorm: return "R16Unorm";
        case Format::R16Snorm: return "R16Snorm";
        case Format::R16Uint: return "R16Uint";
        case Format::R16Sint: return "R16Sint";
        case Format::R16Float: return "R16Float";
        case Format::RG16Unorm: return "RG16Unorm";
        case Format::RG16Snorm: return "RG16Snorm";
        case Format::RG16Uint: return "RG16Uint";
        case Format::RG16Sint: return "RG16Sint";
        case Format::RG16Float: return "RG16Float";
        case Format::RGBA16Unorm: return "RGBA16Unorm";
        case Format::RGBA16Snorm: return "RGBA16Snorm";
        case Format::RGBA16Uint: return "RGBA16Uint";
        case Format::RGBA16Sint: return "RGBA16Sint";
        case Format::RGBA16Float: return "RGBA16Float";
        case Format::R32Uint: return "R32Uint";
        case Format::R32Sint: return "R32Sint";
        case Format::R32Float: return "R32Float";
        case Format::RG32Uint: return "RG32Uint";
        case Format::RG32Sint: return "RG32Sint";
        case Format::RG32Float: return "RG32Float";
        case Format::RGB32Uint: return "RGB32Uint";
        case Format::RGB32Sint: return "RGB32Sint";
        case Format::RGB32Float: return "RGB32Float";
        case Format::RGBA32Uint: return "RGBA32Uint";
        case Format::RGBA32Sint: return "RGBA32Sint";
        case Format::RGBA32Float: return "RGBA32Float";
        case Format::D16Unorm: return "D16Unorm";
        case Format::D32Float: return "D32Float";
        case Format::D24UnormS8Uint: return "D24UnormS8Uint";
        case Format::D32FloatS8Uint: return "D32FloatS8Uint";
        case Format::S8Uint: return "S8Uint";
        default: return "Invalid";
    }
}

const char* versionString() noexcept { return RHI_VERSION_STRING; }
uint32_t versionMajor() noexcept { return RHI_VERSION_MAJOR; }
uint32_t versionMinor() noexcept { return RHI_VERSION_MINOR; }
uint32_t versionPatch() noexcept { return RHI_VERSION_PATCH; }

}  // namespace aether_lumina_rhi


