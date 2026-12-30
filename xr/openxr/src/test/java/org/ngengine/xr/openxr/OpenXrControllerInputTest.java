package org.ngengine.xr.openxr;

import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_INFINITE_DURATION;
import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_SPACE_LOCATION_POSITION_VALID_BIT;
import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;
import static org.mockito.ArgumentMatchers.any;
import static org.mockito.ArgumentMatchers.anyLong;
import static org.mockito.ArgumentMatchers.argThat;

import com.onemillionworlds.tamarin.openxrbindings.XR10;
import com.onemillionworlds.tamarin.openxrbindings.XrActionCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrActionSpaceCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrActionStateBoolean;
import com.onemillionworlds.tamarin.openxrbindings.XrActionStateFloat;
import com.onemillionworlds.tamarin.openxrbindings.XrActionStateGetInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrActionStatePose;
import com.onemillionworlds.tamarin.openxrbindings.XrActionStateVector2f;
import com.onemillionworlds.tamarin.openxrbindings.XrActionSuggestedBinding;
import com.onemillionworlds.tamarin.openxrbindings.XrHapticActionInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrHapticBaseHeader;
import com.onemillionworlds.tamarin.openxrbindings.XrHapticVibration;
import com.onemillionworlds.tamarin.openxrbindings.XrInteractionProfileSuggestedBinding;
import com.onemillionworlds.tamarin.openxrbindings.XrSessionActionSetsAttachInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSpaceLocation;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrAction;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrActionSet;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrInstance;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSession;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSpace;
import com.onemillionworlds.tamarin.openxrbindings.memory.ByteBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.LongBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.CompletableFuture;
import org.junit.jupiter.api.Test;
import org.mockito.MockedStatic;
import org.mockito.Mockito;
import org.mockito.invocation.InvocationOnMock;
import org.ngengine.xr.XrControllerState;

class OpenXrControllerInputTest {
    private final Map<Long, String> paths = new HashMap<>(), actions = new HashMap<>();
    private final List<String> calls = new ArrayList<>(), bindings = new ArrayList<>();
    private XrResult syncResult = XrResult.SUCCESS;
    private long flags = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    private long next = 100;
    private boolean active = true;
    private float hapticAmplitude;
    private long hapticDuration, hapticPath;
    private int haptics, stops;

    private OpenXrControllerInput input() {
        return new OpenXrControllerInput(new XrInstance(1), new XrSession(2), new XrSpace(3));
    }

    @Test
    void officialMicrogesturesAreIndependentPerHandAndNeverRepeatOrSurviveFocusLoss() {
        try (MockedStatic<XR10> api = runtime();
                OpenXrControllerInput input = new OpenXrControllerInput(new XrInstance(1), new XrSession(2),
                        new XrSpace(3), Set.of(OpenXrControllerInput.MICROGESTURES_EXTENSION,
                                OpenXrControllerInput.HAND_INTERACTION_EXTENSION))) {
            assertTrue(input.supportsMicrogestures());
            assertEquals(16, actions.size());
            assertEquals(43, bindings.size());
            assertTrue(bindings.contains("/user/hand/left/input/tap_thumb_meta/click"));
            assertTrue(bindings.contains("/user/hand/right/input/swipe_backward_meta/click"));
            boolean[] changed = { true };
            api.when(() -> XR10.xrGetActionStateBoolean(any(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        XrActionStateGetInfo info = call.getArgument(1);
                        String action = actions.get(info.action().getRawHandle());
                        boolean left = paths.get(info.subactionPath()).endsWith("left");
                        boolean pressed = left ? "tap_thumb".equals(action) : "swipe_left".equals(action);
                        ((XrActionStateBoolean) call.getArgument(2)).isActive(1).currentState(pressed ? 1 : 0)
                                .changedSinceLastSync(changed[0] ? 1 : 0);
                        return XrResult.SUCCESS;
                    });
            input.sync(1, true);
            assertEquals(XrControllerState.THUMB_TAP, input.getController(0).microgestures);
            assertEquals(XrControllerState.SWIPE_LEFT, input.getController(1).microgestures);
            assertTrue(input.getController(0).microgesturesActive);
            changed[0] = false;
            input.sync(2, true);
            assertEquals(0, input.getController(0).microgestures);
            assertEquals(0, input.getController(1).microgestures);
            input.sync(3, false);
            assertFalse(input.getController(0).microgesturesActive);
            assertEquals(0, input.getController(1).microgestures);
            api.verify(() -> XR10.xrAttachSessionActionSets(any(), any()), Mockito.times(1));
        }
    }

    @Test
    void microgesturesRequireBothEnabledExtensions() {
        try (MockedStatic<XR10> api = runtime();
                OpenXrControllerInput input = new OpenXrControllerInput(new XrInstance(1), new XrSession(2),
                        new XrSpace(3), Set.of(OpenXrControllerInput.MICROGESTURES_EXTENSION))) {
            assertFalse(input.supportsMicrogestures());
            assertEquals(11, actions.size());
            assertTrue(bindings.stream().noneMatch((String path) -> path.contains("_meta/")));
        }
    }

    @Test
    void standardProfilesAttachOnceWithoutBindingTheReservedSystemButton() {
        try (MockedStatic<XR10> api = runtime(); OpenXrControllerInput input = input()) {
            assertEquals(11, actions.size());
            assertEquals(29, bindings.size());
            assertTrue(bindings.contains("/user/hand/right/input/a/click"));
            assertTrue(bindings.contains("/user/hand/left/input/x/click"));
            assertTrue(bindings.contains("/user/hand/left/input/menu/click"));
            assertTrue(bindings.contains("/user/hand/right/input/select/click"));
            assertTrue(bindings.stream().noneMatch((String path) -> path.contains("/system/")));
            assertEquals("attach", calls.get(calls.size() - 1));
            api.verify(() -> XR10.xrAttachSessionActionSets(any(), any()), Mockito.times(1));
        }
    }

    @Test
    void independentHandSnapshotsAndInvalidTrackingNeverKeepOldData() {
        try (MockedStatic<XR10> api = runtime(); OpenXrControllerInput input = input()) {
            input.sync(123, true);
            assertEquals(.25f, input.getController(0).trigger);
            assertEquals(.75f, input.getController(1).trigger);
            assertTrue(input.getController(0).primary);
            assertFalse(input.getController(1).primary);
            assertTrue(input.getController(0).aim.positionValid);
            assertEquals(4, input.getController(0).aim.x);
            assertEquals(123, input.getController(1).timeNanos);
            flags = 0;
            input.sync(124, true);
            assertTrue(input.getController(0).aim.active);
            assertFalse(input.getController(0).aim.positionValid);
            assertEquals(0, input.getController(0).aim.x);
            assertEquals(1, input.getController(0).aim.qw);
            active = false;
            input.sync(125, true);
            assertFalse(input.getController(0).grip.active);
            assertEquals(0, input.getController(0).activeControls);
            assertEquals(0, input.getController(1).trigger);
            assertFalse(input.getController(0).primary);
        }
    }

    @Test
    void overlayFocusLossClearsSnapshotsAndDiscardsQueuedFeedback() {
        try (MockedStatic<XR10> api = runtime(); OpenXrControllerInput input = input()) {
            input.sync(1, true);
            input.requestHaptic(1, .5f, .1f);
            input.sync(2, true);
            assertEquals(1, haptics);
            input.requestHaptic(1, 1, .1f);
            syncResult = XrResult.SESSION_NOT_FOCUSED;
            input.sync(3, true);
            assertEquals(0, input.getController(1).activeControls);
            assertFalse(input.getController(0).grip.active);
            assertEquals(1, stops);
            syncResult = XrResult.SUCCESS;
            input.sync(4, false);
            input.sync(5, true);
            assertEquals(1, haptics);
            assertEquals(1, stops);
        }
    }

    @Test
    void sleepingControllersResumeOnTheSameActionsAndSpacesWithoutReattachment() {
        try (MockedStatic<XR10> api = runtime(); OpenXrControllerInput input = input()) {
            input.sync(1, true);
            active = false;
            input.sync(2, true);
            input.sync(3, true);
            assertFalse(input.getController(1).aim.active);
            active = true;
            input.sync(4, true);
            assertTrue(input.getController(1).aim.active);
            assertTrue(input.getController(1).aim.positionValid);
            assertEquals(.75f, input.getController(1).trigger);
            api.verify(() -> XR10.xrAttachSessionActionSets(any(), any()), Mockito.times(1));
            api.verify(() -> XR10.xrCreateActionSpace(any(), any(), any()), Mockito.times(4));
            api.verify(() -> XR10.xrSyncActions(any(), any()), Mockito.times(4));
        }
    }

    @Test
    void hapticsAreQueuedClampedAndSubmittedExactlyOnceOnTheRenderThread() {
        try (MockedStatic<XR10> api = runtime(); OpenXrControllerInput input = input()) {
            CompletableFuture.runAsync(() -> input.requestHaptic(0, 3, .05f)).join();
            assertEquals(0, haptics);
            input.sync(1, true);
            assertEquals(1, haptics);
            assertEquals(1, hapticAmplitude);
            assertEquals(50_000_001L, hapticDuration, 2L);
            assertEquals("/user/hand/left", paths.get(hapticPath));
            input.requestHaptic(1, .2f, Float.POSITIVE_INFINITY);
            input.sync(2, true);
            assertEquals(XR_INFINITE_DURATION, hapticDuration);
            assertEquals(.2f, hapticAmplitude);
            input.requestHaptic(1, 0, Float.POSITIVE_INFINITY);
            input.sync(3, true);
            assertEquals(2, haptics);
            assertEquals(1, stops);
            assertThrows(IllegalArgumentException.class, () -> input.requestHaptic(2, 1, .1f));
            assertThrows(IllegalArgumentException.class, () -> input.requestHaptic(1, Float.NaN, .1f));
            assertThrows(IllegalArgumentException.class,
                    () -> input.requestHaptic(1, 1, Float.NEGATIVE_INFINITY));
            assertThrows(IllegalArgumentException.class, () -> input.requestHaptic(1, 1, Float.NaN));
            assertThrows(java.util.concurrent.CompletionException.class,
                    () -> CompletableFuture.runAsync(() -> input.sync(4, true)).join());
        }
    }

    @Test
    void ownedResourcesAreReleasedWithoutDestroyingBorrowedHandles() {
        try (MockedStatic<XR10> api = runtime()) {
            OpenXrControllerInput input = input();
            input.close();
            input.close();
            api.verify(() -> XR10.xrDestroySpace(any()), Mockito.times(4));
            api.verify(() -> XR10.xrDestroyActionSet(any()), Mockito.times(1));
            api.verify(() -> XR10.xrDestroySpace(argThat((XrSpace space) -> space.getRawHandle() == 3)),
                    Mockito.never());
            api.verify(() -> XR10.xrDestroySession(any()), Mockito.never());
            api.verify(() -> XR10.xrDestroyInstance(any()), Mockito.never());
            assertThrows(IllegalStateException.class, () -> input.sync(1, true));
        }
    }

    @Test
    void pausedSessionsClearInputsWithoutSyncAndFiniteHapticsStayFinite() {
        try (MockedStatic<XR10> api = runtime(); OpenXrControllerInput input = input()) {
            input.requestHaptic(0, .2f, Float.MAX_VALUE);
            input.sync(1, true);
            assertEquals(XR_INFINITE_DURATION - 1, hapticDuration);
            input.requestHaptic(0, .4f, .1f);
            input.clear(2);
            assertEquals(1, stops);
            assertEquals(0, input.getController(0).activeControls);
            assertEquals(2, input.getController(0).timeNanos);
            api.verify(() -> XR10.xrSyncActions(any(), any()), Mockito.times(1));
            input.sync(3, true);
            assertEquals(1, haptics);
        }
    }

    @Test
    void qualifiedCreateSuccessIsCleanedUpBeforeReportingSessionLoss() {
        try (MockedStatic<XR10> api = runtime()) {
            api.when(() -> XR10.xrCreateActionSet(any(), any(), any()))
                    .thenAnswer((InvocationOnMock call) -> {
                        ((XrActionSet.HandleBuffer) call.getArgument(2)).set(0, 777);
                        return XrResult.SESSION_LOSS_PENDING;
                    });
            assertThrows(IllegalStateException.class, this::input);
            api.verify(() -> XR10.xrDestroyActionSet(argThat((XrActionSet set) -> set.getRawHandle() == 777)),
                    Mockito.times(1));
            api.verify(() -> XR10.xrDestroySession(any()), Mockito.never());
        }
    }

    @Test
    void failedAttachCleansUpAllCreatedSpacesAndActionSet() {
        try (MockedStatic<XR10> api = runtime()) {
            api.when(() -> XR10.xrAttachSessionActionSets(any(), any()))
                    .thenReturn(XrResult.ERROR_ACTIONSETS_ALREADY_ATTACHED);
            assertThrows(IllegalStateException.class, this::input);
            api.verify(() -> XR10.xrDestroySpace(any()), Mockito.times(4));
            api.verify(() -> XR10.xrDestroyActionSet(any()), Mockito.times(1));
        }
    }

    private MockedStatic<XR10> runtime() {
        MockedStatic<XR10> api = Mockito.mockStatic(XR10.class);
        api.when(() -> XR10.xrStringToPath(any(), any(), any())).thenAnswer((InvocationOnMock call) -> {
            String path = MemoryUtil.memUTF8(((ByteBufferView) call.getArgument(1)).address());
            long id = next++;
            paths.put(id, path);
            ((LongBufferView) call.getArgument(2)).set(0, id);
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrCreateActionSet(any(), any(), any())).thenAnswer((InvocationOnMock call) -> {
            ((XrActionSet.HandleBuffer) call.getArgument(2)).set(0, next++);
            calls.add("create-set");
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrCreateAction(any(), any(), any())).thenAnswer((InvocationOnMock call) -> {
            XrActionCreateInfo info = call.getArgument(1);
            assertEquals(2, info.countSubactionPaths());
            long id = next++;
            actions.put(id, MemoryUtil.memUTF8(info.actionName().address()));
            ((XrAction.HandleBuffer) call.getArgument(2)).set(0, id);
            calls.add("create-action");
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrSuggestInteractionProfileBindings(any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    XrInteractionProfileSuggestedBinding info = call.getArgument(1);
                    for (int i = 0; i < info.countSuggestedBindings(); i++) {
                        XrActionSuggestedBinding binding = info.suggestedBindings().get(i);
                        bindings.add(paths.get(binding.binding()));
                    }
                    calls.add("suggest");
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrCreateActionSpace(any(), any(), any())).thenAnswer((InvocationOnMock call) -> {
            ((XrSpace.HandleBuffer) call.getArgument(2)).set(0, next++);
            assertEquals(1,
                    ((XrActionSpaceCreateInfo) call.getArgument(1)).poseInActionSpace().orientation().w());
            calls.add("create-space");
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrAttachSessionActionSets(any(), any())).thenAnswer((InvocationOnMock call) -> {
            assertEquals(1, ((XrSessionActionSetsAttachInfo) call.getArgument(1)).countActionSets());
            calls.add("attach");
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrSyncActions(any(), any())).thenAnswer((InvocationOnMock call) -> syncResult);
        api.when(() -> XR10.xrGetActionStatePose(any(), any(), any())).thenAnswer((InvocationOnMock call) -> {
            ((XrActionStatePose) call.getArgument(2)).isActive(active ? 1 : 0);
            return XrResult.SUCCESS;
        });
        api.when(() -> XR10.xrLocateSpace(any(), any(), anyLong(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    XrSpaceLocation location = call.getArgument(3);
                    location.locationFlags(flags);
                    location.pose().position$().x(4);
                    location.pose().orientation().w(1);
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrGetActionStateFloat(any(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    XrActionStateGetInfo info = call.getArgument(1);
                    ((XrActionStateFloat) call.getArgument(2)).isActive(active ? 1 : 0)
                            .currentState(paths.get(info.subactionPath()).endsWith("left") ? .25f : .75f);
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrGetActionStateVector2f(any(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    ((XrActionStateVector2f) call.getArgument(2)).isActive(active ? 1 : 0);
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrGetActionStateBoolean(any(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    XrActionStateGetInfo info = call.getArgument(1);
                    ((XrActionStateBoolean) call.getArgument(2)).isActive(active ? 1 : 0)
                            .currentState(paths.get(info.subactionPath()).endsWith("left") ? 1 : 0);
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrApplyHapticFeedback(any(), any(), any()))
                .thenAnswer((InvocationOnMock call) -> {
                    XrHapticVibration vibration = XrHapticVibration
                            .create(((XrHapticBaseHeader) call.getArgument(2)).address());
                    hapticAmplitude = vibration.amplitude();
                    hapticDuration = vibration.duration();
                    hapticPath = ((XrHapticActionInfo) call.getArgument(1)).subactionPath();
                    haptics++;
                    return XrResult.SUCCESS;
                });
        api.when(() -> XR10.xrStopHapticFeedback(any(), any())).thenAnswer((InvocationOnMock call) -> {
            stops++;
            return XrResult.SUCCESS;
        });
        return api;
    }
}
