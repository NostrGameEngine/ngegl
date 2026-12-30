package org.ngengine.xr.openxr;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNotEquals;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;
import static org.mockito.ArgumentMatchers.any;
import static org.mockito.ArgumentMatchers.anyBoolean;
import static org.mockito.ArgumentMatchers.anyInt;
import static org.mockito.ArgumentMatchers.anyLong;

import com.onemillionworlds.tamarin.openxrbindings.XR10;
import com.onemillionworlds.tamarin.openxrbindings.XR10Constants;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerBaseHeader;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerDepthInfoKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerDepthTestFB;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerPassthroughFB;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerProjection;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerQuad;
import com.onemillionworlds.tamarin.openxrbindings.XrCompositionLayerSettingsFB;
import com.onemillionworlds.tamarin.openxrbindings.XrEventDataBuffer;
import com.onemillionworlds.tamarin.openxrbindings.XrEventDataReferenceSpaceChangePending;
import com.onemillionworlds.tamarin.openxrbindings.XrEventDataSessionStateChanged;
import com.onemillionworlds.tamarin.openxrbindings.XrExtent2Df;
import com.onemillionworlds.tamarin.openxrbindings.XrFoveationLevelProfileCreateInfoFB;
import com.onemillionworlds.tamarin.openxrbindings.XrFoveationProfileCreateInfoFB;
import com.onemillionworlds.tamarin.openxrbindings.XrFrameEndInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrFrameState;
import com.onemillionworlds.tamarin.openxrbindings.XrReferenceSpaceCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSpaceLocation;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageBaseHeader;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageOpenGLESKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrSwapchainImageOpenGLKHR;
import com.onemillionworlds.tamarin.openxrbindings.XrViewState;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrCompareOpFB;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrEnvironmentBlendMode;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrFoveationDynamicFB;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrFoveationLevelFB;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrReferenceSpaceType;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrSessionState;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrStructureType;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrViewConfigurationType;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrInstance;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSession;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSpace;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSwapchain;
import com.onemillionworlds.tamarin.openxrbindings.memory.IntBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.LongBufferView;
import java.util.ArrayList;
import java.util.EnumSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.atomic.AtomicInteger;
import org.junit.jupiter.api.Test;
import org.mockito.MockedStatic;
import org.mockito.Mockito;
import org.mockito.invocation.InvocationOnMock;
import org.ngengine.xr.XrCapabilities;
import org.ngengine.xr.XrCompositionSurface;
import org.ngengine.xr.XrDepthFrame;
import org.ngengine.xr.XrFeature;
import org.ngengine.xr.XrFrame;
import org.ngengine.xr.XrPlayArea;

class OpenXrSessionTest {
    @Test
    void referenceSpaceChangesApplyAtTheirDisplayTimeAndCoalesceDuplicateSpaces() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            session.beginFrame();
            session.endFrame(false);
            long[] times = new long[] { 200000, 200000, 300000, 1, 1 };
            XrReferenceSpaceType[] types = new XrReferenceSpaceType[] {
                    XrReferenceSpaceType.REFERENCE_SPACE_TYPE_LOCAL,
                    XrReferenceSpaceType.REFERENCE_SPACE_TYPE_STAGE,
                    XrReferenceSpaceType.REFERENCE_SPACE_TYPE_LOCAL_FLOOR,
                    XrReferenceSpaceType.REFERENCE_SPACE_TYPE_VIEW,
                    XrReferenceSpaceType.REFERENCE_SPACE_TYPE_LOCAL };
            AtomicInteger polls = new AtomicInteger();
            api.when(() -> XR10.xrPollEvent(any(), any())).thenAnswer((InvocationOnMock call) -> {
                int i = polls.getAndIncrement();
                if (i >= times.length) {
                    return XrResult.EVENT_UNAVAILABLE;
                }
                XrEventDataBuffer event = call.getArgument(1);
                XrEventDataReferenceSpaceChangePending.create(event.address()).type$Default()
                        .session(i == 4 ? new XrSession(999) : handle).referenceSpaceType(types[i])
                        .changeTime(times[i]).poseValid(0);
                return XrResult.SUCCESS;
            });
            session.pollEvents();
            assertEquals(0, session.getReferenceSpaceRevision(),
                    "Pending events must not recenter against old poses");
            session.beginFrame();
            session.endFrame(false);
            assertEquals(0, session.getReferenceSpaceRevision());
            long[] display = { 200000 };
            api.when(() -> XR10.xrWaitFrame(any(), any(), any())).thenAnswer((InvocationOnMock call) -> {
                ((XrFrameState) call.getArgument(2)).predictedDisplayTime(display[0])
                        .predictedDisplayPeriod(11111111).shouldRender(1);
                return XrResult.SUCCESS;
            });
            session.beginFrame();
            session.endFrame(false);
            assertEquals(1, session.getReferenceSpaceRevision(),
                    "LOCAL and STAGE report one recenter at the same time");
            session.beginFrame();
            session.endFrame(false);
            assertEquals(1, session.getReferenceSpaceRevision(),
                    "An unchanged frame must not repeat the recenter");
            display[0] = 300000;
            session.beginFrame();
            session.endFrame(false);
            assertEquals(2, session.getReferenceSpaceRevision(),
                    "Later changes remain pending until their own frame");
            polls.set(0);
            session.beginFrame();
            session.endFrame(false);
            assertEquals(2, session.getReferenceSpaceRevision(),
                    "Late duplicate notifications must not recenter twice");
        }
    }

    @Test
    void passthroughChangesBetweenFramesReusesHandlesAndPreservesHostLayers() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = passthroughSession()) {
            mockPassthrough(api);
            XrCompositionLayerQuad host = XrCompositionLayerQuad.calloc().type$Default();
            try {
                session.setPreProjectionLayers(new long[] { host.address() }, false);
                session.beginFrame();
                assertTrue(session.setPassthroughEnabled(true));
                assertFalse(session.isPassthroughActive());
                api.verify(() -> XR10.xrCreatePassthroughFB(any(), any(), any()), Mockito.never());
                session.endFrame(false);
                int[] expectedLayers = { 3 };
                api.when(() -> XR10.xrEndFrame(any(), any())).thenAnswer((InvocationOnMock call) -> {
                    XrFrameEndInfo info = call.getArgument(1);
                    assertEquals(expectedLayers[0], info.layerCount());
                    long offset = expectedLayers[0] == 3 ? Long.BYTES : 0;
                    if (offset != 0) {
                        long layer = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                                .memGetAddress(info.layers());
                        XrCompositionLayerPassthroughFB underlay = XrCompositionLayerPassthroughFB
                                .create(layer);
                        assertEquals(51, underlay.layerHandle().getRawHandle());
                        assertEquals(0, underlay.space().getRawHandle());
                    }
                    assertEquals(host.address(), com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                            .memGetAddress(info.layers() + offset));
                    long projection = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                            .memGetAddress(info.layers() + offset + Long.BYTES);
                    assertEquals(
                            offset == 0 ? 0
                                    : XR10Constants.XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT,
                            XrCompositionLayerProjection.create(projection).layerFlags());
                    return XrResult.SUCCESS;
                });
                session.beginFrame();
                assertTrue(session.isPassthroughActive());
                assertTrue(session.getCapabilities().isEnabled(XrFeature.PASSTHROUGH));
                session.setPassthroughEnabled(false);
                assertTrue(session.isPassthroughActive(), "The current frame retains its composition state");
                session.endFrame(true);
                expectedLayers[0] = 2;
                session.beginFrame();
                assertFalse(session.isPassthroughActive());
                assertFalse(session.getCapabilities().isEnabled(XrFeature.PASSTHROUGH));
                session.endFrame(true);
                expectedLayers[0] = 3;
                session.setPassthroughEnabled(true);
                session.beginFrame();
                session.endFrame(true);
                api.verify(() -> XR10.xrCreatePassthroughFB(any(), any(), any()), Mockito.times(1));
                api.verify(() -> XR10.xrPassthroughLayerPauseFB(any()), Mockito.times(1));
                api.verify(() -> XR10.xrPassthroughPauseFB(any()), Mockito.times(1));
                session.close();
                api.verify(() -> XR10.xrDestroyPassthroughLayerFB(any()), Mockito.times(1));
                api.verify(() -> XR10.xrDestroyPassthroughFB(any()), Mockito.times(1));
            } finally {
                host.free();
            }
        }
    }

    @Test
    void failedPassthroughCreationKeepsTheProjectionAndReleasesPartialResources() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = passthroughSession()) {
            mockPassthrough(api);
            api.when(() -> XR10.xrCreatePassthroughLayerFB(any(), any(), any()))
                    .thenReturn(XrResult.ERROR_RUNTIME_FAILURE);
            assertTrue(session.setPassthroughEnabled(true));
            session.beginFrame();
            assertFalse(session.isPassthroughActive());
            assertFalse(session.getCapabilities().isEnabled(XrFeature.PASSTHROUGH));
            session.endFrame(true);
            assertEquals(1, submittedLayers);
            assertFalse(session.setPassthroughEnabled(true), "A failed request must not retry every frame");
            session.beginFrame();
            session.endFrame(true);
            api.verify(() -> XR10.xrCreatePassthroughFB(any(), any(), any()), Mockito.times(1));
            api.verify(() -> XR10.xrDestroyPassthroughFB(any()), Mockito.times(1));
            api.verify(() -> XR10.xrDestroyPassthroughLayerFB(any()), Mockito.never());
        }
    }

    @Test
    void unsupportedPassthroughNeverCallsNativeFunctions() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            assertFalse(session.setPassthroughEnabled(true));
            session.beginFrame();
            session.endFrame(true);
            assertFalse(session.isPassthroughActive());
            api.verify(() -> XR10.xrCreatePassthroughFB(any(), any(), any()), Mockito.never());
        }
    }

    private OpenXrSession passthroughSession() {
        Set<XrFeature> features = Set.of(XrFeature.PASSTHROUGH);
        Set<String> extensions = Set.of("XR_FB_passthrough");
        XrCapabilities caps = new XrCapabilities(XrCapabilities.Backend.OPENXR, "test", "simulated", features,
                Set.of(), extensions, extensions);
        return new OpenXrSession(new XrInstance(1), handle, new XrSpace(3), new XrSwapchain(4),
                new long[] { 42 }, new int[] { 100, 100 }, new int[] { 100, 100 },
                XrViewConfigurationType.VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                XrEnvironmentBlendMode.ENVIRONMENT_BLEND_MODE_OPAQUE, caps);
    }

    private void mockPassthrough(MockedStatic<XR10> api) {
        api.when(() -> XR10.xrCreatePassthroughFB(any(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    ((com.onemillionworlds.tamarin.openxrbindings.handles.XrPassthroughFB.HandleBuffer) call
                            .getArgument(2)).set(0, 50);
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrCreatePassthroughLayerFB(any(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    ((com.onemillionworlds.tamarin.openxrbindings.handles.XrPassthroughLayerFB.HandleBuffer) call
                            .getArgument(2)).set(0, 51);
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrPassthroughStartFB(any())).thenReturn(XrResult.SUCCESS);
        api.when(() -> XR10.xrPassthroughLayerResumeFB(any())).thenReturn(XrResult.SUCCESS);
        api.when(() -> XR10.xrPassthroughPauseFB(any())).thenReturn(XrResult.SUCCESS);
        api.when(() -> XR10.xrPassthroughLayerPauseFB(any())).thenReturn(XrResult.SUCCESS);
        api.when(() -> XR10.xrDestroyPassthroughLayerFB(any())).thenReturn(XrResult.SUCCESS);
        api.when(() -> XR10.xrDestroyPassthroughFB(any())).thenReturn(XrResult.SUCCESS);
    }

    @Test
    void layerColorFormatAppliesToEveryNewSurface() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            mockPanels(api);
            session.setGraphicsApi(OpenXrSession.GraphicsApi.OPENGL_ES);
            api.when(() -> XR10.xrEnumerateSwapchainFormats(any(), anyInt(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        ((IntBufferView) call.getArgument(2)).set(0, 3);
                        LongBufferView formats = (LongBufferView) call
                                .getArgument(3);
                        if (formats != null) {
                            formats.set(0, 0x8C43);
                            formats.set(1, 0x8058);
                            formats.set(2, 0x881A);
                        }
                        return XrResult.SUCCESS;
                    });
            session.setLayerColorFormat(OpenXrLayerColorFormat.RGBA16F_LINEAR);
            XrCompositionSurface projection = session.createCompositionSurface(
                    org.ngengine.xr.XrCompositionSurface.Shape.PROJECTION, 100, 100);
            XrCompositionSurface quad = session
                    .createCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD, 100, 100);
            assertEquals(0x881A, projection.nativeFormat);
            assertEquals(0x881A, quad.nativeFormat);
            assertThrows(IllegalStateException.class,
                    () -> session.setLayerColorFormat(OpenXrLayerColorFormat.SRGB8_ALPHA8));
        }
    }

    @Test
    void gammaDisabledSelectsLinearRgba8ForCompositionSurfaces() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            mockPanels(api);
            session.setGraphicsApi(OpenXrSession.GraphicsApi.OPENGL_ES);
            api.when(() -> XR10.xrEnumerateSwapchainFormats(any(), anyInt(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        ((IntBufferView) call.getArgument(2)).set(0, 3);
                        LongBufferView formats = (LongBufferView) call
                                .getArgument(3);
                        if (formats != null) {
                            formats.set(0, 0x8C43);
                            formats.set(1, 0x8058);
                            formats.set(2, 0x881A);
                        }
                        return XrResult.SUCCESS;
                    });
            session.setLayerColorFormat(OpenXrLayerColorFormat.AUTO, false);
            XrCompositionSurface surface = session
                    .createCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD, 100, 100);
            assertEquals(0x8058, surface.nativeFormat);
        }
    }

    @Test
    void foregroundDepthCanOccludePanelsWithoutLettingTheWorldOccludeThemOnEitherGraphicsApi() {
        for (OpenXrSession.GraphicsApi graphics : OpenXrSession.GraphicsApi.values()) {
            try (MockedStatic<XR10> api = mockRuntime(2)) {
                mockPanels(api);
                api.when(() -> XR10.xrEnumerateSwapchainFormats(any(), anyInt(), any(), any()))
                        .thenAnswer((InvocationOnMock call) -> {
                            ((IntBufferView) call.getArgument(2)).set(0, 2);
                            LongBufferView formats = (LongBufferView) call
                                    .getArgument(3);
                            if (formats != null) {
                                formats.set(0, 0x8C43);
                                formats.set(1, 0x88F0);
                            }
                            return XrResult.SUCCESS;
                        });
                Set<String> extensions = Set.of("XR_KHR_composition_layer_depth",
                        "XR_FB_composition_layer_depth_test");
                XrCapabilities caps = new XrCapabilities(XrCapabilities.Backend.OPENXR, "test", "mock",
                        Set.of(), Set.of(), extensions, extensions);
                try (OpenXrSession session = new OpenXrSession(new XrInstance(1), handle, new XrSpace(3),
                        new XrSwapchain(4), new long[] { 42 }, new int[] { 100, 100 }, new int[] { 100, 100 },
                        XrViewConfigurationType.VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                        XrEnvironmentBlendMode.ENVIRONMENT_BLEND_MODE_OPAQUE, caps)) {
                    session.setGraphicsApi(graphics);
                    session.setDepthCompositionEnabled(false);
                    XrCompositionSurface foreground = session.createCompositionSurface(
                            org.ngengine.xr.XrCompositionSurface.Shape.PROJECTION, 100, 100);
                    XrCompositionSurface panel = session.createCompositionSurface(
                            org.ngengine.xr.XrCompositionSurface.Shape.QUAD, 100, 100);
                    foreground.order = 1;
                    foreground.depthWrite = true;
                    panel.order = 2;
                    panel.depthTest = true;
                    panel.superResolution = panel.sharpening = null;
                    boolean[] expectedDepth = { true };
                    api.when(() -> XR10.xrEndFrame(any(), any())).thenAnswer((InvocationOnMock call) -> {
                        XrFrameEndInfo end = call.getArgument(1);
                        assertEquals(3, end.layerCount());
                        long world = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                                .memGetAddress(end.layers());
                        assertEquals(0, XrCompositionLayerProjection.create(world).next(),
                                "World must not seed the panel depth plane");
                        long front = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                                .memGetAddress(end.layers() + Long.BYTES);
                        long quad = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                                .memGetAddress(end.layers() + 2L * Long.BYTES);
                        long seed = XrCompositionLayerProjection.create(front).next();
                        long test = XrCompositionLayerQuad.create(quad).next();
                        if (expectedDepth[0]) {
                            assertEquals(1, XrCompositionLayerDepthTestFB.create(seed).depthMask());
                            assertEquals(XrCompareOpFB.COMPARE_OP_ALWAYS_FB,
                                    XrCompositionLayerDepthTestFB.create(seed).compareOp());
                            assertEquals(0, XrCompositionLayerDepthTestFB.create(test).depthMask());
                            assertEquals(XrCompareOpFB.COMPARE_OP_LESS_OR_EQUAL_FB,
                                    XrCompositionLayerDepthTestFB.create(test).compareOp());
                            for (int eye = 0; eye < 2; eye++) {
                                assertNotEquals(0,
                                        XrCompositionLayerProjection.create(front).views().get(eye).next());
                            }
                        } else {
                            assertEquals(0, seed);
                            assertEquals(0, test,
                                    "Unwritten foreground depth cannot survive into the next frame");
                        }
                        return XrResult.SUCCESS;
                    });
                    for (int frame = 0; frame < 2; frame++) {
                        session.beginFrame();
                        assertNull(session.getDepthFrame());
                        foreground.acquireImage();
                        panel.acquireImage();
                        foreground.rendered = panel.rendered = true;
                        XrDepthFrame depth = foreground.getDepthFrame();
                        assertNotNull(depth);
                        for (int eye = 0; eye < 2; eye++) {
                            depth.nearZ[eye] = .05f;
                            depth.farZ[eye] = 100;
                        }
                        expectedDepth[0] = depth.rendered = frame == 0;
                        session.endFrame(true);
                    }
                }
            }
        }
    }

    @Test
    void independentStereoProjectionsUseArraySwapchainsAndTheirOwnSubmissionOrder() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2, true)) {
            mockPanels(api);
            session.setGraphicsApi(OpenXrSession.GraphicsApi.OPENGL_ES);
            List<Integer> arrays = new ArrayList<>();
            AtomicInteger chain = new AtomicInteger(20);
            api.when(() -> XR10.xrCreateSwapchain(any(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        arrays.add(((XrSwapchainCreateInfo) call.getArgument(1)).arraySize());
                        ((XrSwapchain.HandleBuffer) call.getArgument(2)).set(0, chain.getAndIncrement());
                        return XrResult.SUCCESS;
                    });
            XrCompositionSurface front = session.createCompositionSurface(
                    org.ngengine.xr.XrCompositionSurface.Shape.PROJECTION, 100, 100);
            XrCompositionSurface back = session.createCompositionSurface(
                    org.ngengine.xr.XrCompositionSurface.Shape.PROJECTION, 100, 100);
            front.order = 30;
            back.order = -2;
            session.setPrimaryProjectionOrder(0);
            assertFalse(front.depthTest);
            assertFalse(back.depthTest);
            session.beginFrame();
            front.acquireImage();
            back.acquireImage();
            front.getProjectionFrame().getView(0).x = 12;
            front.rendered = back.rendered = true;
            api.when(() -> XR10.xrEndFrame(any(), any())).thenAnswer((InvocationOnMock call) -> {
                XrFrameEndInfo end = call.getArgument(1);
                assertEquals(3, end.layerCount());
                long[] chains = { 21, 4, 20 };
                for (int layer = 0; layer < 3; layer++) {
                    long pointer = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                            .memGetAddress(end.layers() + layer * Long.BYTES);
                    XrCompositionLayerProjection projection = XrCompositionLayerProjection.create(pointer);
                    assertEquals(2, projection.viewCount());
                    for (int eye = 0; eye < 2; eye++) {
                        assertEquals(eye, projection.views().get(eye).subImage().imageArrayIndex());
                        assertEquals(chains[layer],
                                projection.views().get(eye).subImage().swapchain().getRawHandle());
                    }
                    if (layer != 1) {
                        assertNotEquals(0, projection.layerFlags()
                                & XR10Constants.XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT);
                    }
                    if (layer == 2) {
                        assertEquals(12, projection.views().get(0).pose().position$().x());
                    }
                }
                return XrResult.SUCCESS;
            });
            session.endFrame(true);
            assertEquals(List.of(2, 2), arrays);
            assertFalse(front.rendered);
            assertFalse(back.rendered);
        }
    }

    private final XrSession handle = new XrSession(2);
    private boolean shouldRender = true;
    private long viewFlags = XR10Constants.XR_VIEW_STATE_POSITION_VALID_BIT
            | XR10Constants.XR_VIEW_STATE_ORIENTATION_VALID_BIT;
    private final List<String> calls = new ArrayList<>();
    private int submittedLayers;
    private long filterFlags;

    @Test
    void hostCanDisableSpaceWarpAfterItsBorrowedSessionHasClosed() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            session.beginFrame();
            session.endFrame(false);
            session.close();
            assertFalse(session.setSpaceWarpEnabled(false));
            assertFalse(session.isSpaceWarpActive());
            assertThrows(IllegalStateException.class, () -> session.setSpaceWarpEnabled(true));
            api.verify(() -> XR10.xrDestroySession(any()), Mockito.never());
        }
    }

    @Test
    void projectionDepthAndPanelDepthTestPreserveFilteringAndNeverReuseUnwrittenDepth() {
        try (MockedStatic<XR10> api = mockRuntime(2)) {
            mockPanels(api);
            api.when(() -> XR10.xrEnumerateSwapchainFormats(any(), anyInt(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        ((IntBufferView) call.getArgument(2)).set(0, 2);
                        LongBufferView formats = (LongBufferView) call
                                .getArgument(3);
                        if (formats != null) {
                            formats.set(0, 0x8C43);
                            formats.set(1, 0x88F0);
                        }
                        return XrResult.SUCCESS;
                    });
            Set<String> extensions = Set.of("XR_KHR_opengl_es_enable", "XR_KHR_composition_layer_depth",
                    "XR_FB_composition_layer_depth_test", "XR_FB_composition_layer_settings");
            XrCapabilities caps = new XrCapabilities(XrCapabilities.Backend.OPENXR, "test", "mock", Set.of(),
                    Set.of(), extensions, extensions);
            try (OpenXrSession session = new OpenXrSession(new XrInstance(1), handle, new XrSpace(3),
                    new XrSwapchain(4), new long[] { 42 }, new int[] { 100, 100 }, new int[] { 100, 100 },
                    XrViewConfigurationType.VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                    XrEnvironmentBlendMode.ENVIRONMENT_BLEND_MODE_OPAQUE, caps)) {
                assertTrue(session.setDepthCompositionEnabled(true));
                session.configureSharpening("Quality");
                XrCompositionSurface panel = session
                        .createCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD, 100, 100);
                panel.depthTest = true;
                boolean[] expectedDepth = { true };
                int[] submissions = { 0 };
                api.when(() -> XR10.xrEndFrame(any(), any())).thenAnswer((InvocationOnMock call) -> {
                    XrFrameEndInfo info = call.getArgument(1);
                    assertEquals(2, info.layerCount());
                    long address = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                            .memGetAddress(info.layers());
                    XrCompositionLayerProjection projection = XrCompositionLayerProjection.create(address);
                    long next = projection.next();
                    if (expectedDepth[0]) {
                        XrCompositionLayerDepthTestFB test = XrCompositionLayerDepthTestFB.create(next);
                        assertEquals(XrStructureType.XR_TYPE_COMPOSITION_LAYER_DEPTH_TEST_FB, test.type());
                        assertEquals(1, test.depthMask());
                        assertEquals(XrCompareOpFB.COMPARE_OP_ALWAYS_FB, test.compareOp());
                        next = test.next();
                    }
                    assertEquals(XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB,
                            XrCompositionLayerSettingsFB.create(next).layerFlags());
                    for (int i = 0; i < 2; i++) {
                        long depthAddress = projection.views().get(i).next();
                        if (!expectedDepth[0]) {
                            assertEquals(0, depthAddress);
                            continue;
                        }
                        XrCompositionLayerDepthInfoKHR depth = XrCompositionLayerDepthInfoKHR
                                .create(depthAddress);
                        assertEquals(i, depth.subImage().imageArrayIndex());
                        assertEquals(100, depth.subImage().imageRect().extent().width());
                        assertEquals(.05f, depth.nearZ());
                        assertEquals(100, depth.farZ());
                    }
                    address = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                            .memGetAddress(info.layers() + Long.BYTES);
                    next = XrCompositionLayerQuad.create(address).next();
                    if (expectedDepth[0]) {
                        XrCompositionLayerDepthTestFB test = XrCompositionLayerDepthTestFB.create(next);
                        assertEquals(XrCompareOpFB.COMPARE_OP_LESS_OR_EQUAL_FB, test.compareOp());
                        assertEquals(0, test.depthMask());
                        next = test.next();
                    }
                    assertEquals(XrStructureType.XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB,
                            XrCompositionLayerSettingsFB.create(next).type());
                    submissions[0]++;
                    return XrResult.SUCCESS;
                });
                assertNull(session.getDepthFrame());
                session.beginFrame();
                XrDepthFrame depth = session.getDepthFrame();
                assertNotNull(depth);
                for (int i = 0; i < 2; i++) {
                    depth.nearZ[i] = .05f;
                    depth.farZ[i] = 100;
                }
                depth.rendered = true;
                panel.acquireImage();
                panel.rendered = true;
                session.endFrame(true);
                expectedDepth[0] = false;
                session.beginFrame();
                assertFalse(session.getDepthFrame().rendered);
                panel.acquireImage();
                panel.rendered = true;
                session.endFrame(true);
                assertEquals(2, submissions[0]);
                assertNull(session.getDepthFrame());
            }
        }
    }

    @Test
    void playAreaIncludesStagePoseAndBecomesUnavailableWithoutValidBoundsOrTracking() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            XrPlayArea area = new org.ngengine.xr.XrPlayArea();
            assertFalse(session.getPlayArea(area));
            api.when(() -> XR10.xrDestroySpace(any())).thenReturn(XrResult.SUCCESS);
            api.when(() -> XR10.xrCreateReferenceSpace(any(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        assertEquals(XrReferenceSpaceType.REFERENCE_SPACE_TYPE_STAGE,
                                ((XrReferenceSpaceCreateInfo) call.getArgument(1)).referenceSpaceType());
                        ((XrSpace.HandleBuffer) call.getArgument(2)).set(0, 88);
                        return XrResult.SUCCESS;
                    });
            api.when(() -> XR10.xrGetReferenceSpaceBoundsRect(any(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        ((XrExtent2Df) call.getArgument(2)).width(3).height(2.5f);
                        return XrResult.SUCCESS;
                    });
            api.when(() -> XR10.xrLocateSpace(any(), any(), anyLong(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        XrSpaceLocation location = call.getArgument(3);
                        location.locationFlags(XR10Constants.XR_SPACE_LOCATION_POSITION_VALID_BIT
                                | XR10Constants.XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
                        location.pose().position$().x(1).y(-1.6f).z(2);
                        location.pose().orientation().w(1);
                        return XrResult.SUCCESS;
                    });
            session.beginFrame();
            assertTrue(session.getPlayArea(area));
            assertEquals(3, area.width);
            assertEquals(2.5f, area.depth);
            assertEquals(1, area.x);
            assertEquals(-1.6f, area.y);
            assertEquals(2, area.z);
            api.when(() -> XR10.xrGetReferenceSpaceBoundsRect(any(), any(), any()))
                    .thenReturn(XrResult.SPACE_BOUNDS_UNAVAILABLE);
            assertFalse(session.getPlayArea(area));
            session.endFrame(true);
            assertFalse(session.getPlayArea(area));
        }
    }

    @Test
    void panelFormatsAreNegotiatedAndUnsupportedFormatsKeepTheProjectedFallbackAvailable() {
        for (long format : new long[] { 0x8C43, 0x881A, 0x8058, 0x1234 }) {
            try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2, true)) {
                mockPanels(api);
                session.setGraphicsApi(OpenXrSession.GraphicsApi.OPENGL_ES);
                api.when(() -> XR10.xrEnumerateSwapchainFormats(any(), anyInt(), any(), any()))
                        .thenAnswer((InvocationOnMock call) -> {
                            ((IntBufferView) call.getArgument(2)).set(0, 1);
                            LongBufferView formats = call
                                    .getArgument(3);
                            if (formats != null) {
                                formats.set(0, format);
                            }
                            return XrResult.SUCCESS;
                        });
                XrCompositionSurface panel = session
                        .createCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD, 100, 100);
                if (format == 0x1234) {
                    assertNull(panel);
                } else {
                    assertEquals(format, panel.nativeFormat);
                    panel.close();
                }
            }
        }
    }

    @Test
    void graphicsExtensionInferenceAlsoHandlesDesktopEglAndRejectsAmbiguousBindings() {
        for (Set<String> enabled : List.of(Set.of("XR_KHR_opengl_enable"), Set.of("XR_KHR_opengl_es_enable"),
                Set.of("XR_MNDX_egl_enable"), Set.of("XR_KHR_opengl_enable", "XR_KHR_opengl_es_enable"))) {
            XrCapabilities caps = new XrCapabilities(XrCapabilities.Backend.OPENXR, "test", "any OS",
                    Set.of(), Set.of(), enabled, enabled);
            try (MockedStatic<XR10> api = mockRuntime(2);
                    OpenXrSession session = new OpenXrSession(new XrInstance(1), handle, new XrSpace(3),
                            new XrSwapchain(4), new long[] { 42 }, new int[] { 100, 100 },
                            new int[] { 100, 100 },
                            XrViewConfigurationType.VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                            XrEnvironmentBlendMode.ENVIRONMENT_BLEND_MODE_OPAQUE, caps)) {
                boolean unambiguous = enabled.size() == 1 && !enabled.contains("XR_MNDX_egl_enable");
                assertEquals(unambiguous,
                        session.supportsCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD));
                assertFalse(session
                        .supportsCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.CYLINDER));
                if (unambiguous) {
                    assertEquals(
                            enabled.contains("XR_KHR_opengl_es_enable") ? OpenXrSession.GraphicsApi.OPENGL_ES
                                    : OpenXrSession.GraphicsApi.OPENGL,
                            session.getGraphicsApi());
                } else {
                    session.setGraphicsApi(OpenXrSession.GraphicsApi.OPENGL_ES);
                    assertTrue(session
                            .supportsCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD));
                }
            }
        }
    }

    @Test
    void nativePanelsFollowTheGraphicsBindingNotTheOperatingSystem() {
        for (OpenXrSession.GraphicsApi graphics : OpenXrSession.GraphicsApi.values()) {
            try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2, true)) {
                mockPanels(api);
                session.setGraphicsApi(graphics);
                assertTrue(
                        session.supportsCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD));
                assertTrue(session
                        .supportsCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.CYLINDER));
                XrStructureType expected = graphics == OpenXrSession.GraphicsApi.OPENGL
                        ? XrStructureType.XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR
                        : XrStructureType.XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR;
                api.when(() -> XR10.xrEnumerateSwapchainImages(any(), anyInt(), any(), any()))
                        .thenAnswer((InvocationOnMock call) -> {
                            ((IntBufferView) call.getArgument(2)).set(0, 1);
                            XrSwapchainImageBaseHeader.Buffer images = call.getArgument(3);
                            if (images != null) {
                                assertEquals(expected,
                                        XrSwapchainImageBaseHeader.create(images.address()).type());
                                if (graphics == OpenXrSession.GraphicsApi.OPENGL) {
                                    XrSwapchainImageOpenGLKHR.create(images.address()).image(99);
                                } else {
                                    XrSwapchainImageOpenGLESKHR.create(images.address()).image(99);
                                }
                            }
                            return XrResult.SUCCESS;
                        });
                XrCompositionSurface panel = session
                        .createCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD, 100, 100);
                assertThrows(IllegalStateException.class,
                        () -> session.setGraphicsApi(graphics == OpenXrSession.GraphicsApi.OPENGL
                                ? OpenXrSession.GraphicsApi.OPENGL_ES
                                : OpenXrSession.GraphicsApi.OPENGL));
                session.beginFrame();
                assertEquals(99, panel.acquireImage());
                panel.rendered = true;
                session.endFrame(true, false);
                assertEquals(1, submittedLayers);
                panel.close();
            }
        }
    }

    @Test
    void nativePanelsAreSubmittedAfterProjectionInOrderAndNeverReuseStaleCompletion() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2, true)) {
            mockPanels(api);
            session.setOpenGlesSystemId(3);
            XrCompositionSurface gui = session
                    .createCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD, 800, 600);
            XrCompositionSurface hud = session
                    .createCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.CYLINDER, 800, 600);
            gui.order = 2;
            hud.order = 1;
            gui.z = -.65f;
            ArrayList<XrStructureType> types = new java.util.ArrayList<XrStructureType>();
            api.when(() -> XR10.xrEndFrame(any(), any())).thenAnswer((InvocationOnMock call) -> {
                XrFrameEndInfo info = call.getArgument(1);
                types.clear();
                for (int i = 0; i < info.layerCount(); i++) {
                    long ptr = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                            .memGetAddress(info.layers() + i * 8L);
                    types.add(XrCompositionLayerBaseHeader.create(ptr).type());
                    if (types.get(i) == XrStructureType.XR_TYPE_COMPOSITION_LAYER_QUAD) {
                        XrCompositionLayerQuad quad = XrCompositionLayerQuad.create(ptr);
                        assertEquals(-.65f, quad.pose().position$().z());
                        assertEquals(800, quad.subImage().imageRect().extent().width());
                        assertEquals(XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SUPER_SAMPLING_BIT_FB
                                | XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB,
                                XrCompositionLayerSettingsFB.create(quad.next()).layerFlags());
                    }
                }
                return XrResult.SUCCESS;
            });
            session.beginFrame();
            assertEquals(99, gui.acquireImage());
            assertEquals(99, hud.acquireImage());
            assertThrows(IllegalStateException.class, gui::acquireImage);
            gui.rendered = hud.rendered = true;
            session.endFrame(true);
            assertEquals(List.of(XrStructureType.XR_TYPE_COMPOSITION_LAYER_PROJECTION,
                    XrStructureType.XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR,
                    XrStructureType.XR_TYPE_COMPOSITION_LAYER_QUAD), types);
            session.beginFrame();
            session.endFrame(true);
            assertEquals(List.of(XrStructureType.XR_TYPE_COMPOSITION_LAYER_PROJECTION), types);
            gui.close();
            hud.close();
            api.verify(() -> XR10.xrDestroySwapchain(any()), Mockito.times(2));
            api.verify(() -> XR10.xrDestroySwapchain(new XrSwapchain(4)), Mockito.never());
        }
    }

    @Test
    void cancelledPanelWaitIsRetriedForReleaseAndNeverSubmitted() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2, true)) {
            mockPanels(api);
            session.setOpenGlesSystemId(3);
            XrCompositionSurface panel = session
                    .createCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD, 100, 100);
            session.beginFrame();
            AtomicInteger waits = new AtomicInteger();
            api.when(() -> XR10.xrWaitSwapchainImage(any(), any())).thenAnswer(
                    (InvocationOnMock call) -> waits.getAndIncrement() == 0 ? XrResult.TIMEOUT_EXPIRED
                            : XrResult.SUCCESS);
            assertThrows(IllegalStateException.class, panel::acquireImage);
            session.endFrame(false);
            assertEquals(2, waits.get());
            assertEquals(0, submittedLayers);
            panel.close();
        }
    }

    @Test
    void aPanelCanBeSubmittedWithoutAProjectionAndCancellationStillDropsIt() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2, true)) {
            mockPanels(api);
            session.setOpenGlesSystemId(3);
            XrCompositionSurface panel = session
                    .createCompositionSurface(org.ngengine.xr.XrCompositionSurface.Shape.QUAD, 100, 100);
            ArrayList<XrStructureType> types = new ArrayList<XrStructureType>();
            api.when(() -> XR10.xrEndFrame(any(), any())).thenAnswer((InvocationOnMock call) -> {
                XrFrameEndInfo info = call.getArgument(1);
                types.clear();
                for (int i = 0; i < info.layerCount(); i++) {
                    long address = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                            .memGetAddress(info.layers() + i * 8L);
                    types.add(XrCompositionLayerBaseHeader.create(address).type());
                }
                return XrResult.SUCCESS;
            });
            session.beginFrame();
            panel.acquireImage();
            panel.rendered = true;
            session.endFrame(true, false);
            assertEquals(List.of(XrStructureType.XR_TYPE_COMPOSITION_LAYER_QUAD), types);
            assertFalse(session.isSpaceWarpActive());
            session.beginFrame();
            panel.acquireImage();
            panel.rendered = true;
            session.endFrame(false, false);
            assertTrue(types.isEmpty());
            panel.close();
        }
    }

    private void mockPanels(MockedStatic<XR10> api) {
        AtomicInteger handles = new AtomicInteger(10);
        api.when(() -> XR10.xrCreateReferenceSpace(any(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    ((XrSpace.HandleBuffer) call.getArgument(2)).set(0, 9);
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrEnumerateSwapchainFormats(any(), anyInt(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    ((IntBufferView) call.getArgument(2)).set(0, 1);
                    LongBufferView formats = call
                            .getArgument(3);
                    if (formats != null) {
                        formats.set(0, 0x8C43);
                    }
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrCreateSwapchain(any(), any(), any())).thenAnswer((InvocationOnMock call) -> {
            ((XrSwapchain.HandleBuffer) call.getArgument(2)).set(0, handles.getAndIncrement());
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrEnumerateSwapchainImages(any(), anyInt(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    ((IntBufferView) call.getArgument(2)).set(0, 1);
                    XrSwapchainImageBaseHeader.Buffer images = call.getArgument(3);
                    if (images != null) {
                        XrSwapchainImageOpenGLESKHR.create(images.address()).image(99);
                    }
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrDestroySwapchain(any())).thenReturn(XrResult.SUCCESS);
        api.when(() -> XR10.xrDestroySpace(any())).thenReturn(XrResult.SUCCESS);
    }

    @Test
    void advertisedButNotEnabledSynthesisDoesNotAllocateOrSubmitNativeResources() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            session.setOpenGlesSystemId(3);
            assertTrue(session.getCapabilities().hasExtension("XR_FB_space_warp"));
            assertFalse(session.setSpaceWarpEnabled(true));
            assertNull(session.getSpaceWarpFrame());
            session.beginFrame();
            session.endFrame(true);
            assertFalse(session.isSpaceWarpActive());
            api.verify(() -> XR10.xrCreateSwapchain(any(), any(), any()), Mockito.never());
        }
    }

    @Test
    void compositorSharpeningRequiresAnEnabledExtensionAndCanBeDisabledWithoutAStaleChain() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            session.configureSharpening("Quality");
            assertFalse(session.usesNativeSharpening());
        }
        calls.clear();
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2, true)) {
            session.configureSharpening("Normal");
            assertTrue(session.usesNativeSharpening());
            session.beginFrame();
            session.endFrame(true);
            assertEquals(XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB, filterFlags);
            session.configureSharpening("Quality");
            session.beginFrame();
            session.endFrame(true);
            assertEquals(XR10Constants.XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB, filterFlags);
            session.configureSharpening(null);
            session.beginFrame();
            session.endFrame(true);
            assertEquals(0, filterFlags);
            assertFalse(session.usesNativeSharpening());
        }
    }

    @Test
    void frameOrderingAndImageOwnershipAreEnforced() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            assertThrows(IllegalStateException.class, () -> session.endFrame(true));
            XrFrame frame = session.beginFrame();
            assertTrue(frame.shouldRender);
            assertEquals(2, frame.getViewCount());
            assertEquals(42, frame.getView(1).nativeImage);
            assertEquals(1, frame.getView(1).arrayLayer);
            assertEquals(.032f, frame.getView(1).x, .0001f);
            assertThrows(IllegalStateException.class, session::beginFrame);
            session.endFrame(true);
            assertEquals(1, submittedLayers);
            assertEquals(0, frame.getViewCount());
            assertEquals(List.of("begin-session", "wait-frame", "begin-frame", "locate", "acquire",
                    "wait-image", "release", "end-frame"), calls);
            api.verify(() -> XR10.xrDestroySession(any()), Mockito.never());
            api.verify(() -> XR10.xrDestroySwapchain(any()), Mockito.never());
        }
    }

    @Test
    void invisibleFramesDoNotAcquireImages() {
        shouldRender = false;
        try (MockedStatic<XR10> api = mockRuntime(1); OpenXrSession session = session(1)) {
            assertFalse(session.beginFrame().shouldRender);
            session.endFrame(true);
            assertEquals(0, submittedLayers);
            assertFalse(calls.contains("acquire"));
        }
    }

    @Test
    void invalidTrackingDoesNotRenderStaleViews() {
        viewFlags = 0;
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            XrFrame frame = session.beginFrame();
            assertFalse(frame.shouldRender);
            assertFalse(frame.positionValid);
            assertEquals(0, frame.getView(0).nativeImage);
            session.endFrame(true);
            assertEquals(0, submittedLayers);
            assertFalse(calls.contains("acquire"));
        }
    }

    @Test
    void cancelledFrameReleasesImageWithoutSubmittingProjection() {
        try (MockedStatic<XR10> api = mockRuntime(4); OpenXrSession session = session(4)) {
            assertEquals(4, session.beginFrame().getViewCount());
            session.endFrame(false);
            assertTrue(calls.contains("release"));
            assertEquals(0, submittedLayers);
            session.close();
            session.close();
            assertThrows(IllegalStateException.class, session::beginFrame);
        }
    }

    @Test
    void timeoutIsNotTreatedAsAnImageReadyForRendering() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            AtomicInteger waits = new AtomicInteger();
            api.when(() -> XR10.xrWaitSwapchainImage(any(), any())).thenAnswer(
                    (InvocationOnMock call) -> waits.getAndIncrement() == 0 ? XrResult.TIMEOUT_EXPIRED
                            : XrResult.SUCCESS);
            assertThrows(IllegalStateException.class, session::beginFrame);
            assertEquals(2, waits.get());
            assertTrue(calls.contains("release"));
            assertTrue(calls.contains("end-frame"));
            assertEquals(0, submittedLayers);
        }
    }

    @Test
    void pendingSessionLossStillReleasesTheSuccessfullyAcquiredImage() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            api.when(() -> XR10.xrAcquireSwapchainImage(any(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        calls.add("acquire");
                        ((IntBufferView) call.getArgument(2)).set(0, 0);
                        return XrResult.SESSION_LOSS_PENDING;
                    });
            assertFalse(session.beginFrame().shouldRender);
            session.endFrame(true);
            assertTrue(calls.contains("wait-image"));
            assertTrue(calls.contains("release"));
            assertEquals(0, submittedLayers);
            assertEquals(org.ngengine.xr.XrSession.State.LOSS_PENDING, session.getState());
            assertNull(session.beginFrame());
        }
    }

    @Test
    void releaseFailureDoesNotAllowAnotherFrameOrDestroyBorrowedHandles() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            session.beginFrame();
            api.when(() -> XR10.xrReleaseSwapchainImage(any(), any()))
                    .thenReturn(XrResult.ERROR_RUNTIME_FAILURE);
            assertThrows(IllegalStateException.class, () -> session.endFrame(true));
            assertThrows(IllegalStateException.class, session::beginFrame);
            api.verify(() -> XR10.xrDestroySession(any()), Mockito.never());
        }
    }

    @Test
    void stoppingEndsSessionAndStopsFramePacing() {
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = session(2)) {
            session.beginFrame();
            session.endFrame(false);
            AtomicInteger polls = new AtomicInteger();
            api.when(() -> XR10.xrPollEvent(any(), any())).thenAnswer((InvocationOnMock call) -> {
                if (polls.getAndIncrement() != 0) {
                    return XrResult.EVENT_UNAVAILABLE;
                }
                XrEventDataBuffer event = call.getArgument(1);
                XrEventDataSessionStateChanged.create(event.address()).type$Default().session(handle)
                        .state(XrSessionState.SESSION_STATE_STOPPING);
                return XrResult.SUCCESS;
            });
            api.when(() -> XR10.xrEndSession(any())).thenReturn(XrResult.SUCCESS);
            assertNull(session.beginFrame());
            assertEquals(org.ngengine.xr.XrSession.State.STOPPING, session.getState());
            api.verify(() -> XR10.xrEndSession(handle));
        }
    }

    @Test
    void rejectedFoveationRetriesWithoutFlagsAndDestroysOnlyTheOwnedChain() {
        try (MockedStatic<XR10> api = mockRuntime(2)) {
            mockPanels(api);
            ArrayList<Boolean> attempts = new ArrayList<Boolean>();
            api.when(() -> XR10.xrCreateSwapchain(any(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        XrSwapchainCreateInfo info = call.getArgument(1);
                        attempts.add(info.next() != 0);
                        assertEquals(2, info.arraySize());
                        if (info.next() != 0) {
                            return XrResult.ERROR_FEATURE_UNSUPPORTED;
                        }
                        ((XrSwapchain.HandleBuffer) call.getArgument(2)).set(0, 27);
                        return XrResult.SUCCESS;
                    });
            try (OpenXrProjection projection = OpenXrProjection.gles(new XrSession(1), 128, 120, 0x8058, 2)) {
                assertEquals(1, projection.imageCount());
            }
            assertEquals(List.of(true, false), attempts);
            api.verify(() -> XR10.xrDestroySwapchain(any()));
            api.verify(() -> XR10.xrCreateFoveationProfileFB(any(), any(), any()), Mockito.never());
        }
    }

    @Test
    void foveationReleasesProfileAfterApplyingAndSurvivesUnsupportedUpdates() {
        try (MockedStatic<XR10> api = mockRuntime(2)) {
            mockPanels(api);
            api.when(() -> XR10.xrCreateFoveationProfileFB(any(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        XrFoveationProfileCreateInfoFB info = (XrFoveationProfileCreateInfoFB) call
                                .getArgument(1);
                        assertEquals(XrFoveationLevelFB.FOVEATION_LEVEL_MEDIUM_FB,
                                XrFoveationLevelProfileCreateInfoFB.create(info.next()).level());
                        ((com.onemillionworlds.tamarin.openxrbindings.handles.XrFoveationProfileFB.HandleBuffer) call
                                .getArgument(2)).set(0, 71);
                        return XrResult.SUCCESS;
                    });
            api.when(() -> XR10.xrUpdateSwapchainFB(any(), any()))
                    .thenReturn(XrResult.ERROR_FEATURE_UNSUPPORTED);
            api.when(() -> XR10.xrDestroyFoveationProfileFB(any())).thenReturn(XrResult.SUCCESS);
            try (OpenXrProjection projection = OpenXrProjection.gles(new XrSession(1), 128, 120, 0x8058, 2)) {
                assertEquals(1, projection.imageCount());
                assertEquals(OpenXrProjection.Foveation.OFF, projection.setAdaptiveVrs(true));
                api.verify(() -> XR10.xrUpdateSwapchainFB(any(), any()), Mockito.times(2));
                api.verify(() -> XR10.xrDestroyFoveationProfileFB(any()), Mockito.times(2));
            }
        }
    }

    @Test
    void adaptiveVrsChangesOnlyOnTransitionsAndFallsBackToFixed() {
        try (MockedStatic<XR10> api = mockRuntime(2)) {
            mockPanels(api);
            ArrayList<XrFoveationDynamicFB> modes = new ArrayList<XrFoveationDynamicFB>();
            api.when(() -> XR10.xrCreateFoveationProfileFB(any(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        XrFoveationProfileCreateInfoFB info = (XrFoveationProfileCreateInfoFB) call
                                .getArgument(1);
                        XrFoveationLevelProfileCreateInfoFB level = XrFoveationLevelProfileCreateInfoFB
                                .create(info.next());
                        modes.add(level.dynamic());
                        assertEquals(XrFoveationLevelFB.fromValue(modes.size() == 3 ? 0 : 2), level.level());
                        if (modes.size() == 1) {
                            return XrResult.ERROR_FEATURE_UNSUPPORTED;
                        }
                        ((com.onemillionworlds.tamarin.openxrbindings.handles.XrFoveationProfileFB.HandleBuffer) call
                                .getArgument(2)).set(0, 71);
                        return XrResult.SUCCESS;
                    });
            api.when(() -> XR10.xrUpdateSwapchainFB(any(), any())).thenReturn(XrResult.SUCCESS);
            api.when(() -> XR10.xrDestroyFoveationProfileFB(any())).thenReturn(XrResult.SUCCESS);
            OpenXrProjection projection = OpenXrProjection.gles(new XrSession(1), 128, 120, 0x8058, 2, false);
            try (projection) {
                assertEquals(OpenXrProjection.Foveation.OFF, projection.setAdaptiveVrs(false));
                assertEquals(OpenXrProjection.Foveation.FIXED, projection.setAdaptiveVrs(true));
                assertEquals(OpenXrProjection.Foveation.FIXED, projection.setAdaptiveVrs(true));
                assertEquals(OpenXrProjection.Foveation.OFF, projection.setAdaptiveVrs(false));
                assertEquals(OpenXrProjection.Foveation.DYNAMIC, projection.setAdaptiveVrs(true));
                XrFoveationDynamicFB dynamic = XrFoveationDynamicFB.FOVEATION_DYNAMIC_LEVEL_ENABLED_FB;
                XrFoveationDynamicFB fixed = XrFoveationDynamicFB.FOVEATION_DYNAMIC_DISABLED_FB;
                assertEquals(List.of(dynamic, fixed, fixed, dynamic), modes);
                api.verify(() -> XR10.xrDestroyFoveationProfileFB(any()), Mockito.times(3));
            }
            assertThrows(IllegalStateException.class, () -> projection.setAdaptiveVrs(false));
        }
    }

    @Test
    void vulkanProjectionRequiresTransferUsageAndCleansUpAfterAttachFailure() {
        OpenXrVulkan bridge = Mockito.mock(OpenXrVulkan.class);
        Mockito.when(bridge.attach(any(), anyLong(), anyInt(), anyInt(), anyInt(), anyInt(), anyBoolean()))
                .thenThrow(new IllegalStateException("no images"));
        try (MockedStatic<XR10> api = mockRuntime(2)) {
            mockPanels(api);
            api.when(() -> XR10.xrCreateSwapchain(any(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        XrSwapchainCreateInfo info = call.getArgument(1);
                        assertEquals(37, info.format());
                        assertNotEquals(0,
                                info.usageFlags() & XR10Constants.XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT);
                        assertEquals(0, info.next());
                        ((XrSwapchain.HandleBuffer) call.getArgument(2)).set(0, 34);
                        return XrResult.SUCCESS;
                    });
            assertThrows(IllegalStateException.class,
                    () -> OpenXrProjection.vulkan(new XrSession(1), 128, 120, 0x8058, bridge, 31, true));
            api.verify(() -> XR10.xrDestroySwapchain(any()));
            api.verify(() -> XR10.xrEnumerateSwapchainImages(any(), anyInt(), any(), any()), Mockito.never());
        }
    }

    @Test
    void vulkanProjectionTransfersOnlyCompletedFramesBeforeRelease() {
        OpenXrVulkan bridge = Mockito.mock(OpenXrVulkan.class);
        Mockito.when(bridge.matches(any(), any())).thenReturn(true);
        Mockito.when(bridge.present(0)).thenAnswer((InvocationOnMock call) -> {
            calls.add("transfer");
            return true;
        });
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = vulkanSession()) {
            session.setVulkanProjection(bridge);
            session.beginFrame();
            session.endFrame(false);
            Mockito.verify(bridge, Mockito.never()).present(anyInt());
            calls.clear();
            XrFrame frame = session.beginFrame();
            assertEquals(42, frame.getView(0).nativeImage);
            assertEquals(42, frame.getView(1).nativeImage);
            session.endFrame(true);
            assertEquals(1, submittedLayers);
            assertTrue(calls.indexOf("wait-image") < calls.indexOf("transfer"));
            assertTrue(calls.indexOf("transfer") < calls.indexOf("release"));
            Mockito.verify(bridge).present(0);
        }
    }

    @Test
    void failedVulkanProjectionEndsFrameWithoutStaleLayers() {
        OpenXrVulkan bridge = Mockito.mock(OpenXrVulkan.class);
        Mockito.when(bridge.matches(any(), any())).thenReturn(true);
        try (MockedStatic<XR10> api = mockRuntime(2); OpenXrSession session = vulkanSession()) {
            session.setVulkanProjection(bridge);
            session.beginFrame();
            assertThrows(IllegalStateException.class, () -> session.endFrame(true));
            assertEquals(0, submittedLayers);
            assertTrue(calls.contains("release"));
            assertEquals("end-frame", calls.get(calls.size() - 1));
        }
    }

    @Test
    void systemEglCannotLoadTheDesktopVulkanBridge() {
        assertNull(OpenXrVulkan.prepare(new XrInstance(1), 2, 0));
    }

    @Test
    void vulkanFormatsPreserveLinearGammaAndExplicitRequests() {
        long[] formats = { 37, 43, 97 };
        assertEquals(0x881A, OpenXrVulkan.selectColor(OpenXrLayerColorFormat.AUTO, formats, true));
        assertEquals(0x8058, OpenXrVulkan.selectColor(OpenXrLayerColorFormat.AUTO, formats, false));
        assertEquals(0,
                OpenXrVulkan.selectColor(OpenXrLayerColorFormat.SRGB8_ALPHA8, new long[] { 37 }, true));
        assertEquals(43, OpenXrVulkan.vulkanFormat(0x8c43));
        assertThrows(IllegalArgumentException.class, () -> OpenXrVulkan.vulkanFormat(0));
    }

    private OpenXrSession vulkanSession() {
        XrCapabilities caps = new XrCapabilities(XrCapabilities.Backend.OPENXR, "test", "simulated",
                EnumSet.noneOf(XrFeature.class), EnumSet.noneOf(XrFeature.class),
                Set.of("XR_KHR_vulkan_enable2", "XR_KHR_opengl_es_enable"),
                Set.of("XR_KHR_vulkan_enable2", "XR_KHR_opengl_es_enable"));
        int[] sizes = { 1024, 1024 };
        return new OpenXrSession(new XrInstance(1), handle, new XrSpace(3), new XrSwapchain(4),
                new long[] { 42 }, sizes, sizes,
                XrViewConfigurationType.VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                XrEnvironmentBlendMode.ENVIRONMENT_BLEND_MODE_OPAQUE, caps);
    }

    private OpenXrSession session(int count) {
        return session(count, false);
    }

    private OpenXrSession session(int count, boolean enableFilters) {
        int[] sizes = new int[count];
        java.util.Arrays.fill(sizes, 1024);
        XrCapabilities caps = new XrCapabilities(XrCapabilities.Backend.OPENXR, "test", "simulated",
                EnumSet.noneOf(XrFeature.class), EnumSet.noneOf(XrFeature.class),
                Set.of("XR_FB_composition_layer_settings", "XR_FB_space_warp",
                        "XR_KHR_composition_layer_cylinder"),
                enableFilters
                        ? Set.of("XR_FB_composition_layer_settings", "XR_KHR_composition_layer_cylinder")
                        : Set.of());
        return new OpenXrSession(new XrInstance(1), handle, new XrSpace(3), new XrSwapchain(4),
                new long[] { 42 }, sizes, sizes,
                count == 1 ? XrViewConfigurationType.VIEW_CONFIGURATION_TYPE_PRIMARY_MONO
                        : XrViewConfigurationType.VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                XrEnvironmentBlendMode.ENVIRONMENT_BLEND_MODE_OPAQUE, caps);
    }

    private MockedStatic<XR10> mockRuntime(int count) {
        MockedStatic<XR10> api = Mockito.mockStatic(XR10.class);
        AtomicInteger polls = new AtomicInteger();
        api.when(() -> XR10.xrPollEvent(any(), any())).thenAnswer((InvocationOnMock call) -> {
            if (polls.getAndIncrement() != 0) {
                return XrResult.EVENT_UNAVAILABLE;
            }
            XrEventDataBuffer event = call.getArgument(1);
            XrEventDataSessionStateChanged.create(event.address()).type$Default().session(handle)
                    .state(XrSessionState.SESSION_STATE_READY);
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrBeginSession(any(), any())).thenAnswer((InvocationOnMock call) -> {
            calls.add("begin-session");
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrWaitFrame(any(), any(), any())).thenAnswer((InvocationOnMock call) -> {
            calls.add("wait-frame");
            XrFrameState frame = call.getArgument(2);
            frame.predictedDisplayTime(123456).predictedDisplayPeriod(11111111)
                    .shouldRender(shouldRender ? 1 : 0);
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrBeginFrame(any(), any())).thenAnswer((InvocationOnMock call) -> {
            calls.add("begin-frame");
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrLocateViews(any(), any(), any(), anyInt(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    calls.add("locate");
                    XrViewState state = call.getArgument(2);
                    state.viewStateFlags(viewFlags);
                    IntBufferView size = call.getArgument(4);
                    size.set(0, count);
                    com.onemillionworlds.tamarin.openxrbindings.XrView.Buffer views = call.getArgument(5);
                    for (int i = 0; i < count; i++) {
                        views.get(i).pose().orientation().w(1);
                        views.get(i).pose().position$().x(i == 0 ? -.032f : .032f);
                        views.get(i).fov().angleLeft(-.5f).angleRight(.5f).angleUp(.5f).angleDown(-.5f);
                    }
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrAcquireSwapchainImage(any(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    calls.add("acquire");
                    ((IntBufferView) call.getArgument(2)).set(0, 0);
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrWaitSwapchainImage(any(), any())).thenAnswer((InvocationOnMock call) -> {
            calls.add("wait-image");
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrReleaseSwapchainImage(any(), any())).thenAnswer((InvocationOnMock call) -> {
            calls.add("release");
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrEndFrame(any(), any())).thenAnswer((InvocationOnMock call) -> {
            XrFrameEndInfo info = call.getArgument(1);
            filterFlags = 0;
            if (info.layerCount() > 0) {
                long layer = com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil
                        .memGetAddress(info.layers());
                long next = XrCompositionLayerProjection.create(layer).next();
                if (next != 0) {
                    filterFlags = XrCompositionLayerSettingsFB.create(next).layerFlags();
                }
            }
            calls.add("end-frame");
            submittedLayers = ((XrFrameEndInfo) call.getArgument(1)).layerCount();
            return XrResult.SUCCESS;
        });
        return api;
    }
}
