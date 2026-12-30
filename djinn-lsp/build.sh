#!/usr/bin/env bash
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
djinnc="${1:-${DJINNC:-djinnc}}"
runtime="${2:-$here/../runtime}"
clang="${DJINN_CLANG:-clang}"
mkdir -p "$here/build/runtime"
out="$here/build/djinn-lsp"
lib="$here/build/runtime/libdjinn_runtime.a"
extra=()
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) out="$out.exe"; lib="$here/build/runtime/djinn_runtime.lib";; *) extra=(--link-arg -lm);; esac
sources="runtime_all logger third_party/yyjson/yyjson json/djinn_json"
objects=()
for source in $sources; do
    object="$here/build/runtime/$(basename "$source").o"
    "$clang" -c -O2 -I "$runtime" "$runtime/$source.c" -o "$object"
    objects+=("$object")
done
rm -f "$lib"
llvm-ar rcs "$lib" "${objects[@]}" 2>/dev/null || ar rcs "$lib" "${objects[@]}"
# an optimized build, from a compiler that knows the build variants
if "$djinnc" --help 2>/dev/null | grep -q -- '--release'; then
    extra+=(--release)
fi
# The compiler's front end is compiled into the server, and it only builds against a prebuilt std: compiled along with
# it, the std takes over the compiler's 'str.view' and 'Target' (E3052, E3017).
bash "$here/../tools/build_std.sh" "$djinnc" "$here/build/libs/std.djlib" "${extra[@]}" \
    --runtime-dir "$runtime" --runtime-lib "$lib"
"$djinnc" "$here" -o "$out" --lib-dir "$here/build/libs" --runtime-dir "$runtime" --runtime-lib "$lib" "${extra[@]}"
echo "built $out"
