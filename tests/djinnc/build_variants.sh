#!/usr/bin/env bash
# The build variants (--debug, --release), the overflow setting of a project and of a library, and the progress lines.
set -eu
compiler="${1:?usage: build_variants.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: build_variants.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/build_variants"
rm -rf "$out"
mkdir -p "$out/project/src"
cd "$root"
flags=(--runtime-dir "$runtime" --runtime-lib "$runtime_lib")
if [ -n "${DJINN_USE_LLD:-}" ]; then
    flags+=(--lld)
fi
exe=""
windows=0
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe"; windows=1 ;; esac

fail() { echo "FAIL build_variants: $1"; exit 1; }
build() { # <log name> <djinnc arguments...>
    local log="$out/$1.log"
    shift
    "$compiler" "$@" "${flags[@]}" > "$log" 2>&1 || { cat "$log"; fail "$log: the build must succeed"; }
}

cat > "$out/frames.djinn" <<'EOF'
i32 fail_here(i32 value) {
    return 10 / value;
}

i32 main() {
    return fail_here(0);
}
EOF
trace() { "$out/$1$exe" > "$out/$1.out" 2>&1 && fail "$1 must panic"; grep -q "at fail_here" "$out/$1.out"; }

build debug "$out/frames.djinn" -o "$out/debug$exe"
trace debug || fail "the default build must be a debug build, with stack frames"
build release "$out/frames.djinn" -o "$out/release$exe" --release
trace release && fail "a release build must not have stack frames"
build release_frames "$out/frames.djinn" -o "$out/release_frames$exe" --release --stack-frames
trace release_frames || fail "--stack-frames must keep them in a release build"
build last_wins "$out/frames.djinn" -o "$out/last_wins$exe" --release --debug
trace last_wins || fail "the last variant on the command line must win"
build ir_release "$out/frames.djinn" -o "$out/ir_release" --release --no-link
grep -q "__djinn_frame_push\|DICompileUnit" "$out/ir_release.ll" && fail "release IR must have neither frames nor debug information"
build ir_release_g "$out/frames.djinn" -o "$out/ir_release_g" --release -g --no-link
grep -q "DICompileUnit" "$out/ir_release_g.ll" || fail "-g must add debug information to a release build"
grep -q "__djinn_frame_push" "$out/ir_release_g.ll" && fail "-g must not bring the stack frames to a release build"
if [ "$windows" = 1 ]; then
    [ -f "$out/debug.pdb" ] || fail "a debug build must write a PDB"
    [ -f "$out/release.pdb" ] && fail "a release build must not write a PDB"
fi

# The messages carry no 'djinnc:' prefix; piped output reports one line per stage, 'off' none of them.
grep -q "^compiling 1 file" "$out/debug.log" || fail "piped output must report the stages as lines"
grep -q "^done '.*' (debug, overflow: wrap)" "$out/debug.log" || fail "piped output must end with 'done', the variant and the overflow setting"
grep -q "^done '.*' (release, overflow: wrap)" "$out/release.log" || fail "a release build must say so in its last line"
grep -q "djinnc:" "$out/debug.log" && fail "the messages must not start with 'djinnc:'"
build quiet "$out/frames.djinn" -o "$out/quiet$exe" --progress=off
grep -q "compiling\|linking\|done " "$out/quiet.log" && fail "--progress=off must not report stages"
"$compiler" "$out/frames.djinn" --progress=spinner > "$out/bad.log" 2>&1 && fail "an unknown progress mode must be rejected"
grep -q "unknown progress mode" "$out/bad.log" || fail "an unknown progress mode must be explained"

# The overflow setting: wrap by default, 'overflow:' in djinn.proj, the command line over both.
cat > "$out/project/src/main.djinn" <<'EOF'
i32 add(i32 a, i32 b) {
    return a + b;
}

i32 main() {
    if (add(2147483647, 1) < 0) { return 42; }
    return 1;
}
EOF
manifest() { printf 'project: "overflow"\ncompiler:\n%s  libs: []\n' "$1" > "$out/project/djinn.proj"; }
status_of() { "$out/$1$exe" > "$out/$1.out" 2>&1 && echo 0 || echo $?; }
manifest ""
build wrap "$out/project" -o "$out/wrap$exe"
[ "$(status_of wrap)" = 42 ] || fail "arithmetic without a suffix must wrap by default"
manifest $'  overflow: "checked"\n'
build checked "$out/project" -o "$out/checked$exe"
grep -q "(debug, overflow: checked)" "$out/checked.log" || fail "the last line must show the setting of djinn.proj"
status_of checked > /dev/null
grep -q "integer overflow" "$out/checked.out" || fail "overflow: checked in djinn.proj must check the arithmetic"
build forced "$out/project" -o "$out/forced$exe" --overflow=wrap
[ "$(status_of forced)" = 42 ] || fail "--overflow must win over djinn.proj"
manifest $'  overflow: "never"\n'
"$compiler" "$out/project" -o "$out/never$exe" "${flags[@]}" > "$out/never.log" 2>&1 && fail "an unknown overflow setting must be rejected"
grep -q "unknown overflow setting" "$out/never.log" || fail "an unknown overflow setting must be explained"

# A library keeps the setting it was built with, in its compiled functions and in the generics a consumer compiles.
cat > "$out/sums.djinn" <<'EOF'
namespace sums;

struct Sums {
    public static i32 plain(i32 a, i32 b) {
        return a + b;
    }

    public static T generic<T>(T value, i32 a, i32 b) {
        if (a + b < 0) { return value; }
        return value;
    }
}
EOF
cat > "$out/use.djinn" <<'EOF'
import sums;

i32 main() {
    if (Sums.plain(2147483647, 1) >= 0) { return 1; }
    return Sums.generic<i32>(42, 2147483647, 1);
}
EOF
build lib_wrap "$out/sums.djinn" --library -o "$out/wraps.djlib"
build lib_checked "$out/sums.djinn" --library -o "$out/checks.djlib" --overflow=checked
build inspect_wrap --inspect-lib "$out/wraps.djlib" --sections-only
grep -q "overflow: *wrap" "$out/inspect_wrap.log" || fail "--inspect-lib must show a wrapping library"
build inspect_checked --inspect-lib "$out/checks.djlib" --sections-only
grep -q "overflow: *checked" "$out/inspect_checked.log" || fail "--inspect-lib must show a checked library"
build use_wrap "$out/use.djinn" --lib "$out/wraps.djlib" -o "$out/use_wrap$exe" --overflow=checked
[ "$(status_of use_wrap)" = 42 ] || { cat "$out/use_wrap.out"; fail "a wrapping library must wrap in a checked program"; }
build use_checked "$out/use.djinn" --lib "$out/checks.djlib" -o "$out/use_checked$exe"
status_of use_checked > /dev/null
grep -q "integer overflow" "$out/use_checked.out" || fail "a checked library must stay checked in a wrapping program"

# The overflow warnings: the same lines in both variants, nothing for what the range analysis proves safe.
cat > "$out/project/src/main.djinn" <<'EOF'
extern "C" {
    i32 atoi(i8* text);
}

i32 thrown(i32 a, i32 b) throws(Overflow) {
    return a + b;
}

i32 stops(i32 a, i32 b, i64 wide) {
    i32 low = a & 255;
    return low + 1 + (i32)wide + b * 2;
}

i32 quiet(i32 a) throws(Overflow) {
    return a & 7;
}

i32 main() {
    i32 n = atoi("3");
    if ((try quiet(n) ?: 0) < 0) {
        return 1;
    }
    return (try thrown(n, n) ?: 0) + stops(n, n, (i64)n * 100000);
}
EOF
warned() { grep -c "warning\[$2" "$out/$1.log" || true; }
manifest ""
build warn_debug "$out/project" -o "$out/warn_debug$exe"
build warn_release "$out/project" -o "$out/warn_release$exe" --release
[ "$(warned warn_debug E6012)" = 1 ] || { cat "$out/warn_debug.log"; fail "arithmetic that wraps in a throws(Overflow) function must be reported"; }
[ "$(warned warn_release E6012)" = 1 ] || fail "a release build must report the same warnings"
[ "$(warned warn_debug E6014)" = 1 ] || { cat "$out/warn_debug.log"; fail "a 'throws(Overflow)' that nothing throws must be reported once"; }
[ "$(warned warn_release E6014)" = 1 ] || fail "a release build must report the same unthrown 'throws'"
[ "$(warned warn_debug E6013)" = 0 ] || fail "E6013 needs --warn-overflow"
manifest $'  overflow: "checked"\n'
build warn_quiet "$out/project" -o "$out/warn_quiet$exe"
[ "$(warned warn_quiet E6012)$(warned warn_quiet E6013)" = 00 ] || fail "a checked project has no warnings about operations by default"
[ "$(warned warn_quiet E6014)" = 1 ] || fail "a checked project must report a 'throws(Overflow)' nothing throws"
build warn_flag "$out/project" -o "$out/warn_flag$exe" --warn-overflow
build plain_ir "$out/project" -o "$out/plain_ir" --no-link
build warn_ir "$out/project" -o "$out/warn_ir" --no-link --warn-overflow
[ "$(grep -c "with.overflow" "$out/warn_ir.ll")" = "$(grep -c "with.overflow" "$out/plain_ir.ll")" ] || fail "the warnings must not change an unoptimized build"
manifest $'  overflow: "checked"\n  warn-overflow: true\n'
build warn_proj "$out/project" -o "$out/warn_proj$exe"
for log in warn_flag warn_proj; do
    # 'b * 2', the two sums after 'low + 1' (which fits) and the cast of 'wide'; main adds two results it cannot bound
    [ "$(warned "$log" E6013)" = 5 ] || { cat "$out/$log.log"; fail "$log: five operations can panic"; }
done

echo "PASS build_variants"
