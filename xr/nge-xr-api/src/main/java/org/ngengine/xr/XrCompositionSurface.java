package org.ngengine.xr;

/**
 * A compositor surface, independent of the primary projection. Images are
 * borrowed until endFrame; only a successfully rendered image may be submitted.
 */
public abstract class XrCompositionSurface implements AutoCloseable {
    public enum Shape {
        PROJECTION, QUAD, CYLINDER
    }

    public final Shape shape;
    public final int pixelWidth;
    public final int pixelHeight;
    public final long nativeFormat;
    public float x;
    public float y;
    public float z;
    public float qx;
    public float qy;
    public float qz;
    public float qw = 1;
    public float width = .7f;
    public float height = .5f;
    public float radius = .9f;
    public float centralAngle = 1.5f;
    public int sourceX;
    public int sourceY;
    public int sourceWidth;
    public int sourceHeight;
    public int order;
    public boolean headLocked = true;
    public boolean rendered;
    public boolean depthTest;
    public boolean depthWrite;
    public String superResolution = "Normal";
    public String sharpening = "Quality";
    // UV footprint at presentation resolution for shader-only native-panel filtering.
    // Zero lets projected geometry derive its exact footprint in the fragment shader.
    public float filterUPerPixel;
    public float filterVPerPixel;

    protected XrCompositionSurface(Shape shape, int width, int height, long nativeFormat) {
        this.shape = java.util.Objects.requireNonNull(shape);
        if (width < 1 || height < 1) {
            throw new IllegalArgumentException("Invalid surface dimensions");
        }
        pixelWidth = sourceWidth = width;
        pixelHeight = sourceHeight = height;
        this.nativeFormat = nativeFormat;
    }

    /**
     * Acquires and waits for one image during a live projection frame.
     * The session releases it on every endFrame path, including cancellation.
     */
    public abstract long acquireImage();

    /**
     * Optional synthesis images owned by this projection, acquired with its color.
     */
    public XrSpaceWarpFrame getSpaceWarpFrame() {
        return null;
    }

    public XrDepthFrame getDepthFrame() {
        return null;
    }

    /**
     * Acquired projection poses/FOVs, initialized from tracking and editable by
     * the renderer. Null on mono surfaces or outside an acquired frame.
     */
    public XrFrame getProjectionFrame() {
        return null;
    }

    @Override
    public abstract void close();
}
