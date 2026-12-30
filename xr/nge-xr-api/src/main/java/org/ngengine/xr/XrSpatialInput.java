package org.ngengine.xr;

/**
 * Optional AR hit-test data. Results are reused and valid only during the current frame.
 */
public interface XrSpatialInput {
    int getHitCount();

    XrControllerState.Pose getHit(int index);
}
