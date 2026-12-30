package org.ngengine.xr.openxr;

import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_FREQUENCY_UNSPECIFIED;
import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_INFINITE_DURATION;
import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_MAX_PATH_LENGTH;
import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_NULL_PATH;
import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
import static com.onemillionworlds.tamarin.openxrbindings.XR10Constants.XR_SPACE_LOCATION_POSITION_VALID_BIT;

import com.onemillionworlds.tamarin.openxrbindings.XR10;
import com.onemillionworlds.tamarin.openxrbindings.XrActionCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrActionSetCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrActionSpaceCreateInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrActionStateBoolean;
import com.onemillionworlds.tamarin.openxrbindings.XrActionStateFloat;
import com.onemillionworlds.tamarin.openxrbindings.XrActionStateGetInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrActionStatePose;
import com.onemillionworlds.tamarin.openxrbindings.XrActionStateVector2f;
import com.onemillionworlds.tamarin.openxrbindings.XrActionSuggestedBinding;
import com.onemillionworlds.tamarin.openxrbindings.XrActionsSyncInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrActiveActionSet;
import com.onemillionworlds.tamarin.openxrbindings.XrHapticActionInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrHapticBaseHeader;
import com.onemillionworlds.tamarin.openxrbindings.XrHapticVibration;
import com.onemillionworlds.tamarin.openxrbindings.XrInteractionProfileState;
import com.onemillionworlds.tamarin.openxrbindings.XrInteractionProfileSuggestedBinding;
import com.onemillionworlds.tamarin.openxrbindings.XrQuaternionf;
import com.onemillionworlds.tamarin.openxrbindings.XrSessionActionSetsAttachInfo;
import com.onemillionworlds.tamarin.openxrbindings.XrSpaceLocation;
import com.onemillionworlds.tamarin.openxrbindings.XrVector3f;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrActionType;
import com.onemillionworlds.tamarin.openxrbindings.enums.XrResult;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrAction;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrActionSet;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrInstance;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSession;
import com.onemillionworlds.tamarin.openxrbindings.handles.XrSpace;
import com.onemillionworlds.tamarin.openxrbindings.memory.ByteBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.LongBufferView;
import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryStack;
import com.onemillionworlds.tamarin.openxrbindings.memory.MemoryUtil;
import java.util.Objects;
import org.ngengine.xr.XrControllerInput;
import org.ngengine.xr.XrControllerState;

/**
 * Owns standard actions and action spaces, never the supplied session/reference space.
 */
public final class OpenXrControllerInput implements XrControllerInput, AutoCloseable {
    public static final String MICROGESTURES_EXTENSION = "XR_META_hand_tracking_microgestures";
    public static final String HAND_INTERACTION_EXTENSION = "XR_EXT_hand_interaction";
    private static final int GRIP = 0, AIM = 1, TRIGGER = 2, SQUEEZE = 3, STICK = 4, PRIMARY = 5,
            SECONDARY = 6, STICK_CLICK = 7, MENU = 8, HAPTIC = 9, SELECT = 10;
    private static final int[] BOOLEAN_ACTIONS = { PRIMARY, SECONDARY, STICK_CLICK, MENU, SELECT };
    private static final int[] BOOLEAN_MASKS = { XrControllerState.PRIMARY, XrControllerState.SECONDARY,
            XrControllerState.STICK_CLICK, XrControllerState.MENU, XrControllerState.SELECT };
    private static final String[] MICROGESTURE_PATHS = { "tap_thumb", "swipe_left", "swipe_right",
            "swipe_forward", "swipe_backward" };
    private static final int[] MICROGESTURE_MASKS = { XrControllerState.THUMB_TAP,
            XrControllerState.SWIPE_LEFT, XrControllerState.SWIPE_RIGHT, XrControllerState.SWIPE_FORWARD,
            XrControllerState.SWIPE_BACKWARD };
    private final Thread owner = Thread.currentThread();
    private final XrInstance instance;
    private final XrSession session;
    private final XrSpace referenceSpace;
    private final MemoryStack scratch = new MemoryStack().push();
    private final XrControllerState[] controllers = { new XrControllerState(), new XrControllerState() };
    private final long[] handPaths = new long[2];
    private final XrAction[] actions;
    private final boolean microgesturesEnabled;
    private final XrSpace[][] spaces = new XrSpace[2][2];
    private XrActionSet actionSet;
    private final XrActionStateGetInfo getInfo = XrActionStateGetInfo.calloc(scratch).type$Default();
    private final XrActionStateBoolean boolState = XrActionStateBoolean.calloc(scratch).type$Default();
    private final XrActionStateFloat floatState = XrActionStateFloat.calloc(scratch).type$Default();
    private final XrActionStateVector2f vectorState = XrActionStateVector2f.calloc(scratch).type$Default();
    private final XrActionStatePose poseState = XrActionStatePose.calloc(scratch).type$Default();
    private final XrSpaceLocation location = XrSpaceLocation.calloc(scratch).type$Default();
    private final XrActionsSyncInfo syncInfo = XrActionsSyncInfo.calloc(scratch).type$Default();
    private final XrHapticActionInfo hapticInfo = XrHapticActionInfo.calloc(scratch).type$Default();
    private final XrHapticVibration vibration = XrHapticVibration.calloc(scratch).type$Default();
    private final XrHapticBaseHeader hapticHeader = XrHapticBaseHeader.create(vibration.address());
    private final float[] pendingAmplitude = new float[2], pendingDuration = new float[2];
    private final boolean[] hapticPending = new boolean[2], hapticPlaying = new boolean[2];
    private volatile boolean closed;

    /**
     * Construct before the session starts; an action set can only be attached once.
     */
    public OpenXrControllerInput(XrInstance instance, XrSession session, XrSpace referenceSpace) {
        this(instance, session, referenceSpace, java.util.Collections.emptySet());
    }

    /**
     * Enables official hand microgesture actions only when both required instance
     * extensions were enabled by the host. Attach all input actions together.
     */
    public OpenXrControllerInput(XrInstance instance, XrSession session, XrSpace referenceSpace,
            java.util.Set<String> enabledExtensions) {
        this.instance = Objects.requireNonNull(instance);
        this.session = Objects.requireNonNull(session);
        this.referenceSpace = Objects.requireNonNull(referenceSpace);
        Objects.requireNonNull(enabledExtensions, "enabledExtensions");
        microgesturesEnabled = enabledExtensions.contains(MICROGESTURES_EXTENSION)
                && enabledExtensions.contains(HAND_INTERACTION_EXTENSION);
        actions = new XrAction[microgesturesEnabled ? 16 : 11];
        try (MemoryStack setup = new MemoryStack().push()) {
            for (int hand = 0; hand < 2; hand++) {
                handPaths[hand] = path(hand == LEFT ? "/user/hand/left" : "/user/hand/right", setup);
            }
            XrActionSet.HandleBuffer sets = XrActionSet.create(1, setup);
            XrResult result = XR10.xrCreateActionSet(instance,
                    XrActionSetCreateInfo.calloc(setup).type$Default()
                            .actionSetName(setup.utf8("nge_controllers", true))
                            .localizedActionSetName(setup.utf8("NGE controllers", true)),
                    sets);
            actionSet = sets.getByIndex(0);
            check(result, "xrCreateActionSet");
            String[] names = { "grip", "aim", "trigger", "squeeze", "stick", "primary", "secondary",
                    "stick_click", "menu", "haptic", "select" };
            LongBufferView subpaths = setup.callocLong(2);
            subpaths.set(0, handPaths[0]);
            subpaths.set(1, handPaths[1]);
            XrAction.HandleBuffer handle = XrAction.create(1, setup);
            for (int i = 0; i < actions.length; i++) {
                XrActionType type = i <= AIM ? XrActionType.ACTION_TYPE_POSE_INPUT
                        : i <= SQUEEZE ? XrActionType.ACTION_TYPE_FLOAT_INPUT
                                : i == STICK ? XrActionType.ACTION_TYPE_VECTOR2F_INPUT
                                        : i == HAPTIC ? XrActionType.ACTION_TYPE_VIBRATION_OUTPUT
                                                : XrActionType.ACTION_TYPE_BOOLEAN_INPUT;
                handle.set(0, 0);
                result = XR10
                        .xrCreateAction(actionSet,
                                XrActionCreateInfo.calloc(setup).type$Default()
                                        .actionName(
                                                setup.utf8(
                                                        i < names.length ? names[i]
                                                                : MICROGESTURE_PATHS[i - names.length],
                                                        true))
                                        .localizedActionName(setup.utf8(i < names.length ? names[i]
                                                : MICROGESTURE_PATHS[i - names.length], true))
                                        .actionType(type).countSubactionPaths(2)
                                        .subactionPaths(subpaths.address()),
                                handle);
                actions[i] = handle.getByIndex(0);
                check(result, "xrCreateAction");
            }
            suggest("/interaction_profiles/oculus/touch_controller", false, setup);
            suggest("/interaction_profiles/khr/simple_controller", true, setup);
            if (microgesturesEnabled) {
                XrActionSuggestedBinding.Buffer bindings = XrActionSuggestedBinding.calloc(14, setup);
                for (int hand = 0; hand < 2; hand++) {
                    for (int gesture = 0; gesture < 5; gesture++) {
                        bindings.get(hand * 5 + gesture).action(actions[11 + gesture])
                                .binding(path((hand == LEFT ? "/user/hand/left" : "/user/hand/right")
                                        + "/input/" + MICROGESTURE_PATHS[gesture] + "_meta/click", setup));
                    }
                }
                for (int hand = 0; hand < 2; hand++) {
                    for (int pose = 0; pose < 2; pose++) {
                        bindings.get(10 + hand * 2 + pose).action(actions[pose])
                                .binding(path(
                                        (hand == LEFT ? "/user/hand/left" : "/user/hand/right")
                                                + (pose == GRIP ? "/input/grip/pose" : "/input/aim/pose"),
                                        setup));
                    }
                }
                check(XR10.xrSuggestInteractionProfileBindings(instance,
                        XrInteractionProfileSuggestedBinding.calloc(setup).type$Default()
                                .interactionProfile(
                                        path("/interaction_profiles/ext/hand_interaction_ext", setup))
                                .suggestedBindings(bindings)),
                        "suggest hand microgestures");
            }
            XrSpace.HandleBuffer space = XrSpace.create(1, setup);
            for (int hand = 0; hand < 2; hand++) {
                for (int pose = 0; pose < 2; pose++) {
                    XrActionSpaceCreateInfo info = XrActionSpaceCreateInfo.calloc(setup).type$Default()
                            .action(actions[pose]).subactionPath(handPaths[hand]);
                    info.poseInActionSpace().orientation().w(1);
                    space.set(0, 0);
                    result = XR10.xrCreateActionSpace(session, info, space);
                    spaces[hand][pose] = space.getByIndex(0);
                    check(result, "xrCreateActionSpace");
                }
            }
            check(XR10.xrAttachSessionActionSets(session,
                    XrSessionActionSetsAttachInfo.calloc(setup).type$Default().actionSets(sets)),
                    "xrAttachSessionActionSets");
            XrActiveActionSet.Buffer active = XrActiveActionSet.calloc(1, scratch);
            active.get(0).actionSet(actionSet).subactionPath(0);
            syncInfo.activeActionSets(active);
            hapticInfo.action(actions[HAPTIC]);
        } catch (RuntimeException | Error error) {
            try {
                close();
            } catch (RuntimeException cleanup) {
                error.addSuppressed(cleanup);
            }
            throw error;
        }
    }

    private long path(String value, MemoryStack stack) {
        LongBufferView result = stack.callocLong(1);
        check(XR10.xrStringToPath(instance, stack.utf8(value, true), result), "xrStringToPath");
        return result.get(0);
    }

    private void suggest(String profile, boolean simple, MemoryStack stack) {
        // The runtime's reserved system button is deliberately not bound.
        int[] indices = simple ? new int[] { GRIP, AIM, SELECT, MENU, HAPTIC }
                : new int[] { GRIP, AIM, TRIGGER, SQUEEZE, STICK, PRIMARY, SECONDARY, STICK_CLICK, HAPTIC };
        String[] suffixes = simple
                ? new String[] { "/input/grip/pose", "/input/aim/pose", "/input/select/click",
                        "/input/menu/click", "/output/haptic" }
                : new String[] { "/input/grip/pose", "/input/aim/pose", "/input/trigger/value",
                        "/input/squeeze/value", "/input/thumbstick", "", "", "/input/thumbstick/click",
                        "/output/haptic" };
        int count = 2 * indices.length + (simple ? 0 : 1);
        XrActionSuggestedBinding.Buffer bindings = XrActionSuggestedBinding.calloc(count, stack);
        int offset = 0;
        for (int hand = 0; hand < 2; hand++) {
            for (int i = 0; i < indices.length; i++) {
                String suffix = suffixes[i];
                if (!simple && indices[i] == PRIMARY) {
                    suffix = hand == LEFT ? "/input/x/click" : "/input/a/click";
                }
                if (!simple && indices[i] == SECONDARY) {
                    suffix = hand == LEFT ? "/input/y/click" : "/input/b/click";
                }
                bindings.get(offset++).action(actions[indices[i]]).binding(
                        path((hand == LEFT ? "/user/hand/left" : "/user/hand/right") + suffix, stack));
            }
        }
        if (!simple) {
            bindings.get(offset).action(actions[MENU])
                    .binding(path("/user/hand/left/input/menu/click", stack));
        }
        XrResult result = XR10.xrSuggestInteractionProfileBindings(instance,
                XrInteractionProfileSuggestedBinding.calloc(stack).type$Default()
                        .interactionProfile(path(profile, stack)).suggestedBindings(bindings));
        if (result != XrResult.ERROR_PATH_UNSUPPORTED) {
            check(result, "xrSuggestInteractionProfileBindings");
        }
    }

    @Override
    public XrControllerState getController(int hand) {
        return controllers[hand];
    }

    public boolean supportsMicrogestures() {
        return microgesturesEnabled;
    }

    /**
     * Query after a profile-change event; action activity remains the tracking authority.
     */
    public String getInteractionProfile(int hand) {
        requireOwner();
        if (hand < LEFT || hand > RIGHT) {
            throw new IllegalArgumentException("Invalid controller hand");
        }
        try (MemoryStack stack = new MemoryStack().push()) {
            XrInteractionProfileState profile = XrInteractionProfileState.calloc(stack).type$Default();
            check(XR10.xrGetCurrentInteractionProfile(session, handPaths[hand], profile),
                    "xrGetCurrentInteractionProfile");
            if (profile.interactionProfile() == XR_NULL_PATH) {
                return null;
            }
            ByteBufferView text = stack.calloc(1, XR_MAX_PATH_LENGTH);
            check(XR10.xrPathToString(instance, profile.interactionProfile(), XR_MAX_PATH_LENGTH,
                    stack.callocInt(1), text), "xrPathToString");
            return MemoryUtil.memUTF8(text.address());
        }
    }

    /**
     * Called once per native frame, on the creating/render thread.
     */
    public void sync(long timeNanos, boolean focused) {
        requireOwner();
        for (XrControllerState controller : controllers) {
            controller.reset(timeNanos);
        }
        XrResult synced = XR10.xrSyncActions(session, syncInfo);
        if (!focused || synced == XrResult.SESSION_NOT_FOCUSED) {
            clear(timeNanos);
            if (synced != XrResult.SESSION_NOT_FOCUSED) {
                check(synced, "xrSyncActions");
            }
            return;
        }
        check(synced, "xrSyncActions");
        for (int hand = 0; hand < 2; hand++) {
            XrControllerState controller = controllers[hand];
            getInfo.subactionPath(handPaths[hand]);
            for (int pose = 0; pose < 2; pose++) {
                check(XR10.xrGetActionStatePose(session, getInfo.action(actions[pose]), poseState),
                        "xrGetActionStatePose");
                XrControllerState.Pose target = pose == GRIP ? controller.grip : controller.aim;
                target.active = poseState.isActive() != 0;
                if (!target.active) {
                    continue;
                }
                check(XR10.xrLocateSpace(spaces[hand][pose], referenceSpace, timeNanos, location),
                        "xrLocateSpace");
                long flags = location.locationFlags();
                target.positionValid = (flags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
                target.orientationValid = (flags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0;
                target.positionTracked = (flags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0;
                target.orientationTracked = (flags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) != 0;
                if (target.positionValid) {
                    XrVector3f p = location.pose().position$();
                    target.x = p.x();
                    target.y = p.y();
                    target.z = p.z();
                }
                if (target.orientationValid) {
                    XrQuaternionf q = location.pose().orientation();
                    target.qx = q.x();
                    target.qy = q.y();
                    target.qz = q.z();
                    target.qw = q.w();
                }
            }
            for (int i = TRIGGER; i <= SQUEEZE; i++) {
                check(XR10.xrGetActionStateFloat(session, getInfo.action(actions[i]), floatState),
                        "xrGetActionStateFloat");
                if (floatState.isActive() == 0) {
                    continue;
                }
                controller.activeControls |= i == TRIGGER ? XrControllerState.TRIGGER
                        : XrControllerState.SQUEEZE;
                if (i == TRIGGER) {
                    controller.trigger = floatState.currentState();
                } else {
                    controller.squeeze = floatState.currentState();
                }
            }
            check(XR10.xrGetActionStateVector2f(session, getInfo.action(actions[STICK]), vectorState),
                    "xrGetActionStateVector2f");
            if (vectorState.isActive() != 0) {
                controller.activeControls |= XrControllerState.STICK;
                controller.stickX = vectorState.currentState().x();
                controller.stickY = vectorState.currentState().y();
            }
            for (int i = 0; i < BOOLEAN_ACTIONS.length; i++) {
                check(XR10.xrGetActionStateBoolean(session, getInfo.action(actions[BOOLEAN_ACTIONS[i]]),
                        boolState), "xrGetActionStateBoolean");
                if (boolState.isActive() == 0) {
                    continue;
                }
                controller.activeControls |= BOOLEAN_MASKS[i];
                boolean pressed = boolState.currentState() != 0;
                switch (BOOLEAN_ACTIONS[i]) {
                    case PRIMARY:
                        controller.primary = pressed;
                        break;
                    case SECONDARY:
                        controller.secondary = pressed;
                        break;
                    case STICK_CLICK:
                        controller.stickClick = pressed;
                        break;
                    case MENU:
                        controller.menu = pressed;
                        break;
                    case SELECT:
                        controller.select = pressed;
                        break;
                    default:
                        throw new AssertionError();
                }
            }
            if (microgesturesEnabled) {
                for (int gesture = 0; gesture < 5; gesture++) {
                    check(XR10.xrGetActionStateBoolean(session, getInfo.action(actions[11 + gesture]),
                            boolState), "hand microgesture state");
                    if (boolState.isActive() == 0) {
                        continue;
                    }
                    controller.microgesturesActive = true;
                    if (boolState.currentState() != 0 && boolState.changedSinceLastSync() != 0) {
                        controller.microgestures |= MICROGESTURE_MASKS[gesture];
                    }
                }
            }
            synchronized (this) {
                if (hapticPending[hand]) {
                    hapticPending[hand] = false;
                    hapticInfo.subactionPath(handPaths[hand]);
                    float amplitude = pendingAmplitude[hand], duration = pendingDuration[hand];
                    XrResult result;
                    // Fill before submission, including the standard continuous-rumble sentinel.
                    if (amplitude != 0 && duration != 0) {
                        vibration.amplitude(amplitude).frequency(XR_FREQUENCY_UNSPECIFIED)
                                .duration(duration == Float.POSITIVE_INFINITY ? XR_INFINITE_DURATION
                                        : Math.max(1, Math.min(XR_INFINITE_DURATION - 1,
                                                (long) (duration * 1_000_000_000d))));
                        result = XR10.xrApplyHapticFeedback(session, hapticInfo, hapticHeader);
                    } else {
                        result = XR10.xrStopHapticFeedback(session, hapticInfo);
                    }
                    if (result != XrResult.SESSION_NOT_FOCUSED) {
                        check(result, "controller haptics");
                    }
                    hapticPlaying[hand] = result == XrResult.SUCCESS && amplitude != 0 && duration != 0;
                }
            }
        }
    }

    /**
     * Suspend input/feedback without syncing actions on a non-running session.
     */
    public synchronized void clear(long timeNanos) {
        requireOwner();
        for (int hand = 0; hand < 2; hand++) {
            controllers[hand].reset(timeNanos);
            hapticPending[hand] = false;
            if (hapticPlaying[hand]) {
                XR10.xrStopHapticFeedback(session, hapticInfo.subactionPath(handPaths[hand]));
            }
            hapticPlaying[hand] = false;
        }
    }

    @Override
    public synchronized void requestHaptic(int hand, float amplitude, float durationSeconds) {
        if (hand < LEFT || hand > RIGHT || !Float.isFinite(amplitude) || Float.isNaN(durationSeconds)
                || durationSeconds < 0) {
            throw new IllegalArgumentException("Invalid controller haptic request");
        }
        if (closed) {
            return;
        }
        pendingAmplitude[hand] = Math.max(0, Math.min(1, amplitude));
        pendingDuration[hand] = durationSeconds;
        hapticPending[hand] = true;
    }

    private void requireOwner() {
        if (Thread.currentThread() != owner || closed) {
            throw new IllegalStateException("Use live controller actions on their render thread");
        }
    }

    private static void check(XrResult result, String operation) {
        if (result != XrResult.SUCCESS) {
            throw new IllegalStateException(operation + ": " + result);
        }
    }

    @Override
    public void close() {
        if (closed) {
            return;
        }
        requireOwner();
        clear(0);
        closed = true;
        for (int hand = 0; hand < 2; hand++) {
            for (int pose = 0; pose < 2; pose++) {
                if (spaces[hand][pose] != null && spaces[hand][pose].getRawHandle() != 0) {
                    XR10.xrDestroySpace(spaces[hand][pose]);
                }
            }
        }
        if (actionSet != null && actionSet.getRawHandle() != 0) {
            XR10.xrDestroyActionSet(actionSet);
        }
        scratch.close();
    }
}
