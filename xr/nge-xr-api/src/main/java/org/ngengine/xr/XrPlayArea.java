package org.ngengine.xr;

/**
 * Runtime-reported unobstructed STAGE rectangle in metres. Pose is relative to
 * the session's tracking space. This is not the Guardian polygon or a safety guarantee.
 */
public final class XrPlayArea {
    public float width;
    public float depth;
    public float x;
    public float y;
    public float z;
    public float qx;
    public float qy;
    public float qz;
    public float qw = 1;
}
