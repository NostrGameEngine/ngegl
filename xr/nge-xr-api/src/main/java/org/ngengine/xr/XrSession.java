package org.ngengine.xr;

/**
 * Render-thread API shared by native OpenXR and browser-paced WebXR sessions.
 */
public interface XrSession extends AutoCloseable {
    /**
     * Optional GPU reconstruction on the session's graphics thread. The four names
     * identify single-sampled 2D textures. Output has the runtime eye size.
     * Motion is current minus previous NDC, jitter is in pixels with +Y up.
     */
    interface TemporalUpscaler {
        boolean scale(int eye, int color, int depth, int motion, int output, int width, int height,
                float jitterX, float jitterY, float milliseconds, float nearPlane, float farPlane,
                float verticalFov, float sharpness, boolean reset);
    }

    default TemporalUpscaler getTemporalUpscaler() {
        return null;
    }

    /**
     * Keep the scene graph compositor-controlled even during spatial fallback.
     */
    default boolean managesSceneReconstruction() {
        return getTemporalUpscaler() != null;
    }

    /**
     * Increases when a runtime recenter or room-origin change takes effect. Read on the render thread.
     */
    default long getReferenceSpaceRevision() {
        return 0;
    }

    /**
     * Copies currently valid room bounds and their pose. False means unavailable,
     * not necessarily stationary mode. Call on the render thread during a valid frame.
     */
    default boolean getPlayArea(XrPlayArea store) {
        return false;
    }

    default boolean supportsCompositionSurface(XrCompositionSurface.Shape shape) {
        return false;
    }

    /**
     * Optional native surfaces. Unsupported shapes must be rejected explicitly.
     */
    default XrCompositionSurface createCompositionSurface(XrCompositionSurface.Shape shape, int width,
            int height) {
        throw new UnsupportedOperationException("Native composition surfaces are unavailable");
    }

    /**
     * Requests final compositor sharpening/reconstruction. Null disables it;
     * unsupported modes remain available to the engine's shader fallback instead.
     */
    default void configureSharpening(String sharpening) {}

    default boolean usesNativeSharpening() {
        return false;
    }

    /**
     * Optional compositor reconstruction. False means the session cannot enable
     * the requested feature; applications must retain their ordinary pipeline.
     */
    default boolean setSpaceWarpEnabled(boolean enabled) {
        return false;
    }

    default XrSpaceWarpFrame getSpaceWarpFrame() {
        return null;
    }

    default boolean isSpaceWarpActive() {
        return false;
    }

    /**
     * Requests room passthrough on the render thread; native changes apply before the next frame.
     */
    default boolean setPassthroughEnabled(boolean enabled) {
        return false;
    }

    default boolean isPassthroughActive() {
        return false;
    }

    /**
     * Enables depth-tested native surfaces when supported. Configure between frames.
     */
    default boolean setDepthCompositionEnabled(boolean enabled) {
        return false;
    }

    default boolean supportsCompositionDepthTest() {
        return false;
    }

    default void setPrimaryProjectionOrder(int order) {}

    default XrDepthFrame getDepthFrame() {
        return null;
    }

    enum State {
        UNKNOWN, IDLE, READY, SYNCHRONIZED, VISIBLE, FOCUSED, STOPPING, LOSS_PENDING, EXITING
    }

    XrCapabilities getCapabilities();

    State getState();

    void pollEvents();

    /**
     * Returns null when the session is not running. Every returned frame must be ended.
     */
    XrFrame beginFrame();

    /**
     * Releases borrowed images and submits the frame; false submits no projection layer.
     */
    void endFrame(boolean rendered);

    /**
     * Ends a valid frame whose independent surfaces may be ready without a scene
     * projection. Sessions without separate surfaces retain ordinary behavior.
     */
    default void endFrame(boolean rendered, boolean projectionRendered) {
        endFrame(rendered && projectionRendered);
    }

    @Override
    void close();
}
