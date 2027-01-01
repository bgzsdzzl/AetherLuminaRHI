// Minimal JNI bridge demonstrating AetherLuminaRHI GLES backend on Android.
// This proves createInstance(Backend::OpenGLES) works on a device with libEGL.
// A real app would additionally create an EGL window surface from the Activity's
// Surface and issue draw/dispatch calls through the RHI command buffer.
#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>

#include <aether_lumina_rhi/aether_lumina_rhi.h>
#include <aether_lumina_rhi/Device.h>
#include <aether_lumina_rhi/Resources.h>
#include <aether_lumina_rhi/Pipeline.h>
#include <aether_lumina_rhi/Command.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

using namespace aether_lumina_rhi;

static InstancePtr g_instance;
static DevicePtr   g_device;
static IQueue*     g_queue = nullptr;

extern "C" JNIEXPORT jboolean JNICALL
Java_com_aetherlumina_rhi_example_MainActivity_nativeCreateGlesInstance(
        JNIEnv* env, jobject /*thiz*/) {
    g_instance.reset();
    g_device.reset();
    g_queue = nullptr;

    InstanceDesc desc{};
    desc.preferredBackend = Backend::OpenGLES;  // GLES backend
    desc.enableValidation = false;

    auto result = createInstance(desc);
    if (!result) {
        __android_log_print(ANDROID_LOG_ERROR, "RHI",
                            "createInstance(OpenGLES) failed: %s",
                            errorToString(result.error()));
        return JNI_FALSE;
    }
    g_instance = result.value();

    auto adapters = g_instance->enumerateAdapters();
    if (adapters.empty()) {
        __android_log_print(ANDROID_LOG_ERROR, "RHI", "no adapters");
        return JNI_FALSE;
    }

    g_device = g_instance->createDevice({});
    if (!g_device) {
        __android_log_print(ANDROID_LOG_ERROR, "RHI", "createDevice failed");
        return JNI_FALSE;
    }
    g_queue = g_device->getQueue(QueueType::Graphics);

    __android_log_print(ANDROID_LOG_INFO, "RHI",
                        "GLES backend=%s device=%s api=%u",
                        g_instance->backendName(),
                        g_device->info().deviceName,
                        g_device->info().apiVersion);
    return JNI_TRUE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_aetherlumina_rhi_example_MainActivity_nativeGlesBackendName(
        JNIEnv* env, jobject /*thiz*/) {
    if (!g_instance) return env->NewStringUTF("(none)");
    return env->NewStringUTF(g_instance->backendName());
}

extern "C" JNIEXPORT void JNICALL
Java_com_aetherlumina_rhi_example_MainActivity_nativeDestroyGlesInstance(
        JNIEnv* env, jobject /*thiz*/) {
    g_queue = nullptr;
    g_device.reset();
    g_instance.reset();
}

// Extras: tiny render loop skeleton. On Android you would obtain an ANativeWindow
// from the Activity's Surface, create an EGL window surface, and call
// createSwapchain + present here. Offscreen-only for now.
extern "C" JNIEXPORT void JNICALL
Java_com_aetherlumina_rhi_example_MainActivity_nativeRenderFrame(
        JNIEnv* env, jobject /*thiz*/) {
    if (!g_device || !g_queue) return;

    // Example: create a small offscreen texture + clear (no present yet).
    TextureDesc td{};
    td.type = TextureType::Texture2D;
    td.format = Format::RGBA8Unorm;
    td.extent = {2, 2, 1};
    td.usage = ImageUsage::ColorAttachment;
    auto tex = g_device->createTexture(td);

    SubmitDesc submit{};
    g_queue->submit(submit);
    g_queue->waitIdle();
}
