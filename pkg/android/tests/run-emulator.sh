#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/../../../.." && pwd)"
cd "$root"
: "${ANDROID_SERIAL:?Specify an x86_64 Android emulator}"
: "${ANDROID_SDK_ROOT:?Set the SDK root}"
: "${ANDROID_JAR:?Set the Android platform jar}"
adb=("$ANDROID_SDK_ROOT/platform-tools/adb" -s "$ANDROID_SERIAL")
[[ "$ANDROID_SERIAL" == emulator-* ]] &&
    [[ "$("${adb[@]}" shell getprop ro.kernel.qemu | tr -d '\r')" == 1 ]] &&
    [[ "$("${adb[@]}" shell getprop ro.product.cpu.abi | tr -d '\r')" == x86_64 ]] ||
    { echo 'A dedicated x86_64 emulator is required.' >&2; exit 2; }

version="$(sed -nE 's/^set\(LKC_VERSION ([0-9.]+)\).*/\1/p' livekit-client-cpp/CMakeLists.txt)"
test -n "$version"
tmp="$(mktemp -d)"
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp/classes" "$tmp/dex"
unzip -q "android-out/livekit-client-$version.aar" classes.jar 'jni/x86_64/*' -d "$tmp"
javac --release 17 -cp "$ANDROID_JAR:$tmp/classes.jar" -d "$tmp/classes" \
    livekit-client-cpp/pkg/android/tests/AndroidSmoke.java
jar --create --file "$tmp/tests.jar" -C "$tmp/classes" .
"$ANDROID_SDK_ROOT/build-tools/${BUILD_TOOLS_VERSION:-35.0.0}/d8" --min-api 26 \
    --lib "$ANDROID_JAR" --output "$tmp/dex" "$tmp/classes.jar" "$tmp/tests.jar"
build=.build/android/build/x86_64/client
dest=$("${adb[@]}" shell mktemp -d /data/local/tmp/meet-sdk.XXXXXXXX | tr -d '\r')
[[ "$dest" =~ ^/data/local/tmp/meet-sdk\.[a-zA-Z0-9]+$ ]]
"${adb[@]}" push "$build"/{android_c_smoke,android_cpp_smoke,libframecheck.so} \
    "$tmp/dex/classes.dex" "$tmp/jni/x86_64/"*.so "$dest/"
"${adb[@]}" shell "cd $dest && chmod 755 android_c_smoke android_cpp_smoke &&
    export LD_LIBRARY_PATH=$dest && ./android_c_smoke && ./android_cpp_smoke &&
    CLASSPATH=$dest/classes.dex app_process -Djava.library.path=$dest / io.livekit.client.AndroidSmoke $version"
"${adb[@]}" shell "cd $dest && rm -f android_c_smoke android_cpp_smoke libframecheck.so classes.dex liblivekitclient.so liblivekitclient_java.so libc++_shared.so && rmdir $dest"
