// Copyright 2026 Nostr Game Engine contributors. BSD-3-Clause.
package com.onemillionworlds.tamarin.openxrbindings.thickc;

import java.nio.FloatBuffer;

/**
 * Android GLES operations. All names and histories belong to the current EGL context.
 */
public final class QuestEffects {
    private QuestEffects() {
    }

    public static native boolean hasTextureSlots();

    public static native void bindTextureSlot(int target, int slot, int texture);

    public static native long create(int width, int height);

    public static native boolean supportsReflections(long view);

    public static native int reflections(long view, int signal, int depth, int normal, int motion,
            FloatBuffer matrices, boolean reset, float strength, float smoothing);

    public static native int indirect(long view, int signal, int depth, int normal, int material,
            boolean reset, float strength, float smoothing, int frames, boolean stochastic);

    public static native void destroy(long view);
}
