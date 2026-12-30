package org.ngengine.xr.openxr;

import com.onemillionworlds.tamarin.openxrbindings.XR10;
import com.onemillionworlds.tamarin.openxrbindings.XR10Constants;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerDepthTestFB;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerPassthroughFB;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerProjection;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerProjectionView;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerSettingsFB;
import com.onemillionworlds.tamarin.openxrbindings.XrEventDataBuffer;
import com.onemillionworlds.tamarin.openxrbindings.XrEventDataReferenceSpaceChangePending;
import com.onemillionworlds.tamarin.openxrbindings.XrEventDataSessionStateChanged;
import com.onemillionworlds.tamarin.openxrbindings.XrExtent2Df;
import com.onemillionworlds.tamarin.openxrbindings.XrFovf;
import com.onemillionworlds.tamarin.openxrbindings.XrFrameBeginInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrFrameEndInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrFrameState;
import com.onemillionworlds.tamarin.openxrbindings.XrFrameWaitInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrPassthroughCreateInfoFB;
import com.onemillionworlds.tamarin.openxrbindings.XrPassthroughLayerCreateInfoFB;
import com.onemillionworlds.tamarin.openxrbindings.XrPosef;
import com.onemillionworlds.tamarin.openxrbindings.XrQuaternionf;
import com.onemillionworlds.tamarin.openxrbindings.XrReferenceSpaceCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSessionBeginInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSpaceLocation;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageAcquireInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageReleaseInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageWaitInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrVector3f;
import com.onemillionworlds.tamarin.openxrbindings.XrViewLocateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrViewState;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrCompareOpFB;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrEnvironmentBlendMode;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrPassthroughLayerPurposeFB;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrReferenceSpaceType;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrStructureType;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrViewConfigurationType;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrInstance;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrPassthroughFB;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrPassthroughLayerFB;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSpace;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSwapchain;
import com.onemillionworlds.tamarin.openxrbindings.memory.IntBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.LongBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryStack;
import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil;
import java.nio.ByteBuffer;
import java.util.Objects;
import java.util.function.Consumer;
import org.ngengine.xr.XrCapabilities;
import org.ngengine.xr.XrCompositionSurface;
import org.ngengine.xr.XrFeature;
import org.ngengine.xr.XrFrame;
import org.ngengine.xr.XrView;

/**
 * Native frame/session pacing shared by Android and desktop. All supplied handles
 * and images are borrowed; the graphics host destroys them after close().
 * This class must be used on the render thread with the graphics context current.
 */
public final class OpenXrSession implements org.ngengine.xr.XrSession {
    public enum GraphicsApi {
        OPENGL, OPENGL_ES
    }

    private static final State[] STATES = State.values();
    private final MemoryStack scratch = new MemoryStack().push();
    private final XrInstance instance;
    private final com.onemillionworlds.tamarin.openxrbindings.handles.XrSession session;
    private final XrSwapchain swapchain;
    private XrCapabilities capabilities;
    private final long[] images;
    private final XrFrame frame;
    private final XrViewConfigurationType viewConfiguration;
    private final XrEventDataBuffer event = XrEventDataBuffer.calloc(scratch);
    private final XrSessionBeginInfo sessionBegin = XrSessionBeginInfo.calloc(scratch).type$Default();
    private final XrFrameWaitInfo waitInfo = XrFrameWaitInfo.calloc(scratch).type$Default();
    private final XrFrameState frameState = XrFrameState.calloc(scratch).type$Default();
    private final XrFrameBeginInfo beginInfo = XrFrameBeginInfo.calloc(scratch).type$Default();
    private final XrFrameEndInfo endInfo = XrFrameEndInfo.calloc(scratch).type$Default();
    private final XrViewLocateInfo locateInfo = XrViewLocateInfo.calloc(scratch).type$Default();
    private final XrViewState viewState = XrViewState.calloc(scratch).type$Default();
    private final com.onemillionworlds.tamarin.openxrbindings.XrView.Buffer nativeViews;
    private final XrCompositionLayerProjectionView.Buffer projectionViews;
    private final XrCompositionLayerProjection projection = XrCompositionLayerProjection.calloc(scratch)
            .type$Default();
    private final XrCompositionLayerSettingsFB projectionFilters = XrCompositionLayerSettingsFB
            .calloc(scratch).type$Default();
    private final XrCompositionLayerDepthTestFB projectionDepthTest = XrCompositionLayerDepthTestFB
            .calloc(scratch).type$Default();
    private OpenXrProjectionDepth projectionDepth;
    private boolean depthCompositionEnabled;
    private boolean reportedDepthComposition;
    private boolean nativeSharpening;
    private final XrSwapchainImageAcquireInfo acquireInfo = XrSwapchainImageAcquireInfo.calloc(scratch)
            .type$Default();
    private final XrSwapchainImageWaitInfo imageWaitInfo = XrSwapchainImageWaitInfo.calloc(scratch)
            .type$Default().timeout(XR10Constants.XR_INFINITE_DURATION);
    private final XrSwapchainImageReleaseInfo releaseInfo = XrSwapchainImageReleaseInfo.calloc(scratch)
            .type$Default();
    private final IntBufferView viewCount = IntBufferView.createIntBufferView(1);
    private final IntBufferView imageIndex = IntBufferView.createIntBufferView(1);
    private ByteBuffer layerPointers;
    private int layerCount;
    private long[] preProjectionLayers = new long[0];
    private boolean preProjectionAlpha;
    private XrPassthroughFB passthrough;
    private XrPassthroughLayerFB passthroughLayer;
    private XrCompositionLayerPassthroughFB passthroughComposition;
    private boolean passthroughRequested, passthroughActive, passthroughFailed;
    private final java.util.ArrayList<OpenXrCompositionSurface> surfaces = new java.util.ArrayList<>();
    private OpenXrLayerColorFormat layerColorFormat = OpenXrLayerColorFormat.AUTO;
    private boolean layerGammaCorrection = true;
    private int primaryProjectionOrder;
    private boolean compositionDepthReady;
    private XrSpace headSpace;
    private XrSpace stageSpace;
    private boolean stageUnsupported;
    private final XrExtent2Df stageBounds = XrExtent2Df.calloc(scratch);
    private final XrSpaceLocation stageLocation = XrSpaceLocation.calloc(scratch).type$Default();
    private State state = State.IDLE;
    private boolean running, frameBegun, imageAcquired, imageReady, closed, failed;
    private Consumer<XrEventDataBuffer> eventListener;
    private final java.util.TreeSet<Long> referenceSpaceChanges = new java.util.TreeSet<>();
    private long referenceSpaceRevision;
    private long referenceSpaceChangeTime = Long.MIN_VALUE;
    private long glesSystemId;
    private OpenXrVulkan vulkan;
    private long submittedProjections;

    public long getSubmittedProjectionCount() {
        return submittedProjections;
    }

    public void setVulkanProjection(OpenXrVulkan projection) {
        if (closed || failed || frameBegun || graphicsApi != null || vulkan != null
                || !capabilities.isExtensionEnabled("XR_KHR_vulkan_enable2")
                || !projection.matches(session, swapchain)) {
            throw new IllegalStateException("Incompatible Vulkan projection");
        }
        vulkan = projection;
    }

    @Override
    public boolean managesSceneReconstruction() {
        return vulkan != null;
    }

    @Override
    public TemporalUpscaler getTemporalUpscaler() {
        return closed || failed || vulkan == null ? null : vulkan.upscaler();
    }

    private GraphicsApi graphicsApi;
    private OpenXrSpaceWarp spaceWarp;
    private boolean spaceWarpEnabled;
    private boolean spaceWarpActive;
    private boolean projectionHistoryValid;

    /**
     * Called by GLES hosts after graphics requirements/session setup. Also supplies
     * the system ID needed for the GLES SpaceWarp buffers. Panel-only hosts can
     * select their graphics binding through setGraphicsApi instead.
     */
    public void setOpenGlesSystemId(long systemId) {
        if (frameBegun || closed || failed || systemId == 0
                || spaceWarp != null && systemId != glesSystemId) {
            throw new IllegalStateException("Invalid GLES session setup");
        }
        setGraphicsApi(GraphicsApi.OPENGL_ES);
        glesSystemId = systemId;
    }

    /**
     * Selects the swapchain image binding of the actual session, not the OS.
     * OPENGL_ES is also valid for desktop GLES hosts. EGL alone does not identify
     * the client API: hosts must select the image structures used by their session.
     */
    public void setGraphicsApi(GraphicsApi api) {
        Objects.requireNonNull(api, "api");
        if (frameBegun || closed || failed || vulkan != null || graphicsApi != null && graphicsApi != api
                || glesSystemId != 0 && api != GraphicsApi.OPENGL_ES) {
            throw new IllegalStateException("Cannot change the session graphics binding");
        }
        graphicsApi = api;
    }

    GraphicsApi getGraphicsApi() {
        return graphicsApi;
    }

    /**
     * Selects the format of subsequently created composition layers, before any exist.
     */
    public void setLayerColorFormat(OpenXrLayerColorFormat format) {
        setLayerColorFormat(format, true);
    }

    public void setLayerColorFormat(OpenXrLayerColorFormat format, boolean gammaCorrection) {
        Objects.requireNonNull(format, "format");
        if (closed || failed || frameBegun || !surfaces.isEmpty()) {
            throw new IllegalStateException("Select the layer color format before creating surfaces");
        }
        layerColorFormat = format;
        layerGammaCorrection = gammaCorrection;
    }

    @Override
    public boolean setSpaceWarpEnabled(boolean enabled) {
        // Disabling is local and remains safe when a host closes after its borrowed session.
        if (!enabled) {
            spaceWarpEnabled = spaceWarpActive = false;
            return false;
        }
        if (closed || failed) {
            throw new IllegalStateException("No live session for frame synthesis");
        }
        if (frameBegun) {
            throw new IllegalStateException("Enable synthesis only between frames");
        }
        if (glesSystemId == 0 || !capabilities.isExtensionEnabled("XR_FB_space_warp")) {
            return false;
        }
        if (spaceWarp == null) {
            spaceWarp = new OpenXrSpaceWarp(instance, session, glesSystemId, nativeViews.capacity());
        }
        spaceWarpEnabled = true;
        return true;
    }

    @Override
    public org.ngengine.xr.XrSpaceWarpFrame getSpaceWarpFrame() {
        return spaceWarpEnabled && frameBegun && spaceWarp.frame.motionImage != 0 ? spaceWarp.frame : null;
    }

    @Override
    public boolean isSpaceWarpActive() {
        return spaceWarpActive;
    }

    @Override
    public boolean setPassthroughEnabled(boolean enabled) {
        if (!enabled) {
            passthroughRequested = passthroughFailed = false;
            return false;
        }
        if (closed || failed) {
            throw new IllegalStateException("No live session for passthrough");
        }
        if (passthroughFailed || !capabilities.supports(XrFeature.PASSTHROUGH)
                || !capabilities.isExtensionEnabled("XR_FB_passthrough")) {
            return false;
        }
        passthroughRequested = true;
        return true;
    }

    @Override
    public boolean isPassthroughActive() {
        return passthroughActive;
    }

    private void updatePassthrough() {
        if (passthroughRequested == passthroughActive) {
            return;
        }
        try {
            if (passthroughRequested) {
                if (passthrough == null) {
                    try (MemoryStack memory = MemoryStack.stackGet().push()) {
                        XrPassthroughFB.HandleBuffer handle = XrPassthroughFB.create(1, memory);
                        check(XR10.xrCreatePassthroughFB(session,
                                XrPassthroughCreateInfoFB.calloc(memory).type$Default(), handle),
                                "create passthrough");
                        passthrough = handle.getByIndex(0);
                        XrPassthroughLayerFB.HandleBuffer layer = XrPassthroughLayerFB.create(1, memory);
                        XrPassthroughLayerCreateInfoFB info = XrPassthroughLayerCreateInfoFB.calloc(memory)
                                .type$Default().passthrough(passthrough).purpose(
                                        XrPassthroughLayerPurposeFB.PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB);
                        check(XR10.xrCreatePassthroughLayerFB(session, info, layer),
                                "create passthrough layer");
                        passthroughLayer = layer.getByIndex(0);
                        passthroughComposition = XrCompositionLayerPassthroughFB.calloc().type$Default()
                                .layerHandle(passthroughLayer);
                    }
                }
                check(XR10.xrPassthroughStartFB(passthrough), "start passthrough");
                check(XR10.xrPassthroughLayerResumeFB(passthroughLayer), "resume passthrough layer");
            } else {
                check(XR10.xrPassthroughLayerPauseFB(passthroughLayer), "pause passthrough layer");
                check(XR10.xrPassthroughPauseFB(passthrough), "pause passthrough");
            }
            passthroughActive = passthroughRequested;
            java.util.logging.Logger.getLogger(getClass().getName())
                    .info("XR passthrough active=" + passthroughActive);
        } catch (RuntimeException error) {
            passthroughRequested = passthroughActive = false;
            passthroughFailed = true;
            try {
                destroyPassthrough();
            } catch (RuntimeException cleanup) {
                error.addSuppressed(cleanup);
            }
            java.util.logging.Logger.getLogger(getClass().getName()).log(java.util.logging.Level.WARNING,
                    "Passthrough unavailable; retaining the ordinary projection", error);
        }
        capabilities = capabilities.withFeatureEnabled(XrFeature.PASSTHROUGH, passthroughActive);
        projection.layerFlags(preProjectionAlpha || passthroughActive
                ? XR10Constants.XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT
                : 0);
    }

    private void destroyPassthrough() {
        try {
            if (passthroughLayer != null) {
                check(XR10.xrDestroyPassthroughLayerFB(passthroughLayer), "destroy passthrough layer");
            }
        } finally {
            passthroughLayer = null;
            try {
                if (passthrough != null) {
                    check(XR10.xrDestroyPassthroughFB(passthrough), "destroy passthrough");
                }
            } finally {
                passthrough = null;
                if (passthroughComposition != null) {
                    passthroughComposition.free();
                    passthroughComposition = null;
                }
                passthroughRequested = passthroughActive = false;
                capabilities = capabilities.withFeatureEnabled(XrFeature.PASSTHROUGH, false);
            }
        }
    }

    @Override
    public boolean setDepthCompositionEnabled(boolean enabled) {
        if (closed || failed || frameBegun) {
            throw new IllegalStateException("Configure depth composition between live frames");
        }
        if (!enabled) {
            depthCompositionEnabled = false;
            return false;
        }
        if (graphicsApi == null || !capabilities.isExtensionEnabled("XR_KHR_composition_layer_depth")
                || !capabilities.isExtensionEnabled("XR_FB_composition_layer_depth_test")) {
            return false;
        }
        if (projectionDepth == null) {
            try {
                projectionDepth = new OpenXrProjectionDepth(session, graphicsApi, projectionViews);
            } catch (UnsupportedOperationException unsupported) {
                return false;
            }
        }
        return depthCompositionEnabled = true;
    }

    @Override
    public org.ngengine.xr.XrDepthFrame getDepthFrame() {
        return depthCompositionEnabled && frameBegun && projectionDepth.frame.image != 0
                ? projectionDepth.frame
                : null;
    }

    @Override
    public boolean supportsCompositionDepthTest() {
        return graphicsApi != null && capabilities.isExtensionEnabled("XR_KHR_composition_layer_depth")
                && capabilities.isExtensionEnabled("XR_FB_composition_layer_depth_test");
    }

    @Override
    public void setPrimaryProjectionOrder(int order) {
        primaryProjectionOrder = order;
    }

    void markCompositionDepthReady() {
        compositionDepthReady = true;
    }

    boolean isCompositionDepthReady() {
        return compositionDepthReady;
    }

    boolean isDepthCompositionActive() {
        return depthCompositionEnabled && projectionDepth.frame.rendered;
    }

    public OpenXrSession(XrInstance instance,
            com.onemillionworlds.tamarin.openxrbindings.handles.XrSession session, XrSpace space,
            XrSwapchain swapchain, long[] images, int[] widths, int[] heights,
            XrViewConfigurationType viewConfiguration, XrEnvironmentBlendMode blendMode,
            XrCapabilities capabilities) {
        this.instance = Objects.requireNonNull(instance);
        this.session = Objects.requireNonNull(session);
        this.swapchain = Objects.requireNonNull(swapchain);
        this.capabilities = Objects.requireNonNull(capabilities);
        boolean gl = capabilities.isExtensionEnabled("XR_KHR_opengl_enable");
        boolean gles = capabilities.isExtensionEnabled("XR_KHR_opengl_es_enable");
        if (gl != gles && !capabilities.isExtensionEnabled("XR_KHR_vulkan_enable2")) {
            graphicsApi = gl ? GraphicsApi.OPENGL : GraphicsApi.OPENGL_ES;
        }
        this.viewConfiguration = Objects.requireNonNull(viewConfiguration);
        if (widths.length == 0 || widths.length != heights.length || images.length == 0) {
            throw new IllegalArgumentException("Swapchain images and view dimensions are required");
        }
        this.images = images.clone();
        frame = new XrFrame(widths.length);
        nativeViews = com.onemillionworlds.tamarin.openxrbindings.XrView.calloc(widths.length, scratch);
        projectionViews = XrCompositionLayerProjectionView.calloc(widths.length, scratch);
        frame.setViewCount(widths.length);
        for (int i = 0; i < widths.length; i++) {
            if (widths[i] <= 0 || heights[i] <= 0) {
                throw new IllegalArgumentException("Invalid view dimensions");
            }
            nativeViews.get(i).type$Default();
            XrCompositionLayerProjectionView view = projectionViews.get(i).type$Default();
            view.subImage().swapchain(swapchain).imageArrayIndex(i);
            view.subImage().imageRect().extent().width(widths[i]).height(heights[i]);
            XrView common = frame.getView(i);
            common.width = widths[i];
            common.logicalWidth = common.width;
            common.logicalHeight = heights[i];
            common.height = heights[i];
            common.arrayLayer = i;
        }
        frame.reset();
        sessionBegin.primaryViewConfigurationType(viewConfiguration);
        locateInfo.viewConfigurationType(viewConfiguration).space(space);
        projection.space(space).views(projectionViews);
        endInfo.environmentBlendMode(blendMode);
        setPreProjectionLayers(new long[0], false);
    }

    public void setEventListener(Consumer<XrEventDataBuffer> listener) {
        eventListener = listener;
    }

    public XrInstance getNativeInstance() {
        return instance;
    }

    public com.onemillionworlds.tamarin.openxrbindings.handles.XrSession getNativeSession() {
        return session;
    }

    @Override
    public long getReferenceSpaceRevision() {
        return referenceSpaceRevision;
    }

    @Override
    public boolean getPlayArea(org.ngengine.xr.XrPlayArea store) {
        Objects.requireNonNull(store, "store");
        if (!frameBegun || !frame.shouldRender || stageUnsupported) {
            return false;
        }
        if (stageSpace == null) {
            try (MemoryStack stack = new MemoryStack().push()) {
                XrReferenceSpaceCreateInfo info = XrReferenceSpaceCreateInfo.calloc(stack).type$Default()
                        .referenceSpaceType(XrReferenceSpaceType.REFERENCE_SPACE_TYPE_STAGE);
                info.poseInReferenceSpace().orientation().w(1);
                XrSpace.HandleBuffer handle = XrSpace.create(1);
                XrResult result = XR10.xrCreateReferenceSpace(session, info, handle);
                if (result == XrResult.ERROR_REFERENCE_SPACE_UNSUPPORTED) {
                    stageUnsupported = true;
                    return false;
                }
                if (result != XrResult.SUCCESS) {
                    return false;
                }
                stageSpace = handle.getByIndex(0);
            }
        }
        if (XR10.xrGetReferenceSpaceBoundsRect(session, XrReferenceSpaceType.REFERENCE_SPACE_TYPE_STAGE,
                stageBounds) != XrResult.SUCCESS || !(stageBounds.width() > 0)
                || !(stageBounds.height() > 0)) {
            return false;
        }
        if (XR10.xrLocateSpace(stageSpace, locateInfo.space(), frame.predictedDisplayTime,
                stageLocation) != XrResult.SUCCESS) {
            return false;
        }
        long required = XR10Constants.XR_SPACE_LOCATION_POSITION_VALID_BIT
                | XR10Constants.XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        if ((stageLocation.locationFlags() & required) != required) {
            return false;
        }
        XrVector3f p = stageLocation.pose().position$();
        XrQuaternionf q = stageLocation.pose().orientation();
        store.width = stageBounds.width();
        store.depth = stageBounds.height();
        store.x = p.x();
        store.y = p.y();
        store.z = p.z();
        store.qx = q.x();
        store.qy = q.y();
        store.qz = q.z();
        store.qw = q.w();
        return true;
    }

    @Override
    public boolean supportsCompositionSurface(XrCompositionSurface.Shape shape) {
        return graphicsApi != null
                && (shape == XrCompositionSurface.Shape.PROJECTION || shape == XrCompositionSurface.Shape.QUAD
                        || capabilities.isExtensionEnabled("XR_KHR_composition_layer_cylinder"));
    }

    @Override
    public XrCompositionSurface createCompositionSurface(XrCompositionSurface.Shape shape, int width,
            int height) {
        return createCompositionSurface(shape, width, height, layerColorFormat);
    }

    /**
     * Overrides storage for one surface without changing the session's layer policy.
     */
    public XrCompositionSurface createCompositionSurface(XrCompositionSurface.Shape shape, int width,
            int height, OpenXrLayerColorFormat requestedFormat) {
        Objects.requireNonNull(requestedFormat, "requestedFormat");
        if (closed || failed) {
            throw new IllegalStateException("Create surfaces only on a live session");
        }
        if (graphicsApi == null) {
            throw new UnsupportedOperationException(
                    "Configure the session's OpenGL/OpenGL ES graphics binding first");
        }
        if (shape == XrCompositionSurface.Shape.CYLINDER
                && !capabilities.isExtensionEnabled("XR_KHR_composition_layer_cylinder")) {
            throw new UnsupportedOperationException("XR_KHR_composition_layer_cylinder is not enabled");
        }
        IntBufferView count = IntBufferView.createIntBufferView(1);
        check(XR10.xrEnumerateSwapchainFormats(session, 0, count, null), "panel formats count");
        LongBufferView formats = LongBufferView.createLongBufferView(count.get(0));
        check(XR10.xrEnumerateSwapchainFormats(session, formats.capacity(), count, formats), "panel formats");
        long[] supported = new long[count.get(0)];
        for (int i = 0; i < supported.length; i++) {
            supported[i] = formats.get(i);
        }
        long format = requestedFormat.select(supported, layerGammaCorrection);
        if (format == 0) {
            if (requestedFormat != OpenXrLayerColorFormat.AUTO || !layerGammaCorrection) {
                throw new UnsupportedOperationException(
                        "OpenXR does not support requested layer color format " + requestedFormat);
            }
            return null; // The caller can still project the surface into the scene.
        }
        java.util.logging.Logger.getLogger(OpenXrSession.class.getName())
                .info("XR COLOR surface=" + shape + " format=0x" + Long.toHexString(format));
        if (headSpace == null) {
            XrReferenceSpaceCreateInfo info = XrReferenceSpaceCreateInfo.calloc(scratch).type$Default()
                    .referenceSpaceType(XrReferenceSpaceType.REFERENCE_SPACE_TYPE_VIEW);
            info.poseInReferenceSpace().orientation().w(1);
            XrSpace.HandleBuffer handle = XrSpace.create(1);
            check(XR10.xrCreateReferenceSpace(session, info, handle), "create panel view space");
            headSpace = handle.getByIndex(0);
        }
        OpenXrCompositionSurface surface = new OpenXrCompositionSurface(this, shape, width, height, format,
                projection.space(), headSpace);
        surfaces.add(surface);
        return surface;
    }

    boolean isSurfaceFrameActive() {
        return frameBegun && imageReady && !closed && !failed;
    }

    int getProjectionViewCount() {
        return nativeViews.capacity();
    }

    OpenXrSpaceWarp createProjectionSpaceWarp() {
        return spaceWarpEnabled ? new OpenXrSpaceWarp(instance, session, glesSystemId, nativeViews.capacity())
                : null;
    }

    boolean isProjectionSpaceWarpEnabled() {
        return spaceWarpEnabled;
    }

    void removeSurface(OpenXrCompositionSurface surface) {
        surfaces.remove(surface);
    }

    /**
     * Borrowed native view for optional extensions; valid only during the current frame.
     */
    public com.onemillionworlds.tamarin.openxrbindings.XrView getNativeView(int index) {
        if (!frameBegun || index < 0 || index >= frame.getViewCount()) {
            throw new IllegalStateException("No active native XR view");
        }
        return nativeViews.get(index);
    }

    /**
     * Native AR compositor layers are not restricted to the common/WebXR feature set.
     */
    public void setPreProjectionLayers(long[] layers, boolean alphaBlendProjection) {
        if (closed || failed || frameBegun) {
            throw new IllegalStateException("Cannot change layers on an inactive session/frame");
        }
        preProjectionLayers = layers.clone();
        preProjectionAlpha = alphaBlendProjection;
        layerPointers = ByteBuffer.allocateDirect((layers.length + 1) * Long.BYTES);
        long address = MemoryUtil.memAddress(layerPointers);
        for (int i = 0; i < layers.length; i++) {
            if (layers[i] == 0) {
                throw new IllegalArgumentException("Null composition layer");
            }
            MemoryUtil.memPutAddress(address + i * (long) Long.BYTES, layers[i]);
        }
        MemoryUtil.memPutAddress(address + layers.length * (long) Long.BYTES, projection.address());
        layerCount = layers.length + 1;
        projection.layerFlags(alphaBlendProjection || passthroughActive
                ? XR10Constants.XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT
                : 0);
    }

    @Override
    public XrCapabilities getCapabilities() {
        return capabilities;
    }

    /**
     * Request STOPPING on a live session. The host must continue polling events.
     */
    public boolean requestExit() {
        return !closed && !failed && running && !frameBegun
                && XR10.xrRequestExitSession(session) == XrResult.SUCCESS;
    }

    @Override
    public State getState() {
        return state;
    }

    @Override
    public void configureSharpening(String sharpening) {
        if (closed || failed) {
            throw new IllegalStateException("No live XR session");
        }
        nativeSharpening = sharpening != null
                && capabilities.isExtensionEnabled("XR_FB_composition_layer_settings");
        // Quality sharpening is Meta Quest Super Resolution on projection layers.
        projection.next(nativeSharpening ? projectionFilters.address() : 0);
        if (nativeSharpening) {
            projectionFilters.layerFlags("Quality".equalsIgnoreCase(sharpening)
                    ? XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB
                    : XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB);
        }
    }

    @Override
    public boolean usesNativeSharpening() {
        return nativeSharpening;
    }

    @Override
    public void pollEvents() {
        if (closed || failed || frameBegun) {
            throw new IllegalStateException("Poll events only between live frames");
        }
        XrResult result;
        while (true) {
            event.type$Default();
            result = XR10.xrPollEvent(instance, event);
            if (result == XrResult.EVENT_UNAVAILABLE) {
                return;
            }
            check(result, "xrPollEvent");
            if (event.type() == XrStructureType.XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                XrEventDataSessionStateChanged changed = XrEventDataSessionStateChanged
                        .create(event.address());
                if (changed.session().getRawHandle() == session.getRawHandle()) {
                    int value = changed.state().getValue();
                    state = value >= 0 && value < STATES.length ? STATES[value] : State.UNKNOWN;
                    if (state == State.READY && !running) {
                        check(XR10.xrBeginSession(session, sessionBegin), "xrBeginSession");
                        running = true;
                    } else if (state == State.STOPPING && running) {
                        check(XR10.xrEndSession(session), "xrEndSession");
                        running = false;
                    }
                }
            } else if (event.type() == XrStructureType.XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
                XrEventDataReferenceSpaceChangePending changed = XrEventDataReferenceSpaceChangePending
                        .create(event.address());
                // Meta recenter can change LOCAL even when the app also uses STAGE room bounds.
                if (changed.session().getRawHandle() == session.getRawHandle()
                        && changed.referenceSpaceType() != XrReferenceSpaceType.REFERENCE_SPACE_TYPE_VIEW
                        && changed.changeTime() > referenceSpaceChangeTime) {
                    referenceSpaceChanges.add(changed.changeTime());
                }
            } else if (event.type() == XrStructureType.XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
                state = State.LOSS_PENDING;
            }
            if (eventListener != null) {
                eventListener.accept(event);
            }
        }
    }

    @Override
    public XrFrame beginFrame() {
        if (closed || failed || frameBegun) {
            throw new IllegalStateException("A live session with no unfinished frame is required");
        }
        pollEvents();
        if (!running || state == State.EXITING || state == State.LOSS_PENDING) {
            return null;
        }
        updatePassthrough();
        frame.reset();
        check(XR10.xrWaitFrame(session, waitInfo, frameState), "xrWaitFrame");
        XrResult begun = XR10.xrBeginFrame(session, beginInfo);
        if (begun != XrResult.FRAME_DISCARDED) {
            check(begun, "xrBeginFrame");
        }
        frameBegun = true;
        frame.predictedDisplayTime = frameState.predictedDisplayTime();
        frame.predictedDisplayPeriod = frameState.predictedDisplayPeriod();
        while (!referenceSpaceChanges.isEmpty()
                && referenceSpaceChanges.first() <= frame.predictedDisplayTime) {
            referenceSpaceChangeTime = referenceSpaceChanges.pollFirst();
            referenceSpaceRevision++;
            projectionHistoryValid = false;
        }
        frame.shouldRender = frameState.shouldRender() != 0 && state != State.LOSS_PENDING;
        if (!frame.shouldRender) {
            return frame;
        }
        try {
            locateInfo.displayTime(frame.predictedDisplayTime);
            check(XR10.xrLocateViews(session, locateInfo, viewState, nativeViews.capacity(), viewCount,
                    nativeViews), "xrLocateViews");
            if (state == State.LOSS_PENDING) {
                frame.shouldRender = false;
                return frame;
            }
            if (viewCount.get(0) != nativeViews.capacity()) {
                throw new IllegalStateException("Runtime view configuration changed during a session");
            }
            frame.setViewCount(viewCount.get(0));
            long flags = viewState.viewStateFlags();
            frame.positionValid = (flags & XR10Constants.XR_VIEW_STATE_POSITION_VALID_BIT) != 0;
            frame.orientationValid = (flags & XR10Constants.XR_VIEW_STATE_ORIENTATION_VALID_BIT) != 0;
            frame.positionTracked = (flags & XR10Constants.XR_VIEW_STATE_POSITION_TRACKED_BIT) != 0;
            frame.orientationTracked = (flags & XR10Constants.XR_VIEW_STATE_ORIENTATION_TRACKED_BIT) != 0;
            if (!frame.positionValid || !frame.orientationValid || frame.getViewCount() == 0) {
                frame.shouldRender = false;
                return frame;
            }
            check(XR10.xrAcquireSwapchainImage(swapchain, acquireInfo, imageIndex),
                    "xrAcquireSwapchainImage");
            imageAcquired = true;
            check(XR10.xrWaitSwapchainImage(swapchain, imageWaitInfo), "xrWaitSwapchainImage");
            imageReady = true;
            if (spaceWarpEnabled) {
                spaceWarp.acquire();
            }
            if (depthCompositionEnabled) {
                projectionDepth.acquire();
            }
            if (state == State.LOSS_PENDING) {
                frame.shouldRender = false;
                return frame;
            }
            int index = imageIndex.get(0);
            if (index < 0 || index >= images.length) {
                throw new IllegalStateException("Invalid swapchain image index");
            }
            for (int i = 0; i < frame.getViewCount(); i++) {
                com.onemillionworlds.tamarin.openxrbindings.XrView source = nativeViews.get(i);
                XrPosef pose = source.pose();
                XrVector3f position = pose.position$();
                XrQuaternionf orientation = pose.orientation();
                XrFovf fov = source.fov();
                XrView target = frame.getView(i);
                target.x = position.x();
                target.y = position.y();
                target.z = position.z();
                target.qx = orientation.x();
                target.qy = orientation.y();
                target.qz = orientation.z();
                target.qw = orientation.w();
                target.angleLeft = fov.angleLeft();
                target.angleRight = fov.angleRight();
                target.angleUp = fov.angleUp();
                target.angleDown = fov.angleDown();
                target.nativeImage = images[index];
                projectionViews.get(i).pose().set(pose);
                projectionViews.get(i).fov().set(fov);
            }
            return frame;
        } catch (RuntimeException | Error error) {
            try {
                endFrame(false);
            } catch (RuntimeException | Error cleanup) {
                error.addSuppressed(cleanup);
            }
            throw error;
        }
    }

    @Override
    public void endFrame(boolean rendered) {
        endFrame(rendered, rendered);
    }

    @Override
    public void endFrame(boolean rendered, boolean projectionRendered) {
        if (closed || !frameBegun) {
            throw new IllegalStateException("No XR frame to end");
        }
        Throwable failure = null;
        boolean projectionFailed = false;
        try {
            if (imageAcquired) {
                // A successful wait is required before releasing an acquired image.
                if (!imageReady) {
                    check(XR10.xrWaitSwapchainImage(swapchain, imageWaitInfo), "xrWaitSwapchainImage");
                }
                if (vulkan != null && rendered && projectionRendered && frame.shouldRender
                        && frame.positionValid && frame.orientationValid
                        && !vulkan.present(imageIndex.get(0))) {
                    // Balance the acquire and end this frame without submitting stale pixels.
                    projectionFailed = true;
                    rendered = false;
                }
                check(XR10.xrReleaseSwapchainImage(swapchain, releaseInfo), "xrReleaseSwapchainImage");
                imageAcquired = imageReady = false;
            }
            projection.viewCount(frame.getViewCount());
            boolean submit = rendered && frame.shouldRender && frame.positionValid && frame.orientationValid;
            boolean submitProjection = submit && projectionRendered;
            for (int i = 0; i < projectionViews.capacity(); i++) {
                projectionViews.get(i).next(0);
            }
            if (spaceWarp != null) {
                spaceWarp.chain(projectionViews,
                        submitProjection && spaceWarpEnabled && projectionHistoryValid);
                spaceWarp.release();
            }
            long projectionNext = nativeSharpening ? projectionFilters.address() : 0;
            compositionDepthReady = false;
            if (depthCompositionEnabled) {
                projectionDepth.chain(projectionViews, submitProjection);
                projectionDepth.release();
                if (submitProjection && projectionDepth.frame.rendered) {
                    compositionDepthReady = true;
                    projectionDepthTest.depthMask(1).compareOp(XrCompareOpFB.COMPARE_OP_ALWAYS_FB)
                            .next(projectionNext);
                    projectionNext = projectionDepthTest.address();
                    if (!reportedDepthComposition) {
                        java.util.logging.Logger.getLogger(getClass().getName())
                                .info("Native projection depth submitted: " + projectionDepth.frame.width
                                        + "x" + projectionDepth.frame.height + " views="
                                        + projectionDepth.frame.viewCount);
                        reportedDepthComposition = true;
                    }
                }
            }
            projection.next(projectionNext);
            int capacity = preProjectionLayers.length + 2 + surfaces.size();
            if (layerPointers.capacity() < capacity * Long.BYTES) {
                layerPointers = ByteBuffer.allocateDirect(capacity * Long.BYTES);
            }
            long pointers = MemoryUtil.memAddress(layerPointers);
            layerCount = 0;
            if (passthroughActive) {
                MemoryUtil.memPutAddress(pointers + layerCount++ * (long) Long.BYTES,
                        passthroughComposition.address());
            }
            for (long layer : preProjectionLayers) {
                MemoryUtil.memPutAddress(pointers + layerCount++ * (long) Long.BYTES, layer);
            }
            boolean primarySubmitted = false;
            surfaces.sort(
                    java.util.Comparator.comparingInt((OpenXrCompositionSurface surface) -> surface.order));
            for (OpenXrCompositionSurface surface : surfaces) {
                if (submitProjection && !primarySubmitted && primaryProjectionOrder <= surface.order) {
                    MemoryUtil.memPutAddress(pointers + layerCount++ * (long) Long.BYTES,
                            projection.address());
                    primarySubmitted = true;
                }
                long address = surface.prepareSubmission(submit);
                if (address != 0) {
                    MemoryUtil.memPutAddress(pointers + layerCount++ * (long) Long.BYTES, address);
                }
            }
            if (submitProjection && !primarySubmitted) {
                MemoryUtil.memPutAddress(pointers + layerCount++ * (long) Long.BYTES, projection.address());
            }
            endInfo.displayTime(frame.predictedDisplayTime).layerCount(submit ? layerCount : 0)
                    .layers(submit ? MemoryUtil.memAddress(layerPointers) : 0);
            check(XR10.xrEndFrame(session, endInfo), "xrEndFrame");
            spaceWarpActive = submitProjection && projectionHistoryValid && spaceWarpEnabled
                    && spaceWarp.frame.rendered;
            if (submitProjection) {
                submittedProjections++;
            }
            projectionHistoryValid = submitProjection;
            if (projectionFailed) {
                throw new IllegalStateException("OpenXR Vulkan projection transfer failed");
            }
        } catch (RuntimeException | Error error) {
            failure = error;
            failed = true;
            spaceWarpActive = false;
            projectionHistoryValid = false;
            throw error;
        } finally {
            frameBegun = false;
            frame.reset();
            Throwable cleanupFailure = null;
            if (projectionDepth != null) {
                try {
                    projectionDepth.release();
                } catch (RuntimeException | Error error) {
                    if (failure != null) {
                        failure.addSuppressed(error);
                    } else {
                        cleanupFailure = error;
                    }
                }
            }
            for (OpenXrCompositionSurface surface : surfaces) {
                try {
                    surface.releaseImage();
                } catch (RuntimeException | Error error) {
                    if (failure != null) {
                        failure.addSuppressed(error);
                    } else if (cleanupFailure == null) {
                        cleanupFailure = error;
                    } else {
                        cleanupFailure.addSuppressed(error);
                    }
                }
            }
            if (cleanupFailure instanceof RuntimeException) {
                throw (RuntimeException) cleanupFailure;
            }
            if (cleanupFailure instanceof Error) {
                throw (Error) cleanupFailure;
            }
        }
    }

    @Override
    public void close() {
        if (closed) {
            return;
        }
        try {
            if (frameBegun) {
                endFrame(false);
            }
        } finally {
            // The owner handles xrRequestExitSession/STOPPING before destroying the borrowed session.
            closed = true;
            spaceWarpEnabled = spaceWarpActive = false;
            try {
                destroyPassthrough();
            } finally {
                try {
                    while (!surfaces.isEmpty()) {
                        surfaces.get(surfaces.size() - 1).close();
                    }
                    if (headSpace != null) {
                        check(XR10.xrDestroySpace(headSpace), "destroy panel view space");
                        headSpace = null;
                    }
                    if (stageSpace != null) {
                        check(XR10.xrDestroySpace(stageSpace), "destroy stage bounds space");
                        stageSpace = null;
                    }
                    if (spaceWarp != null) {
                        spaceWarp.close();
                    }
                    if (projectionDepth != null) {
                        projectionDepth.close();
                    }
                } finally {
                    scratch.pop();
                    layerPointers = null;
                }
            }
        }
    }

    private void check(XrResult result, String operation) {
        // Qualified success still completes the operation: acquired images must still be released.
        if (result == XrResult.SESSION_LOSS_PENDING) {
            state = State.LOSS_PENDING;
        } else if (result != XrResult.SUCCESS) {
            throw new IllegalStateException(operation + " returned " + result);
        }
    }
}
