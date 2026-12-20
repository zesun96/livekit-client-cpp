#!/usr/bin/env python3
"""Build the Android Java binding and package both installed ABI trees."""
import argparse
from hashlib import sha256
from pathlib import Path
import re
import os
import subprocess
import tempfile
import zipfile

android = Path(__file__).resolve().parent
sdk = android.parent.parent
root = sdk.parent
output = root / 'android-out'
cache = root / '.build/android'
ndk = Path(os.getenv('ANDROID_NDK_HOME', cache / 'tools/android-ndk-r29'))
llvm = ndk / 'toolchains/llvm/prebuilt/linux-x86_64/bin'
version = re.search(r'set\(LKC_VERSION\s+([0-9.]+)\)', (sdk/'CMakeLists.txt').read_text()).group(1)
abis = ('arm64-v8a', 'x86_64')
libs = ('liblivekitclient.so', 'liblivekitclient_java.so', 'libc++_shared.so')
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--classes-jar', type=Path, help='Use an already compiled binding in place of javac')
args = parser.parse_args()

def build_java():
    java_home = Path(os.getenv('JAVA_HOME', cache/'tools/java/usr/lib/jvm/java-17-openjdk-amd64'))
    api = Path(os.getenv('ANDROID_JAR', cache/'tools/android.jar'))
    def exe(name):
        tool = java_home/'bin'/name
        return str(tool) if tool.exists() else name
    if not api.exists():
        raise SystemExit('Set ANDROID_JAR to the Android SDK platform android.jar')
    sources = sorted((sdk/'pkg/java/src/main/java').rglob('*.java')) + sorted((android/'java').rglob('*.java'))
    dest = cache/'classes-android.jar'
    with tempfile.TemporaryDirectory(dir=cache) as tmp:
        subprocess.run([exe('javac'), '--release', '17', '-encoding', 'UTF-8', '-cp', api,
                        '-d', tmp, *sources], check=True)
        subprocess.run([exe('jar'), '--create', '--file', dest, '-C', tmp, '.'], check=True)
    print('Compiled', len(sources), 'Java files')
    return dest

def exported(lib):
    text = subprocess.check_output([llvm/'llvm-nm','-D','--defined-only','-j',lib],text=True)
    return set(text.splitlines())

def check_abi(abi):
    dest = output/abi
    cpp, jni, stl = [dest/'lib'/lib for lib in libs]
    c_names = set(re.findall(r'^LKC_API\s+[^;()]*?\b(lk_[A-Za-z0-9_]+)\s*\(',
                   (dest/'include/livekit/capi/livekit.h').read_text(), re.M))
    c_exports = exported(cpp)
    missing = c_names - c_exports
    if not c_names or missing:
        raise RuntimeError(f'{abi} C symbols missing {sorted(missing)}')
    print(abi, 'C API', len(c_names), 'header declarations,', sum(x.startswith('lk_') for x in c_exports), 'exports')
    for name, path, symbols in [
        ('Native', sdk/'pkg/java/src/main/java/io/livekit/client/Native.java', exported(jni)),
        ('AndroidScreenSurface', android/'java/io/livekit/client/AndroidScreenSurface.java', c_exports)]:
        names = set(re.findall(r'\bnative\s+\S+\s+(\w+)\s*\(', path.read_text()))
        missing = {'Java_io_livekit_client_' + name + '_' + n for n in names} - symbols
        if not names or missing:
            raise RuntimeError(f'{abi} missing {name} bindings {sorted(missing)}')
        print(abi, name, len(names), 'JNI methods')
    for lib in [cpp, jni, stl]:
        text = subprocess.check_output([llvm/'llvm-readelf','-W','-l',lib],text=True)
        aligns = [int(line.split()[-1],16) for line in text.splitlines() if line.strip().startswith('LOAD ')]
        if not aligns or min(aligns) < 16384:
            raise RuntimeError(f'Unexpected ELF alignment in {lib}')
        elf = lib.read_bytes()[:20]
        if elf[:5] != b'\x7fELF\x02' or int.from_bytes(elf[18:20],'little') != {'arm64-v8a':183,'x86_64':62}[abi]:
            raise RuntimeError(f'Unexpected ELF target in {lib}')

jar = args.classes_jar or build_java()
with zipfile.ZipFile(jar) as z:
    names = z.namelist()
    for name in ('Native','Room','AndroidScreenSurface'):
        if 'io/livekit/client/' + name + '.class' not in names:
            raise RuntimeError('Missing class ' + name)
    if z.testzip() or any('Smoke' in name for name in names):
        raise RuntimeError('Invalid classes.jar')
for abi in abis:
    check_abi(abi)

texts = {
    'SDK': sdk/'LICENSE',
    'media-capture': root/'media-capture/LICENSE',
    'WebRTC': output/'x86_64/share/livekit-client-cpp/WEBRTC_NOTICE',
    'livekit-protocol': root/'.build/deps/livekit_protocol/LICENSE',
    'miniaudio': root/'.build/deps/miniaudio/LICENSE',
    'nlohmann-json': root/'.build/deps/nlohmann_json/LICENSE.MIT',
    'protobuf': cache/'deps/protobuf/LICENSE',
    'libwebsockets': cache/'deps/libwebsockets/LICENSE',
    'mbedtls': cache/'deps/mbedtls/LICENSE',
    'NDK': ndk/'NOTICE',
    'NDK-toolchain': ndk/'NOTICE.toolchain',
}
def add_notices(z):
    for name, path in texts.items():
        z.write(path, 'META-INF/livekit-notices/' + name + '.txt')

aar = output/f'livekit-client-{version}.aar'
native = output/f'livekit-client-cpp-{version}-android.zip'
with zipfile.ZipFile(aar, 'w', compression=zipfile.ZIP_DEFLATED) as z:
    z.write(android/'AndroidManifest.xml', 'AndroidManifest.xml')
    z.write(jar,'classes.jar')
    z.writestr('R.txt', '')
    z.writestr('proguard.txt','-keep class io.livekit.client.** { *; }\n-keep interface io.livekit.client.** { *; }\n')
    for abi in abis:
        for lib in libs:
            z.write(output/abi/'lib'/lib, 'jni/'+abi+'/'+lib)
    add_notices(z)
with zipfile.ZipFile(native, 'w', compression=zipfile.ZIP_DEFLATED) as z:
    for abi in abis:
        for f in sorted((output/abi).rglob('*')):
            if f.is_file():
                z.write(f, f.relative_to(output))
    z.write(android/'README.md', 'README-Android.md')
    z.write(android/'BUILDING.md', 'BUILDING.md')
    add_notices(z)
checks = []
for f in (aar,native):
    with zipfile.ZipFile(f) as z:
        if z.testzip() or len(z.namelist()) != len(set(z.namelist())):
            raise RuntimeError('Archive check failed ' + str(f))
    checks.append(sha256(f.read_bytes()).hexdigest()+'  '+f.name)
    print(f.name, f.stat().st_size, 'bytes')
(output/'SHA256SUMS').write_text('\n'.join(checks)+'\n')
