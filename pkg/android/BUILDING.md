# Building the Android SDK

Use a Linux x86-64 host with Git, Bash, curl, tar, xz, unzip, CMake, Ninja,
Python 3.10+, a JDK 17 installation, protoc 3.21.12, Android NDK r29 and an
Android SDK platform. Install the host protobuf compiler with its matching
standard .proto definitions. The NDK supplies Clang and the LLVM binary tools.

Check out [media-capture](https://github.com/zesun96/media-capture) beside
`livekit-client-cpp`. Run these commands from their common parent in a fresh
workspace. Set the paths to your installations.

```sh
export JAVA_HOME=/opt/jdk-17
export ANDROID_SDK_ROOT=/opt/android-sdk
export ANDROID_NDK_HOME="$ANDROID_SDK_ROOT/ndk/29.0.14206865"
export ANDROID_JAR="$ANDROID_SDK_ROOT/platforms/android-35/android.jar"
export PATH="$JAVA_HOME/bin:$PATH"
bash livekit-client-cpp/pkg/android/prepare.sh
bash livekit-client-cpp/pkg/android/build.sh arm64-v8a
bash livekit-client-cpp/pkg/android/build.sh x86_64
python3 livekit-client-cpp/pkg/android/package.py
(cd android-out && sha256sum -c SHA256SUMS)
```

The preparation script verifies downloaded archives and reuses existing
source directories under `.build/deps` and `.build/android/deps`. Use a new
workspace when changing dependency revisions or the NDK. For offline builds,
place the pinned archives in `.build/android/archives` before running the
script. Set `JOBS` to limit concurrent compilation.

The build uses the WebRTC Android binaries from `webrtc-b9233c3-2`, static
protobuf, libwebsockets and mbedTLS. Each ABI has its own build directory
and installation prefix. `android-out/<abi>` contains the CMake package.
The packaging step builds Java classes, validates C and JNI exports, verifies
ELF load alignment and writes the AAR, native ZIP and checksums to
`android-out/`. See the Android README for app setup.

## Offline checks

Use a disposable Android 13 x86_64 emulator with no camera or microphone.
Set `ANDROID_SERIAL` explicitly to that emulator. The smoke test checks the
C and C++ consumers, the Java version and room state, and a synthetic
320 × 240 frame written to a private Surface. It does not join a room or
request screen capture.

```sh
export ANDROID_SERIAL=emulator-5554
bash livekit-client-cpp/pkg/android/tests/run-emulator.sh
```
