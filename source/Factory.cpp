// Copyright (c) 2026 bgzsdzzl
// Public factory dispatching to the selected backend.
#include "Backends.h"
#include "aether_lumina_rhi/aether_lumina_rhi.h"

namespace aether_lumina_rhi {

Expected<InstancePtr> createInstance(const InstanceDesc& desc) {
    switch (desc.preferredBackend) {
        case Backend::Vulkan: return vk::createVulkanInstance(desc);
        case Backend::D3D12:
#if defined(_WIN32)
            return d3d12::createD3D12Instance(desc);
#else
            return unexpected(Error::NotSupported);
#endif
        case Backend::D3D11:
#if defined(_WIN32) && defined(_MSC_VER)
            return d3d11::createD3D11Instance(desc);
#else
            return unexpected(Error::NotSupported);
#endif
        case Backend::OpenGLES:
#if defined(_WIN32) || defined(__linux__)
            return gles::createGLESInstance(desc);
#else
            return unexpected(Error::NotSupported);
#endif
        case Backend::OpenGL:
#if defined(_WIN32) || defined(__linux__)
            return opengl::createOpenGLInstance(desc);
#else
            return unexpected(Error::NotSupported);
#endif
        case Backend::Null: return unexpected(Error::NotSupported);
    }
    return unexpected(Error::InvalidArgument);
}

const char* backendName(Backend backend) noexcept {
    switch (backend) {
        case Backend::Vulkan: return "Vulkan";
        case Backend::D3D12: return "D3D12 (12.1)";
        case Backend::D3D11: return "D3D11";
        case Backend::OpenGL: return "OpenGL (4.5)";
        case Backend::OpenGLES: return "OpenGL ES";
        case Backend::Null: return "Null";
    }
    return "Unknown";
}

}  // namespace aether_lumina_rhi

