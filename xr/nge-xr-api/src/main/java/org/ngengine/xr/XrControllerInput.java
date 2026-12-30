package org.ngengine.xr;

/**
 * Standard controller snapshots, shared by native and browser adapters.
 */
public interface XrControllerInput {
    int LEFT = 0;
    int RIGHT = 1;

    /**
     * Reused snapshot, read on the session thread. Inactive controls are neutral, not stale.
     */
    XrControllerState getController(int hand);

    /**
     * Zero amplitude stops feedback; positive infinity requests continuous feedback.
     */
    void requestHaptic(int hand, float amplitude, float durationSeconds);
}
