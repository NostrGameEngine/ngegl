// Copyright 2026 Nostr Game Engine contributors. BSD-3-Clause.
package org.ngengine.xr.openxr;

import static org.lwjgl.opengles.GLES30.GL_RGBA16F;
import static org.lwjgl.opengles.GLES30.GL_SRGB8_ALPHA8;
import static org.lwjgl.opengles.GLES30.GL_TEXTURE_2D_ARRAY;
import static org.lwjgl.opengles.GLES30.GL_TEXTURE_BINDING_2D_ARRAY;
import static org.lwjgl.opengles.GLES30.glBindTexture;
import static org.lwjgl.opengles.GLES30.glDeleteTextures;
import static org.lwjgl.opengles.GLES30.glGenTextures;
import static org.lwjgl.opengles.GLES30.glGetInteger;
import static org.lwjgl.opengles.GLES30.glTexStorage3D;

import com.jme3.asset.AssetManager;
import com.jme3.renderer.RenderManager;
import com.jme3.system.AppSettings;
import com.jme3.system.lwjgl.LwjglDisplay;
import com.jme3.texture.Image;
import com.jme3.texture.image.ColorSpace;
import com.onemillionworlds.tamarin.openxrbindings.XR10;
import com.onemillionworlds.tamarin.openxrbindings.XrInstanceCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrReferenceSpaceCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSystemGetInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrViewConfigurationView;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrEnvironmentBlendMode;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrFormFactor;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrReferenceSpaceType;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrViewConfigurationType;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrInstance;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSession;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSpace;
import com.onemillionworlds.tamarin.openxrbindings.memory.IntBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.LongBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryStack;
import com.onemillionworlds.tamarin.openxrbindings.memory.PointerBufferView;
import java.nio.file.Path;
import java.util.Set;
import org.lwjgl.system.Library;
import org.lwjgl.system.SharedLibrary;
import org.ngengine.xr.XrCapabilities;
import org.ngengine.xr.XrSession.State;
import org.ngengine.xr.render.OpenGlXrRenderBackend;
import org.ngengine.xr.render.XrRenderDriver;

/**
 * PCVR display for the standard NGE application lifecycle. OpenXR owns presentation and pacing.
 */
public final class OpenXrDisplay extends LwjglDisplay {
    private static final String VULKAN = "XR_KHR_vulkan_enable2";
    private SharedLibrary egl;
    private XrInstance instance;
    private long system;
    private OpenXrVulkan bridge;
    private XrSession session;
    private XrSpace space;
    private int texture;
    private OpenXrProjection projection;
    private OpenXrSession frames;
    private OpenGlXrRenderBackend backend;
    private RenderManager manager;
    private XrRenderDriver driver;
    private OpenXrControllerInput controllers;
    private String reportedMode;

    @Override
    protected void createContext(AppSettings settings) {
        String directory = System.getProperty("nge.renderer.path");
        if (directory == null) {
            throw new IllegalStateException("PCVR requires nge.renderer.path");
        }
        settings.setRenderer(AppSettings.NGE_RENDERER);
        settings.setSamples(1);
        settings.setUseHDR(false);
        settings.setFrameGeneration(false);
        settings.setVSync(false);
        settings.setSwapBuffers(false);
        settings.setFrameRate(-1);
        // Keep the exact EGL module alive across SDL's initialization and shutdown.
        String library = System
                .mapLibraryName(System.getProperty("os.name").startsWith("Windows") ? "libEGL" : "EGL");
        egl = Library.loadNative(OpenXrDisplay.class, "org.lwjgl.egl",
                Path.of(directory, library).toAbsolutePath().normalize().toString());
        try (MemoryStack stack = new MemoryStack().push()) {
            PointerBufferView extensions = stack.callocPointer(1);
            extensions.set(0, stack.utf8(VULKAN, true).address());
            XrInstanceCreateInfo info = XrInstanceCreateInfo.calloc(stack).type$Default()
                    .enabledExtensionCount(1).enabledExtensionNames(extensions.address());
            info.applicationInfo().applicationName(stack.utf8("NGEGL PCVR", true))
                    .engineName(stack.utf8("NGEGL", true)).apiVersion(1L << 48);
            XrInstance.HandleBuffer instances = XrInstance.create(1, stack);
            check(XR10.xrCreateInstance(info, instances), "create Vulkan OpenXR instance");
            instance = instances.getByIndex(0);
            LongBufferView ids = stack.callocLong(1);
            check(XR10
                    .xrGetSystem(instance,
                            XrSystemGetInfo.calloc(stack).type$Default()
                                    .formFactor(XrFormFactor.FORM_FACTOR_HEAD_MOUNTED_DISPLAY),
                            ids),
                    "find headset");
            system = ids.get(0);
            bridge = OpenXrVulkan.prepare(instance, system, egl.getFunctionAddress("eglGetProcAddress"));
            if (bridge == null) {
                throw new IllegalStateException("PCVR requires an OpenXR-enabled NGE Vulkan build");
            }
        }
        super.createContext(settings);
    }

    @Override
    public void onRenderManagerReady(RenderManager manager, AssetManager assets) {
        this.manager = manager;
        session = bridge.createSession();
        try (MemoryStack stack = new MemoryStack().push()) {
            XrReferenceSpaceCreateInfo local = XrReferenceSpaceCreateInfo.calloc(stack).type$Default()
                    .referenceSpaceType(XrReferenceSpaceType.REFERENCE_SPACE_TYPE_LOCAL);
            local.poseInReferenceSpace().orientation().w(1);
            XrSpace.HandleBuffer spaces = XrSpace.create(1, stack);
            check(XR10.xrCreateReferenceSpace(session, local, spaces), "create local space");
            space = spaces.getByIndex(0);
            IntBufferView count = stack.callocInt(1);
            XrViewConfigurationView.Buffer views = XrViewConfigurationView.calloc(2, stack);
            for (int i = 0; i < 2; i++) {
                views.get(i).type$Default();
            }
            check(XR10.xrEnumerateViewConfigurationViews(instance, system,
                    XrViewConfigurationType.VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, count, views),
                    "get stereo views");
            if (count.get(0) != 2) {
                throw new IllegalStateException("Expected two OpenXR views");
            }
            int width = Math.max(views.get(0).recommendedImageRectWidth(),
                    views.get(1).recommendedImageRectWidth());
            int height = Math.max(views.get(0).recommendedImageRectHeight(),
                    views.get(1).recommendedImageRectHeight());
            for (int i = 0; i < 2; i++) {
                width = Math.min(width, views.get(i).maxImageRectWidth());
                height = Math.min(height, views.get(i).maxImageRectHeight());
            }
            check(XR10.xrEnumerateSwapchainFormats(session, 0, count, null), "count formats");
            long[] formats = new long[count.get(0)];
            LongBufferView values = stack.callocLong(formats.length);
            check(XR10.xrEnumerateSwapchainFormats(session, formats.length, count, values), "get formats");
            for (int i = 0; i < formats.length; i++) {
                formats[i] = values.get(i);
            }
            long format = OpenXrVulkan.selectColor(OpenXrLayerColorFormat.AUTO, formats,
                    settings.isGammaCorrection());
            if (format == 0) {
                throw new IllegalStateException("No compatible OpenXR projection format");
            }
            int previous = glGetInteger(GL_TEXTURE_BINDING_2D_ARRAY);
            texture = glGenTextures();
            try {
                glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
                glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, (int) format, width, height, 2);
            } finally {
                glBindTexture(GL_TEXTURE_2D_ARRAY, previous);
            }
            projection = OpenXrProjection.vulkan(session, width, height, format, bridge, texture, true);
            XrCapabilities caps = new XrCapabilities(XrCapabilities.Backend.OPENXR, "OpenXR", "PCVR",
                    Set.of(), Set.of(), Set.of(VULKAN), Set.of(VULKAN));
            frames = projection.driver(instance, system, space,
                    XrEnvironmentBlendMode.ENVIRONMENT_BLEND_MODE_OPAQUE, caps);
            backend = new OpenGlXrRenderBackend(frames, manager.getRenderer(),
                    format == GL_RGBA16F ? Image.Format.RGBA16F : Image.Format.RGBA8,
                    format == GL_SRGB8_ALPHA8 ? ColorSpace.sRGB : ColorSpace.Linear, 1);
            backend.configurePresentation(manager, assets, settings);
            manager.getRenderer().setOutputCompositor(backend.getOutputCompositor());
        }
        super.onRenderManagerReady(manager, assets);
    }

    @Override
    protected boolean initInThread() {
        if (!super.initInThread()) {
            return false;
        }
        // LegacyApplication creates the projection and HUD after onRenderManagerReady.
        driver = new XrRenderDriver(manager, manager.getMainView("Default"), backend, settings);
        return true;
    }

    public XrRenderDriver getDriver() {
        return driver;
    }

    /**
     * Attach actions on the render thread before the first session poll.
     */
    public OpenXrControllerInput controllers() {
        if (controllers == null) {
            controllers = new OpenXrControllerInput(instance, session, space);
        }
        return controllers;
    }

    public OpenXrSession getSession() {
        return frames;
    }

    @Override
    protected boolean useBlitFramebuffer() {
        return false;
    }

    @Override
    public void restart() {
        // A window-only restart would tear down the Vulkan device beneath the XR session.
        throw new UnsupportedOperationException(
                "Recreate the PCVR application to change its graphics context");
    }

    @Override
    protected void runLoop() {
        super.runLoop();
        if (frames.getSubmittedProjectionCount() > 0) {
            String mode = manager.getRenderer().getOutputCompositor().getVulkanUpscaler();
            if (mode == null) {
                mode = "spatial";
            }
            if (!mode.equals(reportedMode)) {
                java.util.logging.Logger.getLogger(getClass().getName())
                        .info("OpenXR Vulkan presentation: " + mode);
                reportedMode = mode;
            }
        }
        if (frames.getState() == State.LOSS_PENDING || frames.getState() == State.EXITING) {
            destroy(false);
        }
    }

    @Override
    protected void destroyContext() {
        try {
            if (controllers != null) {
                controllers.close();
            }
            if (driver != null) {
                driver.close();
            } else if (backend != null) {
                backend.close();
            }
            if (manager != null) {
                manager.getRenderer().setOutputCompositor(null);
            }
            if (frames != null) {
                try {
                    if (frames.requestExit()) {
                        long deadline = System.nanoTime() + 500_000_000L;
                        do {
                            frames.pollEvents();
                            org.ngengine.xr.XrSession.State state = frames.getState();
                            if (state == State.STOPPING || state == State.IDLE || state == State.EXITING
                                    || state == State.LOSS_PENDING) {
                                break;
                            }
                            java.util.concurrent.locks.LockSupport.parkNanos(1_000_000L);
                        } while (System.nanoTime() < deadline);
                    }
                } finally {
                    frames.close();
                }
            }
            if (projection != null) {
                projection.close();
            }
            if (texture != 0) {
                glDeleteTextures(texture);
            }
            if (bridge != null) {
                bridge.close();
            }
            if (space != null) {
                XR10.xrDestroySpace(space);
            }
            if (session != null) {
                XR10.xrDestroySession(session);
            }
        } finally {
            try {
                super.destroyContext();
            } finally {
                if (instance != null) {
                    XR10.xrDestroyInstance(instance);
                }
                if (egl != null) {
                    egl.free();
                }
            }
        }
    }

    private static void check(XrResult result, String action) {
        if (result != XrResult.SUCCESS) {
            throw new IllegalStateException(action + " returned " + result);
        }
    }
}
