package io.livekit.client;

public final class AndroidSmoke {
    private static native boolean hasFrame(long source);
    public static void main(String[] args) throws Exception {
        if (args.length != 1 || !args[0].equals(Room.version())) throw new AssertionError(Room.version());
        try (Room room = new Room()) {
            System.out.println("Android JNI " + Room.version() + " state=" + room.state());
        }
        System.loadLibrary("framecheck");
        try (AndroidScreenSurface surface = new AndroidScreenSurface(320, 240)) {
            if (!surface.surface().isValid()) throw new AssertionError("Surface");
            if (MediaDevices.listScreenSources().size() != 1) throw new AssertionError("source");
            try (VideoSource source = VideoSource.createScreen(surface.sourceId())) {
                if (!source.isCapturing()) throw new AssertionError("capture not started");
                if (hasFrame(source.handle())) throw new AssertionError("Unexpected initial frame");
                android.graphics.Canvas canvas = surface.surface().lockCanvas(null);
                canvas.drawColor(0xff2266cc);
                surface.surface().unlockCanvasAndPost(canvas);
                for (int i = 0; i < 60 && !hasFrame(source.handle()); i++) Thread.sleep(50);
                if (!hasFrame(source.handle())) throw new AssertionError("Surface frame not received");
                System.out.println("SDK received Surface frame 320x240");
                source.stopCapture();
                if (source.isCapturing()) throw new AssertionError("capture not stopped");
            }
        }
        if (!MediaDevices.listScreenSources().isEmpty()) throw new AssertionError("release");
        System.out.println("Surface lifecycle OK");
    }
}
