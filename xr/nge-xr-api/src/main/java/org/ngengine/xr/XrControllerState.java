package org.ngengine.xr;

/**
 * Mutable, allocation-free snapshot in the session's reference space (metres).
 */
public final class XrControllerState {
    public static final int TRIGGER = 1;
    public static final int SQUEEZE = 2;
    public static final int STICK = 4;
    public static final int PRIMARY = 8;
    public static final int SECONDARY = 16;
    public static final int STICK_CLICK = 32;
    public static final int MENU = 64;
    public static final int SELECT = 128;
    public static final int THUMB_TAP = 1;
    public static final int SWIPE_LEFT = 2;
    public static final int SWIPE_RIGHT = 4;
    public static final int SWIPE_FORWARD = 8;
    public static final int SWIPE_BACKWARD = 16;
    public final Pose grip = new Pose();
    public final Pose aim = new Pose();
    public long timeNanos;
    public int activeControls;
    /**
     * Discrete hand microgesture events for this sync only; zero after reset.
     * Activity is separate from controller pose availability.
     */
    public int microgestures;
    public boolean microgesturesActive;
    public float trigger;
    public float squeeze;
    public float stickX;
    public float stickY;
    public boolean primary;
    public boolean secondary;
    public boolean stickClick;
    public boolean menu;
    public boolean select;

    public static final class Pose {
        public float x;
        public float y;
        public float z;
        public float qx;
        public float qy;
        public float qz;
        public float qw = 1;
        public boolean active;
        public boolean positionValid;
        public boolean orientationValid;
        public boolean positionTracked;
        public boolean orientationTracked;

        public void reset() {
            x = y = z = qx = qy = qz = 0;
            qw = 1;
            active = positionValid = orientationValid = positionTracked = orientationTracked = false;
        }
    }

    public void reset(long timeNanos) {
        this.timeNanos = timeNanos;
        activeControls = 0;
        microgestures = 0;
        microgesturesActive = false;
        trigger = squeeze = stickX = stickY = 0;
        primary = secondary = stickClick = menu = select = false;
        grip.reset();
        aim.reset();
    }
}
