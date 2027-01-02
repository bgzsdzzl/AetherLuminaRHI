// Copyright (c) 2026 bgzsdzzl
// Internal backend factory declarations.
#pragma once

#include "aether_lumina_rhi/aether_lumina_rhi.h"

// Desktop only: Android's system libvulkan.so exports just the 1.0 core and
// WSI symbols, so the 1.1/ray-tracing bindings the Vulkan backend uses cannot
// be resolved there. Android targets the GLES backend instead.
#if !defined(__ANDROID__)
namespace aether_lumina_rhi::vk {
Expected<InstancePtr> createVulkanInstance(const InstanceDesc& desc);
}
#endif

#if defined(_WIN32)
namespace aether_lumina_rhi::d3d12 {
Expected<InstancePtr> createD3D12Instance(const InstanceDesc& desc);
}
#endif
#if defined(_WIN32) && defined(_MSC_VER)
namespace aether_lumina_rhi::d3d11 {
Expected<InstancePtr> createD3D11Instance(const InstanceDesc& desc);
}
#endif

#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
namespace aether_lumina_rhi::opengl {
Expected<InstancePtr> createOpenGLInstance(const InstanceDesc& desc);
}
#endif
#if defined(_WIN32) || defined(__linux__) || defined(__ANDROID__)
namespace aether_lumina_rhi::gles {
Expected<InstancePtr> createGLESInstance(const InstanceDesc& desc);
}
#endif
