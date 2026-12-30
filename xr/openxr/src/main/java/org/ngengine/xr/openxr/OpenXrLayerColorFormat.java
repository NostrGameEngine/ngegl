package org.ngengine.xr.openxr;

/**
 * GL/GLES color storage for OpenXR swapchains. Non-sRGB formats carry linear values.
 */
public enum OpenXrLayerColorFormat {
    AUTO(0), SRGB8_ALPHA8(0x8C43), RGBA8_LINEAR(0x8058), RGBA16F_LINEAR(0x881A);

    public final long nativeFormat;

    OpenXrLayerColorFormat(long nativeFormat) {
        this.nativeFormat = nativeFormat;
    }

    public static OpenXrLayerColorFormat parse(String name) {
        if (name == null || name.equalsIgnoreCase("auto")) {
            return AUTO;
        }
        if (name.equalsIgnoreCase("srgb8")) {
            return SRGB8_ALPHA8;
        }
        if (name.equalsIgnoreCase("rgba8")) {
            return RGBA8_LINEAR;
        }
        if (name.equalsIgnoreCase("rgba16f")) {
            return RGBA16F_LINEAR;
        }
        throw new IllegalArgumentException("Unknown OpenXR layer color format: " + name);
    }

    /**
     * Returns zero if the requested format is not offered by the runtime.
     */
    public long select(long[] supported) {
        return select(supported, true);
    }

    /**
     * Gamma-disabled hosts only accept a plain RGBA8 swapchain.
     */
    public long select(long[] supported, boolean gammaCorrection) {
        if (!gammaCorrection) {
            if (this != AUTO && this != RGBA8_LINEAR) {
                return 0;
            }
            for (long format : supported) {
                if (format == RGBA8_LINEAR.nativeFormat) {
                    return format;
                }
            }
            return 0;
        }
        if (this != AUTO) {
            for (long format : supported) {
                if (format == nativeFormat) {
                    return nativeFormat;
                }
            }
            return 0;
        }
        for (long preferred : new long[] { RGBA16F_LINEAR.nativeFormat, SRGB8_ALPHA8.nativeFormat,
                RGBA8_LINEAR.nativeFormat }) {
            for (long format : supported) {
                if (format == preferred) {
                    return preferred;
                }
            }
        }
        return 0;
    }
}
