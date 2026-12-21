#!/usr/bin/env bash
# The std of an installed toolchain: <root>/lib/std.djlib is linked by a host build, and the warnings of a std compiled
# with the program are not shown.
set -eu
compiler="${1:?usage: installed_std.sh <djinnc> [runtime lib] [runtime dir]}"
runtime_lib="${2:-}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/installed_std"
rm -rf "$out"
mkdir -p "$out/inst/bin" "$out/inst/lib" "$out/app/src"
cd "$root"
flags=(--runtime-dir "$runtime" --lib-dir "$out/no-libs" --stats)
build=(--runtime-dir "$runtime")
if [ -n "$runtime_lib" ]; then
    flags+=(--runtime-lib "$runtime_lib")
    build+=(--runtime-lib "$runtime_lib")
fi
if [ -n "${DJINN_USE_LLD:-}" ]; then
    flags+=(--lld)
    build+=(--lld)
fi
exe=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe" ;; esac
[ -f "$compiler" ] || compiler="$compiler$exe"

fail() { echo "FAIL installed_std: $1"; cat "$out/log" 2>/dev/null || true; exit 1; }

cp "$compiler" "$out/inst/bin/djinnc$exe"
installed="$out/inst/bin/djinnc$exe"
printf 'project: "app"\nversion: "0.1.0"\n\ncompiler:\n  libs: ["std"]\n' > "$out/app/djinn.proj"
printf 'i32 main() {\n    return 0;\n}\n' > "$out/app/src/main.djinn"
check() { "$installed" "$out/app" --check "${flags[@]}" "$@" > "$out/log" 2>&1; }

check || fail "without an installed std.djlib the std is compiled from source"
if grep -q "files: *1\b" "$out/log"; then fail "the std sources must be compiled without a std.djlib"; fi
if grep -q "std/.*warning\[" "$out/log"; then fail "the warnings of the std must not be shown"; fi

bash tools/build_std.sh "$installed" "$out/inst/lib/std.djlib" "${build[@]}" > "$out/log" 2>&1 || fail "the std must build"
check || fail "a program must check against the installed std.djlib"
grep -q "files: *1\b" "$out/log" || fail "the installed std.djlib must be linked"

check --std-dir "$root/std" || fail "--std-dir must compile that std"
if grep -q "files: *1\b" "$out/log"; then fail "--std-dir must win over the installed std.djlib"; fi

echo "installed_std: ok"
