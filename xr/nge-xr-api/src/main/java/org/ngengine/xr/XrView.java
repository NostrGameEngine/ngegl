package org.ngengine.xr;

/**
 * Reused view data in OpenXR coordinates: metres, right-handed, forward -Z, FOV in radians.
 */
public final class XrView {
    public float x;
    public float y;
    public float z;
    public float qx;
    public float qy;
    public float qz;
    public float qw = 1f;
    public float angleLeft;
    public float angleRight;
    public float angleUp;
    public float angleDown;
    public int width;
    public int height;
    /**
     * Origin within a shared framebuffer (WebXR base layers); native array layers normally use zero.
     */
    public int viewportX;
    public int viewportY;
    /**
     * Optional logical dimensions supplied by the host; zero means native physical pixels.
     */
    public int logicalWidth;
    public int logicalHeight;
    public int arrayLayer;
    /**
     * Borrowed graphics image; only valid between beginFrame and endFrame.
     */
    public long nativeImage;
}
