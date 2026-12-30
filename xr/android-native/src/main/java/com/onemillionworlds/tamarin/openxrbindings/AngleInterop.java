package com.onemillionworlds.tamarin.openxrbindings;

import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrStructureType;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrInstance;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSession;

/**
 * Graphics interop helpers for ANGLE and standard GLES multiview extensions.
 *
 * <p>ANGLE presents a GLES frontend to the application but may run on top of
 * Direct3D 11/12, Vulkan, native OpenGL or other backends. An OpenXR session
 * requires the native graphics device behind the current GLES context.</p>
 *
 * <ul>
 *   <li>{@link #detectBackendFromRendererString(String)} identifies the ANGLE
 *       backend from {@code glGetString(GL_RENDERER)} without any native
 *       extension — no ANGLE patch required.</li>
 *   <li>{@link #queryNativeHandles(long)} supports the legacy
 *       {@code EGL_JME_angle_native_handles} patch. New desktop integration
 *       should use ANGLE's public EGL device queries and image imports.</li>
 * </ul>
 *
 * <p>Querying ANGLE's Vulkan handles alone does not establish OpenXR graphics
 * compatibility. Use the EGL_NGE_openxr bridge to negotiate the device.</p>
 *
 * <p>Native device queries are ANGLE-specific. The multiview methods use the
 * current GLES context and work with either native GLES or ANGLE.</p>
 */
public class AngleInterop {

    /**
     * Backend could not be determined.
     */
    public static final int BACKEND_UNKNOWN = 0;
    /**
     * ANGLE on Direct3D 11 (Windows).
     */
    public static final int BACKEND_D3D11 = 1;
    /**
     * ANGLE on Direct3D 12 (Windows).
     */
    public static final int BACKEND_D3D12 = 2;
    /**
     * ANGLE on Vulkan (Linux, Windows, Android).
     */
    public static final int BACKEND_VULKAN = 3;
    /**
     * ANGLE on native desktop OpenGL.
     */
    public static final int BACKEND_OPENGL = 4;
    /**
     * ANGLE on native OpenGL ES.
     */
    public static final int BACKEND_OPENGLES = 5;
    /**
     * ANGLE on Metal (macOS/iOS).
     */
    public static final int BACKEND_METAL = 6;
    /**
     * ANGLE null (headless test) backend.
     */
    public static final int BACKEND_NULL = 7;
    /**
     * ANGLE on WebGPU.
     */
    public static final int BACKEND_WEBGPU = 8;

    private AngleInterop() {
    }

    /**
     * Identifies the ANGLE backend from the {@code GL_RENDERER} string of a
     * current ANGLE context, e.g.
     * {@code "ANGLE (NVIDIA, NVIDIA GeForce RTX 4070 (0x0000286E) Direct3D11 vs_5_0 ps_5_0, D3D11)"}.
     *
     * <p>Pure Java, no native calls. Returns {@link #BACKEND_UNKNOWN} when the
     * string does not look like an ANGLE renderer string.</p>
     *
     * @param glRenderer value of {@code glGetString(GL_RENDERER)}, may be null
     * @return one of the {@code BACKEND_*} constants
     */
    public static int detectBackendFromRendererString(String glRenderer) {
        if (glRenderer == null || !glRenderer.startsWith("ANGLE (")) {
            return BACKEND_UNKNOWN;
        }
        String r = glRenderer;
        if (r.contains("Direct3D11")) {
            return BACKEND_D3D11;
        }
        if (r.contains("Direct3D12")) {
            return BACKEND_D3D12;
        }
        if (r.contains("Vulkan")) {
            return BACKEND_VULKAN;
        }
        if (r.contains("OpenGL ES") || r.contains("OpenGLES")) {
            return BACKEND_OPENGLES;
        }
        if (r.contains("OpenGL")) {
            return BACKEND_OPENGL;
        }
        if (r.contains("Metal")) {
            return BACKEND_METAL;
        }
        return BACKEND_UNKNOWN;
    }

    /**
     * Queries the native graphics handles owned by an ANGLE
     * {@code EGLDisplay} via the legacy {@code EGL_JME_angle_native_handles}
     * extension. New integration must not depend on this patch.
     *
     * <p>All handles in the returned object are <b>borrowed</b>: owned by
     * ANGLE, valid until {@code eglTerminate} on the display. Never release
     * or destroy them.</p>
     *
     * @param eglDisplay the ANGLE {@code EGLDisplay} as a raw pointer address
     * @return the native handles, or {@code null} if the legacy extension is
     *         absent or the query fails
     */
    public static AngleNativeHandles queryNativeHandles(long eglDisplay) {
        try {
            return nqueryNativeHandles(eglDisplay);
        } catch (UnsatisfiedLinkError | Exception e) {
            return null;
        }
    }

    private static native AngleNativeHandles nqueryNativeHandles(long eglDisplay);

    /**
     * Standard GLES extension entry points; no ANGLE patch or resource ownership transfer.
     */
    public static native boolean isMultiviewEntryPointAvailable();

    public static native void framebufferTextureMultiview(int target, int attachment, int texture, int level,
            int baseViewIndex, int views);

    public static native boolean isMultiviewMultisampleEntryPointAvailable();

    public static native void framebufferTextureMultisampleMultiview(int target, int attachment, int texture,
            int level, int samples, int baseViewIndex, int views);

    /**
     * Creates an OpenXR session for an ANGLE context.
     *
     * <p>Legacy helper. It does not check OpenXR graphics requirements or
     * import swapchain images; do not use it as a complete desktop XR path.
     * The graphics API is chosen by the explicit {@code contextType}
     * parameter, never deduced from the OS.</p>
     *
     * @param instance  the OpenXR instance
     * @param systemId  the system id for the HMD
     * @param contextType explicit backend: {@link #BACKEND_VULKAN},
     *                  {@link #BACKEND_D3D11} or {@link #BACKEND_D3D12}
     * @param handles   borrowed native handles from {@link #queryNativeHandles}
     * @return the created session (must be destroyed with
     *         {@code XR10.xrDestroySession})
     * @throws IllegalArgumentException if the backend is not supported for
     *         session creation
     * @throws RuntimeException if {@code xrCreateSession} fails
     */
    public static XrSession createSessionFromAngle(XrInstance instance, long systemId,
            int contextType, AngleNativeHandles handles) {
        if (handles == null) {
            throw new IllegalArgumentException(
                    "handles is null: queryNativeHandles returned null (EGL_JME_angle_native_handles absent?)");
        }
        if (handles.backend != contextType) {
            throw new IllegalArgumentException("contextType (" + contextType
                    + ") does not match queried backend (" + handles.backend + ")");
        }

        Struct<?> graphicsBinding;
        switch (contextType) {
            case BACKEND_VULKAN: {
                XrGraphicsBindingVulkanKHR b = XrGraphicsBindingVulkanKHR.calloc();
                b.type$Default();
                b.instance(handles.vkInstance);
                b.physicalDevice(handles.vkPhysicalDevice);
                b.device(handles.vkDevice);
                b.queueFamilyIndex(handles.vkQueueFamilyIndex);
                b.queueIndex(handles.vkQueueIndex);
                graphicsBinding = b;
                break;
            }
            case BACKEND_D3D11: {
                XrGraphicsBindingD3D11KHR b = XrGraphicsBindingD3D11KHR.calloc();
                b.type(XrStructureType.XR_TYPE_GRAPHICS_BINDING_D3D11_KHR);
                b.device(handles.d3d11Device);
                graphicsBinding = b;
                break;
            }
            case BACKEND_D3D12: {
                XrGraphicsBindingD3D12KHR b = XrGraphicsBindingD3D12KHR.calloc();
                b.type(XrStructureType.XR_TYPE_GRAPHICS_BINDING_D3D12_KHR);
                b.device(handles.d3d12Device);
                b.queue(handles.d3d12CommandQueue);
                graphicsBinding = b;
                break;
            }
            default:
                throw new IllegalArgumentException(
                        "backend " + contextType + " not supported for OpenXR session creation "
                                + "(use BACKEND_VULKAN, BACKEND_D3D11 or BACKEND_D3D12)");
        }

        XrSessionCreateInfo createInfo = XrSessionCreateInfo.calloc();
        createInfo.type(XrStructureType.XR_TYPE_SESSION_CREATE_INFO);
        createInfo.next(graphicsBinding.address());
        createInfo.systemId(systemId);

        XrSession.HandleBuffer sessionBuf = XrSession.create(1);
        XrResult result = XR10.xrCreateSession(instance, createInfo, sessionBuf);
        graphicsBinding.free();
        createInfo.free();
        if (result != XrResult.SUCCESS) {
            throw new RuntimeException("xrCreateSession failed: " + result);
        }
        return sessionBuf.getByIndex(0);
    }

    /**
     * Borrowed native handles for one ANGLE display. Only the fields matching
     * {@link #backend} are meaningful; the rest are zero.
     */
    public static class AngleNativeHandles {
        /**
         * One of the {@code AngleInterop.BACKEND_*} constants.
         */
        public final int backend;

        /**
         * {@code ID3D11Device*} when {@code backend == BACKEND_D3D11}.
         */
        public final long d3d11Device;
        /**
         * {@code ID3D11DeviceContext*} when {@code backend == BACKEND_D3D11}.
         */
        public final long d3d11DeviceContext;

        /**
         * {@code ID3D12Device*} when {@code backend == BACKEND_D3D12}.
         */
        public final long d3d12Device;
        /**
         * {@code ID3D12CommandQueue*} when {@code backend == BACKEND_D3D12}.
         */
        public final long d3d12CommandQueue;

        /**
         * {@code VkInstance} when {@code backend == BACKEND_VULKAN}.
         */
        public final long vkInstance;
        /**
         * {@code VkPhysicalDevice} when {@code backend == BACKEND_VULKAN}.
         */
        public final long vkPhysicalDevice;
        /**
         * {@code VkDevice} when {@code backend == BACKEND_VULKAN}.
         */
        public final long vkDevice;
        /**
         * {@code VkQueue} (graphics) when {@code backend == BACKEND_VULKAN}.
         */
        public final long vkQueue;
        public final int vkQueueFamilyIndex;
        public final int vkQueueIndex;

        public AngleNativeHandles(int backend, long d3d11Device, long d3d11DeviceContext, long d3d12Device,
                long d3d12CommandQueue, long vkInstance, long vkPhysicalDevice, long vkDevice, long vkQueue,
                int vkQueueFamilyIndex, int vkQueueIndex) {
            this.backend = backend;
            this.d3d11Device = d3d11Device;
            this.d3d11DeviceContext = d3d11DeviceContext;
            this.d3d12Device = d3d12Device;
            this.d3d12CommandQueue = d3d12CommandQueue;
            this.vkInstance = vkInstance;
            this.vkPhysicalDevice = vkPhysicalDevice;
            this.vkDevice = vkDevice;
            this.vkQueue = vkQueue;
            this.vkQueueFamilyIndex = vkQueueFamilyIndex;
            this.vkQueueIndex = vkQueueIndex;
        }

        @Override
        public String toString() {
            return "AngleNativeHandles{backend=" + backend + '}';
        }
    }
}
