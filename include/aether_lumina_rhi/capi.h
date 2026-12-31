// Minimal C ABI for AetherLuminaRHI.
//
// This is a first step for language interoperability: opaque handles, plain
// scalar descriptors and an out-param error struct. Rendering calls can be
// added incrementally on top of the same pattern.
#ifndef AETHER_LUMINA_RHI_CAPI_H
#define AETHER_LUMINA_RHI_CAPI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#if defined(ALR_BUILD_DLL)
#define ALR_API __declspec(dllexport)
#elif defined(ALR_USE_DLL)
#define ALR_API __declspec(dllimport)
#else
#define ALR_API
#endif
#else
#if defined(ALR_BUILD_DLL)
#define ALR_API __attribute__((visibility("default")))
#else
#define ALR_API
#endif
#endif

typedef struct alr_instance alr_instance;
typedef struct alr_device alr_device;
typedef struct alr_buffer alr_buffer;

typedef enum alr_backend {
    ALR_BACKEND_VULKAN = 0,
    ALR_BACKEND_D3D12 = 1,
    ALR_BACKEND_OPENGL = 2
} alr_backend;

typedef enum alr_buffer_usage {
    ALR_BUFFER_USAGE_NONE = 0,
    ALR_BUFFER_USAGE_TRANSFER_SRC = 1u << 0,
    ALR_BUFFER_USAGE_TRANSFER_DST = 1u << 1,
    ALR_BUFFER_USAGE_UNIFORM = 1u << 2,
    ALR_BUFFER_USAGE_STORAGE = 1u << 3,
    ALR_BUFFER_USAGE_VERTEX = 1u << 4,
    ALR_BUFFER_USAGE_INDEX = 1u << 5,
    ALR_BUFFER_USAGE_INDIRECT = 1u << 6,
    ALR_BUFFER_USAGE_QUERY_RESOLVE = 1u << 7,
    ALR_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT = 1u << 8,
    ALR_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE = 1u << 9,
    ALR_BUFFER_USAGE_SHADER_BINDING_TABLE = 1u << 10
} alr_buffer_usage;

typedef struct alr_error {
    char message[512];
} alr_error;

ALR_API const char* alr_version_string(void);
ALR_API uint32_t alr_version_major(void);
ALR_API uint32_t alr_version_minor(void);
ALR_API uint32_t alr_version_patch(void);

ALR_API int alr_create_instance(alr_backend backend, alr_instance** out_instance, alr_error* error);
ALR_API void alr_destroy_instance(alr_instance* instance);
ALR_API const char* alr_instance_backend_name(const alr_instance* instance);

ALR_API int alr_device_create(alr_instance* instance, alr_device** out_device, alr_error* error);
ALR_API void alr_device_destroy(alr_device* device);
ALR_API int alr_device_wait_idle(alr_device* device, alr_error* error);

ALR_API int alr_buffer_create(alr_device* device, uint64_t size, uint32_t usage,
                             const void* data, uint64_t data_size,
                             alr_buffer** out_buffer, alr_error* error);
ALR_API void alr_buffer_destroy(alr_buffer* buffer);
ALR_API uint64_t alr_buffer_size(const alr_buffer* buffer);

#ifdef __cplusplus
}  // extern "C"
#endif

#endif  // AETHER_LUMINA_RHI_CAPI_H
