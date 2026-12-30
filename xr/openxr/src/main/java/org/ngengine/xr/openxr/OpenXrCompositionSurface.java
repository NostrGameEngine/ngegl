package org.ngengine.xr.openxr;

import com.onemillionworlds.tamarin.openxrbindings.XR10;
import com.onemillionworlds.tamarin.openxrbindings.XR10Constants;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerCylinderKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerDepthTestFB;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerProjection;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerProjectionView;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerQuad;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerSettingsFB;
import com.onemillionworlds.tamarin.openxrbindings.XrFovf;
import com.onemillionworlds.tamarin.openxrbindings.XrPosef;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageAcquireInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageBaseHeader;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageOpenGLESKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageOpenGLKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageReleaseInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageWaitInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainSubImage;
import com.onemillionworlds.tamarin.openxrbindings.XrView;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrCompareOpFB;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrEyeVisibility;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrStructureType;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSpace;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSwapchain;
import com.onemillionworlds.tamarin.openxrbindings.memory.IntBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryStack;
import org.ngengine.xr.XrCompositionSurface;

/**
 * Owns one GL/GLES panel swapchain and its layer structure, not the host session.
 */
final class OpenXrCompositionSurface extends XrCompositionSurface {
    private final OpenXrSession owner;
    private final MemoryStack memory = new MemoryStack().push();
    private XrSwapchain chain;
    private long[] images;
    private final IntBufferView index = IntBufferView.createIntBufferView(1);
    private final XrSwapchainImageAcquireInfo acquire = XrSwapchainImageAcquireInfo.calloc(memory)
            .type$Default();
    private final XrSwapchainImageWaitInfo wait = XrSwapchainImageWaitInfo.calloc(memory).type$Default()
            .timeout(XR10Constants.XR_INFINITE_DURATION);
    private final XrSwapchainImageReleaseInfo release = XrSwapchainImageReleaseInfo.calloc(memory)
            .type$Default();
    private final XrCompositionLayerQuad quad;
    private final XrCompositionLayerCylinderKHR cylinder;
    private final XrCompositionLayerProjection projection;
    private final XrCompositionLayerProjectionView.Buffer projectionViews;
    private final org.ngengine.xr.XrFrame projectionFrame;
    private OpenXrSpaceWarp spaceWarp;
    private OpenXrProjectionDepth projectionDepth;
    private boolean projectionHistoryValid;
    private final XrCompositionLayerSettingsFB filters = XrCompositionLayerSettingsFB.calloc(memory)
            .type$Default();
    private final XrCompositionLayerDepthTestFB depth = XrCompositionLayerDepthTestFB.calloc(memory)
            .type$Default();
    private final XrSpace worldSpace, headSpace;
    private boolean acquired, ready, closed;

    OpenXrCompositionSurface(OpenXrSession owner, Shape shape, int width, int height, long format,
            XrSpace worldSpace, XrSpace headSpace) {
        super(shape, width, height, format); // Shaders write linear color; sRGB attachments encode on store.
        this.owner = owner;
        this.worldSpace = worldSpace;
        this.headSpace = headSpace;
        quad = shape == Shape.QUAD ? XrCompositionLayerQuad.calloc(memory).type$Default() : null;
        cylinder = shape == Shape.CYLINDER ? XrCompositionLayerCylinderKHR.calloc(memory).type$Default()
                : null;
        projection = shape == Shape.PROJECTION ? XrCompositionLayerProjection.calloc(memory).type$Default()
                : null;
        projectionViews = projection == null ? null
                : XrCompositionLayerProjectionView.calloc(owner.getProjectionViewCount(), memory);
        projectionFrame = projection == null ? null
                : new org.ngengine.xr.XrFrame(owner.getProjectionViewCount());
        if (projectionFrame != null) {
            projectionFrame.setViewCount(owner.getProjectionViewCount());
        }
        if (projection != null) {
            superResolution = null;
        }
        try {
            IntBufferView size = IntBufferView.createIntBufferView(1);
            XrSwapchainCreateInfo info = XrSwapchainCreateInfo.calloc(memory).type$Default()
                    .format(nativeFormat)
                    .usageFlags(XR10Constants.XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT
                            | XR10Constants.XR_SWAPCHAIN_USAGE_SAMPLED_BIT)
                    .sampleCount(1).width(width).height(height).faceCount(1)
                    .arraySize(projectionViews == null ? 1 : projectionViews.capacity()).mipCount(1);
            XrSwapchain.HandleBuffer handles = XrSwapchain.create(1);
            check(XR10.xrCreateSwapchain(owner.getNativeSession(), info, handles), "create panel swapchain");
            chain = handles.getByIndex(0);
            if (projection != null) {
                projection.space(worldSpace).views(projectionViews)
                        .layerFlags(XR10Constants.XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT);
                for (int i = 0; i < projectionViews.capacity(); i++) {
                    XrCompositionLayerProjectionView view = projectionViews.get(i).type$Default();
                    view.subImage().swapchain(chain).imageArrayIndex(i);
                    view.subImage().imageRect().extent().width(width).height(height);
                }
                if (owner.supportsCompositionDepthTest()) {
                    projectionDepth = new OpenXrProjectionDepth(owner.getNativeSession(),
                            owner.getGraphicsApi(), projectionViews);
                }
            }
            check(XR10.xrEnumerateSwapchainImages(chain, 0, size, null), "panel images count");
            images = new long[size.get(0)];
            if (images.length == 0) {
                throw new IllegalStateException("Empty panel swapchain");
            }
            if (owner.getGraphicsApi() == OpenXrSession.GraphicsApi.OPENGL) {
                XrSwapchainImageOpenGLKHR.Buffer nativeImages = XrSwapchainImageOpenGLKHR
                        .calloc(images.length, memory);
                for (int i = 0; i < images.length; i++) {
                    nativeImages.get(i).type(XrStructureType.XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR);
                }
                check(XR10.xrEnumerateSwapchainImages(chain, nativeImages.capacity(), size,
                        new XrSwapchainImageBaseHeader.Buffer(nativeImages.address(),
                                nativeImages.capacity())),
                        "GL panel images");
                for (int i = 0; i < images.length; i++) {
                    images[i] = Integer.toUnsignedLong(nativeImages.get(i).image());
                }
            } else {
                XrSwapchainImageOpenGLESKHR.Buffer nativeImages = XrSwapchainImageOpenGLESKHR
                        .calloc(images.length, memory);
                for (int i = 0; i < images.length; i++) {
                    nativeImages.get(i).type(XrStructureType.XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR);
                }
                check(XR10.xrEnumerateSwapchainImages(chain, nativeImages.capacity(), size,
                        new XrSwapchainImageBaseHeader.Buffer(nativeImages.address(),
                                nativeImages.capacity())),
                        "GLES panel images");
                for (int i = 0; i < images.length; i++) {
                    images[i] = Integer.toUnsignedLong(nativeImages.get(i).image());
                }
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

    @Override
    public long acquireImage() {
        if (closed || !owner.isSurfaceFrameActive() || acquired) {
            throw new IllegalStateException("No new panel image can be acquired");
        }
        rendered = false;
        check(XR10.xrAcquireSwapchainImage(chain, acquire, index), "acquire panel image");
        acquired = true;
        check(XR10.xrWaitSwapchainImage(chain, wait), "wait panel image");
        ready = true;
        if (index.get(0) < 0 || index.get(0) >= images.length) {
            throw new IllegalStateException("Invalid panel image index");
        }
        if (projection != null && owner.isProjectionSpaceWarpEnabled()) {
            if (spaceWarp == null) {
                spaceWarp = owner.createProjectionSpaceWarp();
            }
            if (spaceWarp != null) {
                spaceWarp.acquire();
            }
        }
        if (projectionDepth != null) {
            projectionDepth.acquire();
        }
        if (projectionFrame != null) {
            for (int i = 0; i < projectionFrame.getViewCount(); i++) {
                XrView runtime = owner.getNativeView(i);
                XrPosef pose = runtime.pose();
                XrFovf fov = runtime.fov();
                org.ngengine.xr.XrView view = projectionFrame.getView(i);
                view.x = pose.position$().x();
                view.y = pose.position$().y();
                view.z = pose.position$().z();
                view.qx = pose.orientation().x();
                view.qy = pose.orientation().y();
                view.qz = pose.orientation().z();
                view.qw = pose.orientation().w();
                view.angleLeft = fov.angleLeft();
                view.angleRight = fov.angleRight();
                view.angleDown = fov.angleDown();
                view.angleUp = fov.angleUp();
                view.width = pixelWidth;
                view.height = pixelHeight;
                view.arrayLayer = i;
                view.nativeImage = images[index.get(0)];
            }
        }
        return images[index.get(0)];
    }

    @Override
    public org.ngengine.xr.XrSpaceWarpFrame getSpaceWarpFrame() {
        return acquired && spaceWarp != null && owner.isProjectionSpaceWarpEnabled() ? spaceWarp.frame : null;
    }

    @Override
    public org.ngengine.xr.XrDepthFrame getDepthFrame() {
        return acquired && projectionDepth != null ? projectionDepth.frame : null;
    }

    @Override
    public org.ngengine.xr.XrFrame getProjectionFrame() {
        return acquired ? projectionFrame : null;
    }

    long prepareSubmission(boolean submit) {
        boolean visible = acquired && ready && rendered && submit;
        if (projection != null) {
            for (int i = 0; i < projectionViews.capacity(); i++) {
                XrCompositionLayerProjectionView view = projectionViews.get(i).next(0);
                if (!visible) {
                    continue;
                }
                org.ngengine.xr.XrView source = projectionFrame.getView(i);
                if (!Float.isFinite(
                        source.x + source.y + source.z + source.qx + source.qy + source.qz + source.qw
                                + source.angleLeft + source.angleRight + source.angleUp + source.angleDown)
                        || !(source.angleLeft < source.angleRight) || !(source.angleDown < source.angleUp)
                        || Math.abs(source.qx * source.qx + source.qy * source.qy + source.qz * source.qz
                                + source.qw * source.qw - 1) > .001f) {
                    throw new IllegalArgumentException("Invalid independent projection view");
                }
                view.pose().position$().x(source.x).y(source.y).z(source.z);
                view.pose().orientation().x(source.qx).y(source.qy).z(source.qz).w(source.qw);
                view.fov().angleLeft(source.angleLeft).angleRight(source.angleRight).angleUp(source.angleUp)
                        .angleDown(source.angleDown);
            }
            if (spaceWarp != null) {
                spaceWarp.chain(projectionViews,
                        visible && projectionHistoryValid && owner.isProjectionSpaceWarpEnabled());
                spaceWarp.release();
            }
            if (projectionDepth != null) {
                projectionDepth.chain(projectionViews, visible);
                projectionDepth.release();
            }
            projectionHistoryValid = visible;
        }
        releaseImage();
        if (!visible) {
            return 0;
        }
        if (!Float.isFinite(x + y + z + qx + qy + qz + qw) || !(width > 0) || !(height > 0) || sourceX < 0
                || sourceY < 0 || sourceWidth < 1 || sourceHeight < 1 || sourceX > pixelWidth - sourceWidth
                || sourceY > pixelHeight - sourceHeight) {
            throw new IllegalArgumentException("Invalid composition surface metadata");
        }
        float norm = qx * qx + qy * qy + qz * qz + qw * qw;
        if (!Float.isFinite(norm) || Math.abs(norm - 1) > .001f) {
            throw new IllegalArgumentException("Surface rotation must be normalized");
        }
        XrPosef pose;
        XrSwapchainSubImage subImage;
        long filterAddress = 0;
        if (owner.getCapabilities().isExtensionEnabled("XR_FB_composition_layer_settings")) {
            long flags = superResolution == null ? 0
                    : "Quality".equalsIgnoreCase(superResolution)
                            ? XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SUPER_SAMPLING_BIT_FB
                            : XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SUPER_SAMPLING_BIT_FB;
            flags |= sharpening == null ? 0
                    : "Quality".equalsIgnoreCase(sharpening)
                            ? XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB
                            : XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB;
            filters.layerFlags(flags);
            if (flags != 0) {
                filterAddress = filters.address();
            }
        }
        if (projection != null) {
            if (depthWrite && projectionDepth != null && projectionDepth.frame.rendered) {
                depth.depthMask(1).compareOp(XrCompareOpFB.COMPARE_OP_ALWAYS_FB).next(filterAddress);
                filterAddress = depth.address();
                owner.markCompositionDepthReady();
            }
            projection.next(filterAddress);
            return projection.address();
        }
        if (depthTest && owner.supportsCompositionDepthTest() && owner.isCompositionDepthReady()) {
            // Transparent surfaces test against the projection but do not occlude later UI through alpha
            // holes.
            depth.depthMask(0).compareOp(XrCompareOpFB.COMPARE_OP_LESS_OR_EQUAL_FB).next(filterAddress);
            filterAddress = depth.address();
        }
        if (quad != null) {
            quad.space(headLocked ? headSpace : worldSpace).eyeVisibility(XrEyeVisibility.EYE_VISIBILITY_BOTH)
                    .layerFlags(XR10Constants.XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT)
                    .next(filterAddress);
            quad.size().width(width).height(height);
            pose = quad.pose();
            subImage = quad.subImage();
        } else {
            if (!(radius > 0) || !Float.isFinite(radius) || !(centralAngle > 0)
                    || !(centralAngle < Math.PI * 2)) {
                throw new IllegalArgumentException("Invalid cylinder dimensions");
            }
            cylinder.space(headLocked ? headSpace : worldSpace)
                    .eyeVisibility(XrEyeVisibility.EYE_VISIBILITY_BOTH)
                    .layerFlags(XR10Constants.XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT)
                    .next(filterAddress).radius(radius).centralAngle(centralAngle)
                    .aspectRatio(radius * centralAngle / height);
            pose = cylinder.pose();
            subImage = cylinder.subImage();
        }
        pose.position$().x(x).y(y).z(z);
        pose.orientation().x(qx).y(qy).z(qz).w(qw);
        subImage.swapchain(chain).imageArrayIndex(0);
        subImage.imageRect().offset().x(sourceX).y(sourceY);
        subImage.imageRect().extent().width(sourceWidth).height(sourceHeight);
        return quad != null ? quad.address() : cylinder.address();
    }

    void releaseImage() {
        if (spaceWarp != null) {
            spaceWarp.release();
        }
        if (projectionDepth != null) {
            projectionDepth.release();
        }
        if (!acquired) {
            return;
        }
        if (!ready) {
            check(XR10.xrWaitSwapchainImage(chain, wait), "cleanup panel wait");
        }
        check(XR10.xrReleaseSwapchainImage(chain, release), "release panel image");
        acquired = ready = rendered = false;
    }

    @Override
    public void close() {
        if (closed) {
            return;
        }
        releaseImage();
        if (spaceWarp != null) {
            spaceWarp.close();
            spaceWarp = null;
        }
        if (projectionDepth != null) {
            projectionDepth.close();
            projectionDepth = null;
        }
        if (chain != null) {
            check(XR10.xrDestroySwapchain(chain), "destroy panel swapchain");
            chain = null;
        }
        closed = true;
        owner.removeSurface(this);
        memory.pop();
    }

    private static void check(XrResult result, String operation) {
        if (result != XrResult.SUCCESS && result != XrResult.SESSION_LOSS_PENDING) {
            throw new IllegalStateException(operation + " returned " + result);
        }
    }
}
