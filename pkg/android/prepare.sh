#!/usr/bin/env bash
# Run from a Linux checkout. Artifacts stay outside both source repositories.
set -euo pipefail
root="$(cd "$(dirname "$0")/../../.." && pwd)"
cd "$root"
cache="$root/.build/android/archives"
mkdir -p "$cache" .build/android/{deps,logs} .build/deps
tmp="$(mktemp -d "$root/.build/android/unpack.XXXXXXXX")"
trap 'rm -rf -- "$tmp"' EXIT

archive() {
    local dest="$1" file="$cache/$2" url="$3" digest="$4"
    if [[ -d "$dest" ]]; then
        echo "Using $dest"
        return
    fi
    if [[ ! -e "$file" ]]; then
        curl -fLsS --retry 3 --proto '=https' --proto-redir '=https' "$url" -o "$tmp/download"
        echo "$digest  $tmp/download" | sha256sum --check -
        mv "$tmp/download" "$file"
    fi
    echo "$digest  $file" | sha256sum --check -
    if [[ "$file" == *.zip ]]; then
        unzip -q "$file" -d "$tmp"
        mv "$tmp/$(basename "$dest")" "$dest"
    else
        mkdir "$tmp/src"
        tar xf "$file" -C "$tmp/src" --strip-components=1
        mv "$tmp/src" "$dest"
    fi
}

archive .build/deps/livekit_protocol v1.50.4.tar.gz \
    https://github.com/livekit/protocol/archive/refs/tags/v1.50.4.tar.gz \
    a2aba0546975f51badd7f91f3cebb7dcc94df6801b9d359af6ee52b14705733b
archive .build/deps/nlohmann_json json.tar.xz \
    https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz \
    42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
archive .build/deps/miniaudio miniaudio-0.11.25-upstream.tar.gz \
    https://github.com/mackron/miniaudio/archive/refs/tags/0.11.25.tar.gz \
    b900edcffe979816e2560a0580b9b1216d674b4f17fbadeca8f777a7f8ab0274
archive .build/android/deps/mbedtls Mbed-TLS-mbedtls-v3.6.1.tar.gz \
    https://github.com/Mbed-TLS/mbedtls/archive/refs/tags/v3.6.1.tar.gz \
    e3650e1a2adb506a721ba67ccf0041b2b78bca6979daaebced5b3454275be8b6
archive .build/android/deps/protobuf protocolbuffers-protobuf-v3.21.12.tar.gz \
    https://github.com/protocolbuffers/protobuf/archive/refs/tags/v3.21.12.tar.gz \
    930c2c3b5ecc6c9c12615cf5ad93f1cd6e12d0aba862b572e076259970ac3a53
revision=4415e84c095857629863804e941b9e1c2e9347ef
archive .build/android/deps/libwebsockets "warmcat-libwebsockets-$revision.tar.gz" \
    "https://github.com/warmcat/libwebsockets/archive/$revision.tar.gz" \
    a85b3dbcf42b97722f829538acffca50d77441cec5e76b8223ac36611ae10332
repo=https://github.com/livekit/rust-sdks/releases/download/webrtc-b9233c3-2
archive .build/android/deps/android-arm64-release webrtc-android-arm64-release.zip \
    "$repo/webrtc-android-arm64-release.zip" \
    4e8bf71f2af9e1bc4bb871828a07c4e3660c13bc6bd530db41526e034166ffe9
archive .build/android/deps/android-x64-release webrtc-android-x64-release.zip \
    "$repo/webrtc-android-x64-release.zip" \
    d8d26aedc435b17721c5b585d549c8a705ae7e76192b159c20e32d56d844b886
