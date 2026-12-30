package org.ngengine.xr.openxr;

import com.onemillionworlds.tamarin.openxrbindings.XR10;
import com.onemillionworlds.tamarin.openxrbindings.XR10Constants;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerDepthInfoKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerProjectionView;
import com.onemillionworlds.tamarin.openxrbindings.XrRect2Di;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageAcquireInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageBaseHeader;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageOpenGLESKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageOpenGLKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageReleaseInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageWaitInfo;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrStructureType;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSession;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSwapchain;
import com.onemillionworlds.tamarin.openxrbindings.memory.IntBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.LongBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryStack;
import org.ngengine.xr.XrDepthFrame;

/**
 * Owns projection depth independently of SpaceWarp's lower-resolution motion/depth.
 */
final class OpenXrProjectionDepth implements AutoCloseable {
    private final MemoryStack memory = new MemoryStack().push();
    private final XrSession session;
    private XrSwapchain chain;
    private long[] images;
    private final IntBufferView index = IntBufferView.createIntBufferView(1);
    private final XrSwapchainImageAcquireInfo acquire = XrSwapchainImageAcquireInfo.calloc(memory)
            .type$Default();
    private final XrSwapchainImageWaitInfo wait = XrSwapchainImageWaitInfo.calloc(memory).type$Default()
            .timeout(XR10Constants.XR_INFINITE_DURATION);
    private final XrSwapchainImageReleaseInfo release = XrSwapchainImageReleaseInfo.calloc(memory)
            .type$Default();
    private final XrCompositionLayerDepthInfoKHR.Buffer depthViews;
    private boolean acquired, ready;
    final XrDepthFrame frame;

    OpenXrProjectionDepth(XrSession session, OpenXrSession.GraphicsApi graphics,
            XrCompositionLayerProjectionView.Buffer color) {
        this.session = session;
        int width = 0, height = 0;
        for (int i = 0; i < color.capacity(); i++) {
            XrRect2Di rect = color.get(i).subImage().imageRect();
            width = Math.max(width, rect.offset().x() + rect.extent().width());
            height = Math.max(height, rect.offset().y() + rect.extent().height());
        }
        frame = new XrDepthFrame(width, height, color.capacity());
        depthViews = XrCompositionLayerDepthInfoKHR.calloc(color.capacity(), memory);
        try {
            IntBufferView size = IntBufferView.createIntBufferView(1);
            check(XR10.xrEnumerateSwapchainFormats(session, 0, size, null), "depth formats count");
            LongBufferView formats = LongBufferView.createLongBufferView(size.get(0));
            check(XR10.xrEnumerateSwapchainFormats(session, formats.capacity(), size, formats),
                    "depth formats");
            boolean supported = false;
            for (int i = 0; i < formats.capacity(); i++) {
                supported |= formats.get(i) == 0x88F0;
            } // GL_DEPTH24_STENCIL8
            if (!supported) {
                throw new UnsupportedOperationException("Projection depth needs GL_DEPTH24_STENCIL8");
            }
            XrSwapchainCreateInfo info = XrSwapchainCreateInfo.calloc(memory).type$Default().format(0x88F0)
                    .usageFlags(XR10Constants.XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                            | XR10Constants.XR_SWAPCHAIN_USAGE_SAMPLED_BIT)
                    .sampleCount(1).width(width).height(height).faceCount(1).arraySize(color.capacity())
                    .mipCount(1);
            XrSwapchain.HandleBuffer handles = XrSwapchain.create(1);
            check(XR10.xrCreateSwapchain(session, info, handles), "create projection depth");
            chain = handles.getByIndex(0);
            check(XR10.xrEnumerateSwapchainImages(chain, 0, size, null), "depth images count");
            images = new long[size.get(0)];
            if (images.length == 0) {
                throw new IllegalStateException("Empty projection depth swapchain");
            }
            if (graphics == OpenXrSession.GraphicsApi.OPENGL) {
                XrSwapchainImageOpenGLKHR.Buffer nativeImages = XrSwapchainImageOpenGLKHR
                        .calloc(images.length, memory);
                for (int i = 0; i < images.length; i++) {
                    nativeImages.get(i).type(XrStructureType.XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR);
                }
                check(XR10.xrEnumerateSwapchainImages(chain, images.length, size,
                        new XrSwapchainImageBaseHeader.Buffer(nativeImages.address(), images.length)),
                        "GL depth images");
                for (int i = 0; i < images.length; i++) {
                    images[i] = Integer.toUnsignedLong(nativeImages.get(i).image());
                }
            } else {
                XrSwapchainImageOpenGLESKHR.Buffer nativeImages = XrSwapchainImageOpenGLESKHR
                        .calloc(images.length, memory);
                for (int i = 0; i < images.length; i++) {
                    nativeImages.get(i).type(XrStructureType.XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR);
                }
                check(XR10.xrEnumerateSwapchainImages(chain, images.length, size,
                        new XrSwapchainImageBaseHeader.Buffer(nativeImages.address(), images.length)),
                        "GLES depth images");
                for (int i = 0; i < images.length; i++) {
                    images[i] = Integer.toUnsignedLong(nativeImages.get(i).image());
                }
            }
            for (int i = 0; i < color.capacity(); i++) {
                XrCompositionLayerDepthInfoKHR target = depthViews.get(i).type$Default().minDepth(0)
                        .maxDepth(1);
                target.subImage().set(color.get(i).subImage()).swapchain(chain);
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
        check(XR10.xrAcquireSwapchainImage(chain, acquire, index), "acquire projection depth");
        acquired = true;
        check(XR10.xrWaitSwapchainImage(chain, wait), "wait projection depth");
        ready = true;
        if (index.get(0) < 0 || index.get(0) >= images.length) {
            throw new IllegalStateException("Invalid depth image index");
        }
        frame.image = images[index.get(0)];
    }

    void chain(XrCompositionLayerProjectionView.Buffer projection, boolean submit) {
        if (!submit || !frame.rendered) {
            return;
        }
        for (int i = 0; i < projection.capacity(); i++) {
            if (!(frame.nearZ[i] > 0) || !(frame.farZ[i] > frame.nearZ[i])) {
                throw new IllegalArgumentException("Invalid projection depth range");
            }
            XrCompositionLayerDepthInfoKHR depth = depthViews.get(i).nearZ(frame.nearZ[i]).farZ(frame.farZ[i])
                    .next(projection.get(i).next());
            projection.get(i).next(depth.address());
        }
    }

    void release() {
        if (!acquired) {
            return;
        }
        if (!ready) {
            check(XR10.xrWaitSwapchainImage(chain, wait), "cleanup depth wait");
        }
        check(XR10.xrReleaseSwapchainImage(chain, release), "release projection depth");
        acquired = ready = false;
        frame.image = 0;
    }

    @Override
    public void close() {
        release();
        if (chain != null) {
            check(XR10.xrDestroySwapchain(chain), "destroy projection depth");
            chain = null;
        }
        memory.pop();
    }

    private static void check(XrResult result, String operation) {
        if (result != XrResult.SUCCESS && result != XrResult.SESSION_LOSS_PENDING) {
            throw new IllegalStateException(operation + " returned " + result);
        }
    }
}
