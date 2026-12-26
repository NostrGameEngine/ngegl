package com.onemillionworlds.tamarin.openxrbindings;

import org.junit.jupiter.api.Test;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertNull;

public class AngleInteropTest {

    @Test
    public void detectsD3D11Backend() {
        assertEquals(AngleInterop.BACKEND_D3D11, AngleInterop.detectBackendFromRendererString(
                "ANGLE (NVIDIA, NVIDIA GeForce RTX 4070 (0x0000286E) Direct3D11 vs_5_0 ps_5_0, D3D11)"));
    }

    @Test
    public void detectsD3D12Backend() {
        assertEquals(AngleInterop.BACKEND_D3D12, AngleInterop.detectBackendFromRendererString(
                "ANGLE (NVIDIA, NVIDIA GeForce RTX 4070 Direct3D12, D3D12)"));
    }

    @Test
    public void detectsVulkanBackend() {
        assertEquals(AngleInterop.BACKEND_VULKAN, AngleInterop.detectBackendFromRendererString(
                "ANGLE (AMD, Vulkan 1.3.280 (RADV NAVI21), 1.3.280)"));
    }

    @Test
    public void detectsOpenGLBackend() {
        assertEquals(AngleInterop.BACKEND_OPENGL, AngleInterop.detectBackendFromRendererString(
                "ANGLE (Intel, Intel(R) UHD Graphics 630 OpenGL 4.6, OpenGL)"));
    }

    @Test
    public void detectsOpenGLESBackend() {
        assertEquals(AngleInterop.BACKEND_OPENGLES, AngleInterop.detectBackendFromRendererString(
                "ANGLE (ARM, Mali-G78 OpenGL ES 3.2, OpenGL ES)"));
    }

    @Test
    public void detectsMetalBackend() {
        assertEquals(AngleInterop.BACKEND_METAL, AngleInterop.detectBackendFromRendererString(
                "ANGLE (Apple, Apple M1 Metal 2.4, Metal)"));
    }

    @Test
    public void unknownForNonAngleRenderer() {
        assertEquals(AngleInterop.BACKEND_UNKNOWN,
                AngleInterop.detectBackendFromRendererString("NVIDIA GeForce RTX 4070/PCIe/SSE2"));
    }

    @Test
    public void unknownForNullRenderer() {
        assertEquals(AngleInterop.BACKEND_UNKNOWN,
                AngleInterop.detectBackendFromRendererString(null));
    }

    @Test
    public void backendConstantsMatchExtensionSpec() {
        // Legacy API constants stay stable while callers migrate to public EGL.
        assertEquals(0, AngleInterop.BACKEND_UNKNOWN);
        assertEquals(1, AngleInterop.BACKEND_D3D11);
        assertEquals(2, AngleInterop.BACKEND_D3D12);
        assertEquals(3, AngleInterop.BACKEND_VULKAN);
        assertEquals(4, AngleInterop.BACKEND_OPENGL);
        assertEquals(5, AngleInterop.BACKEND_OPENGLES);
        assertEquals(6, AngleInterop.BACKEND_METAL);
        assertEquals(7, AngleInterop.BACKEND_NULL);
        assertEquals(8, AngleInterop.BACKEND_WEBGPU);
    }

    @Test
    public void handlesObjectHoldsFields() {
        AngleInterop.AngleNativeHandles h = new AngleInterop.AngleNativeHandles(
                AngleInterop.BACKEND_VULKAN,
                0, 0, 0, 0,
                0x1111L, 0x2222L, 0x3333L, 0x4444L, 7, 0);
        assertEquals(AngleInterop.BACKEND_VULKAN, h.backend);
        assertEquals(0x1111L, h.vkInstance);
        assertEquals(0x2222L, h.vkPhysicalDevice);
        assertEquals(0x3333L, h.vkDevice);
        assertEquals(0x4444L, h.vkQueue);
        assertEquals(7, h.vkQueueFamilyIndex);
    }

    @Test
    public void queryReturnsNullWithoutNativeLib() {
        // No native library loaded in unit tests -> graceful null, no throw.
        assertNull(AngleInterop.queryNativeHandles(0x1234L));
    }
}
