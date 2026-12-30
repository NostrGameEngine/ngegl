package org.ngengine.xr;

/**
 * Borrowed projection depth, matching the color swapchain's dimensions and eye indices.
 * The renderer sets rendered only after exporting depth with the submitted projection.
 */
public final class XrDepthFrame {
    public final int width;
    public final int height;
    public final int viewCount;
    public long image;
    public final float[] nearZ;
    public final float[] farZ;
    public boolean rendered;

    public XrDepthFrame(int width, int height, int views) {
        if (width < 1 || height < 1 || views < 1) {
            throw new IllegalArgumentException("Invalid depth dimensions");
        }
        this.width = width;
        this.height = height;
        viewCount = views;
        nearZ = new float[views];
        farZ = new float[views];
    }
}
