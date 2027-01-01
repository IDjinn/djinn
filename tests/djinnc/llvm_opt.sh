#!/usr/bin/env bash
set -eu
compiler="${1:?usage: llvm_opt.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: llvm_opt.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/llvm_opt"
mkdir -p "$out"
cd "$root"
flags=(--runtime-dir "$runtime" --runtime-lib "$runtime_lib")
if [ -n "${DJINN_USE_LLD:-}" ]; then
    flags+=(--lld)
fi

nm_tool=nm
command -v llvm-nm > /dev/null 2>&1 && nm_tool=llvm-nm

fail() { echo "FAIL llvm_opt: $1"; exit 1; }

exe=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe" ;; esac
cat > "$out/app.djinn" <<'SOURCE'
extern "C" {
    i32 printf(ptr<i8> format, ...);
}

[NonNull]
i32* identity(i32* value) {
    return value;
}

i32 hidden_helper(i32 x) {
    return x * 3 + 1;
}

[Export]
i32 exported_helper(i32 x) {
    return x + 7;
}

i32 main() {
    mut i32 sum = 0;
    [Unroll(4)]
    for (mut i32 i = 0; i < 8; i++) { sum = sum + i; }
    [NoVectorize]
    for (mut i32 i = 0; i < 8; i++) { sum = sum + i; }
    i32 value = 5;
    i32* same = identity(&value);
    printf("%d\n", hidden_helper(*same));
    return 0;
}
SOURCE

"$compiler" "$out/app.djinn" -O2 -o "$out/app$exe" --keep-ir "${flags[@]}" > "$out/app.log" 2>&1 || { cat "$out/app.log"; fail "the program must compile"; }
[ "$("$out/app$exe")" = "16" ] || fail "the program must print 16"

grep -Eq "define [^@]*nonnull[^@]* @identity" "$out/app$exe.ll" || fail "[NonNull] on a pointer function must mark its return value nonnull"

symbols="$("$nm_tool" "$out/app$exe.obj")"
grep -q '!"llvm.loop.unroll.count", i32 4' "$out/app$exe.ll" || fail "[Unroll(n)] must emit llvm.loop.unroll.count"
grep -q '!"llvm.loop.vectorize.enable", i1 false' "$out/app$exe.ll" || fail "[NoVectorize] must emit llvm.loop.vectorize.enable false"

echo "$symbols" | grep -q " T main" || fail "main must stay exported"
echo "$symbols" | grep -q " T exported_helper" || fail "[Export] must keep a function external"
if echo "$symbols" | grep -q "hidden_helper"; then
    fail "a function nobody references must be internalized and removed"
fi


cat > "$out/inl_lib.djinn" <<'SOURCE'
namespace inlib;

public i32 triple(i32 x) {
    return x * 3 + 1;
}

public i32 clamp_low(i32 x, i32 low) {
    if (x < low) {
        return low;
    }
    return x;
}
SOURCE
cat > "$out/inl_app.djinn" <<'SOURCE'
i32 main() {
    return inlib::triple(inlib::clamp_low(4, 1)) - 13;
}
SOURCE
"$compiler" "$out/inl_lib.djinn" --library -O2 -o "$out/inlib.djlib" "${flags[@]}" > "$out/inl_lib.log" 2>&1 || { cat "$out/inl_lib.log"; fail "the library must build"; }
"$compiler" --inspect-lib "$out/inlib.djlib" | grep -q "bitcode:" || fail "an optimized library must carry a bitcode section"
"$compiler" "$out/inl_app.djinn" --lib "$out/inlib.djlib" -O2 -o "$out/inl_app$exe" "${flags[@]}" > "$out/inl_app.log" 2>&1 || { cat "$out/inl_app.log"; fail "the consumer must build"; }
"$out/inl_app$exe" || fail "the consumer must return 0"
if "$nm_tool" "$out/inl_app$exe.obj" | grep -q "inlib"; then
    fail "small library functions must be inlined into the consumer"
fi
"$compiler" "$out/inl_lib.djinn" --library -o "$out/inlib_o0.djlib" "${flags[@]}" > /dev/null 2>&1
"$compiler" --inspect-lib "$out/inlib_o0.djlib" | grep -q "bitcode: *[1-9]" || fail "an unoptimized library must carry bitcode too"
# A block that is only lent, of any alignment or of either branch, comes from the stack (issue 398); one the callee keeps
# or frees does not. It is here and not in the conformance suite, whose binaries have stack frames.
cat > "$out/lent.djinn" <<'SOURCE'
import std::types;
import std::memory;
import std::libc;
extern "C" { void __djinn_alloc_stats(u64* out); }
struct Point { i64 x; i64 y; }
[Align(64)] struct Lane { i64 a; i64 b; }
unsafe static mut i32 seed = 3;
unsafe static mut ptr<Point> kept = null;

[NoInline] i64 look(Point* p) { return p.x + p.y; }
[NoInline] i64 lane(Lane* p) { return p.a + p.b; }
[NoInline] unsafe i64 keep(Point* p) { kept = (ptr<Point>)p; return p.x; }
[NoInline] unsafe i64 free_it(Point* p) { i64 x = p.x; __djinn_free((void*)p); return x; }

[NoInline] i64 lent(i64 n) { owner<Point> p = owner<Point>({ .x = n, .y = 2 }); return look(p.get()); }
[NoInline] i64 aligned(i64 n) { owner<Lane> p = owner<Lane>({ .a = n, .b = 2 }); return lane(p.get()); }
[NoInline] i64 kept_address(i64 n) { owner<Point> p = owner<Point>({ .x = n, .y = 2 }); unsafe { return keep(p.get()); } }
[NoInline] unsafe i64 freed(i64 n) {
    Point* p = (Point*)__djinn_alloc(16u);
    p.x = n;
    p.y = 0;
    return free_it(p);
}
[NoInline] unsafe i64 branches(i64 n) {
    mut ptr<Point> p = null;
    if (n > 5) {
        p = (ptr<Point>)__djinn_alloc(16u);
        p[0] = { .x = n, .y = 1 };
    } else {
        p = (ptr<Point>)__djinn_alloc(16u);
        p[0] = { .x = 7, .y = n };
    }
    i64 got = look((Point*)p);
    __djinn_free((void*)p);
    return got;
}

unsafe u64 allocations() {
    mut u64[5] counted = {};
    __djinn_alloc_stats(&counted[0]);
    return counted[0];
}

i32 main() {
    unsafe {
        i64 n = (i64)atomic_load(&seed);
        u64 start = allocations();
        if (lent(n) != 5 || allocations() != start) { return 1; }
        if (aligned(n) != 5 || allocations() != start) { return 2; }
        if (branches(n) != 10 || branches(n + 5) != 9 || allocations() != start) { return 3; }
        if (kept_address(n) != 3 || allocations() != start + 1u) { return 4; }
        if (freed(n) != 3 || allocations() != start + 2u) { return 5; }
    }
    return 42;
}
SOURCE
"$compiler" "$out/lent.djinn" --std --release --overflow=checked -o "$out/lent$exe" "${flags[@]}" > "$out/lent.log" 2>&1 || { cat "$out/lent.log"; fail "the program with lent blocks must compile"; }
code=0
"$out/lent$exe" || code=$?
[ "$code" = "42" ] || fail "blocks that are only lent must come from the stack (check $code)"
echo "PASS llvm_opt"
