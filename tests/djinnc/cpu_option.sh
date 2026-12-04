#!/usr/bin/env bash
set -eu
compiler="${1:?usage: cpu_option.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: cpu_option.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/cpu_option"
rm -rf "$out"
mkdir -p "$out"
cd "$root"
flags=(--runtime-dir "$runtime" --runtime-lib "$runtime_lib")
if [ -n "${DJINN_USE_LLD:-}" ]; then
    flags+=(--lld)
fi
exe=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe" ;; esac

fail() { echo "FAIL cpu_option: $1"; exit 1; }

cat > "$out/main.djinn" <<'DJINN'
i32 main() {
    return 0;
}
DJINN

rejected() {
    local name="$1" log="$out/$1.log"
    shift
    if "$compiler" "$out/main.djinn" --cpu "$name" -o "$out/bad$exe" "${flags[@]}" "$@" > "$log" 2>&1; then
        fail "--cpu $name must be rejected $*"
    fi
    grep -q "cannot generate code for CPU '$name'" "$log" || { cat "$log"; fail "expected the CPU diagnostic for $name $*"; }
    if grep -q "LLVM ERROR" "$log"; then
        cat "$log"
        fail "LLVM must not abort on --cpu $name $*"
    fi
}

case "$(uname -m)" in
    x86_64|amd64)
        rejected notacpu
        rejected notacpu --run
        rejected i386
        "$compiler" "$out/main.djinn" --cpu x86-64 -o "$out/ok$exe" "${flags[@]}" > "$out/ok.log" 2>&1 || { cat "$out/ok.log"; fail "a listed CPU must compile"; }
        ;;
esac
"$compiler" "$out/main.djinn" --cpu native -o "$out/native$exe" "${flags[@]}" > "$out/native.log" 2>&1 || { cat "$out/native.log"; fail "--cpu native must compile"; }

echo "PASS cpu_option"
