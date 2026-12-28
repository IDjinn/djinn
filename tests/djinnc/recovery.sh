#!/usr/bin/env bash
set -eu
compiler="${1:?usage: recovery.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: recovery.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/recovery"
rm -rf "$out"
mkdir -p "$out"
cd "$root"
check=(--check --diagnostics-format=json --runtime-dir "$runtime")
exe=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe" ;; esac

fail() { echo "FAIL recovery: $1"; exit 1; }

error_lines() { grep '^{"severity":"error"' "$1" | sed 's/.*"line":\([0-9]*\).*/\1/' | tr '\n' ' '; }

rejected() {
    set +e; "$compiler" "$out/$1.djinn" "${check[@]}" > "$out/$1.log" 2>&1; code=$?; set -e
    [ "$code" = 1 ] || { cat "$out/$1.log"; fail "$1: expected exit 1, got $code"; }
}

cat > "$out/many.djinn" <<'SOURCE'
namespace probe;

i32 first(i32 a) {
    i32 x = a +;
    i32 y = 2
    return y;
}

struct Box {
    i32 ;
    i32 size;

    i32 broken(i32 x,, ) {
        return x;
    }

    i32 fine() {
        if (this.size {
            return 1;
        }
        return this.size;
    }
}

interface Shape {
    i32 area(;
    i32 sides();
}

i32 second() {
    switch (1) {
        case 1: i32 z = ; break;
        default: break;
    }
    return missing(1, ;
}

struct Last {
    i32 value;
}
SOURCE
rejected many
lines="$(error_lines "$out/many.log")"
[ "$lines" = "4 5 10 13 18 26 32 35 " ] || { cat "$out/many.log"; fail "unexpected error lines: $lines"; }

# a normal build still stops at the first syntax error
if "$compiler" "$out/many.djinn" -o "$out/many$exe" --diagnostics-format=json --runtime-dir "$runtime" --runtime-lib "$runtime_lib" ${DJINN_USE_LLD:+--lld} > "$out/build.log" 2>&1; then
    fail "a file with syntax errors must not build"
fi
lines="$(error_lines "$out/build.log")"
[ "$lines" = "4 " ] || { cat "$out/build.log"; fail "a build must report only the first error, got: $lines"; }

# every file reports its errors, not only the first broken one
printf 'i32 one() {\n    return +;\n}\n' > "$out/one.djinn"
printf 'i32 two() {\n    i32 y = 0;\n    i32 x = 1\n    return x + y;\n}\n' > "$out/two.djinn"
set +e; "$compiler" "$out/one.djinn" "$out/two.djinn" "${check[@]}" > "$out/files.log" 2>&1; code=$?; set -e
[ "$code" = 1 ] || { cat "$out/files.log"; fail "two broken files: expected exit 1, got $code"; }
lines="$(error_lines "$out/files.log")"
[ "$lines" = "2 3 " ] || { cat "$out/files.log"; fail "expected one error per file, got: $lines"; }

# inputs that crashed the parser
printf 'void f() {\n    if + x[' > "$out/stray_bracket.djinn"
printf 'macro ! {\n    () => { }\n}\n' > "$out/macro_name.djinn"
printf 'macro m! {\n    (, a) => { }\n}\n' > "$out/macro_parameter.djinn"
printf 'struct S<,> {\n    i32 a;\n}\n' > "$out/generic_name.djinn"
printf 's\na(){[];' > "$out/empty_attribute.djinn"
printf 'struct Box{t(){Box<i>*.e' > "$out/pointer_member.djinn"
printf 'struct Box<T>{}\nvoid f(){ Box<i32>*(); }\n' > "$out/pointer_constructor.djinn"
printf 'struct Box<T>{}\nvoid f(){ Box<i32>*::e; }\n' > "$out/pointer_variant.djinn"
printf 'void f(){ a::Box<i32>*.e; }\n' > "$out/pointer_qualified.djinn"
printf 'union n{=9223372036854775807' > "$out/enum_max_value.djinn"
printf 'enum E{A=9223372036854775807,B}\n' > "$out/enum_past_max.djinn"
for name in stray_bracket macro_name macro_parameter generic_name empty_attribute \
    pointer_member pointer_constructor pointer_variant pointer_qualified enum_max_value enum_past_max; do
    rejected "$name"
    [ -n "$(error_lines "$out/$name.log")" ] || { cat "$out/$name.log"; fail "$name: expected a syntax error"; }
done
echo "PASS recovery"
