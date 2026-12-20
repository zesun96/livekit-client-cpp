package io.livekit.client;

import android.view.Surface;

/**
 * Output surface for a user-authorized MediaProjection virtual display.
 * Create it at the virtual display size, pass surface() to createVirtualDisplay,
 * then open VideoSource.createScreen(sourceId()). Release the virtual display
 * and the video source before closing this object.
 */
public final class AndroidScreenSurface implements AutoCloseable {
    static { System.loadLibrary("livekitclient"); }
    private final long id;
    private final Surface surface;
    private boolean closed;

    public AndroidScreenSurface(int width, int height) {
        id = allocate(width, height);
        if (id == 0) throw new IllegalArgumentException("Unable to allocate screen surface");
        surface = surfaceFor(id);
        if (surface == null) {
            release(id);
            throw new IllegalStateException("No native window");
        }
    }
    public Surface surface() { return surface; }
    public String sourceId() { return "android-display:" + id; }
    @Override public synchronized void close() {
        if (closed) return;
        closed = true;
        surface.release();
        release(id);
    }
    private static native long allocate(int width, int height);
    private static native Surface surfaceFor(long id);
    private static native void release(long id);
}
