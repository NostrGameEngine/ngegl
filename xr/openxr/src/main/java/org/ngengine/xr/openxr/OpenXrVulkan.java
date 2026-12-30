// Copyright 2026 Nostr Game Engine contributors. BSD-3-Clause.
package org.ngengine.xr.openxr;

import com.onemillionworlds.tamarin.openxrbindings.handles.XrInstance;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSession;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSwapchain;
import java.util.Arrays;

/**
 * Negotiates a new ANGLE Vulkan display with the OpenXR runtime. The host owns the
 * instance, session, swapchain and single-sampled GLES array used as the render target.
 * Keep this object alive until the last frame has ended, then close it on the EGL thread.
 */
public final class OpenXrVulkan implements AutoCloseable {
    private final Thread owner = Thread.currentThread();
    private long handle;
    private XrSession session;
    private boolean fsr;
    private XrSwapchain swapchain;

    private OpenXrVulkan(long handle) {
        this.handle = handle;
    }

    /**
     * PCXR only. Pass the renderer's eglGetProcAddress before eglInitialize.
     */
    public static OpenXrVulkan prepare(XrInstance instance, long systemId, long eglGetProcAddress) {
        // The Android JNI library provides GLES presentation only.
        if (eglGetProcAddress == 0 || "Dalvik".equals(System.getProperty("java.vm.name"))) {
            return null;
        }
        long handle = nPrepare(eglGetProcAddress, instance.getRawHandle(), systemId);
        return handle == 0 ? null : new OpenXrVulkan(handle);
    }

    /**
     * Called with the new Vulkan-backed EGL context current.
     */
    public XrSession createSession() {
        checkThread();
        if (session != null) {
            throw new IllegalStateException("Session already created");
        }
        long value = nCreateSession(handle);
        if (value == 0) {
            throw new IllegalStateException("OpenXR rejected the ANGLE Vulkan device or queue");
        }
        session = new XrSession(value);
        fsr = nEnableFsr(handle);
        return session;
    }

    public static int vulkanFormat(long glFormat) {
        if (glFormat == OpenXrLayerColorFormat.RGBA16F_LINEAR.nativeFormat) {
            return 97;
        } // R16G16B16A16_SFLOAT
        if (glFormat == OpenXrLayerColorFormat.SRGB8_ALPHA8.nativeFormat) {
            return 43;
        } // R8G8B8A8_SRGB
        if (glFormat == OpenXrLayerColorFormat.RGBA8_LINEAR.nativeFormat) {
            return 37;
        } // R8G8B8A8_UNORM
        throw new IllegalArgumentException("Invalid projection format " + glFormat);
    }

    public static long selectColor(OpenXrLayerColorFormat requested, long[] formats, boolean gamma) {
        long[] candidates = new long[formats.length];
        for (int i = 0; i < formats.length; i++) {
            for (OpenXrLayerColorFormat color : OpenXrLayerColorFormat.values()) {
                if (color != OpenXrLayerColorFormat.AUTO && vulkanFormat(color.nativeFormat) == formats[i]) {
                    candidates[i] = color.nativeFormat;
                }
            }
        }
        return requested.select(candidates, gamma);
    }

    /**
     * The swapchain must have TRANSFER_DST usage and the same format, size and layers as the array.
     */
    public long[] attach(XrSwapchain chain, long glFormat, int width, int height, int layers, int texture,
            boolean flipY) {
        checkThread();
        if (session == null || swapchain != null) {
            throw new IllegalStateException("Unexpected swapchain");
        }
        int count = nAttach(handle, chain.getRawHandle(), vulkanFormat(glFormat), width, height, layers,
                texture, flipY);
        if (count <= 0) {
            throw new IllegalStateException("Cannot enumerate OpenXR Vulkan images");
        }
        swapchain = chain;
        // The GL driver sees only the shared staging array. Native images never become GL names.
        long[] projections = new long[count];
        Arrays.fill(projections, Integer.toUnsignedLong(texture));
        return projections;
    }

    /**
     * Returns whether the current swapchain can still reconstruct both eyes.
     */
    public boolean isUpscalingAvailable() {
        checkThread();
        return fsr;
    }

    /**
     * Reconstruct one eye. On failure, use spatial presentation for both eyes.
     */
    public boolean scale(int eye, int color, int depth, int motion, int output, int width, int height,
            float jitterX, float jitterY, float milliseconds, float nearPlane, float farPlane,
            float verticalFov, float sharpness, boolean reset) {
        checkThread();
        if (!fsr || swapchain == null) {
            return false;
        }
        fsr = nScale(handle, eye, color, depth, motion, output, width, height, jitterX, jitterY, milliseconds,
                nearPlane, farPlane, verticalFov, sharpness, reset);
        return fsr;
    }

    /**
     * Check that the supplied session and swapchain are attached to this bridge.
     */
    public boolean matches(XrSession session, XrSwapchain swapchain) {
        checkThread();
        return session.equals(this.session) && swapchain.equals(this.swapchain);
    }

    /**
     * Transfer both eyes to an acquired image before releasing it to the runtime.
     */
    public boolean present(int index) {
        checkThread();
        return nPresent(handle, index);
    }

    private void checkThread() {
        if (Thread.currentThread() != owner || handle == 0) {
            throw new IllegalStateException("OpenXR Vulkan bridge is closed or on a different thread");
        }
    }

    @Override
    public void close() {
        if (handle == 0) {
            return;
        }
        checkThread();
        nClose(handle);
        handle = 0;
    }

    private static native long nPrepare(long eglGetProcAddress, long instance, long systemId);

    private static native long nCreateSession(long handle);

    private static native int nAttach(long handle, long chain, int format, int width, int height, int layers,
            int texture, boolean flipY);

    private static native boolean nPresent(long handle, int index);

    private static native boolean nEnableFsr(long handle);

    private static native boolean nScale(long handle, int eye, int color, int depth, int motion, int output,
            int width, int height, float jitterX, float jitterY, float milliseconds, float nearPlane,
            float farPlane, float verticalFov, float sharpness, boolean reset);

    private static native void nClose(long handle);
}
