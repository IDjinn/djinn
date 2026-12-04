#!/usr/bin/env bash
set -eu
compiler="${1:?usage: build_std.sh <djinnc> <output djlib> [djinnc flags]}"
output="${2:?usage: build_std.sh <djinnc> <output djlib> [djinnc flags]}"
shift 2
root="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$(dirname "$output")"
# The std is built through its project, so std/djinn.proj is the only place for its options and sources. The std is a
# build product, without debug information or stack frames; its level stays -O0 unless the caller's flags say otherwise.
variant=()
if "$compiler" --help 2>/dev/null | grep -q -- '--release'; then
    variant=(--release -O0)
fi
"$compiler" "$root/std" -o "$output" ${variant[@]+"${variant[@]}"} "$@"
