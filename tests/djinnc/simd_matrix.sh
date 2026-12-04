#!/usr/bin/env bash
# The std::simd matrix: every operation on every lane type, on shapes that are mostly not powers of two, compared lane by
# lane with the Djinn body that defines it (tests/simd/matrix.djinn). Each lane type is built at -O0, at -O2,
# for --cpu x86-64-v2 and x86-64-v3 (on an x86 host that has them) and for WebAssembly with and without simd128 (when
# wasm-ld and node exist; bf16 is native only), and every build must print the same hashes. SIMD_GROUPS and SIMD_BUILDS narrow a run.
set -eu
compiler="${1:?usage: simd_matrix.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: simd_matrix.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="${SIMD_OUT:-$root/build/unit/simd}"
rm -rf "$out"
mkdir -p "$out/reference"
cd "$root"

fail() { echo "FAIL simd matrix: $1"; exit 1; }

exe=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe" ;; esac
native_flags=(--std-dir "$root/std" --runtime-dir "$runtime" --runtime-lib "$runtime_lib")
if [ -n "${DJINN_USE_LLD:-}" ]; then
    native_flags+=(--lld)
fi

for name in vector mask vectors; do
    sed -e 's/^namespace std::simd;/namespace simdref;/' -e 's/\bvector</rvector</g' -e 's/\bmask</rmask</g' \
        -e 's/\bVectors\b/RVectors/g' "std/simd/$name.djinn" > "$out/reference/ref_$name.djinn"
done

# group <name> <call>...: a program running Matrix.<call kind><types and shape>(rounds) for every call, written
# kind:arguments:rounds.
group() {
    local name="$1" dir="$out/$1" call kind rest args rounds
    shift
    mkdir -p "$dir"
    cp tests/simd/matrix.djinn "$out"/reference/*.djinn "$dir/"
    printf 'project: "simd_%s"
version: "0.1.0"

compiler:
  overflow: "checked"
  entry: "main.djinn"
' "$name" > "$dir/djinn.proj"
    {
        echo "import std::types;"
        echo "import std::simd;"
        echo
        echo "namespace app;"
        echo
        echo "unsafe i32 main() {"
        echo "    mut Tally tally = { .hash = 0, .seed = 0, .failures = 0 };"
        for call in "$@"; do
            kind="${call%%:*}"
            rest="${call#*:}"
            args="${rest%:*}"
            rounds="${rest##*:}"
            echo "    Matrix.$kind<${args/x/, }>(&tally, \"$kind $args\", $rounds);"
        done
        echo "    if (tally.failures != 0) {"
        echo "        return 1;"
        echo "    }"
        echo "    return 0;"
        echo "}"
    } > "$dir/main.djinn"
}

# lanes <type> <shapes> <converted shapes>: the operations of a lane type on each shape, and its conversions to every
# other lane type on the converted ones.
lanes() {
    local calls=() count
    for count in $2; do
        calls+=("shape_of:$1x$count:24")
    done
    for count in $3; do
        calls+=("converting:$1x$count:24")
    done
    group "$1" "${calls[@]}"
}

# One program per lane type: instantiating them all in one takes the compiler far longer than building them apart.
build_group() {
    case "$1" in
        i8) lanes i8 "1 3 16 17 33" "3" ;;
        u8) lanes u8 "1 7 16 32 63 64" "7" ;;
        i16|u16) lanes "$1" "1 5 12 31" "5" ;;
        i32|u32) lanes "$1" "1 3 7 15" "3" ;;
        i64|u64) lanes "$1" "1 3 5 9" "3" ;;
        i128|u128) lanes "$1" "1 3" "3" ;;
        f32|f64) lanes "$1" "1 3 7 9" "3 7" ;;
        f16|bf16) lanes "$1" "1 3 9" "3" ;;
        brain)
            group brain brain:i8x3:24 brain:u16x5:24 brain:i32x7:24 brain:u64x3:24 brain:i128x3:24 brain:f32x7:40 brain:f64x5:40 brain:f16x3:40 ;;
        builtins)
            group builtins differences:8:64 differences:16:64 differences:24:64 differences:32:64 differences:40:64                 differences:64:64 pairs:2:64 pairs:6:64 pairs:8:64 pairs:10:64 pairs:16:64 pairs:18:64 pairs:32:64 pairs:64:64 ;;
        *) fail "unknown group '$1'" ;;
    esac
}
groups="${SIMD_GROUPS:-builtins i8 u8 i16 u16 i32 u32 i64 u64 i128 u128 f32 f64 f16 bf16 brain}"

# Whether this machine runs code built for an x86-64 level.
host_has() {
    mkdir -p "$out/probe"
    printf 'import std::simd;\n\ni32 main() {\n    if (Cpu.%s()) {\n        return 0;\n    }\n    return 1;\n}\n' "$1" > "$out/probe/$1.djinn"
    "$compiler" "$out/probe/$1.djinn" -o "$out/probe/$1$exe" "${native_flags[@]}" > "$out/probe/$1.log" 2>&1 \
        || { cat "$out/probe/$1.log"; fail "the CPU probe must build"; }
    "$out/probe/$1$exe"
}

builds="O0 O2"
case "$(uname -m)" in
    x86_64|amd64)
        if host_has has_sse42; then builds="$builds v2"; else echo "simd matrix: this CPU has no x86-64-v2"; fi
        if host_has has_avx2; then builds="$builds v3"; else echo "simd matrix: this CPU has no x86-64-v3"; fi ;;
esac
wasm_ld="${DJINN_WASM_LD:-wasm-ld}"
if command -v "$wasm_ld" > /dev/null 2>&1 && command -v node > /dev/null 2>&1; then
    builds="$builds wasm wasm-simd128"
else
    echo "simd matrix: no WebAssembly builds (they need $wasm_ld and node)"
fi
builds="${SIMD_BUILDS:-$builds}"

broken=0
for name in $groups; do
    build_group "$name"
    reference=""
    ran=""
    for build in $builds; do
        # WebAssembly has no bf16.
        case "$name:$build" in bf16:wasm*|brain:wasm*) continue ;; esac
        ran="$ran $build"
        target="$out/$name-$build$exe"
        flags=("${native_flags[@]}")
        case "$build" in
            O0) flags+=(-O0) ;;
            O2) flags+=(-O2) ;;
            v2) flags+=(-O2 --cpu x86-64-v2) ;;
            v3) flags+=(-O2 --cpu x86-64-v3) ;;
            wasm|wasm-simd128)
                target="$out/$name-$build.wasm"
                flags=(--std-dir "$root/std" --runtime-dir "$runtime" --target wasm -O2)
                if [ "$build" = wasm-simd128 ]; then flags+=(--features +simd128); fi ;;
        esac
        if ! "$compiler" "$out/$name" -o "$target" "${flags[@]}" > "$out/$name-$build.log" 2>&1; then
            tail -20 "$out/$name-$build.log"
            echo "simd matrix: $name does not build for $build"
            broken=1
            continue
        fi
        status=0
        case "$build" in
            wasm*) node tests/web/run.mjs "$target" > "$out/$name-$build.out" 2> "$out/$name-$build.err" || status=$? ;;
            *) "$target" > "$out/$name-$build.out" 2> "$out/$name-$build.err" || status=$? ;;
        esac
        tr -d '\r' < "$out/$name-$build.out" > "$out/$name-$build.hashes"
        if [ "$status" != 0 ]; then
            grep MISMATCH "$out/$name-$build.hashes" | head -40 || true
            tail -5 "$out/$name-$build.err"
            echo "simd matrix: $name at $build ends with $status"
            broken=1
        fi
        if [ -z "$reference" ]; then
            reference="$build"
        elif ! diff "$out/$name-$reference.hashes" "$out/$name-$build.hashes" > "$out/$name-$build.diff"; then
            head -20 "$out/$name-$build.diff"
            echo "simd matrix: $name gives other results at $build than at $reference"
            broken=1
        fi
    done
    echo "simd matrix: $name done (${ran# })"
done

[ "$broken" = 0 ] || fail "see above"
echo "PASS simd matrix"
