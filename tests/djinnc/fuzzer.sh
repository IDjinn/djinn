#!/usr/bin/env bash
# --sanitize=fuzzer: SanitizerCoverage feeds libFuzzer, which the program drives from its own main through
# LLVMFuzzerRunDriver; with address it finds a heap overflow behind a 4-byte comparison chain. The module constructors
# of the sanitizers go to .init_array (lld and glibc ignore .ctors), so the coverage and the AddressSanitizer globals
# are registered.
set -eu
compiler="${1:?usage: fuzzer.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: fuzzer.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/fuzzer"
rm -rf "$out"
mkdir -p "$out"
cd "$root"

fail() { echo "FAIL fuzzer: $1"; exit 1; }
show() { cat "$1"; fail "$2"; }

if [ "$(uname -s)" != Linux ]; then
    echo "PASS fuzzer (skipped: libFuzzer programs are built on Linux)"
    exit 0
fi
clang="${DJINN_CLANG:-clang}"
builtins="$("$clang" -print-libgcc-file-name -rtlib=compiler-rt 2>/dev/null || true)"
if [ ! -f "${builtins/clang_rt.builtins/clang_rt.fuzzer_no_main}" ]; then
    echo "PASS fuzzer (skipped: no libFuzzer next to $builtins)"
    exit 0
fi

cat > "$out/main.djinn" <<'DJINN'
extern "C" {
    i32 LLVMFuzzerRunDriver(ptr<i32> argc, ptr<ptr<ptr<i8>>> argv, ptr callback);
    i32 __djinn_args_count();
    ptr<i8> __djinn_args_item(i32 index);
}

unsafe i32 one(ptr<u8> data, u64 size) {
    if (size >= 4u && data[0] == (u8)70 && data[1] == (u8)85 && data[2] == (u8)90 && data[3] == (u8)90) {
        ptr<u8> small = (ptr<u8>)__djinn_alloc(4u);
        small[size + 4u] = (u8)1;
        __djinn_free((void*)small);
    }
    return 0;
}

i32 main() {
    unsafe {
        mut i32 count = __djinn_args_count();
        mut ptr<ptr<i8>> items = (ptr<ptr<i8>>)__djinn_alloc_zeroed(((u64)count + 1u) * 8u);
        for (mut i32 i = 0; i < count; i = i + 1) {
            items[i] = __djinn_args_item(i);
        }
        return LLVMFuzzerRunDriver(&count, &items, &one);
    }
}
DJINN

"$compiler" "$out/main.djinn" -o "$out/fuzz" --sanitize=fuzzer,address -O0 --runtime-dir "$runtime" > "$out/build.log" 2>&1 \
    || show "$out/build.log" "the fuzzer did not build"
readelf="$(command -v llvm-readelf || command -v readelf)" || fail "no readelf"
"$readelf" -SW "$out/fuzz" > "$out/sections.txt"
grep -q '\.ctors' "$out/sections.txt" && show "$out/sections.txt" "module constructors are in .ctors, which never runs"

(cd "$out" && ASAN_OPTIONS=detect_leaks=0 timeout 300 ./fuzz -seed=1 -max_total_time=240 > "$out/run.log" 2>&1) && show "$out/run.log" "the fuzzer did not find the overflow"
grep -q 'Loaded 1 modules' "$out/run.log" || show "$out/run.log" "libFuzzer saw no coverage counters"
grep -q 'heap-buffer-overflow' "$out/run.log" || show "$out/run.log" "no AddressSanitizer report"
grep -q 'main.djinn:9' "$out/run.log" || show "$out/run.log" "the report does not point at the Djinn line"
ls "$out"/crash-* > /dev/null 2>&1 || show "$out/run.log" "no crash input written"
grep -q 'FUZZ' "$out"/crash-* || fail "the crash input is not the one that overflows"

"$compiler" "$out/main.djinn" -o "$out/coverage_only" --sanitize=fuzzer -O1 --runtime-dir "$runtime" > "$out/build2.log" 2>&1 \
    || show "$out/build2.log" "--sanitize=fuzzer without address did not build"
(cd "$out" && timeout 60 ./coverage_only -runs=2000 > "$out/run2.log" 2>&1) || show "$out/run2.log" "the coverage-only fuzzer failed"
grep -q 'Loaded 1 modules' "$out/run2.log" || show "$out/run2.log" "no coverage counters without address"

"$compiler" "$out/main.djinn" -o "$out/nope" --sanitize=fuzzer --lld --runtime-lib "$runtime_lib" > "$out/lld.log" 2>&1 \
    && fail "--sanitize=fuzzer with --lld should be refused"
echo "PASS fuzzer"
