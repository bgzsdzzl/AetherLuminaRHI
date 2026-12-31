// Smoke test for the C ABI: create an instance/device, create a small buffer,
// print its size, then clean up. Build with the C API example target.
#include <aether_lumina_rhi/capi.h>

#include <stdio.h>

static int fail(const char* action, const alr_error* error) {
    printf("FAIL: %s: %s\n", action, error->message[0] ? error->message : "unknown error");
    return 1;
}

int main(void) {
    alr_error error;
    error.message[0] = '\0';

    alr_instance* instance = NULL;
    if (alr_create_instance(ALR_BACKEND_VULKAN, &instance, &error) != 0) {
        return fail("create_instance", &error);
    }
    printf("instance backend: %s\n", alr_instance_backend_name(instance));

    alr_device* device = NULL;
    if (alr_device_create(instance, &device, &error) != 0) {
        alr_destroy_instance(instance);
        return fail("create_device", &error);
    }

    const float data[] = {1.f, 2.f, 3.f, 4.f};
    alr_buffer* buffer = NULL;
    if (alr_buffer_create(device, sizeof(data),
                          ALR_BUFFER_USAGE_TRANSFER_DST | ALR_BUFFER_USAGE_STORAGE,
                          data, sizeof(data), &buffer, &error) != 0) {
        alr_device_destroy(device);
        alr_destroy_instance(instance);
        return fail("create_buffer", &error);
    }

    printf("buffer size: %llu bytes\n", (unsigned long long)alr_buffer_size(buffer));
    alr_buffer_destroy(buffer);
    alr_device_wait_idle(device, &error);
    alr_device_destroy(device);
    alr_destroy_instance(instance);
    return 0;
}
