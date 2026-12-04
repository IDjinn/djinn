#!/usr/bin/env bash
set -eu
seed="${1:?usage: ctest.sh <seed djinnc> [runner flags]}"
shift
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/conformance"
mkdir -p "$out/cases"
cd "$root"

# DJINN_TEST_COMPILER and DJINN_TEST_RUNTIME_LIB reuse a djinnc and a runtime that are already built (CI passes the
# bootstrap's stage2, which the fixpoint proved equal to a rebuild); without them both are built here from the seed.
runtime_lib="${DJINN_TEST_RUNTIME_LIB:-}"
if [ -z "$runtime_lib" ]; then
    bash tools/build_runtime.sh --out "$out/runtime"
    runtime_lib="$out/runtime/djinn_runtime.lib"
    [ -f "$runtime_lib" ] || runtime_lib="$out/runtime/libdjinn_runtime.a"
fi

flags=(--runtime-dir runtime --runtime-lib "$runtime_lib")
if [ -n "${DJINN_USE_LLD:-}" ]; then
    flags+=(--lld)
fi
compiler="${DJINN_TEST_COMPILER:-}"
if [ -z "$compiler" ]; then
    bash tools/seed_source.sh "$out/seed_src"
    "$seed" "$out/seed_src" -o "$out/djinnc_seeded" "${flags[@]}"
    "$out/djinnc_seeded" djinnc -o "$out/djinnc" --release "${flags[@]}"
    compiler="$out/djinnc"
fi
bash tests/conformance/build.sh "$compiler" "$runtime_lib" "$out/runner"

"$out/runner" --compiler "$compiler" --lib-dir "$out/libs" --runtime-lib "$runtime_lib" --runtime-dir "$root/runtime" \
    --out "$out/cases" --report "$out/report.json" ${DJINN_USE_LLD:+--lld} "$@"
