#!/usr/bin/env bash
set -eu

usage() {
    echo "usage: build_runtime.sh [--out <dir>] [--android <abi>]"
    echo "  --android <abi>: cross-compile for Android with the NDK (DJINN_NDK or ANDROID_NDK_HOME); abi is arm64-v8a or x86_64"
    echo "builds the release runtime library (djinn_runtime.lib on Windows, libdjinn_runtime.a elsewhere)"
    echo "environment: DJINN_CLANG (default clang), DJINN_AR (default llvm-lib on Windows, llvm-ar elsewhere)"
    exit 2
}

root="$(cd "$(dirname "$0")/.." && pwd)"
out="$root/build/runtime"
android=""

while [ $# -gt 0 ]; do
    case "$1" in
        --out) out="$2"; shift 2 ;;
        --android) android="$2"; shift 2 ;;
        *) usage ;;
    esac
done

clang="${DJINN_CLANG:-clang}"
# -ffunction-sections -fdata-sections: one section per function and variable, so a link with --gc-sections (or
# /OPT:REF) drops what a program does not use instead of keeping the whole object. No effect on behavior.
flags=(-c -O2 -ffunction-sections -fdata-sections -I "$root/runtime")
# Our own C code only (not yyjson or stb): the runtime receives memory that Djinn code wrote with other types, so the
# optimizer must not assume pointers of different types never alias (-fno-strict-aliasing), and signed overflow wraps
# instead of being undefined behavior (-fwrapv). Asserts (DJINN_ASSERT) never depend on NDEBUG and stay on.
own_flags=(-fno-strict-aliasing -fwrapv)
if [ -n "$android" ]; then
    # Bionic through the NDK: the NDK clang wrapper already carries the triple and the sysroot.
    ndk="${DJINN_NDK:-${ANDROID_NDK_HOME:-}}"
    api="${DJINN_ANDROID_API:-26}"
    if [ -z "$ndk" ]; then echo "build_runtime: set DJINN_NDK or ANDROID_NDK_HOME"; exit 2; fi
    case "$android" in
        arm64-v8a) triple="aarch64-linux-android$api" ;;
        x86_64) triple="x86_64-linux-android$api" ;;
        *) echo "build_runtime: unknown Android ABI '$android'"; exit 2 ;;
    esac
    ndk_bin="$(ls -d "$ndk"/toolchains/llvm/prebuilt/*/bin | head -1)"
    clang="$ndk_bin/$triple-clang"
    windows=0
    flags+=(-std=c2x -fPIC)
    archive="$out/libdjinn_runtime.a"
    archiver="${DJINN_AR:-$ndk_bin/llvm-ar}"
else
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        windows=1
        flags+=(-std=c17 -fms-runtime-lib=dll)
        archive="$out/djinn_runtime.lib"
        archiver="${DJINN_AR:-llvm-lib}"
        ;;
    *)
        windows=0
        flags+=(-std=c2x -fPIC)
        archive="$out/libdjinn_runtime.a"
        archiver="${DJINN_AR:-llvm-ar}"
        ;;
esac
fi

# Hardening for the C runtime, the same levels as djinnc --harden: DJINN_HARDEN=off|basic|standard|strict (also 0 and 1;
# default standard). standard: stack protector on frames with arrays or taken addresses, stack-clash probes and checked
# memcpy/snprintf (_FORTIFY_SOURCE=3, needs -O); strict: a canary in every function and zero-initialized locals
# (-ftrivial-auto-var-init=zero). basic and off add nothing here (basic only changes the link of a program). Windows
# gets none of them: its CRT is linked as a DLL. Same flags linker.djinn passes when it compiles the runtime from source.
# hardware control-flow markers: endbr64 on x86-64 (IBT), BTI and pointer authentication on arm64
cfi_flags=()
case "${android:-$(uname -m)}" in
    x86_64|amd64) cfi_flags=(-fcf-protection=full) ;;
    arm64-v8a|aarch64|arm64) cfi_flags=(-mbranch-protection=standard) ;;
esac
# atomics written out instead of calls into libgcc (__aarch64_*), which a direct ld.lld link and the JIT do not have
case "${android:-$(uname -m)}" in
    arm64-v8a|aarch64|arm64) flags+=(-mno-outline-atomics) ;;
esac
# DJINN_SANITIZE=address|undefined|thread (a comma list, like djinnc --sanitize) builds a runtime instrumented for programs
# linked with that sanitizer (the coroutine frame cache turns itself off under AddressSanitizer). It drops FORTIFY_SOURCE.
sanitize="${DJINN_SANITIZE:-}"
fortify=-D_FORTIFY_SOURCE=3
if [ -n "$sanitize" ]; then
    flags+=("-fsanitize=$sanitize" -fno-omit-frame-pointer)
    fortify=-U_FORTIFY_SOURCE
fi
case "${DJINN_HARDEN:-standard}" in
    off|basic|0) ;;
    standard|on|1) [ "$windows" = 0 ] && flags+=(-fstack-protector-strong -fstack-clash-protection -U_FORTIFY_SOURCE $fortify "${cfi_flags[@]}") ;;
    strict) [ "$windows" = 0 ] && flags+=(-fstack-protector-all -fstack-clash-protection -U_FORTIFY_SOURCE $fortify -ftrivial-auto-var-init=zero "${cfi_flags[@]}") ;;
    *) echo "build_runtime: unknown DJINN_HARDEN '$DJINN_HARDEN' (off, basic, standard, strict)"; exit 2 ;;
esac

mkdir -p "$out"
rm -f "$archive"
for name in runtime_all logger; do
    "$clang" "${flags[@]}" "${own_flags[@]}" "$root/runtime/$name.c" -o "$out/$name.o"
done
"$clang" "${flags[@]}" "${own_flags[@]}" "$root/runtime/tier.c" -o "$out/tier.o"
"$clang" "${flags[@]}" "$root/runtime/third_party/yyjson/yyjson.c" -o "$out/yyjson.o"
"$clang" "${flags[@]}" "${own_flags[@]}" "$root/runtime/json/djinn_json.c" -o "$out/djinn_json.o"

# Image decoding for the UI (PNG: stb_image, JPEG: libjpeg-turbo 8-bit without SIMD, WebP: libwebp decoder). Archive members
# are only linked when a program references them.
image_objects=()
image_dir="$out/image"
mkdir -p "$image_dir"
jpeg_dir="$root/runtime/third_party/libjpeg-turbo"
webp_dir="$root/runtime/third_party/libwebp"
for source in "$jpeg_dir"/*.c; do
    base="$(basename "$source" .c)"
    case "$base" in jdcolext|jdmrgext|jstdhuff|jdcol565|jdmrg565) continue ;; esac
    "$clang" "${flags[@]}" -w -D_GNU_SOURCE -DBITS_IN_JSAMPLE=8 -I "$jpeg_dir" "$source" -o "$image_dir/jpeg_$base.o"
    image_objects+=("$image_dir/jpeg_$base.o")
done
case "${android:-$(uname -m)}" in
    x86_64|amd64) simd=x86 ;;
    arm64-v8a|aarch64|arm64) simd=arm ;;
    *) simd=none ;;
esac
for source in "$webp_dir"/src/dec/*.c "$webp_dir"/src/dsp/*.c "$webp_dir"/src/utils/*.c; do
    base="$(basename "$source" .c)"
    extra=()
    case "$base" in
        *_sse2|*_sse41|lossless_avx2) [ "$simd" = x86 ] || continue ;;
        *_neon) [ "$simd" = arm ] || continue ;;
    esac
    case "$base" in
        *_sse41) extra=(-msse4.1) ;;
        lossless_avx2) extra=(-mavx2 -mfma) ;;
    esac
    "$clang" "${flags[@]}" -w -D_GNU_SOURCE ${extra[@]+"${extra[@]}"} -I "$webp_dir" "$source" -o "$image_dir/webp_$base.o"
    image_objects+=("$image_dir/webp_$base.o")
done
"$clang" "${flags[@]}" "${own_flags[@]}" "$root/runtime/image/djinn_image.c" -o "$image_dir/djinn_image.o"
image_objects+=("$image_dir/djinn_image.o")
"$clang" "${flags[@]}" "${own_flags[@]}" "$root/runtime/image/djinn_image_loader.c" -o "$image_dir/djinn_image_loader.o"
image_objects+=("$image_dir/djinn_image_loader.o")
if [ -z "$android" ]; then
    # the photos and videos of a desktop's Pictures and Videos folders (libs/win32: WinMedia)
    "$clang" "${flags[@]}" "${own_flags[@]}" "$root/runtime/desktop/djinn_desktop_media.c" -o "$image_dir/djinn_desktop_media.o"
    image_objects+=("$image_dir/djinn_desktop_media.o")
fi
android_objects=()
if [ -n "$android" ]; then
    # the UI host shim (looper, window, touch, fonts) and the NDK's native_app_glue, which defines ANativeActivity_onCreate
    "$clang" "${flags[@]}" "${own_flags[@]}" -w "$root/runtime/android/android_host.c" -I "$ndk/sources/android/native_app_glue" -o "$out/android_host.o"
    "$clang" "${flags[@]}" -w "$ndk/sources/android/native_app_glue/android_native_app_glue.c" -o "$out/android_glue.o"
    "$clang" "${flags[@]}" "${own_flags[@]}" -w "$root/runtime/android/android_media.c" -I "$root/runtime/image" -o "$out/android_media.o"
    android_objects=("$out/android_host.o" "$out/android_glue.o" "$out/android_media.o")
fi

if [ "$windows" = 1 ]; then
    "$archiver" "-out:$archive" "$out/runtime_all.o" "$out/logger.o" "$out/yyjson.o" "$out/djinn_json.o" "$out/tier.o" "${image_objects[@]}"
else
    "$archiver" rcs "$archive" "$out/runtime_all.o" "$out/logger.o" "$out/yyjson.o" "$out/djinn_json.o" "$out/tier.o" "${image_objects[@]}" ${android_objects[@]+"${android_objects[@]}"}
fi
echo "$archive"
