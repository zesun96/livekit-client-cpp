#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/../../.." && pwd)"
cd "$root"
base="$root/.build/android"
ndk="${ANDROID_NDK_HOME:-$base/tools/android-ndk-r29}"
abi="${1:-arm64-v8a}"
case "$abi" in
  arm64-v8a) arch=arm64; triple=aarch64-linux-android ;;
  x86_64) arch=x64; triple=x86_64-linux-android ;;
  *) echo "Expected arm64-v8a or x86_64" >&2; exit 2;;
esac
export LC_ALL=C
dep="$base/deps/android-$arch-release"
prefix="$base/prefix/$abi"
build="$base/build/$abi/client"
tools="$ndk/toolchains/llvm/prebuilt/linux-x86_64"
dest="$root/android-out/$abi"
if [[ ! -e "$prefix/lib/libprotobuf.a" || ! -e "$prefix/lib/libwebsockets.a" ]]; then
  bash "$root/livekit-client-cpp/pkg/android/build-deps.sh" "$abi"
fi
# The libwebsockets mbedTLS compatibility layer and Android WebRTC both
# define OpenSSL-style C names. Namespace the former, including all references.
nm="$tools/bin/llvm-nm"
mkdir -p "$base/logs"
map="$base/logs/$abi-lws-symbols.map"
comm -12 <("$nm" -gj --defined-only "$dep/lib/libwebrtc.a" 2>/dev/null | grep -E '^[A-Za-z][A-Za-z0-9_]+$' | sort -u) \
  <("$nm" -gj --defined-only "$prefix/lib/libwebsockets.a" | grep -E '^[A-Za-z][A-Za-z0-9_]+$' | sort -u) \
  | awk '{print $1, "lkc_lws_" $1}' > "$map"
if [[ ! -e "$prefix/lib/liblkwebsockets.a" || "$prefix/lib/libwebsockets.a" -nt "$prefix/lib/liblkwebsockets.a" || "$dep/lib/libwebrtc.a" -nt "$prefix/lib/liblkwebsockets.a" ]]; then
  "$tools/bin/llvm-objcopy" --redefine-syms="$map" "$prefix/lib/libwebsockets.a" "$prefix/lib/liblkwebsockets.a"
  "$tools/bin/llvm-ranlib" "$prefix/lib/liblkwebsockets.a"
fi
cmake -S livekit-client-cpp -B "$build" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_shared \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$dest" -DCMAKE_INSTALL_LIBDIR=lib \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DBUILD_SHARED_LIBS=ON -DBUILD_TEST=OFF -DBUILD_EXAMPLES=OFF -DBUILD_INTEGRATION_TESTS=OFF \
  -DLIBWEBRTC_ROOT="$dep" -DLIBWEBRTC_USE_H264=OFF -DMEDIA_CAPTURE_ROOT="$root/media-capture" \
  -DMEDIA_CAPTURE_MINIAUDIO_ROOT="$root/.build/deps/miniaudio" -DLKC_ANDROID_BUILD_SMOKE=ON \
  -DFETCHCONTENT_SOURCE_DIR_LIVEKIT_PROTOCOL="$root/.build/deps/livekit_protocol" \
  -DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON="$root/.build/deps/nlohmann_json" \
  -DLKC_ANDROID_PREFIX="$prefix" -DProtobuf_PROTOC_EXECUTABLE="$(command -v protoc)"
cmake --build "$build" --parallel "${JOBS:-4}" --target livekitclient_java android_c_smoke android_cpp_smoke framecheck
cmake --install "$build" --strip
install -m 755 "$tools/sysroot/usr/lib/$triple/libc++_shared.so" "$dest/lib/"
"$tools/bin/llvm-strip" --strip-unneeded "$dest/lib/liblivekitclient_java.so" "$dest/lib/libc++_shared.so"
install -m 644 "$dep/LICENSE.md" "$dest/share/livekit-client-cpp/WEBRTC_NOTICE"
echo "Installed $abi into $dest"
