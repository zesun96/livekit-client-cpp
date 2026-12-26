# livekit-client-cpp-sdk

A C++20 client SDK for [LiveKit](https://livekit.io/), with a native C++ API and a stable C ABI.

## Platform status

| Platform | Status |
| --- | --- |
| Microsoft Windows | Supported; prebuilt DLLs guarantee the C ABI only |
| GNU/Linux | x86-64 source builds with GCC and X11 |
| Apple macOS | Experimental [arm64 static SDK](docs/APPLE.md), macOS 13+ |
| iOS | Experimental [arm64 device and simulator builds](docs/APPLE.md), iOS 16+ |
| Android | Experimental [NDK and Java builds](pkg/android/README.md) for arm64-v8a and x86_64, API 26+ |

> [!IMPORTANT]
> **Windows DLL ABI:** The stable binary boundary of the prebuilt Windows DLL package is the C API
> in `livekit/capi/livekit.h`. The native C++ API exposes STL and compiler-specific types and is not
> a stable DLL ABI, even when the SDK and application both use the dynamic MSVC runtime (`/MD` or
> `/MDd`). Use the C ABI for independently built applications. Native C++ DLL consumers must use an
> exactly matching MSVC toolset, runtime, build configuration, iterator-debug level, and dependency
> set; building the SDK and application together from source remains the safest C++ option.

## Highlights

- Room signaling, participant state, track publication, subscriptions, and lifecycle events.
- Signal resume, ICE restart, full-reconnect fallback, dynamic token sources, room migration, and
  configurable retry policy.
- PCM audio and multi-format video publishing (RGBA, ABGR, ARGB, BGRA, RGB24, I420/I420A,
  I422, I444, I010, and NV12) with VP8, VP9, H264, and AV1 transport.
- Bounded pull-based `AudioStream` and `VideoStream` readers alongside remote-frame callbacks.
- Per-track remote recording to PCM WAV, H264/H265 Annex-B, or VP8/VP9/AV1 IVF files.
- End-to-end video frame metadata with timestamps, frame IDs, and application bytes.
- Native microphone, camera, monitor, window, system-audio capture, and remote-audio playback.
- WebRTC AEC, AGC, and noise suppression for native microphone capture.
- Reliable/lossy data, DataTrack schemas, DataStreams, chat, transcription, metrics, SIP DTMF,
  file transfer, and participant RPC.
- Media and data E2EE with key rotation, ratcheting, reconnect recovery, and C API coverage.
- RTC statistics, bounded DataChannel backpressure, simulcast/dynacast, SVC, and backup codecs.
- A stable C ABI based on opaque handles, explicit ownership, callbacks, and structured errors.
- Application-owned logging sinks with independent LiveKit, WebRTC, and WebSocket levels.
- Optional Perfetto/Chrome Trace compatible lifecycle, signaling, transport, track, data, RPC, and
  E2EE tracing through C++ and C APIs.

See [SDK features](docs/FEATURES.md) for capability boundaries and advanced behavior.

## Quick start

For Android, follow the [Android build and packaging guide](pkg/android/BUILDING.md).

Run desktop commands from the SDK repository root. Windows and Linux use C++20, CMake, a matching
libwebrtc package, and the [media-capture](https://github.com/zesun96/media-capture) source tree
checked out at `../media-capture`. Set `MEDIA_CAPTURE_ROOT` to use another location.
On Windows, use media-capture `93c34d0` or later so the Media Foundation backend can
select the requested native resolution before conversion and shut down cleanly after a read failure.

### GNU/Linux x86-64

The Release build was tested on Ubuntu 26.10 with GCC 15, Protobuf 3.21.12, and
`media-capture` revision `e169796`. Use matching versions of `protoc` and `libprotobuf`.
On Linux and Windows, call `livekit::core::EnumerateCameraModes(device_id)` with a video
input ID from `EnumerateMediaDevices()` to obtain resolution, FPS and pixel format combinations.
For 1280x720 at 30 FPS, prefer a device offering MJPG at that rate. Raw YUYV modes can have
lower frame rates. Unsupported backends return an empty list.

For hotplug handling, keep a `MediaDeviceMonitor` on a worker timer. When `Poll()` returns true,
read `Devices()` to update selectors and check active IDs. The application decides whether to
switch to the new default or stop a disconnected input.

On Wayland, start the `portal:desktop` source only after the user requests sharing.
The system picker selects a screen or window. Wait for the first frame before publishing.
The source reports zero dimensions before selection. Use `-DMEDIA_CAPTURE_WAYLAND=OFF`
for X11-only builds without the desktop portal and GStreamer development packages.

Install the build tools and development libraries on Ubuntu with the following command.

```bash
sudo apt install build-essential binutils cmake ninja-build git curl unzip pkg-config \
  protobuf-compiler libprotobuf-dev libwebsockets-dev libuv1-dev libssl-dev libcap-dev zlib1g-dev \
  libportal-dev libgstreamer-plugins-base1.0-dev gstreamer1.0-pipewire \
  libjpeg-dev libasound2-dev libpulse-dev libx11-dev libxext-dev libxfixes-dev libxtst-dev libxinerama-dev
```

Download and verify the [H264-enabled WebRTC package for Linux x64](https://github.com/livekit/rust-sdks/releases/tag/webrtc-b9233c3-2).
If you already have this package, set `LIBWEBRTC_ROOT` in the CMake command to the directory containing
`include/` and `lib/libwebrtc.a`.

```bash
mkdir -p out/deps
archive=out/deps/webrtc-linux-x64-release.zip
sha256=7beecb1da2357e33275e2636492ef5fe5153ab41fd397f4b80cd533e043e4d05
curl -fL -o "$archive" \
  https://github.com/livekit/rust-sdks/releases/download/webrtc-b9233c3-2/webrtc-linux-x64-release.zip &&
  echo "$sha256  $archive" | sha256sum -c - &&
  unzip -q "$archive" -d out/deps
```

Build the shared library, run the unit tests, and install it under the current user's home directory.

```bash
build=out/build/linux-x64-release
cmake -S . -B "$build" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local" -DCMAKE_INSTALL_LIBDIR=lib \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
  -DLIBWEBRTC_ROOT="$PWD/out/deps/linux-x64-release" -DLIBWEBRTC_USE_H264=ON \
  -DMEDIA_CAPTURE_ROOT="$PWD/../media-capture" -DBUILD_SHARED_LIBS=ON \
  -DBUILD_EXAMPLES=OFF -DBUILD_TEST=ON -DBUILD_FUNCTIONAL_TESTS=ON \
  -DBUILD_INTEGRATION_TESTS=OFF
cmake --build "$build" --parallel 4
ctest --test-dir "$build" -L unit --output-on-failure
cmake --install "$build"
```

Run `ctest --test-dir "$build" -L functional --output-on-failure` in a session with a working
X11 or XWayland display. The screen-source tests enumerate monitors and windows through X11.

The installation provides `~/.local/lib/liblivekitclient.so` and headers under
`~/.local/include/livekit`. Configure a consumer with `-DCMAKE_PREFIX_PATH="$HOME/.local"`,
call `find_package(LiveKitClient CONFIG REQUIRED)`, and link `LiveKitClient::livekitclient`.

### Windows x64

The Windows build uses Visual Studio 2022 (`v143`) and vcpkg.
Build the required `/MD` Release and `/MDd` Debug libwebrtc packages with
[`zesun96/webrtc-build`](https://github.com/zesun96/webrtc-build):

```powershell
git clone --branch build https://github.com/zesun96/webrtc-build.git
Push-Location webrtc-build\build
.\build_windows.cmd release x64 h264 dynamic
.\build_windows.cmd debug x64 h264 dynamic
Pop-Location
```

The commands keep libwebrtc monolithic while selecting the dynamic MSVC runtime; they do not use
WebRTC component mode.

```powershell
cmake -S . -B out/build/vs2022-x64-release `
  -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_OVERLAY_TRIPLETS="$PWD/cmake/triplets" `
  -DVCPKG_TARGET_TRIPLET=x64-windows-static-md `
  -DLIBWEBRTC_ROOT=C:/path/to/webrtc-build/build/_package/windows_x86_64/release-md/webrtc `
  -DMEDIA_CAPTURE_ROOT=C:/path/to/media-capture `
  -DBUILD_EXAMPLES=ON -DBUILD_TEST=ON -DBUILD_FUNCTIONAL_TESTS=ON

cmake --build out/build/vs2022-x64-release --config Release --parallel
ctest --test-dir out/build/vs2022-x64-release -C Release --output-on-failure
```

H264 is enabled by default, so the selected libwebrtc package must include H264 support. Pass
`-DLIBWEBRTC_USE_H264=OFF` only when intentionally using a package built without H264.

`LKC_MSVC_RUNTIME=dynamic` is the default. Use the `x64-windows-static-md` overlay triplet plus a
matching `/MD` or `/MDd` libwebrtc package. Set `-DLKC_MSVC_RUNTIME=static` explicitly only for a
fully matched `/MT` or `/MTd` source build.

For dependency choices, source builds, runtime requirements, and a complete local command,
see [Building from source](docs/BUILDING.md).

## Consuming the Windows DLL package

The default Windows SDK is identified as `windows-x64-v143-md-dll`. Its ZIP contains Release and
Debug DLLs, matching import libraries, the Debug PDB, headers, runtime dependencies, and an
imported CMake target. Prebuilt-DLL applications should use the stable C ABI:

```c
#include <livekit/capi/livekit.h>
```

Link the application to the imported target:

```cmake
find_package(LiveKitClient CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE LiveKitClient::livekitclient)
```

The target selects `livekitclient.dll` or `livekitclientd.dll` for the active configuration.
Deploy it together with the configuration-matching `websockets.dll`.

Although the DLL contains exported native C++ symbols, they are not a supported stable ABI. Do not
rely on them across MSVC toolset, runtime, Debug/Release, compiler-option, or dependency changes.
Native C++ consumers should build and statically link the SDK from source with a completely matching
configuration. Static builds are not included in the prebuilt Windows package.

See [Windows SDK packaging and deployment](docs/WINDOWS_SDK_PACKAGING.md) for packaging,
installation, runtime layout, and installed-package consumer checks.

## Documentation

| Topic | Document |
| --- | --- |
| Documentation index | [Documentation index](docs/README.md) |
| Current implementation route | [Implementation roadmap](docs/ROADMAP.md) |
| Dependencies and source builds | [Building from source](docs/BUILDING.md) |
| Generated C and C++ API reference | [API reference build](docs/API_REFERENCE.md) |
| Formatting, static analysis, and memory checks | [Engineering quality gates](docs/QUALITY_GATES.md) |
| Capability details and API behavior | [SDK features](docs/FEATURES.md) |
| Video frame metadata | [Frame metadata](docs/FRAME_METADATA.md) / [Chinese](docs/FRAME_METADATA_zh.md) |
| Integration matrix and recorded acceptance results | [Integration testing](docs/integration.md) |
| Reliability, soak, and weak-network procedures | [Reliability testing](docs/RELIABILITY_TESTING.md) |
| Windows DLL packaging and deployment | [Windows SDK packaging](docs/WINDOWS_SDK_PACKAGING.md) |
| Media devices, playback, and audio processing | [Media device design](docs/design/media-device-design.md) |
| Per-track remote recording | [Remote track recording](docs/RECORDING.md) |
| E2EE design and interoperability | [E2EE](docs/E2EE.md) / [Chinese](docs/E2EE_zh.md) |
| Executable examples | [Examples guide](https://github.com/zesun96/livekit-client-cpp/tree/main/examples) |

## Tests

Tests use a checksum-pinned GoogleTest source archive:

- `unit`: deterministic utilities without a LiveKit server and normally without libwebrtc linkage.
- `functional`: local public API, media processing, and lifecycle behavior.
- `integration`: opt-in tests against a real LiveKit server.

```powershell
ctest --test-dir <build-directory> -C Release -L unit --output-on-failure
ctest --test-dir <build-directory> -C Release -L functional --output-on-failure
```

Integration tests require short-lived credentials and may restart a server, alter loopback network
traffic, run for hours, or open physical media devices. Use the documented harness instead of
including them in ordinary test runs. The commands, safety boundaries, and recorded Windows H264
acceptance results are in [Integration testing](docs/integration.md).

## C API

Pure C applications include `livekit/capi/livekit.h` and link the same `livekitclient` target. No
C++ type or exception crosses the ABI boundary. The API provides opaque handles, caller-owned
output buffers, function-pointer callbacks, explicit cleanup, and structured thread-local errors.

See [`c_sample`](https://github.com/zesun96/livekit-client-cpp/blob/main/examples/c_sample/sample.c)
for a complete connection and cleanup flow. The standalone
[`test/consumer/main.c`](https://github.com/zesun96/livekit-client-cpp/blob/main/test/consumer/main.c)
program verifies pure C compilation,
linkage, version reporting, structured errors, runtime initialization, and shutdown against both a
source build and an installed package.

## Language bindings

| Language | Available API | Guide |
| --- | --- | --- |
| Lua 5.1+ | Room, media, data and streams, DataTrack, RPC, E2EE, recording, diagnostics, and coroutine-based operations | [Lua binding](pkg/lua/README.md) |
| Python 3.10+ | Async room and participant APIs, media publishing and capture, data and streams, DataTrack, RPC, E2EE, recording, and diagnostics | [Python binding](pkg/python/README.md) |
| .NET 8 / C# | Room and participant APIs, async connection and data publishing, media, streams, DataTrack, RPC, E2EE, recording, and diagnostics | [.NET binding](pkg/dotnet/README.md) |
| Java 17 | Room and participant APIs, `CompletableFuture` operations, media and devices, data and streams, DataTrack, RPC, E2EE, recording, and diagnostics | [Java binding](pkg/java/README.md) |
| Swift 5.9+ | Complete C ABI access, ARC-owned wrappers, async room and data operations, participants, media and capture, streams, DataTrack, RPC, E2EE, recording, and diagnostics | [Swift binding](pkg/swift/README.md) |
| Zig 0.18 dev | Complete C ABI access, with owned handles for common room, media, stream, RPC, E2EE, and DataTrack operations | [Zig binding](pkg/zig/README.md) |
| Rust 1.77+ | Complete C ABI access, safe owned room/media handles, Future-based room/messaging APIs, streams, RPC, E2EE, DataTrack, devices, recording, diagnostics, and bounded event queues | [Rust binding](pkg/rust/README.md) |
| Node.js 20+ / TypeScript | Worker-based Promise APIs, dynamic tokens/ICE/reconnect, snapshots/statistics, media/capture, streams, RPC handlers, DataTrack, E2EE, recording, diagnostics and bounded queues | [Node.js binding](pkg/nodejs/README.md) |

The Lua binding loads through a DLL-linked Lua interpreter on Windows. See the
[Lua examples](pkg/lua/examples/README.md) for runnable feature scenarios.

The Python package uses the same stable C ABI and imports as `from livekit import rtc`.
Install it with `python -m pip install -e pkg/python`, then point
`LIVEKIT_CLIENT_CPP_LIBRARY` to the built `livekitclient.dll` and make its native
dependencies available to the Windows loader. See the [Python examples](pkg/python/examples/README.md)
for standalone programs and a local-server smoke test using two Python participants.

The .NET 8 package uses the stable C ABI through P/Invoke. Build the
`LiveKit.Client` project in `pkg/dotnet`, set `LIVEKIT_CLIENT_CPP_LIBRARY` to the
matching shared library, and see the [.NET examples](pkg/dotnet/examples/README.md)
for runnable feature scenarios and a local-server smoke test.

The Java 17 package calls the stable C ABI through JNI. Build the matching
`livekitclient` shared library and `livekitclient_java` bridge, then compile the Java sources
with `javac` or Gradle. See the [Java examples](pkg/java/examples/README.md) for runnable
feature scenarios and a device-free local two-participant smoke test. Physical capture examples
require a usable device and are not part of that smoke test.

The Zig package translates the C ABI header during `zig build` and links the shared
`livekitclient` library. Run `zig build test example` from `pkg/zig` to run its
offline tests and build the examples; its guide also documents the local two-participant
smoke test.

The Swift package imports the stable C ABI as `CLiveKit` and provides the `LiveKitCpp` module
through Swift Package Manager. Build the matching `livekitclient` shared library, then run
`./pkg/swift/build.ps1 -Action test` from the repository root for offline tests and example builds.
See the [Swift examples](pkg/swift/Examples/README.md) for feature scenarios and the opt-in
two-participant data/RPC test. Windows x64 builds and 15 offline tests have passed; server
integration and physical capture remain unvalidated. The Swift binding has not been validated
on Linux or macOS.

See the [binding API support matrix](pkg/README.md) for feature
coverage and the status of other language bindings.

## Dependencies

The main dependencies are LiveKit Protocol, libwebrtc, media-capture, libwebsockets, protobuf,
nlohmann/json, and plog. Downloaded CMake dependencies use pinned archives and SHA-256 checksums;
Git submodules are not required. See [Building from source](docs/BUILDING.md) for version and ABI
constraints.

## Continuous integration

The independent documentation workflow can be started manually to validate the public API
reference and publish the generated HTML as a short-lived workflow artifact.

Automatic Windows CI runs are currently paused. `.github/workflows/windows.yml` and
`.github/workflows/windows-integration.yml` can be started manually with `workflow_dispatch` when
their required binary fixtures are configured.

## Thanks

- [LiveKit](https://livekit.io/)
- [webrtc-sdk](https://github.com/webrtc-sdk)
- [protobuf](https://github.com/protocolbuffers/protobuf)
- [nlohmann/json](https://github.com/nlohmann/json)
- [plog](https://github.com/SergiusTheBest/plog)
- [libwebsockets](https://github.com/warmcat/libwebsockets)
- [vcpkg](https://github.com/microsoft/vcpkg)

## License

livekit-client-cpp is licensed under the Apache License 2.0. See [LICENSE](LICENSE).
