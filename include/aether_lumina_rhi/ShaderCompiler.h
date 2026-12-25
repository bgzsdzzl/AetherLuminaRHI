// Copyright (c) 2026 bgzsdzzl
// Runtime shader compilation + hot-reload abstraction.
#pragma once

#include "aether_lumina_rhi/Resources.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace aether_lumina_rhi {

class IDevice;

// ShaderTarget is defined per-backend compiler needs; ShaderLanguage comes
// from Resources.h (shared with IShader/ShaderDesc).
enum class ShaderTarget : uint32_t { SPIRV, DXIL };
struct ShaderCompileDesc {
    ShaderLanguage language = ShaderLanguage::ALS;
    ShaderTarget target = ShaderTarget::SPIRV;
    ShaderStage stage = ShaderStage::Vertex;
    const char* entryPoint = "main";
    const char* source = nullptr;      // shader source text
    size_t sourceSize = 0;
    const char* filePath = nullptr;    // for hot-reload watching
    const char* definePrefix = nullptr; // optional "#define ..." injected before source
};

class RHI_API IShaderCompiler {
public:
    virtual ~IShaderCompiler() = default;

    // Whether a usable compiler backend is present on this machine.
    virtual bool available() const noexcept = 0;
    // Compile once. On failure, error message is written into outLog.
    virtual Expected<std::vector<uint8_t>> compile(const ShaderCompileDesc& desc,
                                                   std::string& outLog) noexcept = 0;

    // Create a watcher for a source file; callback fires on change with new source path.
    using ReloadFn = std::function<void(const std::filesystem::path&)>;
    virtual uint64_t watchFile(const std::filesystem::path& path, ReloadFn callback) noexcept = 0;
    virtual void unwatch(uint64_t watchId) noexcept = 0;
    // Call periodically (e.g. once per frame) to process file changes.
    virtual void poll() noexcept = 0;

    static Expected<std::unique_ptr<IShaderCompiler>> create(ShaderLanguage language,
                                                               ShaderTarget target) noexcept;
};

// ---------------------------------------------------------------------------
// Hot-reloaded shader handle
// ---------------------------------------------------------------------------
class RHI_API HotShader {
public:
    HotShader() = default;
    HotShader(IDevice* device, IShaderCompiler* compiler, ShaderCompileDesc desc);
    ~HotShader();

    HotShader(const HotShader&) = delete;
    HotShader& operator=(const HotShader&) = delete;
    HotShader(HotShader&&) noexcept;
    HotShader& operator=(HotShader&&) noexcept;

    // Returns the latest compiled shader module (recreated on reload).
    ShaderPtr shader() const noexcept { return shader_; }

    // Manually trigger recompile from current source (if file path set) or stored source.
    Expected<bool> reload(IDevice* device) noexcept;

    const ShaderCompileDesc& desc() const noexcept { return desc_; }
    bool isDirty() const noexcept { return dirty_; }

private:
    ShaderCompileDesc desc_{};
    IShaderCompiler* compiler_ = nullptr;
    ShaderPtr shader_;
    std::string source_;
    uint64_t watchId_ = ~0ull;
    bool dirty_ = false;
    std::filesystem::file_time_type lastWriteTime_{};
};

}  // namespace aether_lumina_rhi

