#!/usr/bin/env bash
# Hardening and sanitizers where code runs inside djinnc: --run and procedural macros of strict and sanitized libraries.
set -eu
compiler="${1:?usage: jit_harden.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: jit_harden.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/jit_harden"
rm -rf "$out"
mkdir -p "$out"
cd "$root"

fail() { echo "FAIL jit_harden: $1"; exit 1; }
show() { cat "$1"; fail "$2"; }

exe=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe" ;; esac
flags=(--runtime-dir "$runtime" --runtime-lib "$runtime_lib")
if [ -n "${DJINN_USE_LLD:-}" ]; then
    flags+=(--lld)
fi

cat > "$out/macros.djinn" <<'EOF'
import std::meta;
namespace demo;

TokenStream expand_pick(TokenStream input) {
    Token token = input.get(0);
    i32 chosen = token.text switch { "a" => 1, "b" => 2, _ => 0 };
    i32 equal = token.text == "b" ? 40 : 0;
    mut TokenStream out = TokenStream.create();
    string text = $"{chosen + equal}";
    out.push(Token.number(text == "42" ? "39" : "1"));
    return out;
}

proc macro pick => expand_pick;

extern "C" {
    i32 atoi(i8* text);
    void qsort(void* base, u64 count, u64 size, void* compare);
}

unsafe i32 ascending(void* left, void* right) {
    return *(i32*)left - *(i32*)right;
}

struct Native {
    // a stack buffer (a canary) and a call through a pointer (a Control Flow Guard check)
    [NoInline]
    public static unsafe i32 three(fn(i32) -> i32 identity) {
        i8* digits = i8[32];
        digits[0] = 51;
        digits[1] = 0;
        return identity(atoi(digits));
    }
}
EOF
cat > "$out/app.djinn" <<'EOF'
import demo;

unsafe i32 main() {
    i32 offset = 0;
    return pick!(b) + Native.three((value) => value + offset);
}
EOF

# <name> <std level> <library options...>: builds a std and the macro library with those options
libraries() {
    local name="$1"; shift
    mkdir -p "$out/$name"
    bash tools/build_std.sh "$compiler" "$out/$name/std.djlib" "${flags[@]}" "$@" > "$out/$name/std.log" 2>&1 || show "$out/$name/std.log" "$name: std.djlib must build"
    "$compiler" "$out/macros.djinn" --library -o "$out/$name/demo.djlib" --lib-dir "$out/$name" --std-dir "$root/std" --std "${flags[@]}" "$@" > "$out/$name/lib.log" 2>&1 || show "$out/$name/lib.log" "$name: the macro library must build"
}
app() { # <log> <libraries> <djinnc options...>
    local log="$1" name="$2"; shift 2
    "$compiler" "$out/app.djinn" --lib "$out/$name/demo.djlib" --lib-dir "$out/$name" --std-dir "$root/std" --std "${flags[@]}" "$@" > "$log" 2>&1
}
exits_42() { # <what> <status> <log>
    [ "$2" = 42 ] || show "$3" "$1 must exit with 42, got $2"
}

# Strict libraries (Control Flow Guard on Windows): their macros run, and --run executes their code.
libraries strict --harden=strict
for level in standard strict; do
    app "$out/strict/build_$level.log" strict -o "$out/strict/app_$level$exe" --harden=$level || show "$out/strict/build_$level.log" "the macros of a strict library must run (--harden=$level)"
    status=0; "$out/strict/app_$level$exe" || status=$?
    exits_42 "the program built against strict libraries ($level)" "$status" "$out/strict/build_$level.log"
    status=0; app "$out/strict/run_$level.log" strict -o "$out/strict/run" --run --harden=$level || status=$?
    exits_42 "--run with strict libraries ($level)" "$status" "$out/strict/run_$level.log"
done
status=0; app "$out/strict/tiered.log" strict -o "$out/strict/run" --run --tiered --harden=strict || status=$?
exits_42 "--run --tiered with strict libraries" "$status" "$out/strict/tiered.log"

# --sanitize cannot run in the JIT: said so, not ignored.
for sanitizer in address undefined thread; do
    status=0; app "$out/strict/sanitize_$sanitizer.log" strict -o "$out/strict/run" --run --sanitize=$sanitizer || status=$?
    [ "$status" = 1 ] || show "$out/strict/sanitize_$sanitizer.log" "--run --sanitize=$sanitizer must fail, got $status"
    grep -q "sanitize is not available with --run" "$out/strict/sanitize_$sanitizer.log" || show "$out/strict/sanitize_$sanitizer.log" "--run --sanitize=$sanitizer must say why"
done

# Sanitized libraries: their macros still run (from an object without instrumentation); --run refuses their code.
libraries asan --sanitize=address
"$compiler" --inspect-lib "$out/asan/demo.djlib" --sections-only > "$out/asan/inspect.log" 2>&1 || show "$out/asan/inspect.log" "--inspect-lib must read a sanitized library"
grep -q "sanitized:" "$out/asan/inspect.log" || show "$out/asan/inspect.log" "--inspect-lib must name a sanitized library"
app "$out/asan/check.log" asan -o "$out/asan/check" --check || show "$out/asan/check.log" "the macros of a sanitized library must run"
status=0; app "$out/asan/run.log" asan -o "$out/asan/run" --run || status=$?
[ "$status" = 1 ] || show "$out/asan/run.log" "--run of a sanitized library must fail, got $status"
grep -q "was built with --sanitize" "$out/asan/run.log" || show "$out/asan/run.log" "--run of a sanitized library must say why"
case "$(uname -s)" in
    Linux)
        # linking a sanitized program needs the clang driver, not --lld
        "$compiler" "$out/app.djinn" --lib "$out/asan/demo.djlib" --lib-dir "$out/asan" --std-dir "$root/std" --std --runtime-dir "$runtime" --runtime-lib "$runtime_lib" --sanitize=address -o "$out/asan/app" > "$out/asan/link.log" 2>&1 || show "$out/asan/link.log" "a sanitized program must link against sanitized libraries"
        status=0; "$out/asan/app" > "$out/asan/app.log" 2>&1 || status=$?
        exits_42 "the sanitized program" "$status" "$out/asan/app.log"
        ;;
esac

echo "PASS jit_harden"
