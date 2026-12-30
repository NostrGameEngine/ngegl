package org.ngengine.xr.openxr;

import com.onemillionworlds.tamarin.openxrbindings.XR10;
import com.onemillionworlds.tamarin.openxrbindings.XR10Constants;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerProjectionView;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerSpaceWarpInfoFB;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageAcquireInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageBaseHeader;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageOpenGLESKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageReleaseInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageWaitInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSystemProperties;
import com.onemillionworlds.tamarin.openxrbindings.XrSystemSpaceWarpPropertiesFB;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrStructureType;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrInstance;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSession;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSwapchain;
import com.onemillionworlds.tamarin.openxrbindings.memory.IntBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.LongBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryStack;
import org.ngengine.xr.XrSpaceWarpFrame;

/**
 * Owns the two optional GLES SpaceWarp swapchains, never the host's session or
 * color swapchain. Acquires/releases each image independently on the XR thread.
 */
final class OpenXrSpaceWarp implements AutoCloseable {
    private final MemoryStack memory = new MemoryStack().push();
    private final XrSession session;
    private final XrSwapchain[] chains = new XrSwapchain[2];
    private final long[][] images = new long[2][];
    private final boolean[] acquired = new boolean[2], ready = new boolean[2];
    private final IntBufferView index = IntBufferView.createIntBufferView(1);
    private final XrSwapchainImageAcquireInfo acquire = XrSwapchainImageAcquireInfo.calloc(memory)
            .type$Default();
    private final XrSwapchainImageWaitInfo wait = XrSwapchainImageWaitInfo.calloc(memory).type$Default()
            .timeout(XR10Constants.XR_INFINITE_DURATION);
    private final XrSwapchainImageReleaseInfo release = XrSwapchainImageReleaseInfo.calloc(memory)
            .type$Default();
    private final XrCompositionLayerSpaceWarpInfoFB.Buffer views;
    final XrSpaceWarpFrame frame;

    OpenXrSpaceWarp(XrInstance instance, XrSession session, long systemId, int count) {
        this.session = session;
        frame = new XrSpaceWarpFrame(count);
        views = XrCompositionLayerSpaceWarpInfoFB.calloc(count, memory);
        try {
            XrSystemSpaceWarpPropertiesFB properties = XrSystemSpaceWarpPropertiesFB.calloc(memory)
                    .type$Default();
            check(XR10.xrGetSystemProperties(instance, systemId,
                    XrSystemProperties.calloc(memory).type$Default().next(properties.address())),
                    "SpaceWarp system properties");
            frame.width = properties.recommendedMotionVectorImageRectWidth();
            frame.height = properties.recommendedMotionVectorImageRectHeight();
            frame.viewCount = count;
            if (frame.width <= 0 || frame.height <= 0) {
                throw new IllegalStateException("Invalid SpaceWarp dimensions");
            }
            IntBufferView formatsCount = IntBufferView.createIntBufferView(1);
            check(XR10.xrEnumerateSwapchainFormats(session, 0, formatsCount, null),
                    "SpaceWarp formats count");
            LongBufferView formats = LongBufferView.createLongBufferView(formatsCount.get(0));
            check(XR10.xrEnumerateSwapchainFormats(session, formats.capacity(), formatsCount, formats),
                    "SpaceWarp formats");
            // Required GLES storage: signed XYZ motion and sampleable device depth/stencil.
            long[] required = { 0x881A, 0x88F0 }; // GL_RGBA16F, GL_DEPTH24_STENCIL8
            for (int c = 0; c < chains.length; c++) {
                boolean supported = false;
                for (int f = 0; f < formatsCount.get(0); f++) {
                    supported |= formats.get(f) == required[c];
                }
                if (!supported) {
                    throw new UnsupportedOperationException("Missing GLES SpaceWarp format " + required[c]);
                }
                XrSwapchainCreateInfo info = XrSwapchainCreateInfo.calloc(memory).type$Default()
                        .format(required[c])
                        .usageFlags(XR10Constants.XR_SWAPCHAIN_USAGE_SAMPLED_BIT
                                | (c == 0 ? XR10Constants.XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT
                                        : XR10Constants.XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))
                        .sampleCount(1).width(frame.width).height(frame.height).faceCount(1).arraySize(count)
                        .mipCount(1);
                XrSwapchain.HandleBuffer handles = XrSwapchain.create(1);
                check(XR10.xrCreateSwapchain(session, info, handles), "SpaceWarp create swapchain");
                chains[c] = handles.getByIndex(0);
                IntBufferView size = IntBufferView.createIntBufferView(1);
                check(XR10.xrEnumerateSwapchainImages(chains[c], 0, size, null), "SpaceWarp images count");
                XrSwapchainImageOpenGLESKHR.Buffer nativeImages = XrSwapchainImageOpenGLESKHR
                        .calloc(size.get(0), memory);
                for (int i = 0; i < nativeImages.capacity(); i++) {
                    nativeImages.get(i).type(XrStructureType.XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR);
                }
                check(XR10.xrEnumerateSwapchainImages(chains[c], nativeImages.capacity(), size,
                        new XrSwapchainImageBaseHeader.Buffer(nativeImages.address(),
                                nativeImages.capacity())),
                        "SpaceWarp images");
                images[c] = new long[size.get(0)];
                for (int i = 0; i < images[c].length; i++) {
                    images[c][i] = Integer.toUnsignedLong(nativeImages.get(i).image());
                }
            }
            for (int i = 0; i < count; i++) {
                XrCompositionLayerSpaceWarpInfoFB view = views.get(i).type$Default().minDepth(0).maxDepth(1);
                view.motionVectorSubImage().swapchain(chains[0]).imageArrayIndex(i);
                view.motionVectorSubImage().imageRect().extent().width(frame.width).height(frame.height);
                view.depthSubImage().swapchain(chains[1]).imageArrayIndex(i);
                view.depthSubImage().imageRect().extent().width(frame.width).height(frame.height);
            }
        } catch (RuntimeException | Error failure) {
            try {
                close();
            } catch (RuntimeException | Error cleanup) {
                failure.addSuppressed(cleanup);
            }
            throw failure;
        }
    }

    void acquire() {
        frame.rendered = false;
        for (int i = 0; i < chains.length; i++) {
            check(XR10.xrAcquireSwapchainImage(chains[i], acquire, index), "SpaceWarp acquire");
            acquired[i] = true;
            check(XR10.xrWaitSwapchainImage(chains[i], wait), "SpaceWarp wait");
            ready[i] = true;
            int image = index.get(0);
            if (image < 0 || image >= images[i].length) {
                throw new IllegalStateException("Invalid SpaceWarp image index");
            }
            if (i == 0) {
                frame.motionImage = images[i][image];
            } else {
                frame.depthImage = images[i][image];
            }
        }
    }

    void release() {
        for (int i = 0; i < chains.length; i++) {
            if (acquired[i]) {
                if (!ready[i]) {
                    check(XR10.xrWaitSwapchainImage(chains[i], wait), "SpaceWarp cleanup wait");
                }
                check(XR10.xrReleaseSwapchainImage(chains[i], release), "SpaceWarp release");
                acquired[i] = ready[i] = false;
            }
        }
        frame.motionImage = frame.depthImage = 0;
    }

    void chain(XrCompositionLayerProjectionView.Buffer projection, boolean submit) {
        for (int i = 0; i < projection.capacity(); i++) {
            if (submit && frame.rendered) {
                if (!(frame.nearZ[i] > 0) || !(frame.farZ[i] > frame.nearZ[i])) {
                    throw new IllegalArgumentException("Invalid SpaceWarp clip range");
                }
                XrCompositionLayerSpaceWarpInfoFB view = views.get(i).nearZ(frame.nearZ[i])
                        .farZ(frame.farZ[i]);
                view.appSpaceDeltaPose().position$().x(frame.deltaX).y(frame.deltaY).z(frame.deltaZ);
                view.appSpaceDeltaPose().orientation().x(frame.deltaQx).y(frame.deltaQy).z(frame.deltaQz)
                        .w(frame.deltaQw);
                projection.get(i).next(view.address());
            } else {
                projection.get(i).next(0);
            }
        }
    }

    @Override
    public void close() {
        release();
        for (int i = 0; i < chains.length; i++) {
            if (chains[i] != null) {
                check(XR10.xrDestroySwapchain(chains[i]), "SpaceWarp destroy swapchain");
                chains[i] = null;
            }
        }
        memory.pop();
    }

    private static void check(XrResult result, String operation) {
        if (result != XrResult.SUCCESS && result != XrResult.SESSION_LOSS_PENDING) {
            throw new IllegalStateException(operation + " returned " + result);
        }
    }
}
