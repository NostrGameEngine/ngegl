package org.ngengine.xr;

/**
 * Borrowed, acquired images for native frame synthesis. Motion is current minus
 * previous NDC XYZ, without raster jitter; depth uses the matching projection.
 */
public final class XrSpaceWarpFrame {
    public long motionImage;
    public long depthImage;
    public int width;
    public int height;
    public int viewCount;
    public final float[] nearZ;
    public final float[] farZ;
    public float deltaX;
    public float deltaY;
    public float deltaZ;
    public float deltaQx;
    public float deltaQy;
    public float deltaQz;
    public float deltaQw = 1;
    /**
     * Set only after every required geometry output has been rendered.
     */
    public boolean rendered;

    public XrSpaceWarpFrame(int views) {
        if (views < 1) {
            throw new IllegalArgumentException("Views must be positive");
        }
        nearZ = new float[views];
        farZ = new float[views];
    }
}
