// Copyright (c) 2026 bgzsdzzl
// Shader reflection helpers, used to derive bind group layouts and vertex inputs.
#pragma once

#include "aether_lumina_rhi/aether_lumina_rhi.h"

namespace aether_lumina_rhi {

struct ShaderBindingReflection {
    std::string name;
    uint32_t binding = 0;
    uint32_t set = 0;
    DescriptorType type = DescriptorType::UniformBuffer;
    ShaderStage stages = ShaderStage::Vertex;
    uint32_t count = 1;
};

struct VertexInputReflection {
    std::string semanticName = "TEXCOORD";
    uint32_t semanticIndex = 0;
    uint32_t location = 0;
    Format format = Format::Undefined;
    uint32_t offset = 0;
};

struct ShaderReflection {
    std::vector<ShaderBindingReflection> bindings;
    std::vector<VertexInputReflection> vertexInputs;
};

RHI_API Expected<ShaderReflection> reflectShader(IShader* shader);

// Derives one layout per descriptor set found in the reflection.
RHI_API std::vector<BindGroupLayoutPtr> createLayoutsFromReflection(
    IDevice* device, const ShaderReflection& reflection, ShaderStage stage);

// Derives vertex buffer bindings and attributes from reflected vertex inputs.
struct ReflectedVertexLayout {
    std::vector<VertexBufferDesc> buffers;
    std::vector<VertexAttributeDesc> attributes;
};
RHI_API ReflectedVertexLayout createVertexLayoutFromReflection(const ShaderReflection& reflection);

}  // namespace aether_lumina_rhi

