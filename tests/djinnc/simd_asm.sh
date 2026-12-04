#!/usr/bin/env bash
# The assembly of the std::simd kernels in tests/simd/kernels.djinn for each target: the instructions an operation is
# expected to become, and the ones a CPU without them must not get. Assembly only, so no target needs to run here.
set -eu
compiler="${1:?usage: simd_asm.sh <djinnc>}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/simd_asm"
rm -rf "$out"
mkdir -p "$out"
cd "$root"

fail() { echo "FAIL simd assembly: $1"; exit 1; }

target=""
build() {
    target="$1"
    shift
    "$compiler" tests/simd/kernels.djinn -o "$out/$target.s" --emit-asm --release --std-dir "$root/std" "$@" > "$out/$target.log" 2>&1 \
        || { cat "$out/$target.log"; fail "the kernels must compile for $target"; }
}

# The instructions of one function, without comments, labels or directives.
body() {
    tr -d '\r' < "$out/$target.s" | awk -v name="$1" '
        !inside { if (index($0, name ":") == 1) { inside = 1 } next }
        /func_end|end_function/ { exit }
        { sub(/[ \t]*(#|\/\/).*/, ""); if ($0 !~ /^[ \t]*\./ && $0 !~ /:$/ && $0 != "") { print } }'
}

# has <function> <extended regex of one instruction>
has() {
    local text
    text="$(body "$1")"
    [ -n "$text" ] || fail "$target has no function '$1'"
    grep -qE "(^|[[:space:]])($2)([[:space:]]|\$)" <<< "$text" || { echo "$text"; fail "$target: '$1' has no $2"; }
}

lacks() {
    local text
    text="$(body "$1")"
    [ -n "$text" ] || fail "$target has no function '$1'"
    if grep -qE "(^|[[:space:]])($2)([[:space:]]|\$)" <<< "$text"; then
        echo "$text"
        fail "$target: '$1' must not use $2"
    fi
}

build x86-64 --target x86_64-linux-gnu
has mix pmuludq
has mix paddq
has madd pmaddwd
has sad psadbw
has saturate paddusb
has average pavgb
has bits pmovmskb
has population psadbw
lacks table "v?pshufb"
lacks fused "vfmadd[0-9]+ps"
has fused "callq?[[:space:]]+fmaf(@PLT)?"

build x86-64-v3 --target x86_64-linux-gnu --cpu x86-64-v3
has mix vpmuludq
has table vpshufb
has madd vpmaddwd
has sad vpsadbw
has saturate vpaddusb
has average vpavgb
has fused "vfmadd[0-9]+ps"
has bits vpmovmskb
has population vpshufb
lacks population "vpopcnt[bwdq]"

build x86-64-v4 --target x86_64-linux-gnu --cpu x86-64-v4
has fused "vfmadd[0-9]+ps"
has bits "kmov[wdq]"
lacks population "vpopcnt[bwdq]"

build icelake-server --target x86_64-linux-gnu --cpu icelake-server
has population vpopcntq

build aarch64 --target aarch64-linux-gnu
has mix "umlal|umull"
has table tbl
has madd smull
has saturate uqadd
has average urhadd
has fused fmla
has population cnt

build wasm-simd128 --target wasm32-unknown-unknown --features +simd128
has mix i64x2.mul
has table i8x16.swizzle
has saturate i8x16.add_sat_u
# avgr_u, or the same average spelled with shifts: it depends on the patch release of LLVM 21.
has average "i8x16.avgr_u|i8x16.shr_u"
has bits i8x16.bitmask

build wasm --target wasm32-unknown-unknown
for kernel in mix table madd sad saturate average fused bits population; do
    lacks "$kernel" "(v128|i8x16|i16x8|i32x4|i64x2|f32x4|f64x2)\.[a-z0-9_]+"
done

echo "PASS simd assembly"
