// Copyright (c) 2026 bgzsdzzl
// ALSL (Aether Lumina Shading Language) - unified shader source abstraction.
// ALSL is a minimal C-like shading language. Each backend translates ALSL
// source to its native shading language (HLSL for D3D12, GLSL for OpenGL /
// Vulkan) before compiling to the final binary (DXIL / SPIR-V / GLSL).
#pragma once

#include <aether_lumina_rhi/Resources.h>

#include <string>
#include <vector>

namespace aether_lumina_rhi {

// Target shading language for ALSL translation.
enum class ALSLTarget : uint32_t { HLSL, GLSL };

// Translate ALSL source to a backend-native shading language source.
// Returns translated source text. On failure, outLog receives the error.
std::string alslTranslate(const char* source, size_t sourceSize,
                          ALSLTarget target,
                          const char* entryPoint,
                          std::string& outLog) noexcept;

// Simple built-in ALSL examples for testing when no source file is available.
const char* alslDefaultVertexSource() noexcept;
const char* alslDefaultFragmentSource() noexcept;
const char* alslDefaultComputeSource() noexcept;

}  // namespace aether_lumina_rhi
