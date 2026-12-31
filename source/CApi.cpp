// Minimal C ABI implementation.
#include "aether_lumina_rhi/capi.h"

#include "aether_lumina_rhi/Device.h"
#include "aether_lumina_rhi/rhi.h"

#include <cstdio>
#include <new>
#include <utility>

namespace {

void set_error(alr_error* error, const char* message) {
    if (!error) return;
    if (message && message[0] != '\0') {
        std::snprintf(error->message, sizeof(error->message), "%s", message);
    } else {
        error->message[0] = '\0';
    }
}

void clear_error(alr_error* error) {
    if (error) error->message[0] = '\0';
}

}  // namespace

struct alr_instance {
    aether_lumina_rhi::InstancePtr instance;
};

struct alr_device {
    aether_lumina_rhi::DevicePtr device;
};

struct alr_buffer {
    aether_lumina_rhi::BufferPtr buffer;
};

extern "C" {

const char* alr_version_string(void) {
    return aether_lumina_rhi::versionString();
}

uint32_t alr_version_major(void) {
    return aether_lumina_rhi::versionMajor();
}

uint32_t alr_version_minor(void) {
    return aether_lumina_rhi::versionMinor();
}

uint32_t alr_version_patch(void) {
    return aether_lumina_rhi::versionPatch();
}

int alr_create_instance(alr_backend backend, alr_instance** out_instance, alr_error* error) {
    if (!out_instance) {
        set_error(error, "out_instance is null");
        return 1;
    }
    *out_instance = nullptr;
    clear_error(error);

    aether_lumina_rhi::InstanceDesc desc{};
    switch (backend) {
        case ALR_BACKEND_VULKAN: desc.preferredBackend = aether_lumina_rhi::Backend::Vulkan; break;
        case ALR_BACKEND_D3D12: desc.preferredBackend = aether_lumina_rhi::Backend::D3D12; break;
        case ALR_BACKEND_OPENGL: desc.preferredBackend = aether_lumina_rhi::Backend::OpenGL; break;
        default: set_error(error, "unknown backend"); return 1;
    }

    auto instance = aether_lumina_rhi::createInstance(desc);
    if (!instance) {
        set_error(error, aether_lumina_rhi::errorToString(instance.error()));
        return 1;
    }

    auto* created = new (std::nothrow) alr_instance{aether_lumina_rhi::InstancePtr(std::move(instance.value()))};
    if (!created) {
        set_error(error, "out of memory");
        return 1;
    }
    *out_instance = created;
    return 0;
}

void alr_destroy_instance(alr_instance* instance) {
    delete instance;
}

const char* alr_instance_backend_name(const alr_instance* instance) {
    if (!instance || !instance->instance) return "none";
    return instance->instance->backendName();
}

int alr_device_create(alr_instance* instance, alr_device** out_device, alr_error* error) {
    if (!instance || !instance->instance) {
        set_error(error, "instance is null");
        return 1;
    }
    if (!out_device) {
        set_error(error, "out_device is null");
        return 1;
    }
    *out_device = nullptr;
    clear_error(error);

    aether_lumina_rhi::DeviceDesc desc{};
    auto device = instance->instance->createDevice(desc);
    if (!device) {
        set_error(error, "failed to create device");
        return 1;
    }

    auto* created = new (std::nothrow) alr_device{aether_lumina_rhi::DevicePtr(std::move(device))};
    if (!created) {
        set_error(error, "out of memory");
        return 1;
    }
    *out_device = created;
    return 0;
}

void alr_device_destroy(alr_device* device) {
    delete device;
}

int alr_device_wait_idle(alr_device* device, alr_error* error) {
    if (!device || !device->device) {
        set_error(error, "device is null");
        return 1;
    }
    device->device->waitIdle();
    return 0;
}

int alr_buffer_create(alr_device* device, uint64_t size, uint32_t usage,
                     const void* data, uint64_t data_size,
                     alr_buffer** out_buffer, alr_error* error) {
    if (!device || !device->device) {
        set_error(error, "device is null");
        return 1;
    }
    if (!out_buffer) {
        set_error(error, "out_buffer is null");
        return 1;
    }
    if (size == 0) {
        set_error(error, "buffer size must be greater than zero");
        return 1;
    }
    if (data && data_size != size) {
        set_error(error, "data size must match buffer size");
        return 1;
    }
    if (!data && data_size != 0) {
        set_error(error, "data pointer is null but data size is non-zero");
        return 1;
    }

    *out_buffer = nullptr;
    clear_error(error);

    aether_lumina_rhi::BufferDesc desc{};
    desc.size = size;
    desc.usage = aether_lumina_rhi::Flags<aether_lumina_rhi::BufferUsage>(usage);
    desc.memory = data ? aether_lumina_rhi::MemoryUsage::CpuToGpu
                      : aether_lumina_rhi::MemoryUsage::GpuOnly;
    desc.initialData = data;

    auto buffer = device->device->createBuffer(desc);
    if (!buffer) {
        set_error(error, aether_lumina_rhi::errorToString(buffer.error()));
        return 1;
    }

    auto* created = new (std::nothrow) alr_buffer{aether_lumina_rhi::BufferPtr(std::move(buffer.value()))};
    if (!created) {
        set_error(error, "out of memory");
        return 1;
    }
    *out_buffer = created;
    return 0;
}

void alr_buffer_destroy(alr_buffer* buffer) {
    delete buffer;
}

uint64_t alr_buffer_size(const alr_buffer* buffer) {
    return buffer ? buffer->buffer->size() : 0;
}

}  // extern "C"
