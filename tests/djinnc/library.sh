#!/usr/bin/env bash
# Library (.djlib) checks: no source text in the file, generics/constexpr/macros/proc macros/private/sync/reflection across
# the boundary, the format guards, and inlining across the boundary for every library optimization level.
set -eu
compiler="${1:?usage: library.sh <djinnc> [runtime lib] [runtime dir]}"
runtime_lib="${2:-}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/library"
rm -rf "$out"
mkdir -p "$out"
cd "$root"
flags=(--runtime-dir "$runtime")
if [ -n "$runtime_lib" ]; then
    flags+=(--runtime-lib "$runtime_lib")
fi
if [ -n "${DJINN_USE_LLD:-}" ]; then
    flags+=(--lld)
fi
exe=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe" ;; esac

fail() { echo "FAIL library: $1"; exit 1; }

sample="$root/tests/djinnc/library"

# --- the sample: a library with a macro, generics, constexpr, reflection, and an app that exits with 35
"$compiler" "$sample/mathlib.djinn" --library -o "$out/mathlib.djlib" "${flags[@]}" > "$out/mathlib.log" 2>&1 || { cat "$out/mathlib.log"; fail "the sample library must build"; }
"$compiler" --inspect-lib "$out/mathlib.djlib" > "$out/mathlib.inspect" || fail "--inspect-lib must work"
grep -q "integrity:  ok" "$out/mathlib.inspect" || fail "--inspect-lib must report the integrity"
grep -q "bitcode:" "$out/mathlib.inspect" || fail "--inspect-lib must list the bitcode line"
"$compiler" --inspect-lib "$out/mathlib.djlib" --sections-only > "$out/mathlib.brief"
if grep -q "// ----" "$out/mathlib.brief"; then fail "--sections-only must not dump the interface"; fi
grep -q "interface:" "$out/mathlib.brief" || fail "--sections-only must list the sections"
if grep -q "secret implementation detail" "$out/mathlib.djlib"; then fail "the library must not contain comments"; fi
if grep -q "namespace mathlib;" "$out/mathlib.djlib"; then fail "the library must not contain source text"; fi
"$compiler" "$sample/app.djinn" --lib "$out/mathlib.djlib" -o "$out/app$exe" "${flags[@]}" > "$out/app.log" 2>&1 || { cat "$out/app.log"; fail "the app must build against the library"; }
status=0
"$out/app$exe" > /dev/null || status=$?
[ "$status" = "$(cat "$sample/app.exit")" ] || fail "the app must exit with $(cat "$sample/app.exit"), got $status"

# --- format guards: a greater version and an interface of another build are refused
python_patch() {
    # $1 input, $2 output, $3 offset, $4 hex byte
    printf '%s' "$4" | xxd -r -p | dd of="$2" bs=1 seek="$3" conv=notrunc status=none
}
cp "$out/mathlib.djlib" "$out/future.djlib"
python_patch "$out/mathlib.djlib" "$out/future.djlib" 8 "02"
if "$compiler" "$sample/app.djinn" --lib "$out/future.djlib" -o "$out/future$exe" "${flags[@]}" > "$out/future.log" 2>&1; then fail "a greater format version must be rejected"; fi
grep -q "unsupported library version" "$out/future.log" || { cat "$out/future.log"; fail "a greater format version must say so"; }

# version policy: another major.minor is refused (build it again), another patch is accepted
cp "$out/mathlib.djlib" "$out/minor.djlib"
python_patch "$out/mathlib.djlib" "$out/minor.djlib" 28 "000200"  # patch, minor, major: 0.2.0
python_patch "$out/mathlib.djlib" "$out/minor.djlib" 104 "0000000000000000"  # unseal: this test is about the version policy
if "$compiler" "$sample/app.djinn" --lib "$out/minor.djlib" -o "$out/minor$exe" "${flags[@]}" > "$out/minor.log" 2>&1; then fail "a library of another compiler version must be rejected"; fi
grep -q "written by djinnc 0.2.0" "$out/minor.log" || { cat "$out/minor.log"; fail "the version message must name the compiler that wrote the library"; }
cp "$out/mathlib.djlib" "$out/patch.djlib"
python_patch "$out/mathlib.djlib" "$out/patch.djlib" 28 "c8"  # patch 200, which no release has
python_patch "$out/mathlib.djlib" "$out/patch.djlib" 104 "0000000000000000"  # unseal: this test is about the version policy
"$compiler" "$sample/app.djinn" --lib "$out/patch.djlib" -o "$out/patch$exe" "${flags[@]}" > "$out/patch.log" 2>&1 || { cat "$out/patch.log"; fail "a library of another patch version must be accepted"; }
# the header records the compiler that wrote the library; releases up to 0.7.22 all recorded 0.1.0 and are refused
version="$(sed -n 's/.*return "\([0-9][0-9.]*\).*/\1/p' "$root/djinnc/src/support/version.djinn")"
tr -d '\r' < "$out/mathlib.inspect" | grep -q "written by djinnc $version\$" || { cat "$out/mathlib.inspect"; fail "--inspect-lib must name djinnc $version"; }
cp "$out/mathlib.djlib" "$out/old.djlib"
python_patch "$out/mathlib.djlib" "$out/old.djlib" 28 "000100"
python_patch "$out/mathlib.djlib" "$out/old.djlib" 104 "0000000000000000"  # unseal: this test is about the version policy
if "$compiler" "$sample/app.djinn" --lib "$out/old.djlib" -o "$out/old$exe" "${flags[@]}" > "$out/old.log" 2>&1; then fail "a library stamped 0.1.0 must be rejected"; fi
grep -q "written by djinnc 0.1.0" "$out/old.log" || { cat "$out/old.log"; fail "the version message must name 0.1.0"; }

# interface hash: a header that names another interface marks the library stale
"$compiler" --inspect-lib "$out/mathlib.djlib" --sections-only | grep -q "interface hash:" || fail "--inspect-lib must show the interface hash"
cp "$out/mathlib.djlib" "$out/stale.djlib"
python_patch "$out/mathlib.djlib" "$out/stale.djlib" 96 "7a7b"
if "$compiler" "$sample/app.djinn" --lib "$out/stale.djlib" -o "$out/stale$exe" "${flags[@]}" > "$out/stale.log" 2>&1; then fail "a stale interface hash must be rejected"; fi
grep -qE "is stale|corrupted" "$out/stale.log" || { cat "$out/stale.log"; fail "a stale library must say so"; }

# header hash: the header and the section table are sealed, so a change to either is refused
"$compiler" --inspect-lib "$out/mathlib.djlib" --sections-only | grep -q "header hash: *ok" || fail "--inspect-lib must show an intact header hash"
cp "$out/mathlib.djlib" "$out/sealed.djlib"
python_patch "$out/mathlib.djlib" "$out/sealed.djlib" 40 "7a"
if "$compiler" "$sample/app.djinn" --lib "$out/sealed.djlib" -o "$out/sealed$exe" "${flags[@]}" > "$out/sealed.log" 2>&1; then fail "a changed header must be rejected"; fi
grep -q "header or section table" "$out/sealed.log" || { cat "$out/sealed.log"; fail "a changed header must say so"; }
"$compiler" --inspect-lib "$out/sealed.djlib" --sections-only | grep -q "DAMAGED" || fail "--inspect-lib must flag a damaged header"

# compression: interface and bitcode are stored as LZ4 blocks, --no-compress keeps them raw, a damaged one is refused
"$compiler" --inspect-lib "$out/mathlib.djlib" | grep -q "stored: .* bytes (lz4)" || fail "the interface and bitcode of a library must be stored compressed"
"$compiler" "$sample/mathlib.djinn" --library --no-compress -o "$out/raw.djlib" "${flags[@]}" > "$out/raw.log" 2>&1 || { cat "$out/raw.log"; fail "library --no-compress must build"; }
if "$compiler" --inspect-lib "$out/raw.djlib" | grep -q "(lz4)"; then fail "--no-compress must store the sections raw"; fi
[ "$(stat -c %s "$out/raw.djlib")" -gt "$(stat -c %s "$out/mathlib.djlib")" ] || fail "the compressed library must be smaller than the raw one"
"$compiler" "$sample/app.djinn" --lib "$out/raw.djlib" -o "$out/raw_app$exe" "${flags[@]}" > "$out/raw_app.log" 2>&1 || { cat "$out/raw_app.log"; fail "an app must build against a raw library"; }
size=$(stat -c %s "$out/mathlib.djlib")
cp "$out/mathlib.djlib" "$out/damaged.djlib"
python_patch "$out/mathlib.djlib" "$out/damaged.djlib" $((size - 3)) "5a5a5a"
if "$compiler" "$sample/app.djinn" --lib "$out/damaged.djlib" -o "$out/damaged$exe" "${flags[@]}" > "$out/damaged.log" 2>&1; then fail "a damaged compressed section must be rejected"; fi
grep -q "corrupted" "$out/damaged.log" || { cat "$out/damaged.log"; fail "a damaged compressed section must say corrupted"; }

# --- features across the boundary
cat > "$out/features_lib.djinn" <<'SOURCE'
namespace featurelib;

[Reflect]
struct Pair<T> {
    T first;
    T second;

    public T sum() {
        return this.first + this.second;
    }
}

[Reflect]
struct Plain {
    i32 value;
}

constexpr i32 triple_const(i32 x) {
    return x * 3;
}

macro negate {
    (expression v) => { 0 - v }
}

T biggest<T>(T a, T b) {
    if (a > b) {
        return a;
    }
    return b;
}

public sync i32 blocking(i32 x) {
    return x + 1;
}

public async task<i32> asynchronous(i32 x) {
    return x + 2;
}

private i32 hidden(i32 x) {
    return x;
}

public i32 shown(i32 x) {
    return hidden(x) + 1;
}
SOURCE
cat > "$out/features_app.djinn" <<'SOURCE'
namespace app;
import featurelib;

extern "C" {
    i32 printf(ptr<i8> format, ...);
}

unsafe task<i32> main() {
    const i32 FIXED = triple_const(4);
    Pair<i32> p = { .first = 3, .second = 4 };
    i32 a = p.sum() + biggest(2, 9) + negate(5) + FIXED + shown(1);
    i32 b = blocking(1) + await asynchronous(1);
    printf("%d %d %d %d\n", a, b, Reflection.type_count(), typeof(Plain).id);
    return 0;
}
SOURCE
"$compiler" "$out/features_lib.djinn" --library --reflect-all -o "$out/features.djlib" "${flags[@]}" > "$out/features_lib.log" 2>&1 || { cat "$out/features_lib.log"; fail "feature library must build"; }
"$compiler" "$out/features_app.djinn" --lib "$out/features.djlib" --reflect-all -o "$out/features_lib_app$exe" "${flags[@]}" > "$out/features_a.log" 2>&1 || { cat "$out/features_a.log"; fail "feature app must build against the library"; }
"$compiler" "$out/features_lib.djinn" "$out/features_app.djinn" --reflect-all -o "$out/features_src_app$exe" "${flags[@]}" > "$out/features_b.log" 2>&1 || { cat "$out/features_b.log"; fail "feature app must build from source"; }
"$out/features_lib_app$exe" > "$out/features_lib.out" || fail "library build must run"
"$out/features_src_app$exe" > "$out/features_src.out" || fail "source build must run"
cmp -s "$out/features_lib.out" "$out/features_src.out" || { cat "$out/features_lib.out" "$out/features_src.out"; fail "generics, constexpr, macros, reflection and TypeInfo ids must match the source build"; }

cat > "$out/private_use.djinn" <<'SOURCE'
namespace app;
import featurelib;

i32 main() {
    return hidden(1);
}
SOURCE
if "$compiler" "$out/private_use.djinn" --lib "$out/features.djlib" -o "$out/private_use$exe" "${flags[@]}" > "$out/private_use.log" 2>&1; then fail "a private function of a library must not be callable"; fi
grep -q "E3062" "$out/private_use.log" || { cat "$out/private_use.log"; fail "private access through a library must report E3062"; }

cat > "$out/sync_use.djinn" <<'SOURCE'
namespace app;
import featurelib;

task<i32> main() {
    return await blocking(1);
}
SOURCE
if "$compiler" "$out/sync_use.djinn" --lib "$out/features.djlib" -o "$out/sync_use$exe" "${flags[@]}" > "$out/sync_use.log" 2>&1; then fail "awaiting a sync function of a library must be rejected"; fi

# --- procedural macros keep running from the library object (needs std)
std_dir="$root/build/unit/libs"
if [ -f "$std_dir/std.djlib" ]; then
    cat > "$out/proc_lib.djinn" <<'SOURCE'
import std::meta;
namespace demo;

TokenStream expand_double(TokenStream input) {
    mut TokenStream out = TokenStream.create();
    out.push(Token.open("("));
    out.append(input);
    out.push(Token.close(")"));
    out.push(Token.punct("*"));
    out.push(Token.number("2"));
    return out;
}

proc macro double => expand_double;
SOURCE
    cat > "$out/proc_app.djinn" <<'SOURCE'
import demo;

i32 main() {
    return double!(3 + 4) + double!{1};
}
SOURCE
    std_flags=("${flags[@]}" --lib-dir "$std_dir" --std-dir "$root/std" --std)
    "$compiler" "$out/proc_lib.djinn" --library -o "$out/demo.djlib" "${std_flags[@]}" > "$out/proc_lib.log" 2>&1 || { cat "$out/proc_lib.log"; fail "proc macro library must build"; }
    "$compiler" "$out/proc_app.djinn" --lib "$out/demo.djlib" -o "$out/proc_app$exe" "${std_flags[@]}" > "$out/proc_app.log" 2>&1 || { cat "$out/proc_app.log"; fail "proc macro app must build"; }
    status=0
    "$out/proc_app$exe" || status=$?
    [ "$status" = 16 ] || fail "the proc macro must expand from the library (exit 16, got $status)"

    # a handler runs code of the core and the std ('==' and 'switch' on str, interpolation), with a prebuilt std.djlib
    # and with the std compiled from source
    cat > "$out/words_lib.djinn" <<'SOURCE'
import std::meta;
namespace words;

TokenStream expand_pick(TokenStream input) {
    Token token = input.get(0);
    i32 chosen = token.text switch { "a" => 1, "b" => 2, _ => 0 };
    i32 equal = token.text == "b" ? 40 : 0;
    mut TokenStream out = TokenStream.create();
    f64 half = 0.5;
    string text = $"{chosen + equal}{half}";
    out.push(Token.number(text == "420.5" ? "42" : "1"));
    return out;
}

proc macro pick => expand_pick;
SOURCE
    cat > "$out/words_app.djinn" <<'SOURCE'
import words;

i32 main() {
    return pick!(b);
}
SOURCE
    mkdir -p "$out/no_std"
    for libs in "$std_dir" "$out/no_std"; do
        words_flags=("${flags[@]}" --lib-dir "$libs" --std-dir "$root/std" --std)
        "$compiler" "$out/words_lib.djinn" --library -o "$out/words.djlib" "${words_flags[@]}" > "$out/words_lib.log" 2>&1 || { cat "$out/words_lib.log"; fail "the proc macro library using str must build ($libs)"; }
        "$compiler" "$out/words_app.djinn" --lib "$out/words.djlib" -o "$out/words_app$exe" "${words_flags[@]}" > "$out/words_app.log" 2>&1 || { cat "$out/words_app.log"; fail "'==' and 'switch' on str must work in a proc macro ($libs)"; }
        status=0
        "$out/words_app$exe" || status=$?
        [ "$status" = 42 ] || fail "the proc macro using str must expand to 42, got $status ($libs)"
        # the same library lends its macros to a program compiled to JavaScript
        "$compiler" "$out/words_app.djinn" --lib "$out/words.djlib" --target web --check "${words_flags[@]}" > "$out/words_web.log" 2>&1 || { cat "$out/words_web.log"; fail "a web program must run the proc macro using str ($libs)"; }
    done
fi

# --- inlining across the boundary: the library at every level, the consumer with and without -g
cat > "$out/fastlib.djinn" <<'SOURCE'
namespace fastlib;

public i32 triple(i32 x) {
    return x * 3 + 1;
}
SOURCE
cat > "$out/fastapp.djinn" <<'SOURCE'
namespace app;
import fastlib;

extern "C" {
    i32 rand();
}

i32 main() {
    return triple(rand()) & 1;
}
SOURCE
build_fast() { # <name> <library flags...>
    name="$1"; shift
    "$compiler" "$out/fastlib.djinn" --library -o "$out/$name.djlib" "$@" "${flags[@]}" > "$out/$name.log" 2>&1 || { cat "$out/$name.log"; fail "library $name must build"; }
    "$compiler" --inspect-lib "$out/$name.djlib" | grep -q "bitcode: " || fail "library $name must have a bitcode section"
}
build_fast fast_o0 -O0
build_fast fast_o3 -O3
build_fast fast_g -O0 -g
build_fast fast_o3g -O3 -g
inlined() { # <library> <consumer flags...>: 0 when the call to triple is gone from the optimized IR
    lib="$1"; shift
    "$compiler" "$out/fastapp.djinn" --lib "$out/$lib.djlib" --emit-ir -o "$out/ir_$lib" "$@" "${flags[@]}" > "$out/ir.log" 2>&1 || { cat "$out/ir.log"; fail "consumer of $lib must compile"; }
    if grep -q "call .*triple" "$out/ir_$lib.ll"; then return 1; fi
    return 0
}
for lib in fast_o0 fast_o3 fast_g fast_o3g; do
    inlined "$lib" -O3 || fail "$lib: a consumer at -O3 must inline the library function"
    inlined "$lib" -O3 -g || fail "$lib: a consumer at -O3 -g must inline the library function"
    if inlined "$lib" -O0; then fail "$lib: a consumer at -O0 must not inline"; fi
    if inlined "$lib" -O3 --tiered; then fail "$lib: a --tiered consumer must not inline"; fi
done
# the bitcode of a -g library carries no debug bookkeeping: about the size of the one without -g
plain=$("$compiler" --inspect-lib "$out/fast_o0.djlib" --sections-only | grep -o 'bitcode: *[0-9]*' | grep -o '[0-9]*$')
debug=$("$compiler" --inspect-lib "$out/fast_g.djlib" --sections-only | grep -o 'bitcode: *[0-9]*' | grep -o '[0-9]*$')
[ $((debug * 10)) -le $((plain * 12)) ] && [ $((plain * 10)) -le $((debug * 12)) ] || fail "the bitcode must not depend on -g (plain $plain bytes, -g $debug bytes)"

# [ForceInline] keeps a body in the bitcode past the size limit
{
    printf 'namespace forcedlib;\n\nunsafe static mut i32 hits = 0;\n'
    for name in forced_steps plain_steps counted_steps; do
        attribute="[ForceInline] "
        [ "$name" = plain_steps ] && attribute=""
        printf '\n%spublic i32 %s(i32 x) {\n    mut i32 a = x;\n' "$attribute" "$name"
        for _ in $(seq 1 30); do printf '    a = a + 1;\n'; done
        [ "$name" = counted_steps ] && printf '    hits = hits + 1;\n'
        printf '    return a;\n}\n'
    done
    printf '\n[ForceInline] public async task<i32> forced_wait(i32 x) {\n    return x;\n}\n'
} > "$out/forcedlib.djinn"
cat > "$out/forcedapp.djinn" <<'SOURCE'
namespace app;
import forcedlib;

extern "C" {
    i32 rand();
}

i32 main() {
    i32 seed = rand() & 1023;
    return forced_steps(seed) + plain_steps(seed) + counted_steps(seed) - 3 * seed - 90;
}
SOURCE
for level in -O0 -O3 "-O0 -g"; do
    # shellcheck disable=SC2086
    "$compiler" "$out/forcedlib.djinn" --library --no-async-elision -o "$out/forced.djlib" $level "${flags[@]}" > "$out/forced.log" 2>&1 || { cat "$out/forced.log"; fail "forced library must build ($level)"; }
    grep -q "cannot inline \[ForceInline\] '.*forced_wait" "$out/forced.log" || { cat "$out/forced.log"; fail "a [ForceInline] body that cannot cross must be reported ($level)"; }
    if grep -q "cannot inline \[ForceInline\] '.*_steps" "$out/forced.log"; then fail "a portable [ForceInline] body must not be reported ($level)"; fi
    for consumer in -O1 -O3; do
        "$compiler" "$out/forcedapp.djinn" --lib "$out/forced.djlib" --emit-ir -o "$out/ir_forced" "$consumer" "${flags[@]}" > "$out/forced_ir.log" 2>&1 || { cat "$out/forced_ir.log"; fail "consumer of the forced library must compile"; }
        if grep -q "call .*forced_steps" "$out/ir_forced.ll"; then fail "[ForceInline] above the limit must be inlined ($level, consumer $consumer)"; fi
        grep -q "call .*plain_steps" "$out/ir_forced.ll" || fail "a large function without [ForceInline] must stay a call ($level, consumer $consumer)"
        if grep -q "call .*counted_steps" "$out/ir_forced.ll"; then fail "a body using a global of the library must be inlined ($level, consumer $consumer)"; fi
    done
    "$compiler" "$out/forcedapp.djinn" --lib "$out/forced.djlib" -o "$out/forcedapp$exe" -O3 "${flags[@]}" > "$out/forced_app.log" 2>&1 || { cat "$out/forced_app.log"; fail "the forced app must link"; }
    status=0
    "$out/forcedapp$exe" || status=$?
    [ "$status" = 0 ] || fail "the forced app must exit with 0, got $status"
done

# incremental rebuild: the same sources keep the existing file (same bytes and timestamp), a change rewrites it
"$compiler" "$out/fastlib.djinn" --library -o "$out/again.djlib" -O3 "${flags[@]}" > "$out/again.log" 2>&1 || { cat "$out/again.log"; fail "library again must build"; }
cp -p "$out/again.djlib" "$out/again.keep"
sleep 1
"$compiler" "$out/fastlib.djinn" --library -o "$out/again.djlib" -O3 "${flags[@]}" > "$out/again2.log" 2>&1 || { cat "$out/again2.log"; fail "library again must rebuild"; }
cmp -s "$out/again.djlib" "$out/again.keep" || fail "an unchanged library must keep its bytes"
[ ! "$out/again.djlib" -nt "$out/again.keep" ] || fail "an unchanged library must keep its timestamp"
sed 's/ 3 + 1/ 5 + 1/' "$out/fastlib.djinn" > "$out/fastlib2.djinn"
cmp -s "$out/fastlib.djinn" "$out/fastlib2.djinn" && fail "the incremental test needs a different source"
"$compiler" "$out/fastlib2.djinn" --library -o "$out/again.djlib" -O3 "${flags[@]}" > "$out/again3.log" 2>&1 || { cat "$out/again3.log"; fail "library again must rebuild after a change"; }
cmp -s "$out/again.djlib" "$out/again.keep" && fail "a changed library must be rewritten"

# --- libraries built on other libraries: recorded, loaded transitively, and checked
deps="$out/deps"
mkdir -p "$deps/libs" "$deps/elsewhere"
cat > "$deps/base.djinn" <<'SOURCE'
namespace base;

macro twice {
    (expression v) => { (v) * 2 }
}

public i32 seven() {
    return 7;
}
SOURCE
cat > "$deps/mid.djinn" <<'SOURCE'
namespace mid;
import base;

public T plus_base<T>(T value) {
    return value + (T)twice!(seven());
}

public i32 eight() {
    return seven() + 1;
}
SOURCE
cat > "$deps/top.djinn" <<'SOURCE'
namespace top;
import mid;

public i32 total(i32 x) {
    return plus_base<i32>(x) + eight();
}
SOURCE
cat > "$deps/app.djinn" <<'SOURCE'
import top;

i32 main() {
    return total(20);
}
SOURCE
build_dep() { # <name> <source> <out directory> <flags...>
    name="$1"; source="$2"; into="$3"; shift 3
    "$compiler" "$source" --library -o "$into/$name.djlib" "$@" "${flags[@]}" > "$deps/$name.log" 2>&1 || { cat "$deps/$name.log"; fail "library $name must build"; }
}
dep_app() { # <expected status> <consumer flags...>
    expected="$1"; shift
    "$compiler" "$deps/app.djinn" -o "$deps/app$exe" "$@" "${flags[@]}" > "$deps/app.log" 2>&1 || { cat "$deps/app.log"; fail "the app over dependent libraries must build ($*)"; }
    status=0
    "$deps/app$exe" || status=$?
    [ "$status" = "$expected" ] || fail "the app over dependent libraries must exit with $expected, got $status ($*)"
}
dep_error() { # <message> <consumer flags...>
    message="$1"; shift
    if "$compiler" "$deps/app.djinn" -o "$deps/bad$exe" "$@" "${flags[@]}" > "$deps/bad.log" 2>&1; then fail "the app must be refused: $message"; fi
    grep -q -- "$message" "$deps/bad.log" || { cat "$deps/bad.log"; fail "the diagnostic must say: $message"; }
}
build_dep base "$deps/base.djinn" "$deps/libs"
build_dep mid "$deps/mid.djinn" "$deps/libs" --lib "$deps/libs/base.djlib"
build_dep top "$deps/top.djinn" "$deps/libs" --lib "$deps/libs/mid.djlib"
"$compiler" --inspect-lib "$deps/libs/mid.djlib" --sections-only | grep -q "depends: *base (interface hash [0-9]*)" || fail "--inspect-lib must list the dependencies"
"$compiler" --inspect-lib "$deps/libs/base.djlib" --sections-only | grep -q "depends:" && fail "a library built on nothing must not list a dependency"
"$compiler" --inspect-lib "$deps/libs/top.djlib" --sections-only | grep -q "depends: *base" && fail "only the libraries asked for are recorded"
# the consumer names the top library alone, or all of them in any order, or one twice
dep_app 42 --lib "$deps/libs/top.djlib"
dep_app 42 --lib "$deps/libs/top.djlib" --lib "$deps/libs/base.djlib" --lib "$deps/libs/mid.djlib"
dep_app 42 --lib "$deps/libs/top.djlib" --lib "$deps/libs/top.djlib"
dep_app 42 --lib "$deps/libs/top.djlib" -O3
"$compiler" "$deps/app.djinn" --lib "$deps/libs/top.djlib" --run "${flags[@]}" > "$deps/run.log" 2>&1 && fail "--run must return the status of the program"
status=0
"$compiler" "$deps/app.djinn" --lib "$deps/libs/top.djlib" --run "${flags[@]}" > "$deps/run.log" 2>&1 || status=$?
[ "$status" = 42 ] || { cat "$deps/run.log"; fail "--run over dependent libraries must exit with 42, got $status"; }
# a dependency that is not beside the library is looked up in the library directory
cp "$deps/libs/top.djlib" "$deps/elsewhere/"
dep_app 42 --lib "$deps/elsewhere/top.djlib" --lib-dir "$deps/libs"
dep_error "needs the library 'mid', which was not found" --lib "$deps/elsewhere/top.djlib" --lib-dir "$deps/nowhere"
mv "$deps/libs/base.djlib" "$deps/base.keep"
dep_error "needs the library 'base', which was not found" --lib "$deps/libs/top.djlib" --lib-dir "$deps/nowhere"
grep -q "mid.djlib' is needed by '.*top.djlib'" "$deps/bad.log" || { cat "$deps/bad.log"; fail "the diagnostic must say who needs the library"; }
# a dependency written by another compiler version is refused, naming the library that needs it
cp "$deps/base.keep" "$deps/libs/base.djlib"
python_patch "$deps/base.keep" "$deps/libs/base.djlib" 28 "000200"
python_patch "$deps/base.keep" "$deps/libs/base.djlib" 104 "0000000000000000"
dep_error "written by djinnc 0.2.0" --lib "$deps/libs/top.djlib" --lib-dir "$deps/nowhere"
grep -q "base.djlib' is needed by '.*mid.djlib'" "$deps/bad.log" || { cat "$deps/bad.log"; fail "the version diagnostic must say who needs the library"; }
# a changed body keeps the interface; a changed declaration does not
sed 's/return 7;/return 8;/' "$deps/base.djinn" > "$deps/base_body.djinn"
mkdir -p "$deps/variant"
cp "$deps/base_body.djinn" "$deps/variant/base.djinn"
build_dep base "$deps/variant/base.djinn" "$deps/libs"
dep_app 45 --lib "$deps/libs/top.djlib"
printf '\npublic i32 extra() {\n    return 1;\n}\n' >> "$deps/variant/base.djinn"
build_dep base "$deps/variant/base.djinn" "$deps/libs"
dep_error "built against another interface of the library 'base'" --lib "$deps/libs/top.djlib"
dep_error "built against another interface of the library 'base'" --lib "$deps/libs/base.djlib" --lib "$deps/libs/top.djlib"
build_dep mid "$deps/mid.djinn" "$deps/libs" --lib "$deps/libs/base.djlib"
build_dep top "$deps/top.djinn" "$deps/libs" --lib "$deps/libs/mid.djlib"
dep_app 45 --lib "$deps/libs/top.djlib"
# a library cannot be built on itself, directly or through others
if "$compiler" "$deps/base.djinn" --library -o "$deps/libs/base.djlib" --lib "$deps/libs/top.djlib" "${flags[@]}" > "$deps/cycle.log" 2>&1; then fail "a dependency cycle must be refused"; fi
grep -q "library dependency cycle: base -> top -> mid -> base" "$deps/cycle.log" || { cat "$deps/cycle.log"; fail "the cycle must be spelled out"; }
if [ -f "$root/build/unit/libs/std.djlib" ]; then
    "$compiler" --inspect-lib "$out/demo.djlib" --sections-only | grep -q "depends:" && fail "the std is recorded by its flag, not as a dependency"
fi

# while cross-compiling, a library built for the target may depend on one that only has a host build (its macros)
if [ -n "$exe" ]; then cross_triple=x86_64-unknown-linux-gnu; else cross_triple=x86_64-pc-windows-msvc; fi
cross="$deps/cross"
mkdir -p "$cross/$cross_triple"
printf 'namespace shapes;\n\nmacro twice {\n    (expression v) => { (v) * 2 }\n}\n' > "$cross/shapes.djinn"
printf 'namespace drawing;\nimport shapes;\n\npublic i32 doubled(i32 x) {\n    return twice!(x);\n}\n' > "$cross/drawing.djinn"
printf 'import drawing;\n\ni32 main() {\n    return doubled(3);\n}\n' > "$cross/app.djinn"
build_dep shapes "$cross/shapes.djinn" "$cross"
build_dep drawing "$cross/drawing.djinn" "$cross/$cross_triple" --lib "$cross/shapes.djlib" --target "$cross_triple"
"$compiler" "$cross/app.djinn" --lib "$cross/drawing.djlib" --lib-dir "$deps/nowhere" --target "$cross_triple" --emit-ir -o "$cross/ir" "${flags[@]}" > "$cross/app.log" 2>&1 || { cat "$cross/app.log"; fail "a cross build must find the host build of a macro dependency"; }

# --- supported platforms: `targets:` in djinn.proj, stored in the library and checked by consumers
if [ -n "$exe" ]; then host=windows; other=linux; other_triple=x86_64-unknown-linux-gnu; else host=linux; other=windows; other_triple=x86_64-pc-windows-msvc; fi
tgt="$out/targets"
mkdir -p "$tgt/hostlib/src" "$tgt/otherlib/src" "$tgt/anylib/src" "$tgt/both/src" "$tgt/bad/src"
for name in hostlib otherlib anylib; do
    printf 'namespace %s;

public i32 value() {
    return 7;
}
' "$name" > "$tgt/$name/src/lib.djinn"
done
write_proj() { # <dir> <name> <targets line or empty> <library-mode>
    printf 'project: "%s"

compiler:
  library-mode: %s
%s  output:
    file: "%s.djlib"
    directory: "."
  libs: []
' "$2" "$4" "$3" "$2" > "$1/djinn.proj"
}
write_proj "$tgt/hostlib" hostlib "  targets: [$host]
" true
write_proj "$tgt/otherlib" otherlib "  targets: [$other]
" true
write_proj "$tgt/anylib" anylib "" true
for name in hostlib otherlib anylib; do
    "$compiler" "$tgt/$name" -o "$tgt/$name.djlib" "${flags[@]}" > "$tgt/$name.log" 2>&1 && continue
    # a library for the other platform cannot be built here: the project refuses first
    [ "$name" = otherlib ] && grep -q "the project supports $other; building for $host" "$tgt/$name.log" && continue
    cat "$tgt/$name.log"; fail "library project $name must build"
done
"$compiler" --inspect-lib "$tgt/hostlib.djlib" | grep -q "targets: *$host" || fail "--inspect-lib must list the targets of the library"
"$compiler" --inspect-lib "$tgt/anylib.djlib" | grep -q "targets:" && fail "a library without targets must not list any"
printf 'namespace app;
import hostlib;

i32 main() {
    return hostlib::value() - 7;
}
' > "$tgt/app.djinn"
"$compiler" "$tgt/app.djinn" --lib "$tgt/hostlib.djlib" -o "$tgt/app$exe" "${flags[@]}" > "$tgt/app.log" 2>&1 || { cat "$tgt/app.log"; fail "an app must build against a library for this platform"; }
# a library for another platform: a clear message, not a link error
"$compiler" "$tgt/app.djinn" --lib "$tgt/hostlib.djlib" --target "$other_triple" --emit-ir -o "$tgt/cross" "${flags[@]}" > "$tgt/cross.log" 2>&1 && fail "a library must not be accepted for another platform"
grep -q "supports $host; building for $other" "$tgt/cross.log" || { cat "$tgt/cross.log"; fail "the message must name the platforms the library supports"; }
# the project itself must support the platform being built for
printf 'namespace both;

i32 main() {
    return 0;
}
' > "$tgt/both/src/main.djinn"
write_proj "$tgt/both" both "  targets: [$other]
" false
"$compiler" "$tgt/both" -o "$tgt/both$exe" "${flags[@]}" > "$tgt/both.log" 2>&1 && fail "a project must refuse a platform outside its targets"
grep -q "the project supports $other; building for $host" "$tgt/both.log" || { cat "$tgt/both.log"; fail "the project message must name both platforms"; }
# an app can not claim more platforms than its libraries support
write_proj "$tgt/both" both "  targets: [$host, $other]
  libs: ['hostlib']
" false
"$compiler" "$tgt/both" -o "$tgt/both$exe" --lib-dir "$tgt" "${flags[@]}" > "$tgt/wide.log" 2>&1 && fail "an app must not claim platforms its libraries lack"
grep -q "supports only $host" "$tgt/wide.log" || { cat "$tgt/wide.log"; fail "the message must name the library that narrows the targets"; }
# an unknown word is an error
printf 'namespace bad;

i32 main() {
    return 0;
}
' > "$tgt/bad/src/main.djinn"
write_proj "$tgt/bad" bad "  targets: [plan9]
" false
"$compiler" "$tgt/bad" -o "$tgt/bad$exe" "${flags[@]}" > "$tgt/bad.log" 2>&1 && fail "an unknown platform word must be an error"
grep -q "unknown platform 'plan9'" "$tgt/bad.log" || { cat "$tgt/bad.log"; fail "the message must name the unknown word"; }

# --- writes, requires uow and uow declarations across the boundary
uowdir="$out/uow"
mkdir -p "$uowdir"
cat > "$uowdir/bank.djinn" <<'SOURCE'
struct Account { i64 id; mut i64 balance; }

uow Move {
    Account* from;
    Account* to;
    i64 amount;
    writes(*from, *to)
}

unsafe static mut i64 total = 0;

unsafe void credit(Account* to, i64 amount) writes(*to) {
    to.balance = to.balance + amount;
}

unsafe void guarded(Account* to) writes(*to) requires uow {
    to.balance = to.balance + 1;
}

unsafe void bump() {
    total = total + 1;
}
SOURCE
"$compiler" "$uowdir/bank.djinn" --library -o "$uowdir/bank.djlib" "${flags[@]}" > "$uowdir/bank.log" 2>&1 || { cat "$uowdir/bank.log"; fail "the uow library must build"; }
cat > "$uowdir/good.djinn" <<'SOURCE'
import bank;

unsafe void shifted(Account* from, Account* to, i64 amount) uow(Move) strategy cooperative {
    from.balance = from.balance - amount;
    to.balance = to.balance + amount;
}

unsafe void inside(Account* a) writes(*a) requires uow {
    guarded(a);
    credit(a, 1);
}

unsafe i32 main() {
    Account a = Account { .id = 1, .balance = 10 };
    Account b = Account { .id = 2, .balance = 0 };
    shifted(&a, &b, 4);
    return (i32)b.balance;
}
SOURCE
"$compiler" "$uowdir/good.djinn" --lib "$uowdir/bank.djlib" -o "$uowdir/good$exe" "${flags[@]}" > "$uowdir/good.log" 2>&1 || { cat "$uowdir/good.log"; fail "a uow of a library must bind in the consumer"; }
status=0
"$uowdir/good$exe" > /dev/null || status=$?
[ "$status" = "4" ] || fail "the consumer of the uow library must exit with 4, got $status"
cat > "$uowdir/bad.djinn" <<'SOURCE'
import bank;

unsafe void outside(Account* a, Account* b) writes(*a) {
    credit(b, 1);
}

unsafe void global_write() writes() {
    bump();
}

unsafe void bare(Account* a) {
    guarded(a);
}

i32 main() { return 0; }
SOURCE
"$compiler" "$uowdir/bad.djinn" --lib "$uowdir/bank.djlib" -o "$uowdir/bad$exe" "${flags[@]}" > "$uowdir/bad.log" 2>&1 && fail "the writes audit must cross the library boundary"
grep -q "E7013" "$uowdir/bad.log" || { cat "$uowdir/bad.log"; fail "a callee's writes clause must be audited"; }
grep -q "E7014" "$uowdir/bad.log" || { cat "$uowdir/bad.log"; fail "a library function that writes a global must not pass as pure"; }
grep -q "E7015" "$uowdir/bad.log" || { cat "$uowdir/bad.log"; fail "requires uow must cross the library boundary"; }

echo "library: ok"
