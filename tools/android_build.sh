#!/usr/bin/env bash
# Builds a Djinn UI app for Android: the libraries for the target (ui, android), the app as a shared library and, with
# --apk, a signed APK. The macros library runs on the host (procedural macros run in the JIT), everything else is built
# for the Android triple.
# usage: android_build.sh <app dir> --out <dir> [--abi arm64-v8a|x86_64] [--api 26] [--apk] [--debug] [--package id] [--label name]
#        android_build.sh --libs-only --out <dir> [--abi ...] [--api ...]   (only the libraries for the target: release packaging)
# Two layouts: in a checkout the libraries are built from libs/ into <out>/libs; in an installed toolchain (the 'android'
# component) the target libraries are prebuilt in lib/<triple>/ and only the app is built.
# environment: DJINN_NDK (or ANDROID_NDK_HOME), ANDROID_HOME for the APK, DJINNC (default: djinnc on PATH),
#   DJINN_HOST_RUNTIME_LIB (the host runtime library, default: the install's lib/), DJINN_ANDROID_RUNTIME_LIB (the target
#   runtime, default: built here with tools/build_runtime.sh --android).
set -eu

root="$(cd "$(dirname "$0")/.." && pwd)"
app="" out="" abi="arm64-v8a" api=26 apk=0 debug=0 libs_only=0 package="dev.djinn.app" label="Djinn app" permissions=()
while [ $# -gt 0 ]; do
    case "$1" in
        --out) out="$2"; shift 2 ;;
        --abi) abi="$2"; shift 2 ;;
        --api) api="$2"; shift 2 ;;
        --apk) apk=1; shift ;;
        --debug) debug=1; shift ;;
        --libs-only) libs_only=1; shift ;;
        --package) package="$2"; shift 2 ;;
        --label) label="$2"; shift 2 ;;
        --permission) permissions+=(--permission "$2"); shift 2 ;;
        -*) echo "android_build: unknown option $1"; exit 2 ;;
        *) app="$1"; shift ;;
    esac
done
if [ -z "$out" ] || { [ -z "$app" ] && [ "$libs_only" = 0 ]; }; then
    echo "usage: android_build.sh <app dir> --out <dir> [--abi arm64-v8a|x86_64] [--api 26] [--apk] [--debug] [--package id] [--label name] [--permission android.permission.X]"
    exit 2
fi
# the permissions the app declares in djinn.proj ("android:" section, permissions: ["android.permission.X", ...]) go in the manifest
if [ -n "$app" ] && [ -f "$app/djinn.proj" ]; then
    for declared in $(sed -n 's/^ *permissions: *\[\(.*\)\].*/\1/p' "$app/djinn.proj" | tr -d '"' | tr ',' ' '); do
        permissions+=(--permission "$declared")
    done
fi
# the build runs from the root of the tools: keep the app path usable
[ -z "$app" ] || app="$(cd "$app" && pwd)"
export DJINN_NDK="${DJINN_NDK:-${ANDROID_NDK_HOME:-}}"
[ -n "$DJINN_NDK" ] || { echo "android_build: set DJINN_NDK (or ANDROID_NDK_HOME); tools/android_doctor.sh checks the setup"; exit 1; }

case "$abi" in
    arm64-v8a) triple="aarch64-linux-android$api" ;;
    x86_64) triple="x86_64-linux-android$api" ;;
    *) echo "android_build: unknown ABI $abi"; exit 2 ;;
esac
djinnc="${DJINNC:-djinnc}"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
libs="$out/libs"
prebuilt=0
if [ ! -d "$root/libs/android" ] && [ -f "$root/lib/$triple/android.djlib" ]; then
    prebuilt=1
    libs="$root/lib"
else
    mkdir -p "$libs/$triple"
fi

host_runtime="${DJINN_HOST_RUNTIME_LIB:-}"
if [ -z "$host_runtime" ]; then
    install_root="$(cd "$(dirname "$(command -v "$djinnc")")/.." && pwd)"
    for candidate in "$install_root/lib/djinn_runtime.lib" "$install_root/lib/libdjinn_runtime.a"; do
        [ -f "$candidate" ] && host_runtime="$candidate" && break
    done
fi
[ -n "$host_runtime" ] || { echo "android_build: set DJINN_HOST_RUNTIME_LIB"; exit 1; }

if [ -z "${DJINN_ANDROID_RUNTIME_LIB:-}" ] && [ -f "$root/lib/android/$abi/libdjinn_runtime.a" ]; then
    export DJINN_ANDROID_RUNTIME_LIB="$root/lib/android/$abi/libdjinn_runtime.a"
fi
if [ -z "${DJINN_ANDROID_RUNTIME_LIB:-}" ]; then
    bash "$root/tools/build_runtime.sh" --android "$abi" --out "$out/runtime-$abi" > /dev/null
    export DJINN_ANDROID_RUNTIME_LIB="$out/runtime-$abi/libdjinn_runtime.a"
fi

cd "$root"
flags=(--lib-dir "$libs" --std-dir "$root/std" --runtime-dir "$root/runtime" --runtime-lib "$host_runtime")
if [ "$prebuilt" = 0 ]; then
    # the libraries are build products: no debug information or stack frames
    lib_variant=(--release -O0)
    for lib in ui_macros spirv; do
        "$djinnc" "libs/$lib" -o "$libs/$lib.djlib" "${flags[@]}" "${lib_variant[@]}" > "$out/host-$lib.log" 2>&1 || { cat "$out/host-$lib.log"; exit 1; }
    done
    # spirv is built for the target after vulkan: while vulkan expands spirv!, the host build of it must be the one found
    rm -f "$libs/$triple/spirv.djlib"
    for lib in ui vulkan spirv android; do
        "$djinnc" "libs/$lib" -o "$libs/$triple/$lib.djlib" "${flags[@]}" "${lib_variant[@]}" --target "$triple" > "$out/$lib.log" 2>&1 || { cat "$out/$lib.log"; exit 1; }
    done
fi
if [ "$libs_only" = 1 ]; then
    echo "$libs/$triple"
    exit 0
fi
name="$(basename "$app")"
so="$out/lib$name.so"
# A release app stays at -O0 unless its djinn.proj sets a level: above it, a program that takes the std from source
# beside the libraries built here does not link.
variant=(--release)
grep -q -E '^[[:space:]]*optimization:' "$app/djinn.proj" 2>/dev/null || variant+=(-O0)
[ "$debug" = 1 ] && variant=(--debug -O0)
"$djinnc" "$app" -o "$so" "${flags[@]}" --target "$triple" "${variant[@]}" > "$out/app.log" 2>&1 || { cat "$out/app.log"; exit 1; }
echo "$so"
if [ "$apk" = 1 ]; then
    bash "$root/tools/android_apk.sh" --lib "$so" --abi "$abi" --out "$out/$name-$abi.apk" --package "$package" --label "$label" --min-api "$api" ${permissions[@]+"${permissions[@]}"} $([ "$debug" = 1 ] && echo --debuggable)
fi
