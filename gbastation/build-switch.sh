#!/usr/bin/env bash
# Build the native host and stage a WoPlay Switch module.
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
cd "$repo"
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export DEVKITA64=${DEVKITA64:-$DEVKITPRO/devkitA64}
export PATH="$DEVKITPRO/tools/bin:$DEVKITA64/bin:$PATH"
sdk="$repo/../GBAStationEX"
cache=${DRASTIC_BUILD_CACHE_DIR:-$repo/.drasticds-nx-cache}
mesa=${MESA_SDK_DIR:-$repo/../mesa-switch/mesa-unified-install-26.3.1/opt/devkitpro/portlibs/switch}
apk=${DRASTIC_APK_DIR:?Set DRASTIC_APK_DIR to the extracted ARM64 build 109 APK}
jobs=${JOBS:-8}
python=${PYTHON3:-python3}
native=${WOPLAY_NATIVE_BUILD:-$sdk/build/native-switch}
output=${1:?Supply the output module ZIP path}
cross=(-G Ninja "-DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake" -DCMAKE_BUILD_TYPE=Release)
cmake -S "$sdk/tools/cores/native" -B "$native" "${cross[@]}"
cmake --build "$native" --target woplay_tico -j"$jobs"
storage_args=()
if [[ -n ${LIBSMB2_SOURCE:-} ]]; then storage_args+=("-DFETCHCONTENT_SOURCE_DIR_LIBSMB2=$LIBSMB2_SOURCE"); fi
if [[ -n ${LIBUSBHSFS_SOURCE:-} ]]; then storage_args+=("-DFETCHCONTENT_SOURCE_DIR_LIBUSBHSFS=$LIBUSBHSFS_SOURCE"); fi
cmake -S launcher/dependencies -B "$cache/storage" "${cross[@]}" "${storage_args[@]}"
cmake --build "$cache/storage" -j"$jobs"
cmake -S source/deko_compiler -B "$cache/deko-deps" "${cross[@]}" "-DUAM_PYTHON=$(command -v "$python")"
cmake --build "$cache/deko-deps" -j"$jobs"
dfx="$cache/dfx"
glslang=${GLSLANG_VALIDATOR:-$(command -v glslangValidator.exe || command -v glslangValidator)}
uam=${UAM:-$(command -v uam.exe || command -v uam)}
"$python" tools/build_dfx.py --source "$apk/assets/shaders" --output "$dfx" --glslang "$glslang"
"$python" tools/build_deko3d.py --source "$apk/assets/shaders" --output "$dfx" --uam "$uam"
"$python" tools/build_gpu3d.py --output "$dfx/include/gpu3d_shaders.h" --glslang "$glslang" --uam "$uam"
smb=${LIBSMB2_SOURCE:-$cache/storage/_deps/libsmb2-src}
usb=${LIBUSBHSFS_SOURCE:-$cache/storage/_deps/libusbhsfs-src}
make -j"$jobs" WOPLAY_MODULE=1 WOPLAY_SDK="$native" MESA_SDK="$mesa" DFX_GENERATED="$dfx" \
  DEKO_DEPS="$cache/deko-deps" STORAGE_BUILD="$cache/storage" LIBSMB2_INCLUDE="$smb/include" LIBUSBHSFS_INCLUDE="$usb/include"
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
mkdir -p "$stage/cores" "$stage/system" "$stage/shaders/Bundled" "$stage/licenses/nds-i-cheat-databases"
cp "$apk/lib/arm64-v8a/libdrastic_arm64.so" "$stage/cores/"
"$python" tools/patch_game_database.py --input "$apk/assets/game_database.xml" --output "$stage/system/game_database.xml"
cp third_party/nds-i-cheat-databases/usrcheat.dat "$stage/system/"
cp third_party/nds-i-cheat-databases/{COPYING,NOTICE.md} "$stage/licenses/nds-i-cheat-databases/"
cp -a third_party/drastic-ds-shaders/. "$stage/shaders/Bundled/"
"$python" tools/compile_custom_shader.py "$stage/shaders/Bundled" --glslang "$glslang" --uam "$uam"
"$python" -B "$sdk/tools/cores/native/package.py" "$repo" switch "$repo/woplay-drastic.nro" "$output" --files "$stage"
