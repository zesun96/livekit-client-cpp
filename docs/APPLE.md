# Apple native SDK

Use a Mac with Xcode, CMake, Ninja and a sibling checkout of
[media-capture](https://github.com/zesun96/media-capture) at
`e16979657973a817bdf50b42ec557ecc6ae6af6a`. The
[Apple native SDK workflow](../.github/workflows/apple-native.yml) creates one
static package per Apple SDK. The device and simulator packages target different
platforms even when both use arm64.

## Build from source

Run this example with Bash from the SDK repository. Choose `macosx`,
`iphoneos` or `iphonesimulator`. Use a separate output directory for each.

```bash
sdk=macosx
out="$PWD/out/apple/$sdk"
bash pkg/apple/prepare.sh "$sdk" "$out/deps"
args=(-DCMAKE_OSX_DEPLOYMENT_TARGET=13.0)
if [[ "$sdk" != macosx ]]; then
  args=(-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0)
fi
cmake -S . -B "$out/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_SYSROOT="$(xcrun --sdk "$sdk" --show-sdk-path)" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 "${args[@]}" \
  -DLKC_APPLE_PREFIX="$out/deps" -DMEDIA_CAPTURE_ROOT="$PWD/../media-capture" \
  -DBUILD_EXAMPLES=OFF -DBUILD_TEST=OFF -DLIBWEBRTC_USE_H264=OFF \
  -DLKC_APPLE_BUILD_SMOKE=ON
cmake --build "$out/build" --parallel 3
cmake --install "$out/build" --prefix "$out/install"
```

The preparation script verifies the upstream LiveKit WebRTC archive, miniaudio,
the host protoc executable and the Protobuf source. It compiles Protobuf 3.21.12
for the selected target. Use a fresh dependency directory when changing versions.
The native consumer runs on macOS. iOS builds check compilation and linkage.

## Application requirements

- Use the static package matching the deployment platform. Set
  `LiveKitClient_DIR` to its `lib/cmake/LiveKitClient` directory and link
  `LiveKitClient::livekitclient` from a C++20 application.
- WebSocket signaling uses Foundation and the system trust store. Use `wss`
  for remote services. Local meetings need local network permission on supported
  OS versions. The server must advertise reachable ICE candidates.
- Provide camera and microphone usage descriptions and request access before
  capture. Camera frames use AVFoundation. Audio uses the miniaudio Core Audio
  backend. Validate device routing, interruptions and echo cancellation on hardware.
- Desktop capture lists Mac displays. Window capture and publishing an iOS screen
  via ReplayKit are outside this backend. Remote screen subscriptions are supported.
- These builds disable the OpenH264 adapter. Use VP8 for interoperability tests.
  The SDK contains no application signing identity or provisioning profile.
