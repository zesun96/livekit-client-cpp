#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/../../.." && pwd)"
cd "$root"
abi="${1:?ABI required}"
dir="$root/.build/android"
ndk="${ANDROID_NDK_HOME:-$dir/tools/android-ndk-r29}"
build="$dir/build/$abi"
prefix="$dir/prefix/$abi"
src="$dir/deps"
log="$dir/logs"
mkdir -p "$build" "$prefix" "$log"
args=(-G Ninja -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake"
  -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_shared
  -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_BUILD_TYPE=Release
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_POSITION_INDEPENDENT_CODE=ON
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG")
compile_dep() {
  local name="$1"; shift
  local logfile="$log/$abi-$name.log"
  echo "Configuring $abi $name"
  ( set -e
    cmake -S "$src/$name" -B "$build/$name" "${args[@]}" "$@"
    cmake --build "$build/$name" --parallel "${JOBS:-5}"
    cmake --install "$build/$name"
  ) > "$logfile" 2>&1
  echo "$abi $name installed"
}
compile_dep mbedtls -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
 -DUSE_STATIC_MBEDTLS_LIBRARY=ON -DMBEDTLS_FATAL_WARNINGS=OFF
compile_dep libwebsockets -DLWS_WITH_STATIC=ON -DLWS_WITH_SHARED=OFF -DLWS_STATIC_PIC=ON \
 -DLWS_WITH_SSL=ON -DLWS_WITH_MBEDTLS=ON -DLWS_HAVE_mbedtls_md_setup=ON \
 -DLWS_MBEDTLS_INCLUDE_DIRS="$prefix/include" \
 -DLWS_MBEDTLS_LIBRARIES="$prefix/lib/libmbedtls.a;$prefix/lib/libmbedx509.a;$prefix/lib/libmbedcrypto.a" \
 -DLWS_WITHOUT_TESTAPPS=ON -DLWS_WITHOUT_SERVER=ON -DLWS_WITH_HTTP2=OFF -DLWS_IPV6=ON \
 -DLWS_AVOID_SIGPIPE_IGN=ON -DLWS_WITH_LIBUV=OFF -DLWS_WITH_LIBCAP=OFF -DDISABLE_WERROR=ON \
 -DLWS_WITHOUT_DAEMONIZE=ON -DLWS_WITH_ZLIB=OFF -DLWS_WITHOUT_EXTENSIONS=ON \
 -DLWS_WITH_SYS_ASYNC_DNS=OFF -DLWS_WITH_SYS_SMD=OFF -DLWS_WITH_SYS_STATE=ON \
 -DLWS_WITH_PLUGINS=OFF -DLWS_WITH_MINIMAL_EXAMPLES=OFF -DLWS_WITH_EXPORT_LWSTARGETS=OFF
compile_dep protobuf -Dprotobuf_BUILD_TESTS=OFF -Dprotobuf_BUILD_PROTOC_BINARIES=OFF \
 -Dprotobuf_BUILD_LIBPROTOC=OFF -Dprotobuf_WITH_ZLIB=OFF -Dprotobuf_BUILD_SHARED_LIBS=OFF
