# LiveKit Client Android

The experimental Android build of 0.9.0 contains arm64-v8a and x86_64 libraries built with NDK r29 for API 26.
The WebRTC build provides VP8 and AV1 video encoding and decoding. H.264 and VP9 are disabled.

See [Building from source](BUILDING.md) in the SDK repository for the Linux build and offline checks.

## Android app

Copy livekit-client-0.9.0.aar into the app module's libs directory.
Use Java 17 with a recent Android Gradle plugin and enable core library desugaring
on older Android versions. The Java API uses records and Java collection factories.
Use an Android 13 (API 33) x86_64 emulator for offline tests.
In the app module's build.gradle.kts add the following dependency.

    dependencies {
        implementation(files("libs/livekit-client-0.9.0.aar"))
    }

The AAR includes the Java API, JNI bridge, native SDK and libc++_shared.so.
Avoid packaging a second copy of these libraries from the native archive.
The Java entry point is io.livekit.client.Room. Call Room.version() to check loading.
Camera and microphone users must declare CAMERA and RECORD_AUDIO as needed in the
application manifest and obtain runtime permission before opening the corresponding device.

To share a display, request MediaProjection consent in the host app. Manage the
foreground service and the MediaProjection callback according to the target Android version.
Create AndroidScreenSurface(width, height) and pass its surface() to the virtual display.
Open VideoSource.createScreen(surface.sourceId()). Release the display and the source
before closing AndroidScreenSurface. The SDK does not start a system projection by itself.

## CMake

Extract livekit-client-cpp-0.9.0-android.zip. Pass the absolute path to the extracted
ABI directory as SDK_ABI_DIR. Use ANDROID_STL=c++_shared and C++20.

    set(LiveKitClient_DIR "${SDK_ABI_DIR}/lib/cmake/LiveKitClient")
    find_package(LiveKitClient CONFIG REQUIRED)
    target_link_libraries(your_target PRIVATE LiveKitClient::livekitclient)

Package liblivekitclient.so and the matching libc++_shared.so with the app.
Java consumers also need liblivekitclient_java.so and the Java classes provided by the AAR.
