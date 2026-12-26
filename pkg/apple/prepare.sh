#!/usr/bin/env bash
# Stage one Apple SDK's dependencies in an isolated directory.
set -euo pipefail
sdk=${1:?expected macosx, iphoneos or iphonesimulator}
out=${2:?absolute output directory required}
case "$sdk" in
  macosx) platform=mac-arm64; min=13.0
    digest=e9b74c8ff30223f1962ce17622429c02b4db25a861cb9caa9809344f93887da3 ;;
  iphoneos) platform=ios-device-arm64; min=16.0
    digest=4d1a2e13035b3bfa93d6de45346a25c72bec3771fec306065413e41f4461a17c ;;
  iphonesimulator) platform=ios-simulator-arm64; min=16.0
    digest=71ddcce5860a97f5dd6d50b245d19c50c11c2c9cbbca749bb6aa9a60f7a1ffcf ;;
  *) echo "Unsupported Apple SDK" >&2; exit 2 ;;
esac
[[ "$out" == /* ]] || exit 2
mkdir -p "$out"
cd "$out"
if [[ -f ready && "$(cat ready)" == "$sdk" ]]; then exit 0; fi
fetch() {
  curl -fLsS --retry 4 --proto '=https' --proto-redir '=https' "$1" -o "$2"
  echo "$3  $2" | shasum -a 256 -c -
}
fetch "https://github.com/livekit/rust-sdks/releases/download/webrtc-b9233c3-2/webrtc-$platform-release.zip" \
  rtc.zip "$digest"
unzip -qo rtc.zip
test -f "$platform-release/lib/libwebrtc.a"
ln -sfn "$platform-release" webrtc
fetch https://github.com/protocolbuffers/protobuf/releases/download/v21.12/protoc-21.12-osx-universal_binary.zip \
  protoc.zip 1acab3d1f774d120d5a38bccb78fd379d35226b254dc258978bc45593478ca4c
unzip -qo protoc.zip -d host
chmod +x host/bin/protoc
host/bin/protoc --version
fetch https://github.com/mackron/miniaudio/archive/refs/tags/0.11.25.tar.gz \
  audio.tar.gz b900edcffe979816e2560a0580b9b1216d674b4f17fbadeca8f777a7f8ab0274
mkdir -p miniaudio
tar -xf audio.tar.gz -C miniaudio --strip-components=1
fetch https://github.com/protocolbuffers/protobuf/archive/refs/tags/v3.21.12.tar.gz \
  proto.tar.gz 930c2c3b5ecc6c9c12615cf5ad93f1cd6e12d0aba862b572e076259970ac3a53
build=$(mktemp -d)
trap 'rm -rf -- "$build"' EXIT
tar -xf proto.tar.gz -C "$build" --strip-components=1
args=()
if [[ "$sdk" != macosx ]]; then args+=(-DCMAKE_SYSTEM_NAME=iOS); fi
cmake -S "$build" -B "$build/build" -G Ninja ${args[@]+"${args[@]}"} \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_SYSROOT="$(xcrun --sdk "$sdk" --show-sdk-path)" -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$min" -DCMAKE_INSTALL_PREFIX="$out" -DCMAKE_INSTALL_LIBDIR=lib \
  -Dprotobuf_BUILD_TESTS=OFF -Dprotobuf_BUILD_PROTOC_BINARIES=OFF -Dprotobuf_BUILD_LIBPROTOC=OFF \
  -Dprotobuf_WITH_ZLIB=OFF -Dprotobuf_BUILD_SHARED_LIBS=OFF
cmake --build "$build/build" --parallel 3 --target install
echo "$sdk" > ready
