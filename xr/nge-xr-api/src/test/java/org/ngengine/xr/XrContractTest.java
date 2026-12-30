package org.ngengine.xr;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertSame;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;

import java.util.EnumSet;
import java.util.HashSet;
import java.util.Set;
import org.junit.jupiter.api.Test;

class XrContractTest {
    @Test
    void controllerResetPreservesSnapshotsButClearsEveryInputAndTrackingFlag() {
        XrControllerState controller = new XrControllerState();
        XrControllerState.Pose aim = controller.aim;
        controller.activeControls = 255;
        controller.trigger = controller.squeeze = controller.stickX = controller.stickY = 1;
        controller.primary =
                controller.secondary = controller.select = controller.stickClick = controller.menu = true;
        controller.aim.x = controller.grip.qw = 4;
        controller.aim.active = controller.aim.positionValid = controller.aim.orientationValid = true;
        controller.aim.positionTracked = controller.aim.orientationTracked = true;
        controller.reset(123);
        assertSame(aim, controller.aim);
        assertEquals(123, controller.timeNanos);
        assertEquals(0, controller.activeControls);
        assertEquals(0, controller.trigger + controller.squeeze + controller.stickX + controller.stickY);
        assertFalse(controller.primary || controller.secondary || controller.select || controller.stickClick
                || controller.menu);
        assertFalse(aim.active || aim.positionValid || aim.orientationValid || aim.positionTracked
                || aim.orientationTracked);
        assertEquals(0, aim.x);
        assertEquals(1, aim.qw);
        assertEquals(1, controller.grip.qw);
    }

    @Test
    void runtimeSupportDoesNotImplyPermissionOrActivation() {
        Set<XrFeature> supported = EnumSet.of(XrFeature.PASSTHROUGH, XrFeature.SCENE_MESH);
        Set<String> extensions = new HashSet<>(Set.of("XR_FB_passthrough"));
        XrCapabilities caps = new XrCapabilities(XrCapabilities.Backend.OPENXR, "Meta", "Quest",
                supported, EnumSet.of(XrFeature.PASSTHROUGH), extensions);
        supported.clear();
        extensions.clear();
        assertTrue(caps.supports(XrFeature.SCENE_MESH));
        assertFalse(caps.isEnabled(XrFeature.SCENE_MESH));
        assertTrue(caps.isEnabled(XrFeature.PASSTHROUGH));
        assertTrue(caps.hasExtension("XR_FB_passthrough"));
        assertFalse(caps.supports(XrFeature.CAMERA_ACCESS));
        assertThrows(UnsupportedOperationException.class, () -> caps.getExtensions().clear());
    }

    @Test
    void cannotEnableUnsupportedFeatures() {
        assertThrows(IllegalArgumentException.class, () -> new XrCapabilities(
                XrCapabilities.Backend.WEBXR, "browser", "unknown", EnumSet.noneOf(XrFeature.class),
                EnumSet.of(XrFeature.SCENE_MESH), Set.of()));
    }

    @Test
    void viewsAreReusedAndNotRestrictedToStereo() {
        for (int count : new int[] { 1, 2, 4 }) {
            XrFrame frame = new XrFrame(count);
            frame.setViewCount(count);
            XrView first = frame.getView(0);
            first.nativeImage = 123;
            frame.positionValid = frame.shouldRender = true;
            frame.reset();
            assertEquals(0, frame.getViewCount());
            assertFalse(frame.shouldRender);
            assertFalse(frame.positionValid);
            assertEquals(0, first.nativeImage);
            assertThrows(IndexOutOfBoundsException.class, () -> frame.getView(0));
            frame.setViewCount(count);
            assertSame(first, frame.getView(0));
            assertThrows(IllegalArgumentException.class, () -> frame.setViewCount(count + 1));
        }
    }
}
