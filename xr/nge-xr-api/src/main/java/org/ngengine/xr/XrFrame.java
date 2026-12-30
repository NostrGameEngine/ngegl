package org.ngengine.xr;

/**
 * Reused by a session. Do not retain its views across frames. Times are nanoseconds.
 */
public final class XrFrame {
    private final XrView[] views;
    private int viewCount;
    public long predictedDisplayTime;
    public long predictedDisplayPeriod;
    public boolean shouldRender;
    public boolean positionValid;
    public boolean orientationValid;
    public boolean positionTracked;
    public boolean orientationTracked;

    public XrFrame(int viewCapacity) {
        if (viewCapacity < 1) {
            throw new IllegalArgumentException("XR requires at least one view");
        }
        views = new XrView[viewCapacity];
        for (int i = 0; i < views.length; i++) {
            views[i] = new XrView();
        }
    }

    public int getViewCount() {
        return viewCount;
    }

    public int getViewCapacity() {
        return views.length;
    }

    public void setViewCount(int count) {
        if (count < 0 || count > views.length) {
            throw new IllegalArgumentException("Invalid XR view count: " + count);
        }
        viewCount = count;
    }

    public XrView getView(int index) {
        if (index < 0 || index >= viewCount) {
            throw new IndexOutOfBoundsException("Inactive XR view: " + index);
        }
        return views[index];
    }

    public void reset() {
        viewCount = 0;
        predictedDisplayTime = predictedDisplayPeriod = 0;
        shouldRender = positionValid = orientationValid = positionTracked = orientationTracked = false;
        for (XrView view : views) {
            view.nativeImage = 0;
            view.viewportX = view.viewportY = 0;
        }
    }
}
