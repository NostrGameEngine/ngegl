package org.ngengine.xr;

/**
 * Optional features are queried independently; WebXR does not restrict native XR.
 */
public enum XrFeature {
    HAND_TRACKING,
    PASSTHROUGH,
    ENVIRONMENT_DEPTH,
    SCENE_MESH,
    ANCHORS,
    HIT_TEST,
    CAMERA_ACCESS,
    HAPTICS,
    EYE_TRACKING,
    MULTIVIEW
}
