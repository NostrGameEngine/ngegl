// Copyright 2026 Nostr Game Engine contributors. BSD-3-Clause.
package org.ngengine.xr.openxr;

import com.onemillionworlds.tamarin.openxrbindings.*;
import com.onemillionworlds.tamarin.openxrbindings.enums.*;
import com.onemillionworlds.tamarin.openxrbindings.handles.*;
import com.onemillionworlds.tamarin.openxrbindings.memory.*;
import java.util.Set;
import java.util.logging.Logger;

/** Owns the primary stereo color swapchain. The host owns the session and any staging texture. */
public final class OpenXrProjection implements AutoCloseable {
    public static final Set<String> FOVEATION_EXTENSIONS = Set.of(
            "XR_FB_swapchain_update_state", "XR_FB_foveation", "XR_FB_foveation_configuration");

    private final XrSession session;
    private final OpenXrVulkan vulkan;
    private final int width, height;
    private XrSwapchain chain;
    private final long[] images;
    private int foveationLevel;
    private boolean adaptiveRequested;
    public enum Foveation { UNAVAILABLE, OFF, FIXED, DYNAMIC }
    private Foveation foveationMode = Foveation.UNAVAILABLE;

    /** Call after querying GLES requirements and making the Android context current. */
    public static XrSession createGlesSession(XrInstance instance, long system, long display,
                                              long config, long context) {
        try (MemoryStack stack = new MemoryStack().push()) {
            var graphics = XrGraphicsBindingOpenGLESAndroidKHR.calloc(stack)
                    .type(XrStructureType.XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR)
                    .display(new EGLDisplay(display)).config(new EGLConfig(config)).context(new EGLContext(context));
            var info = XrSessionCreateInfo.calloc(stack).type$Default().next(graphics.address()).systemId(system);
            var sessions = XrSession.create(1, stack);
            check(XR10.xrCreateSession(instance, info, sessions), "create GLES session");
            return sessions.getByIndex(0);
        }
    }

    /** Foveation levels 1..3 require the FB extensions and GL_QCOM_texture_foveated. Zero disables it. */
    public static OpenXrProjection gles(XrSession session, int width, int height, long format, int foveation) {
        return gles(session, width, height, format, foveation, true);
    }

    /** Negotiate support at creation so changing the setting never requires a new swapchain. */
    public static OpenXrProjection gles(XrSession session, int width, int height, long format,
                                        int foveation, boolean enabled) {
        if (foveation < 0 || foveation > 3) throw new IllegalArgumentException("Invalid foveation level");
        return new OpenXrProjection(session, width, height, format, foveation, enabled, null, 0, false);
    }

    public static OpenXrProjection vulkan(XrSession session, int width, int height, long format,
                                           OpenXrVulkan bridge, int texture, boolean flipY) {
        if (bridge == null || texture == 0) throw new IllegalArgumentException("Missing Vulkan projection source");
        return new OpenXrProjection(session, width, height, format, 0, false, bridge, texture, flipY);
    }

    private OpenXrProjection(XrSession session, int width, int height, long format, int foveation,
                             boolean enabled, OpenXrVulkan vulkan, int texture, boolean flipY) {
        this.session = session;
        this.width = width;
        this.height = height;
        this.vulkan = vulkan;
        try (MemoryStack stack = new MemoryStack().push()) {
            var info = XrSwapchainCreateInfo.calloc(stack).type$Default()
                    .usageFlags(XR10Constants.XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT
                            | XR10Constants.XR_SWAPCHAIN_USAGE_SAMPLED_BIT
                            | (vulkan == null ? 0 : XR10Constants.XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT))
                    .format(vulkan == null ? format : OpenXrVulkan.vulkanFormat(format))
                    .sampleCount(1).width(width).height(height).faceCount(1).arraySize(2).mipCount(1);
            if (foveation > 0) {
                info.next(XrSwapchainCreateInfoFoveationFB.calloc(stack).type$Default()
                        .flags(XR10Constants.XR_SWAPCHAIN_CREATE_FOVEATION_SCALED_BIN_BIT_FB).address());
            }
            var chains = XrSwapchain.create(1, stack);
            var result = XR10.xrCreateSwapchain(session, info, chains);
            if (result != XrResult.SUCCESS && foveation > 0) {
                Logger.getLogger(getClass().getName()).warning("Foveated swapchain rejected: " + result);
                foveation = 0;
                result = XR10.xrCreateSwapchain(session, info.next(0), chains);
            }
            check(result, "create stereo swapchain");
            chain = chains.getByIndex(0);
            if (vulkan != null) {
                images = vulkan.attach(chain, format, width, height, 2, texture, flipY);
            } else {
                if (foveation > 0) {
                    foveationLevel = foveation;
                    foveationMode = Foveation.OFF;
                    setAdaptiveVrs(enabled);
                }
                var count = stack.callocInt(1);
                check(XR10.xrEnumerateSwapchainImages(chain, 0, count, null), "count GLES images");
                if (count.get(0) <= 0) throw new IllegalStateException("Empty projection swapchain");
                images = new long[count.get(0)];
                var views = XrSwapchainImageOpenGLESKHR.calloc(images.length, stack);
                for (int i = 0; i < images.length; i++)
                    views.get(i).type(XrStructureType.XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR);
                check(XR10.xrEnumerateSwapchainImages(chain, images.length, count,
                        new XrSwapchainImageBaseHeader.Buffer(views.address(), images.length)), "get GLES images");
                if (count.get(0) != images.length) throw new IllegalStateException("Inconsistent image count");
                for (int i = 0; i < images.length; i++) images[i] = Integer.toUnsignedLong(views.get(i).image());
            }
        } catch (RuntimeException | Error failure) {
            try { close(); } catch (RuntimeException error) { failure.addSuppressed(error); }
            throw failure;
        }
    }

    /** Call on the session thread outside the acquire/release interval. */
    public Foveation setAdaptiveVrs(boolean enabled) {
        if (chain == null) throw new IllegalStateException("Projection has been closed");
        if (foveationLevel == 0 || adaptiveRequested == enabled) return foveationMode;
        adaptiveRequested = enabled;
        try (MemoryStack stack = new MemoryStack().push()) {
            if (enabled && applyFoveation(stack, foveationLevel, true) == XrResult.SUCCESS) {
                foveationMode = Foveation.DYNAMIC;
            } else {
                XrResult result = applyFoveation(stack, enabled ? foveationLevel : 0, false);
                if (result == XrResult.SUCCESS) foveationMode = enabled ? Foveation.FIXED : Foveation.OFF;
                else Logger.getLogger(getClass().getName()).warning("Foveation update rejected: " + result);
            }
            return foveationMode;
        }
    }

    private XrResult applyFoveation(MemoryStack stack, int level, boolean dynamic) {
        var settings = XrFoveationLevelProfileCreateInfoFB.calloc(stack).type$Default()
                .level(XrFoveationLevelFB.fromValue(level)).dynamic(dynamic
                        ? XrFoveationDynamicFB.FOVEATION_DYNAMIC_LEVEL_ENABLED_FB
                        : XrFoveationDynamicFB.FOVEATION_DYNAMIC_DISABLED_FB);
        var info = XrFoveationProfileCreateInfoFB.calloc(stack).type$Default().next(settings.address());
        var profiles = XrFoveationProfileFB.create(1, stack);
        var result = XR10.xrCreateFoveationProfileFB(session, info, profiles);
        if (result == XrResult.SUCCESS) {
            var profile = profiles.getByIndex(0);
            try {
                var state = XrSwapchainStateFoveationFB.calloc(stack).type$Default().profile(profile);
                result = XR10.xrUpdateSwapchainFB(chain, XrSwapchainStateBaseHeaderFB.create(state.address()));
            } finally {
                check(XR10.xrDestroyFoveationProfileFB(profile), "destroy foveation profile");
            }
        }
        return result;
    }

    public int imageCount() { return images.length; }

    /** Close the frame driver before destroying the projection. */
    public OpenXrSession driver(XrInstance instance, long system, XrSpace space,
                                XrEnvironmentBlendMode blendMode, org.ngengine.xr.XrCapabilities capabilities) {
        if (chain == null) throw new IllegalStateException("Projection has been closed");
        var driver = new OpenXrSession(instance, session, space, chain, images,
                new int[]{width, width}, new int[]{height, height},
                XrViewConfigurationType.VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, blendMode, capabilities);
        try {
            if (vulkan == null) driver.setOpenGlesSystemId(system);
            else driver.setVulkanProjection(vulkan);
            return driver;
        } catch (RuntimeException | Error failure) {
            try { driver.close(); } catch (RuntimeException error) { failure.addSuppressed(error); }
            throw failure;
        }
    }

    @Override public void close() {
        if (chain == null) return;
        var owned = chain;
        chain = null;
        check(XR10.xrDestroySwapchain(owned), "destroy stereo swapchain");
    }

    private static void check(XrResult result, String action) {
        if (result != XrResult.SUCCESS) throw new IllegalStateException(action + " returned " + result);
    }
}
