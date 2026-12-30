package org.ngengine.xr.openxr;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.mockito.ArgumentMatchers.any;
import static org.mockito.ArgumentMatchers.anyInt;

import com.onemillionworlds.tamarin.openxrbindings.XR10;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerDepthInfoKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerProjectionView;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageBaseHeader;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageOpenGLESKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageOpenGLKHR;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrStructureType;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSession;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSwapchain;
import com.onemillionworlds.tamarin.openxrbindings.memory.IntBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.LongBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryStack;
import org.junit.jupiter.api.Test;
import org.mockito.MockedStatic;
import org.mockito.Mockito;
import org.mockito.invocation.InvocationOnMock;

class OpenXrProjectionDepthTest {
    @Test
    void depthMatchesColorRectsAndEyeIndicesOnBothGraphicsApisAndPreservesExtensionChains() {
        for (OpenXrSession.GraphicsApi graphics : OpenXrSession.GraphicsApi.values()) {
            try (MemoryStack memory = new MemoryStack().push();
                    MockedStatic<XR10> api = Mockito.mockStatic(XR10.class)) {
                api.when(() -> XR10.xrEnumerateSwapchainFormats(any(), anyInt(), any(), any()))
                        .thenAnswer((InvocationOnMock call) -> {
                            ((IntBufferView) call.getArgument(2)).set(0, 1);
                            LongBufferView formats = call.getArgument(3);
                            if (formats != null) {
                                formats.set(0, 0x88F0);
                            }
                            return XrResult.SUCCESS;
                        });
                api.when(() -> XR10.xrCreateSwapchain(any(), any(), any()))
                        .thenAnswer((InvocationOnMock call) -> {
                            XrSwapchainCreateInfo info = call.getArgument(1);
                            assertEquals(100, info.width());
                            assertEquals(80, info.height());
                            assertEquals(2, info.arraySize());
                            assertEquals(0x88F0, info.format());
                            ((XrSwapchain.HandleBuffer) call.getArgument(2)).set(0, 44);
                            return XrResult.SUCCESS;
                        });
                api.when(() -> XR10.xrEnumerateSwapchainImages(any(), anyInt(), any(), any()))
                        .thenAnswer((InvocationOnMock call) -> {
                            ((IntBufferView) call.getArgument(2)).set(0, 2);
                            XrSwapchainImageBaseHeader.Buffer images = call.getArgument(3);
                            if (images != null) {
                                for (int i = 0; i < 2; i++) {
                                    if (graphics == OpenXrSession.GraphicsApi.OPENGL) {
                                        XrSwapchainImageOpenGLKHR image = new XrSwapchainImageOpenGLKHR.Buffer(
                                                images.address(), 2).get(i);
                                        assertEquals(XrStructureType.XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR,
                                                image.type());
                                        image.image(50 + i);
                                    } else {
                                        XrSwapchainImageOpenGLESKHR image = new XrSwapchainImageOpenGLESKHR.Buffer(
                                                images.address(), 2).get(i);
                                        assertEquals(XrStructureType.XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR,
                                                image.type());
                                        image.image(50 + i);
                                    }
                                }
                            }
                            return XrResult.SUCCESS;
                        });
                api.when(() -> XR10.xrAcquireSwapchainImage(any(), any(), any()))
                        .thenAnswer((InvocationOnMock call) -> {
                            ((IntBufferView) call.getArgument(2)).set(0, 1);
                            return XrResult.SUCCESS;
                        });
                api.when(() -> XR10.xrWaitSwapchainImage(any(), any())).thenReturn(XrResult.SUCCESS);
                api.when(() -> XR10.xrReleaseSwapchainImage(any(), any())).thenReturn(XrResult.SUCCESS);
                api.when(() -> XR10.xrDestroySwapchain(any())).thenReturn(XrResult.SUCCESS);
                XrCompositionLayerProjectionView.Buffer views = XrCompositionLayerProjectionView.calloc(2,
                        memory);
                for (int i = 0; i < 2; i++) {
                    views.get(i).type$Default().next(1234);
                    views.get(i).subImage().imageArrayIndex(1 - i).imageRect().extent().width(100).height(80);
                }
                try (OpenXrProjectionDepth depth = new OpenXrProjectionDepth(new XrSession(2), graphics,
                        views)) {
                    depth.acquire();
                    assertEquals(51, depth.frame.image);
                    depth.chain(views, true);
                    assertEquals(1234, views.get(0).next(), "Unwritten depth must not be submitted");
                    depth.frame.rendered = true;
                    for (int i = 0; i < 2; i++) {
                        depth.frame.nearZ[i] = .05f;
                        depth.frame.farZ[i] = 100;
                    }
                    depth.chain(views, true);
                    for (int i = 0; i < 2; i++) {
                        XrCompositionLayerDepthInfoKHR info = XrCompositionLayerDepthInfoKHR
                                .create(views.get(i).next());
                        assertEquals(1234, info.next(), "Keep the existing SpaceWarp extension chain");
                        assertEquals(1 - i, info.subImage().imageArrayIndex());
                        assertEquals(100, info.subImage().imageRect().extent().width());
                        assertEquals(80, info.subImage().imageRect().extent().height());
                        assertEquals(.05f, info.nearZ());
                        assertEquals(100, info.farZ());
                    }
                    depth.release();
                    assertEquals(0, depth.frame.image);
                    depth.acquire();
                    assertFalse(depth.frame.rendered, "A new acquired image needs new depth");
                }
                api.verify(() -> XR10.xrReleaseSwapchainImage(any(), any()), Mockito.times(2));
                api.verify(() -> XR10.xrDestroySwapchain(any()), Mockito.times(1));
            }
        }
    }
}
