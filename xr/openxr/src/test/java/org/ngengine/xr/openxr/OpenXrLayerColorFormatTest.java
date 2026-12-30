package org.ngengine.xr.openxr;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertThrows;

import org.junit.jupiter.api.Test;

class OpenXrLayerColorFormatTest {
    @Test
    void selectsTheRequestedFormatWithoutSilentlyChangingIt() {
        long[] formats = { 0x8058, 0x881A, 0x8C43 };
        assertEquals(0x881A, OpenXrLayerColorFormat.AUTO.select(formats));
        assertEquals(0x8C43, OpenXrLayerColorFormat.SRGB8_ALPHA8.select(formats));
        assertEquals(0x8058, OpenXrLayerColorFormat.RGBA8_LINEAR.select(formats));
        assertEquals(0x881A, OpenXrLayerColorFormat.RGBA16F_LINEAR.select(formats));
        assertEquals(0, OpenXrLayerColorFormat.RGBA16F_LINEAR.select(new long[] { 0x8C43, 0x8058 }));
        assertEquals(0x881A, OpenXrLayerColorFormat.AUTO.select(new long[] { 0x8058, 0x881A }));
        assertEquals(0x8C43, OpenXrLayerColorFormat.AUTO.select(new long[] { 0x8058, 0x8C43 }));
        assertEquals(0x8058, OpenXrLayerColorFormat.AUTO.select(new long[] { 0x8058 }));
        assertEquals(0, OpenXrLayerColorFormat.AUTO.select(new long[] { 42 }));
        assertEquals(0x8058, OpenXrLayerColorFormat.AUTO.select(formats, false));
        assertEquals(0x8058, OpenXrLayerColorFormat.RGBA8_LINEAR.select(formats, false));
        assertEquals(0, OpenXrLayerColorFormat.RGBA16F_LINEAR.select(formats, false));
        assertEquals(0, OpenXrLayerColorFormat.SRGB8_ALPHA8.select(formats, false));
        assertEquals(0, OpenXrLayerColorFormat.AUTO.select(new long[] { 0x8C43, 0x881A }, false));
    }

    @Test
    void parsesQuestLaunchOptions() {
        assertEquals(OpenXrLayerColorFormat.AUTO, OpenXrLayerColorFormat.parse(null));
        assertEquals(OpenXrLayerColorFormat.SRGB8_ALPHA8, OpenXrLayerColorFormat.parse("sRGB8"));
        assertEquals(OpenXrLayerColorFormat.RGBA8_LINEAR, OpenXrLayerColorFormat.parse("rgba8"));
        assertEquals(OpenXrLayerColorFormat.RGBA16F_LINEAR, OpenXrLayerColorFormat.parse("rgba16f"));
        assertThrows(IllegalArgumentException.class, () -> OpenXrLayerColorFormat.parse("wrong"));
    }
}
