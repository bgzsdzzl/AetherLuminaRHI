package com.aetherlumina.rhi.example;

import android.app.Activity;
import android.os.Bundle;
import android.widget.TextView;

/**
 * Minimal Android entry point that loads the AetherLuminaRHI native library
 * and exercises the GLES backend through a tiny JNI bridge.
 *
 * The C++ side (android/native-render.cpp) demonstrates:
 *   System.loadLibrary("aether_lumina_rhi")
 *   nativeCreateGlesInstance() -> createInstance(Backend::OpenGLES)
 *   nativeRenderFrame()        -> clear + present (offscreen on Android until
 *                                 an EGL window surface is wired)
 *
 * To see a real triangle on screen, extend nativeRenderFrame() to create an
 * EGL window surface from the Activity's Surface and draw with the RHI API.
 */
public class MainActivity extends Activity {

    static {
        // Core RHI library first, then the JNI bridge that links against it.
        // The bridge's CMake target is named aether_lumina_rhi_example
        // (android/app/src/main/cpp/CMakeLists.txt); without loading it the
        // native* methods below would throw UnsatisfiedLinkError.
        System.loadLibrary("aether_lumina_rhi");
        System.loadLibrary("aether_lumina_rhi_example");
    }

    private native boolean nativeCreateGlesInstance();
    private native String nativeGlesBackendName();
    private native void nativeDestroyGlesInstance();

    private TextView statusView;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        statusView = new TextView(this);
        statusView.setTextSize(20f);
        statusView.setPadding(24, 24, 24, 24);
        setContentView(statusView);

        try {
            boolean ok = nativeCreateGlesInstance();
            String name = nativeGlesBackendName();
            statusView.setText("AetherLuminaRHI GLES on Android\n" +
                    "createInstance(OpenGLES): " + ok + "\n" +
                    "backend: " + name);
        } catch (UnsatisfiedLinkError e) {
            statusView.setText("Failed to load native library: " + e.getMessage());
        }
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        nativeDestroyGlesInstance();
    }
}
