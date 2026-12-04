#!/usr/bin/env bash
# The output kinds of djinn.proj ('type:' and 'target:' under output:): each is built, and a C program links and calls
# the native ones.
# usage: outputs.sh <djinnc> <runtime library>
set -eu

djinnc="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
runtime_lib="$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/outputs"
clang="${DJINN_CLANG:-clang}"
rm -rf "$out"
mkdir -p "$out/src"
cd "$out"

case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) exe=".exe"; static="mathlib.lib"; shared="mathlib.dll"; import="mathlib.lib"; object="mathlib.obj" ;;
    Darwin) exe=""; static="mathlib.a"; shared="mathlib.dylib"; import="mathlib.dylib"; object="mathlib.o" ;;
    *) exe=""; static="mathlib.a"; shared="mathlib.so"; import="mathlib.so"; object="mathlib.o" ;;
esac
system_libs=()
if [ -z "$exe" ]; then
    system_libs=(-lm -lpthread)
fi

fail() {
    echo "FAIL outputs: $1"
    exit 1
}

cat >src/lib.djinn <<'DJINN'
namespace mathlib;

[Export("djm_add")]
i32 add(i32 a, i32 b) {
    return a + b;
}

struct Maths {
    [Export]
    public static i32 twice(i32 a) {
        return a * 2;
    }
}
DJINN

cat >host.c <<'C'
int djm_add(int, int);
int mathlib_Maths_twice(int);
int main(void) { return mathlib_Maths_twice(djm_add(20, 1)) == 42 ? 0 : 1; }
C

project() { # <type> [target]
    {
        printf 'project: "mathlib"\nversion: "0.1.0"\n\ncompiler:\n  language: "0.8"\n  libs: []\n\n  output:\n'
        printf '    type: "%s" # the kind\n' "$1"
        if [ -n "${2:-}" ]; then
            printf '    target: "%s"\n' "$2"
        fi
        printf '    file: "mathlib"\n    directory: "%s"\n' "$1"
    } >djinn.proj
}

build() {
    "$djinnc" . --runtime-dir "$root/runtime" --runtime-lib "$runtime_lib" "$@" >build.log 2>&1
}

project static-library
build || { cat build.log; fail "the static library did not build"; }
"$clang" host.c "static-library/$static" "$runtime_lib" ${system_libs[@]+"${system_libs[@]}"} -fuse-ld=lld -o "host_static$exe" || fail "C does not link the static library"
"./host_static$exe" || fail "the static library answers wrong"

project shared-library
build || { cat build.log; fail "the shared library did not build"; }
test -f "shared-library/$shared" || fail "no $shared"
"$clang" host.c "shared-library/$import" -fuse-ld=lld -o "shared-library/host$exe" -Wl,-rpath,"$out/shared-library" 2>/dev/null \
    || "$clang" host.c "shared-library/$import" -fuse-ld=lld -o "shared-library/host$exe" || fail "C does not link the shared library"
"./shared-library/host$exe" || fail "the shared library answers wrong"

project object
build || { cat build.log; fail "the object did not build"; }
"$clang" host.c "object/$object" "$runtime_lib" ${system_libs[@]+"${system_libs[@]}"} -fuse-ld=lld -o "host_object$exe" || fail "C does not link the object"
"./host_object$exe" || fail "the object answers wrong"

project library
build || { cat build.log; fail "the .djlib did not build"; }
test -f library/mathlib.djlib || fail "no mathlib.djlib"

# --type wins over djinn.proj
project executable
build --type=library -o forced.djlib || { cat build.log; fail "--type=library did not build"; }
test -f forced.djlib || fail "--type did not win over djinn.proj"

project shared-library wasm
if build; then
    fail "a shared library for wasm was accepted"
fi

project banana
if build; then
    fail "an unknown output type was accepted"
fi
grep -q "unknown output type 'banana'" build.log || fail "no message for an unknown output type"

echo "PASS outputs"
