// Copyright (c) 2026 bgzsdzzl
// ALSL (Aether Lumina Shading Language) v2 - unified shader source abstraction.
//
// ALSL is a compact C-like shading language translated to a backend-native
// shading language before final compilation (DXIL / SPIR-V / GLSL):
//
//   ALSL -> HLSL  : D3D11 (FXC) and D3D12 (DXC)
//   ALSL -> GLSL  : desktop OpenGL (GLSL 430 core)
//   ALSL -> GLSL_ES : OpenGL ES 3.0 / Android (GLSL 300 es)
//   ALSL -> GLSL_VULKAN : Vulkan SPIR-V via glslang (GLSL 450 core)
//
// Language overview
// -----------------
// Attributes (may precede a declaration, or follow the declared name):
//   [[binding(set, slot)]]   resource / uniform binding
//   [[semantic("NAME")]]     HLSL semantic (e.g. "SV_POSITION", "SV_TARGET0")
//   [[location(n)]]          explicit GLSL in/out location
//   [[numthreads(x,y,z)]]    compute group size
//   [[builtin("NAME")]]      explicit GLSL built-in name
//   : SEMANTIC               short form of [[semantic("SEMANTIC")]] on params
//
// Types:
//   void, bool, int, uint, float, half, double
//   boolN / intN / uintN / floatN / halfN (N = 2..4)
//   floatNxM / halfNxM (N,M = 2..4)
//   struct, cbuffer, texture2D, texture3D, textureCube, texture2DArray
//   sampler2D, sampler3D, samplerCube, sampler
//   StructuredBuffer<T>, RWStructuredBuffer<T>
//   ByteAddressBuffer, RWByteAddressBuffer (HLSL targets only)
//
// Intrinsics with cross-target mapping:
//   mul, texture, textureLod, textureGrad, textureLoad,
//   saturate, lerp, mix, frac, atan2, rsqrt, ddx, ddy, fmod,
//   asfloat, asint, asuint, plus common GLSL/HLSL math built-ins.
//
// Semantic mapping (stage-aware):
//   SV_Position, SV_Target[0..7], SV_Depth, SV_IsFrontFace,
//   SV_VertexID, SV_InstanceID, SV_DispatchThreadID, SV_GroupID,
//   SV_GroupThreadID, SV_GroupIndex -> native GLSL built-ins / outputs;
//   all other semantics receive deterministic layout(location = N) bindings.
//
// Translation is dependency-free and noexcept; syntax errors produce an empty
// result and a line-numbered diagnostic in outLog.
#pragma once

#include <aether_lumina_rhi/alsl/Ast.h>
#include <aether_lumina_rhi/Resources.h>

#include <cstddef>
#include <string>

namespace aether_lumina_rhi {

// Target shading language for ALSL translation.
enum class ALSLTarget : uint32_t {
    HLSL,          // HLSL for D3D11 / D3D12
    GLSL,          // Desktop GLSL 430 core for OpenGL
    GLSL_ES,       // GLSL ES 3.00 for OpenGL ES / Android
    GLSL_VULKAN,   // GLSL 450 core for Vulkan SPIR-V
};

// Human-readable target name (for diagnostics and logging).
const char* alslTargetName(ALSLTarget target) noexcept;

// Translate ALSL source to a backend-native shading language source.
// `stage` drives semantic mapping and entry-point inference; `entryPoint`
// overrides the entry function name (empty/null infers from the stage).
// Returns translated source text. On failure, outLog receives the error.
std::string alslTranslate(const char* source, size_t sourceSize,
                          ALSLTarget target,
                          ShaderStage stage,
                          const char* entryPoint,
                          std::string& outLog) noexcept;

// Backward-compatible overload: stage is inferred from entryPoint and
// declaration attributes, defaulting to ShaderStage::Vertex.
std::string alslTranslate(const char* source, size_t sourceSize,
                          ALSLTarget target,
                          const char* entryPoint,
                          std::string& outLog) noexcept;

// Simple built-in ALSL examples for testing when no source file is available.
const char* alslDefaultVertexSource() noexcept;
const char* alslDefaultFragmentSource() noexcept;
const char* alslDefaultComputeSource() noexcept;

}  // namespace aether_lumina_rhi
