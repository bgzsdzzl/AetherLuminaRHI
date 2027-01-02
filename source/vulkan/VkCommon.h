// Copyright (c) 2026 bgzsdzzl
// Vulkan backend shared helpers and enum conversions.
#pragma once

#if defined(_WIN32)
#define VK_USE_PLATFORM_WIN32_KHR
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__ANDROID__)
// Android: platform surfaces come through ANativeWindow (VK_KHR_android_surface);
// no X11 headers exist in the NDK sysroot.
#define VK_USE_PLATFORM_ANDROID_KHR
#elif defined(__linux__)
#define VK_USE_PLATFORM_XLIB_KHR
#include <X11/Xlib.h>
// X11 defines None/Always as macros; they collide with aether_lumina_rhi enum values.
#undef None
#undef Always
#endif
#include <vulkan/vulkan.h>

#include "aether_lumina_rhi/aether_lumina_rhi.h"

#include <array>
#include <cstring>
#include <string>
#include <vector>

namespace aether_lumina_rhi::vk {

inline Error toError(VkResult result) noexcept {
    switch (result) {
        case VK_SUCCESS: return Error::None;
        case VK_ERROR_OUT_OF_HOST_MEMORY:
        case VK_ERROR_OUT_OF_DEVICE_MEMORY: return Error::OutOfMemory;
        case VK_ERROR_DEVICE_LOST: return Error::DeviceLost;
        case VK_ERROR_OUT_OF_DATE_KHR: return Error::OutOfDate;
        case VK_TIMEOUT: return Error::Timeout;
        case VK_ERROR_EXTENSION_NOT_PRESENT:
        case VK_ERROR_FEATURE_NOT_PRESENT: return Error::NotSupported;
        case VK_ERROR_VALIDATION_FAILED_EXT: return Error::ValidationFailed;
        default: return Error::Unknown;
    }
}

inline bool ok(VkResult result) noexcept { return result == VK_SUCCESS; }

inline Expected<void> check(VkResult result, const char* operation) noexcept {
    if (ok(result)) return Expected<void>{};
    RHI_ERROR("vulkan", operation, " failed: ", static_cast<int>(result), " (", errorToString(toError(result)), ")");
    return unexpected(toError(result));
}

inline VkFormat toVk(Format f) noexcept {
    switch (f) {
        case Format::R8Unorm: return VK_FORMAT_R8_UNORM;
        case Format::R8Snorm: return VK_FORMAT_R8_SNORM;
        case Format::R8Uint: return VK_FORMAT_R8_UINT;
        case Format::R8Sint: return VK_FORMAT_R8_SINT;
        case Format::RG8Unorm: return VK_FORMAT_R8G8_UNORM;
        case Format::RG8Snorm: return VK_FORMAT_R8G8_SNORM;
        case Format::RG8Uint: return VK_FORMAT_R8G8_UINT;
        case Format::RG8Sint: return VK_FORMAT_R8G8_SINT;
        case Format::RGBA8Unorm: return VK_FORMAT_R8G8B8A8_UNORM;
        case Format::RGBA8UnormSrgb: return VK_FORMAT_R8G8B8A8_SRGB;
        case Format::RGBA8Snorm: return VK_FORMAT_R8G8B8A8_SNORM;
        case Format::RGBA8Uint: return VK_FORMAT_R8G8B8A8_UINT;
        case Format::RGBA8Sint: return VK_FORMAT_R8G8B8A8_SINT;
        case Format::BGRA8Unorm: return VK_FORMAT_B8G8R8A8_UNORM;
        case Format::BGRA8UnormSrgb: return VK_FORMAT_B8G8R8A8_SRGB;
        case Format::RGB10A2Unorm: return VK_FORMAT_A2R10G10B10_UNORM_PACK32;
        case Format::R16Unorm: return VK_FORMAT_R16_UNORM;
        case Format::R16Snorm: return VK_FORMAT_R16_SNORM;
        case Format::R16Uint: return VK_FORMAT_R16_UINT;
        case Format::R16Sint: return VK_FORMAT_R16_SINT;
        case Format::R16Float: return VK_FORMAT_R16_SFLOAT;
        case Format::RG16Unorm: return VK_FORMAT_R16G16_UNORM;
        case Format::RG16Snorm: return VK_FORMAT_R16G16_SNORM;
        case Format::RG16Uint: return VK_FORMAT_R16G16_UINT;
        case Format::RG16Sint: return VK_FORMAT_R16G16_SINT;
        case Format::RG16Float: return VK_FORMAT_R16G16_SFLOAT;
        case Format::RGBA16Unorm: return VK_FORMAT_R16G16B16A16_UNORM;
        case Format::RGBA16Snorm: return VK_FORMAT_R16G16B16A16_SNORM;
        case Format::RGBA16Uint: return VK_FORMAT_R16G16B16A16_UINT;
        case Format::RGBA16Sint: return VK_FORMAT_R16G16B16A16_SINT;
        case Format::RGBA16Float: return VK_FORMAT_R16G16B16A16_SFLOAT;
        case Format::R32Uint: return VK_FORMAT_R32_UINT;
        case Format::R32Sint: return VK_FORMAT_R32_SINT;
        case Format::R32Float: return VK_FORMAT_R32_SFLOAT;
        case Format::RG32Uint: return VK_FORMAT_R32G32_UINT;
        case Format::RG32Sint: return VK_FORMAT_R32G32_SINT;
        case Format::RG32Float: return VK_FORMAT_R32G32_SFLOAT;
        case Format::RGB32Uint: return VK_FORMAT_R32G32B32_UINT;
        case Format::RGB32Sint: return VK_FORMAT_R32G32B32_SINT;
        case Format::RGB32Float: return VK_FORMAT_R32G32B32_SFLOAT;
        case Format::RGBA32Uint: return VK_FORMAT_R32G32B32A32_UINT;
        case Format::RGBA32Sint: return VK_FORMAT_R32G32B32A32_SINT;
        case Format::RGBA32Float: return VK_FORMAT_R32G32B32A32_SFLOAT;
        case Format::D16Unorm: return VK_FORMAT_D16_UNORM;
        case Format::D32Float: return VK_FORMAT_D32_SFLOAT;
        case Format::D24UnormS8Uint: return VK_FORMAT_D24_UNORM_S8_UINT;
        case Format::D32FloatS8Uint: return VK_FORMAT_D32_SFLOAT_S8_UINT;
        case Format::S8Uint: return VK_FORMAT_S8_UINT;
        default: return VK_FORMAT_UNDEFINED;
    }
}

inline VkBufferUsageFlags toVk(Flags<BufferUsage> usage) noexcept {
    VkBufferUsageFlags flags = 0;
    if (usage.has(BufferUsage::TransferSrc)) flags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (usage.has(BufferUsage::TransferDst)) flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (usage.has(BufferUsage::Uniform)) flags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (usage.has(BufferUsage::Storage)) flags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (usage.has(BufferUsage::Vertex)) flags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (usage.has(BufferUsage::Index)) flags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (usage.has(BufferUsage::Indirect)) flags |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    if (usage.has(BufferUsage::QueryResolve)) flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (usage.has(BufferUsage::AccelerationStructureBuildInput))
        flags |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    if (usage.has(BufferUsage::AccelerationStructureStorage))
        flags |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR;
    if (usage.has(BufferUsage::ShaderBindingTable)) flags |= VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR;
    return flags;
}

inline VkImageUsageFlags toVk(Flags<ImageUsage> usage) noexcept {
    VkImageUsageFlags flags = 0;
    if (usage.has(ImageUsage::TransferSrc)) flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (usage.has(ImageUsage::TransferDst)) flags |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (usage.has(ImageUsage::Sampled)) flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (usage.has(ImageUsage::Storage)) flags |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (usage.has(ImageUsage::ColorAttachment)) flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (usage.has(ImageUsage::DepthStencilAttachment)) flags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (usage.has(ImageUsage::InputAttachment)) flags |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    return flags;
}

inline VkShaderStageFlagBits toVk(ShaderStage stage) noexcept {
    switch (stage) {
        case ShaderStage::Vertex: return VK_SHADER_STAGE_VERTEX_BIT;
        case ShaderStage::Fragment: return VK_SHADER_STAGE_FRAGMENT_BIT;
        case ShaderStage::Compute: return VK_SHADER_STAGE_COMPUTE_BIT;
        case ShaderStage::RayGeneration: return VK_SHADER_STAGE_RAYGEN_BIT_KHR;
        case ShaderStage::Miss: return VK_SHADER_STAGE_MISS_BIT_KHR;
        case ShaderStage::ClosestHit: return VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
        case ShaderStage::AnyHit: return VK_SHADER_STAGE_ANY_HIT_BIT_KHR;
        case ShaderStage::Intersection: return VK_SHADER_STAGE_INTERSECTION_BIT_KHR;
        case ShaderStage::Callable: return VK_SHADER_STAGE_CALLABLE_BIT_KHR;
        default: return static_cast<VkShaderStageFlagBits>(0);
    }
}

inline VkShaderStageFlags toVkShaderStages(Flags<ShaderStage> stages) noexcept {
    VkShaderStageFlags flags = 0;
    if (stages.has(ShaderStage::Vertex)) flags |= VK_SHADER_STAGE_VERTEX_BIT;
    if (stages.has(ShaderStage::Fragment)) flags |= VK_SHADER_STAGE_FRAGMENT_BIT;
    if (stages.has(ShaderStage::Compute)) flags |= VK_SHADER_STAGE_COMPUTE_BIT;
    if (stages.has(ShaderStage::RayGeneration)) flags |= VK_SHADER_STAGE_RAYGEN_BIT_KHR;
    if (stages.has(ShaderStage::Miss)) flags |= VK_SHADER_STAGE_MISS_BIT_KHR;
    if (stages.has(ShaderStage::ClosestHit)) flags |= VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
    if (stages.has(ShaderStage::AnyHit)) flags |= VK_SHADER_STAGE_ANY_HIT_BIT_KHR;
    if (stages.has(ShaderStage::Intersection)) flags |= VK_SHADER_STAGE_INTERSECTION_BIT_KHR;
    if (stages.has(ShaderStage::Callable)) flags |= VK_SHADER_STAGE_CALLABLE_BIT_KHR;
    return flags;
}

inline VkPipelineStageFlags toVk(Flags<PipelineStage> stages) noexcept {
    VkPipelineStageFlags flags = 0;
    if (stages.has(PipelineStage::TopOfPipe)) flags |= VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    if (stages.has(PipelineStage::Transfer)) flags |= VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (stages.has(PipelineStage::VertexInput)) flags |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
    if (stages.has(PipelineStage::VertexShader)) flags |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
    if (stages.has(PipelineStage::FragmentShader)) flags |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    if (stages.has(PipelineStage::EarlyFragmentTests)) flags |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    if (stages.has(PipelineStage::LateFragmentTests)) flags |= VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    if (stages.has(PipelineStage::ColorAttachmentOutput)) flags |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (stages.has(PipelineStage::ComputeShader)) flags |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    if (stages.has(PipelineStage::BottomOfPipe)) flags |= VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    if (stages.has(PipelineStage::Host)) flags |= VK_PIPELINE_STAGE_HOST_BIT;
    if (stages.has(PipelineStage::RayTracingShader)) flags |= VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
    if (stages.has(PipelineStage::AccelerationStructureBuild))
        flags |= VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    return flags;
}

inline VkAccessFlags toVk(Flags<Access> access) noexcept {
    VkAccessFlags flags = 0;
    if (access.has(Access::IndirectCommandRead)) flags |= VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    if (access.has(Access::IndexRead)) flags |= VK_ACCESS_INDEX_READ_BIT;
    if (access.has(Access::VertexAttributeRead)) flags |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    if (access.has(Access::UniformRead)) flags |= VK_ACCESS_UNIFORM_READ_BIT;
    if (access.has(Access::InputAttachmentRead)) flags |= VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
    if (access.has(Access::ShaderRead)) flags |= VK_ACCESS_SHADER_READ_BIT;
    if (access.has(Access::ShaderWrite)) flags |= VK_ACCESS_SHADER_WRITE_BIT;
    if (access.has(Access::ColorAttachmentRead)) flags |= VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    if (access.has(Access::ColorAttachmentWrite)) flags |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    if (access.has(Access::DepthStencilAttachmentRead)) flags |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    if (access.has(Access::DepthStencilAttachmentWrite)) flags |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    if (access.has(Access::TransferRead)) flags |= VK_ACCESS_TRANSFER_READ_BIT;
    if (access.has(Access::TransferWrite)) flags |= VK_ACCESS_TRANSFER_WRITE_BIT;
    if (access.has(Access::HostRead)) flags |= VK_ACCESS_HOST_READ_BIT;
    if (access.has(Access::HostWrite)) flags |= VK_ACCESS_HOST_WRITE_BIT;
    if (access.has(Access::MemoryRead)) flags |= VK_ACCESS_MEMORY_READ_BIT;
    if (access.has(Access::MemoryWrite)) flags |= VK_ACCESS_MEMORY_WRITE_BIT;
    if (access.has(Access::AccelerationStructureRead)) flags |= VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    if (access.has(Access::AccelerationStructureWrite)) flags |= VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    return flags;
}

inline VkImageLayout toVk(ImageLayout layout) noexcept {
    switch (layout) {
        case ImageLayout::Undefined: return VK_IMAGE_LAYOUT_UNDEFINED;
        case ImageLayout::General: return VK_IMAGE_LAYOUT_GENERAL;
        case ImageLayout::ColorAttachment: return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        case ImageLayout::DepthStencilAttachment: return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        case ImageLayout::ShaderReadOnly: return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        case ImageLayout::TransferSrc: return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        case ImageLayout::TransferDst: return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        case ImageLayout::DepthStencilReadOnly: return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        case ImageLayout::Present: return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    return VK_IMAGE_LAYOUT_UNDEFINED;
}

inline VkFilter toVk(Filter f) noexcept { return f == Filter::Linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST; }
inline VkSamplerMipmapMode toVk(SamplerMipmapMode m) noexcept {
    return m == SamplerMipmapMode::Linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
}
inline VkSamplerAddressMode toVk(AddressMode m) noexcept {
    switch (m) {
        case AddressMode::Repeat: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        case AddressMode::MirroredRepeat: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case AddressMode::ClampToEdge: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case AddressMode::ClampToBorder: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    }
    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
}
inline VkBorderColor toVk(BorderColor c) noexcept {
    switch (c) {
        case BorderColor::FloatTransparentBlack: return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
        case BorderColor::FloatOpaqueBlack: return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
        case BorderColor::FloatOpaqueWhite: return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    }
    return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
}
inline VkCompareOp toVk(CompareOp op) noexcept {
    switch (op) {
        case CompareOp::Never: return VK_COMPARE_OP_NEVER;
        case CompareOp::Less: return VK_COMPARE_OP_LESS;
        case CompareOp::Equal: return VK_COMPARE_OP_EQUAL;
        case CompareOp::LessEqual: return VK_COMPARE_OP_LESS_OR_EQUAL;
        case CompareOp::Greater: return VK_COMPARE_OP_GREATER;
        case CompareOp::NotEqual: return VK_COMPARE_OP_NOT_EQUAL;
        case CompareOp::GreaterEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
        case CompareOp::Always: return VK_COMPARE_OP_ALWAYS;
    }
    return VK_COMPARE_OP_ALWAYS;
}
inline VkDescriptorType toVk(DescriptorType t) noexcept {
    switch (t) {
        case DescriptorType::UniformBuffer: return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        case DescriptorType::StorageBuffer: return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case DescriptorType::UniformBufferDynamic: return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        case DescriptorType::StorageBufferDynamic: return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
        case DescriptorType::SampledImage: return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        case DescriptorType::StorageImage: return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        case DescriptorType::Sampler: return VK_DESCRIPTOR_TYPE_SAMPLER;
        case DescriptorType::CombinedImageSampler: return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        case DescriptorType::AccelerationStructure: return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    }
    return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
}
inline VkPrimitiveTopology toVk(PrimitiveTopology t) noexcept {
    switch (t) {
        case PrimitiveTopology::PointList: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
        case PrimitiveTopology::LineList: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        case PrimitiveTopology::LineStrip: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
        case PrimitiveTopology::TriangleList: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        case PrimitiveTopology::TriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        case PrimitiveTopology::LineListWithAdjacency: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY;
        case PrimitiveTopology::LineStripWithAdjacency: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
        case PrimitiveTopology::TriangleListWithAdjacency: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY;
        case PrimitiveTopology::TriangleStripWithAdjacency: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
        case PrimitiveTopology::PatchList: return VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}
inline VkVertexInputRate toVk(VertexInputRate r) noexcept {
    return r == VertexInputRate::Instance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
}
inline VkCullModeFlags toVk(CullMode c) noexcept {
    switch (c) {
        case CullMode::None: return VK_CULL_MODE_NONE;
        case CullMode::Front: return VK_CULL_MODE_FRONT_BIT;
        case CullMode::Back: return VK_CULL_MODE_BACK_BIT;
        case CullMode::FrontAndBack: return VK_CULL_MODE_FRONT_AND_BACK;
    }
    return VK_CULL_MODE_NONE;
}
inline VkFrontFace toVk(FrontFace f) noexcept {
    return f == FrontFace::Clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
}
inline VkPolygonMode toVk(FillMode f) noexcept {
    switch (f) {
        case FillMode::Wireframe: return VK_POLYGON_MODE_LINE;
        case FillMode::Points: return VK_POLYGON_MODE_POINT;
        default: return VK_POLYGON_MODE_FILL;
    }
}
inline VkBlendFactor toVk(BlendFactor f) noexcept {
    switch (f) {
        case BlendFactor::Zero: return VK_BLEND_FACTOR_ZERO;
        case BlendFactor::One: return VK_BLEND_FACTOR_ONE;
        case BlendFactor::SrcColor: return VK_BLEND_FACTOR_SRC_COLOR;
        case BlendFactor::OneMinusSrcColor: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case BlendFactor::DstColor: return VK_BLEND_FACTOR_DST_COLOR;
        case BlendFactor::OneMinusDstColor: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        case BlendFactor::SrcAlpha: return VK_BLEND_FACTOR_SRC_ALPHA;
        case BlendFactor::OneMinusSrcAlpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        case BlendFactor::DstAlpha: return VK_BLEND_FACTOR_DST_ALPHA;
        case BlendFactor::OneMinusDstAlpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
        case BlendFactor::ConstantColor: return VK_BLEND_FACTOR_CONSTANT_COLOR;
        case BlendFactor::OneMinusConstantColor: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    }
    return VK_BLEND_FACTOR_ONE;
}
inline VkBlendOp toVk(BlendOp op) noexcept {
    switch (op) {
        case BlendOp::Subtract: return VK_BLEND_OP_SUBTRACT;
        case BlendOp::ReverseSubtract: return VK_BLEND_OP_REVERSE_SUBTRACT;
        case BlendOp::Min: return VK_BLEND_OP_MIN;
        case BlendOp::Max: return VK_BLEND_OP_MAX;
        default: return VK_BLEND_OP_ADD;
    }
}
inline VkColorComponentFlags toVk(Flags<ColorComponent> mask) noexcept {
    VkColorComponentFlags flags = 0;
    if (mask.has(ColorComponent::R)) flags |= VK_COLOR_COMPONENT_R_BIT;
    if (mask.has(ColorComponent::G)) flags |= VK_COLOR_COMPONENT_G_BIT;
    if (mask.has(ColorComponent::B)) flags |= VK_COLOR_COMPONENT_B_BIT;
    if (mask.has(ColorComponent::A)) flags |= VK_COLOR_COMPONENT_A_BIT;
    return flags;
}
inline VkIndexType toVk(IndexType t) noexcept {
    return t == IndexType::Uint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
}
inline VkAttachmentLoadOp toVk(AttachmentLoadOp op) noexcept {
    return op == AttachmentLoadOp::Clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
         : op == AttachmentLoadOp::Load  ? VK_ATTACHMENT_LOAD_OP_LOAD
                                        : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
}
inline VkAttachmentStoreOp toVk(AttachmentStoreOp op) noexcept {
    return op == AttachmentStoreOp::Store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
}
inline VkSampleCountFlagBits toVk(SampleCount c) noexcept {
    switch (c) {
        case SampleCount::X2: return VK_SAMPLE_COUNT_2_BIT;
        case SampleCount::X4: return VK_SAMPLE_COUNT_4_BIT;
        case SampleCount::X8: return VK_SAMPLE_COUNT_8_BIT;
        case SampleCount::X16: return VK_SAMPLE_COUNT_16_BIT;
        default: return VK_SAMPLE_COUNT_1_BIT;
    }
}
inline VkImageAspectFlags toVk(TextureAspect a) noexcept {
    switch (a) {
        case TextureAspect::Depth: return VK_IMAGE_ASPECT_DEPTH_BIT;
        case TextureAspect::Stencil: return VK_IMAGE_ASPECT_STENCIL_BIT;
        case TextureAspect::DepthStencil: return static_cast<VkImageAspectFlags>(VK_IMAGE_ASPECT_DEPTH_BIT) | VK_IMAGE_ASPECT_STENCIL_BIT;
        default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}
inline VkQueryType toVk(QueryType t) noexcept {
    return t == QueryType::Timestamp ? VK_QUERY_TYPE_TIMESTAMP : VK_QUERY_TYPE_OCCLUSION;
}
inline VkDynamicState toVk(DynamicState s) noexcept {
    switch (s) {
        case DynamicState::Viewport: return VK_DYNAMIC_STATE_VIEWPORT;
        case DynamicState::Scissor: return VK_DYNAMIC_STATE_SCISSOR;
        case DynamicState::LineWidth: return VK_DYNAMIC_STATE_LINE_WIDTH;
        case DynamicState::DepthBias: return VK_DYNAMIC_STATE_DEPTH_BIAS;
        case DynamicState::BlendConstants: return VK_DYNAMIC_STATE_BLEND_CONSTANTS;
        default: return VK_DYNAMIC_STATE_VIEWPORT;
    }
}
inline VkStencilOp toVk(StencilOp op) noexcept {
    switch (op) {
        case StencilOp::Zero: return VK_STENCIL_OP_ZERO;
        case StencilOp::Replace: return VK_STENCIL_OP_REPLACE;
        case StencilOp::IncrementSaturate: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
        case StencilOp::DecrementSaturate: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
        case StencilOp::Invert: return VK_STENCIL_OP_INVERT;
        default: return VK_STENCIL_OP_KEEP;
    }
}
inline VkPresentModeKHR toVk(PresentMode m) noexcept {
    switch (m) {
        case PresentMode::Immediate: return VK_PRESENT_MODE_IMMEDIATE_KHR;
        case PresentMode::Mailbox: return VK_PRESENT_MODE_MAILBOX_KHR;
        case PresentMode::FifoRelaxed: return VK_PRESENT_MODE_FIFO_RELAXED_KHR;
        default: return VK_PRESENT_MODE_FIFO_KHR;
    }
}

inline VkImageType imageType(TextureType t) noexcept {
    switch (t) {
        case TextureType::Texture1D: return VK_IMAGE_TYPE_1D;
        case TextureType::Texture3D: return VK_IMAGE_TYPE_3D;
        default: return VK_IMAGE_TYPE_2D;
    }
}
inline VkImageViewType imageViewType(TextureType t, bool array) noexcept {
    switch (t) {
        case TextureType::Texture1D: return array ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
        case TextureType::Texture3D: return VK_IMAGE_VIEW_TYPE_3D;
        default: return array ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    }
}

inline VkImageSubresourceRange toVk(const SubresourceRange& r, uint32_t mipCount, uint32_t layerCount) noexcept {
    VkImageSubresourceRange range{};
    range.aspectMask = toVk(r.aspect);
    range.baseMipLevel = r.baseMipLevel;
    range.levelCount = r.mipLevelCount == 0 ? VK_REMAINING_MIP_LEVELS : r.mipLevelCount;
    range.baseArrayLayer = r.baseArrayLayer;
    range.layerCount = r.arrayLayerCount == 0 ? VK_REMAINING_ARRAY_LAYERS : r.arrayLayerCount;
    (void)mipCount; (void)layerCount;
    return range;
}

inline uint32_t vulkanVersion(uint32_t major, uint32_t minor, uint32_t patch) noexcept {
    return VK_MAKE_API_VERSION(0, major, minor, patch);
}

}  // namespace aether_lumina_rhi::vk

