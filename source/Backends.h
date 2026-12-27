// Copyright (c) 2026 bgzsdzzl
// Internal backend factory declarations.
#pragma once

#include "aether_lumina_rhi/aether_lumina_rhi.h"

namespace aether_lumina_rhi::vk {
Expected<InstancePtr> createVulkanInstance(const InstanceDesc& desc);
}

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

#if defined(_WIN32) || defined(__linux__)
namespace aether_lumina_rhi::opengl {
Expected<InstancePtr> createOpenGLInstance(const InstanceDesc& desc);
}
namespace aether_lumina_rhi::gles {
Expected<InstancePtr> createGLESInstance(const InstanceDesc& desc);
}
#endif

