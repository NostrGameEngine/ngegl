package org.ngengine.xr.openxr;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.mockito.ArgumentMatchers.any;
import static org.mockito.ArgumentMatchers.anyInt;
import static org.mockito.ArgumentMatchers.anyLong;
import static org.mockito.ArgumentMatchers.argThat;

import com.onemillionworlds.tamarin.openxrbindings.XR10;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerProjectionView;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerSpaceWarpInfoFB;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageBaseHeader;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageOpenGLESKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrSystemProperties;
import com.onemillionworlds.tamarin.openxrbindings.XrSystemSpaceWarpPropertiesFB;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrInstance;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSession;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSwapchain;
import com.onemillionworlds.tamarin.openxrbindings.memory.IntBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.LongBufferView;
import java.util.ArrayList;
import java.util.concurrent.atomic.AtomicInteger;
import org.junit.jupiter.api.Test;
import org.mockito.MockedStatic;
import org.mockito.Mockito;
import org.mockito.invocation.InvocationOnMock;

class OpenXrSpaceWarpTest {
    private final ArrayList<Long> released = new ArrayList<>();
    private final ArrayList<Long> destroyed = new ArrayList<>();

    @Test
    void acquiresIndependentImagesAndChainsEveryViewThenDisablesWithoutStalePointers() {
        try (MockedStatic<XR10> api = runtime();
                OpenXrSpaceWarp warp = new OpenXrSpaceWarp(new XrInstance(1), new XrSession(2), 3, 2)) {
            assertEquals(480, warp.frame.width);
            assertEquals(512, warp.frame.height);
            warp.acquire();
            assertEquals(1011, warp.frame.motionImage);
            assertEquals(1020, warp.frame.depthImage);
            XrCompositionLayerProjectionView.Buffer views = XrCompositionLayerProjectionView.calloc(2);
            try {
                warp.frame.rendered = true;
                warp.frame.deltaX = .125f;
                for (int i = 0; i < 2; i++) {
                    warp.frame.nearZ[i] = .1f;
                    warp.frame.farZ[i] = 100;
                }
                warp.chain(views, true);
                for (int i = 0; i < 2; i++) {
                    XrCompositionLayerSpaceWarpInfoFB chained = XrCompositionLayerSpaceWarpInfoFB
                            .create(views.get(i).next());
                    assertEquals(i, chained.motionVectorSubImage().imageArrayIndex());
                    assertEquals(i, chained.depthSubImage().imageArrayIndex());
                    assertEquals(101, chained.motionVectorSubImage().swapchain().getRawHandle());
                    assertEquals(102, chained.depthSubImage().swapchain().getRawHandle());
                    assertEquals(.125f, chained.appSpaceDeltaPose().position$().x());
                    assertEquals(.1f, chained.nearZ());
                }
                warp.release();
                assertEquals(java.util.List.of(101L, 102L), released);
                assertEquals(0, warp.frame.motionImage);
                warp.chain(views, false);
                assertEquals(0, views.get(0).next());
                assertEquals(0, views.get(1).next());
            } finally {
                views.free();
            }
        }
        assertEquals(java.util.List.of(101L, 102L), destroyed);
    }

    @Test
    void invalidClipDistancesCannotBeSubmittedAndUnrenderedFramesHaveNoChain() {
        try (MockedStatic<XR10> api = runtime();
                OpenXrSpaceWarp warp = new OpenXrSpaceWarp(new XrInstance(1), new XrSession(2), 3, 2)) {
            XrCompositionLayerProjectionView.Buffer views = XrCompositionLayerProjectionView.calloc(2);
            try {
                warp.chain(views, true);
                assertEquals(0, views.get(0).next());
                warp.frame.rendered = true;
                assertThrows(IllegalArgumentException.class, () -> warp.chain(views, true));
            } finally {
                views.free();
            }
        }
    }

    @Test
    void aFailedSecondAcquireStillReleasesTheFirstImage() {
        try (MockedStatic<XR10> api = runtime();
                OpenXrSpaceWarp warp = new OpenXrSpaceWarp(new XrInstance(1), new XrSession(2), 3, 2)) {
            api.when(() -> XR10.xrAcquireSwapchainImage(argThat((XrSwapchain s) -> s.getRawHandle() == 102),
                    any(), any())).thenReturn(XrResult.ERROR_RUNTIME_FAILURE);
            assertThrows(IllegalStateException.class, warp::acquire);
            warp.release();
            assertEquals(java.util.List.of(101L), released);
        }
    }

    private MockedStatic<XR10> runtime() {
        MockedStatic<XR10> api = Mockito.mockStatic(XR10.class);
        api.when(() -> XR10.xrGetSystemProperties(any(), anyLong(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    XrSystemProperties properties = call.getArgument(2);
                    XrSystemSpaceWarpPropertiesFB.create(properties.next())
                            .recommendedMotionVectorImageRectWidth(480)
                            .recommendedMotionVectorImageRectHeight(512);
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrEnumerateSwapchainFormats(any(), anyInt(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    ((IntBufferView) call.getArgument(2)).set(0, 2);
                    LongBufferView formats = call.getArgument(3);
                    if (formats != null) {
                        formats.set(0, 0x881A);
                        formats.set(1, 0x88F0);
                    }
                    return XrResult.SUCCESS;
                });
        AtomicInteger next = new AtomicInteger(101);
        api.when(() -> XR10.xrCreateSwapchain(any(), any(), any())).thenAnswer((InvocationOnMock call) -> {
            XrSwapchainCreateInfo info = call.getArgument(1);
            assertEquals(2, info.arraySize());
            assertEquals(1, info.sampleCount());
            ((XrSwapchain.HandleBuffer) call.getArgument(2)).set(0, next.getAndIncrement());
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrEnumerateSwapchainImages(any(), anyInt(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    ((IntBufferView) call.getArgument(2)).set(0, 2);
                    XrSwapchainImageBaseHeader.Buffer buffer = call.getArgument(3);
                    if (buffer != null) {
                        XrSwapchainImageOpenGLESKHR.Buffer images = new XrSwapchainImageOpenGLESKHR.Buffer(
                                buffer.address(), 2);
                        long handle = ((XrSwapchain) call.getArgument(0)).getRawHandle();
                        images.get(0).image((int) handle * 10);
                        images.get(1).image((int) handle * 10 + 1);
                    }
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrAcquireSwapchainImage(any(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    long handle = ((XrSwapchain) call.getArgument(0)).getRawHandle();
                    ((IntBufferView) call.getArgument(2)).set(0, handle == 101 ? 1 : 0);
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrWaitSwapchainImage(any(), any())).thenReturn(XrResult.SUCCESS);
        api.when(() -> XR10.xrReleaseSwapchainImage(any(), any())).thenAnswer((InvocationOnMock call) -> {
            released.add(((XrSwapchain) call.getArgument(0)).getRawHandle());
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrDestroySwapchain(any())).thenAnswer((InvocationOnMock call) -> {
            destroyed.add(((XrSwapchain) call.getArgument(0)).getRawHandle());
            return XrResult.SUCCESS;
        });
        return api;
    }
}
