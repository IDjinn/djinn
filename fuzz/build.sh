#!/usr/bin/env bash
# Builds every fuzz target of fuzz/targets.json on Linux with LLVM (clang, compiler-rt with libFuzzer):
#
#   bash fuzz/build.sh <seed djinnc> <out dir> [target ...]
#
# The seed compiles djinnc from this checkout (so --sanitize=fuzzer is the one of this source); that djinnc builds the
# runtime and the std with libFuzzer's coverage and AddressSanitizer, then each target. <out>/bin holds the fuzzers,
# <out>/seeds and <out>/dicts what they start from, <out>/targets.json their options.
set -euo pipefail
seed="${1:?usage: build.sh <seed djinnc> <out dir> [target ...]}"
out="${2:?usage: build.sh <seed djinnc> <out dir> [target ...]}"
shift 2
root="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
work="$out/work"
mkdir -p "$work" "$out/bin"
llvm_lib="${LLVM_LIB:-$(llvm-config --libdir 2>/dev/null || echo /usr/lib/llvm-21/lib)}"
llvm_name="${LLVM_NAME:-LLVM-$(llvm-config --version 2>/dev/null | cut -d. -f1 || echo 21)}"
sanitize="${FUZZ_SANITIZE:-fuzzer,address}"
cd "$root"

step() { echo "== $*"; }

wanted() {
    [ "${#selected[@]}" -eq 0 ] && return 0
    local name
    for name in "${selected[@]}"; do [ "$name" = "$1" ] && return 0; done
    return 1
}
selected=("$@")

# djinnc/djinn.proj links the Windows LLVM install; on Linux it is libLLVM-<major>.so
proj="$work/djinnc.proj"
sed "s|'-LC:/dev/llvm-[^']*',|'-L$llvm_lib',|; s|'-lLLVM-C'|'-l$llvm_name'|" djinnc/djinn.proj > "$proj"
if ! cmp -s "$proj" djinnc/djinn.proj; then
    cp djinnc/djinn.proj "$work/djinn.proj.orig"
    cp "$proj" djinnc/djinn.proj
    trap 'cp "$work/djinn.proj.orig" "$root/djinnc/djinn.proj"' EXIT
fi

# FUZZ_REUSE=1 keeps the runtime, djinnc and std of an earlier build (only the targets are built again)
reuse() { [ "${FUZZ_REUSE:-0}" = 1 ] && [ -e "$1" ]; }

step "runtime"
reuse "$work/runtime/libdjinn_runtime.a" || bash tools/build_runtime.sh --out "$work/runtime" > "$work/runtime.log" 2>&1 || { cat "$work/runtime.log"; exit 1; }
step "djinnc (stage1, from the seed)"
reuse "$work/djinnc" || "$seed" djinnc -o "$work/djinnc" --runtime-dir runtime --runtime-lib "$work/runtime/libdjinn_runtime.a" > "$work/djinnc.log" 2>&1 \
    || { tail -40 "$work/djinnc.log"; exit 1; }
djinnc="$work/djinnc"
step "runtime with $sanitize"
reuse "$work/runtime-fuzz/libdjinn_runtime.a" || DJINN_SANITIZE="${sanitize/fuzzer/fuzzer-no-link}" bash tools/build_runtime.sh --out "$work/runtime-fuzz" > "$work/runtime-fuzz.log" 2>&1 \
    || { cat "$work/runtime-fuzz.log"; exit 1; }
runtime_lib="$work/runtime-fuzz/libdjinn_runtime.a"
step "std with $sanitize"
reuse "$work/libs/std.djlib" || bash tools/build_std.sh "$djinnc" "$work/libs/std.djlib" --runtime-dir runtime --sanitize="$sanitize" -O1 > "$work/std.log" 2>&1 \
    || { tail -40 "$work/std.log"; exit 1; }

common=(--runtime-dir runtime --runtime-lib "$runtime_lib" --sanitize="$sanitize" -O1 --lib-dir "$work/libs")
# libs/ui for the html target. Its macros run inside the compiler, so they and the runtime the compiler loads them with
# are built without the sanitizers
step "ui with $sanitize"
ui_flags=(--runtime-dir runtime --runtime-lib "$work/runtime/libdjinn_runtime.a")
reuse "$work/libs/ui.djlib" || { "$djinnc" libs/ui_macros -o "$work/libs/ui_macros.djlib" "${ui_flags[@]}" --lib-dir "$work/libs" \
    && "$djinnc" libs/ui -o "$work/libs/ui.djlib" "${ui_flags[@]}" --lib-dir "$work/libs" --sanitize="$sanitize" -O1; } \
    > "$work/ui.log" 2>&1 || { tail -40 "$work/ui.log"; exit 1; }
failed=()
for name in $(python3 -c 'import json,sys; print(" ".join(t["name"] for t in json.load(open(sys.argv[1]))["targets"]))' fuzz/targets.json); do
    wanted "$name" || continue
    kind="$(python3 -c 'import json,sys; print(next(t["kind"] for t in json.load(open(sys.argv[1]))["targets"] if t["name"]==sys.argv[2]))' fuzz/targets.json "$name")"
    step "$name ($kind)"
    log="$work/$name.log"
    case "$kind" in
        std)
            "$djinnc" "fuzz/targets/$name" -o "$out/bin/$name" "${common[@]}" > "$log" 2>&1 || { tail -30 "$log"; failed+=("$name"); continue; } ;;
        djinnc)
            # the compiler's sources without its main, with the harness and its driver
            mapfile -t sources < <(find djinnc/src -name '*.djinn' ! -name main.djinn ! -name '*_test.djinn' | sort)
            "$djinnc" "${sources[@]}" std/sys/spectre_progress.djinn djinnc/no_std/*.djinn fuzz/common/fuzz_driver.djinn fuzz/targets/"$name"/*.djinn \
                -o "$out/bin/$name" "${common[@]}" --overflow=checked --link-arg "-L$llvm_lib" --link-arg "-l$llvm_name" > "$log" 2>&1 \
                || { tail -30 "$log"; failed+=("$name"); continue; } ;;
        c)
            clang -g -O1 -fsanitize="$sanitize" -fno-omit-frame-pointer -I runtime -I runtime/image \
                fuzz/targets/"$name"/*.c -o "$out/bin/$name" $(tr -d $'\r' < "fuzz/targets/$name/link.txt" 2>/dev/null | sed "s|@RUNTIME@|$work/runtime-fuzz|g") \
                > "$log" 2>&1 || { tail -30 "$log"; failed+=("$name"); continue; } ;;
        *) echo "unknown kind '$kind'"; failed+=("$name"); continue ;;
    esac
done

rm -f "$out"/bin/*.obj "$out"/bin/*.natvis
rm -rf "$out/seeds" "$out/dicts"
cp -r fuzz/seeds "$out/seeds"
python3 fuzz/tools/djinn_seeds.py "$root" "$out/seeds/djinnc_parser" 8192
cp -r fuzz/dicts "$out/dicts"
cp fuzz/targets.json "$out/targets.json"
git -C "$root" rev-parse HEAD > "$out/revision" 2>/dev/null || echo unknown > "$out/revision"

if [ "${#failed[@]}" -gt 0 ]; then
    echo "FAIL: ${failed[*]}"
    exit 1
fi
echo "built: $(ls "$out/bin" | tr '\n' ' ')"
