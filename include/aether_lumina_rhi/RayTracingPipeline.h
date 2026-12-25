// Copyright (c) 2026 bgzsdzzl
// Ray tracing pipeline and shader group descriptors.
#pragma once

#include "Pipeline.h"

namespace aether_lumina_rhi {

enum class RayTracingPipelineFlags : uint32_t {
    None = 0,
    SkipTriangles = 1u << 0,
    SkipAABBs = 1u << 1,
};
using RayTracingPipelineFlagsT = Flags<RayTracingPipelineFlags>;

struct RayTracingShaderGroupDesc {
    enum class Type : uint32_t { General, TrianglesHitGroup, ProceduralHitGroup };
    Type type = Type::General;
    IShader* generalShader = nullptr;
    IShader* closestHitShader = nullptr;
    IShader* anyHitShader = nullptr;
    IShader* intersectionShader = nullptr;
    const char* name = nullptr;
};

struct RayTracingPipelineDesc {
    std::vector<IShader*> shaders;
    std::vector<RayTracingShaderGroupDesc> groups;
    uint32_t maxRecursionDepth = 1;
    uint32_t maxPayloadSize = 32;
    uint32_t maxAttributeSize = 8;
    uint32_t maxCallableSize = 32;
    RayTracingPipelineFlagsT flags = RayTracingPipelineFlags::None;
    std::vector<BindGroupLayoutPtr> bindGroupLayouts;
    uint32_t pushConstantSize = 0;
    const char* name = nullptr;
};

class IRayTracingPipeline : public IPipeline {
public:
    bool isCompute() const noexcept final { return false; }
    bool isRayTracing() const noexcept final { return true; }
    virtual uint32_t shaderGroupHandleSize() const noexcept = 0;
    virtual uint32_t shaderGroupHandleAlignment() const noexcept = 0;
    virtual uint32_t shaderGroupCount() const noexcept = 0;
    virtual const void* shaderGroupHandle(uint32_t groupIndex) const noexcept = 0;
    virtual void* pipelineLayout() const noexcept = 0;
};

}  // namespace aether_lumina_rhi
