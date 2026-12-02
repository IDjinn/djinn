#!/usr/bin/env bash
# Language version checks: 'language:' and 'language-features:' in djinn.proj, the options that win over them, the
# warning for unknown keys, the std compiled from source and what a .djlib records.
set -eu
compiler="${1:?usage: versioning.sh <djinnc> [runtime lib] [runtime dir]}"
runtime_lib="${2:-}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/versioning"
rm -rf "$out"
mkdir -p "$out/app/src" "$out/lib/src" "$out/std"
cd "$root"
flags=(--runtime-dir "$runtime" --lib-dir "$out/no-libs")
if [ -n "$runtime_lib" ]; then
    flags+=(--runtime-lib "$runtime_lib")
fi
if [ -n "${DJINN_USE_LLD:-}" ]; then
    flags+=(--lld)
fi
exe=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe" ;; esac

fail() { echo "FAIL versioning: $1"; cat "$out/log" 2>/dev/null || true; exit 1; }

printf 'i32 main() {\n    return 0;\n}\n' > "$out/app/src/main.djinn"
project() { # extra lines of the compiler: section, then the libs
    printf 'project: "app"\nversion: "0.1.0"\n\ncompiler:\n%b  libs: [%s]\n' "$1" "${2:-}" > "$out/app/djinn.proj"
}
check() { "$compiler" "$out/app" --check "${flags[@]}" "$@" > "$out/log" 2>&1; }

project ''
check || fail "a project that declares no language must check"

project '  language: "0.8"\n  language-features: ["namespace-externs"]\n'
check || fail "a project that declares language 0.8 must check"
if grep -q "unknown key" "$out/log"; then fail "known keys must not be reported"; fi

# unknown keys are reported from 0.8 on; what is nested under 'android:' belongs to the packaging tools
project '  language: "0.8"\n  languge: "0.9"\n'
printf '\nandroid:\n  package: "dev.example"\n  version-code: 2\n' >> "$out/app/djinn.proj"
check || fail "an unknown key must not stop the build"
grep -q "djinn.proj:6: unknown key 'languge'" "$out/log" || fail "an unknown key must be reported with its line"
[ "$(grep -c "unknown key" "$out/log")" = 1 ] || fail "only the unknown key must be reported"
check --lang=0.7 || fail "--lang=0.7 must check"
if grep -q "unknown key" "$out/log"; then fail "--lang must win over the project's language"; fi
project '  languge: "0.9"\n'
check || fail "a 0.7 project with an unknown key must check"
if grep -q "unknown key" "$out/log"; then fail "a project older than 0.8 must not be told about unknown keys"; fi

project '  language: "99.0"\n'
if check; then fail "a newer language must be refused"; fi
grep -q "djinn.proj asks for language 99.0" "$out/log" || fail "the refusal must name the project and the version"
check --lang=0.8 || fail "--lang must win over a newer language in the project"

project '  language: "latest"\n'
if check; then fail "a malformed language must be refused"; fi
grep -q "unknown language version 'latest'" "$out/log" || fail "a malformed language must be explained"

project '  language-features: [\n    namespace-externs,\n    "teleport"\n  ]\n'
if check; then fail "an unknown feature must be refused"; fi
grep -q "unknown language feature 'teleport'" "$out/log" || fail "the unknown feature must be named"
[ "$(grep -c "unknown language feature" "$out/log")" = 1 ] || fail "a bare feature name over several lines must be read"
check --lang-feature=namespace-externs || fail "--lang-feature must win over the project's features"
if check --lang=99.0; then fail "--lang with a newer language must be refused"; fi
grep -q -e "--lang asks for language 99.0" "$out/log" || fail "the --lang refusal must be explained"
if check --lang=eight; then fail "a malformed --lang must be refused"; fi
grep -q "unknown language version 'eight'" "$out/log" || fail "a malformed --lang must be explained"
if check --lang-feature=teleport; then fail "an unknown --lang-feature must be refused"; fi
grep -q "unknown language feature 'teleport'" "$out/log" || fail "the unknown --lang-feature must be named"

# a std compiled from source keeps the language of its own djinn.proj
printf 'namespace std;\n\npublic i32 versioned() {\n    return 1;\n}\n' > "$out/std/versioned.djinn"
printf 'project: "std"\nversion: "1.0.0"\n\ncompiler:\n  language: "99.0"\n' > "$out/std/djinn.proj"
project '' '"std"'
if check --std-dir "$out/std"; then fail "a std in a newer language must be refused"; fi
grep -q "std/djinn.proj asks for language 99.0" "$out/log" || fail "the refusal must name the std's project"
printf 'project: "std"\nversion: "1.0.0"\n\ncompiler:\n  language: "0.8"\n' > "$out/std/djinn.proj"
check --std-dir "$out/std" || fail "a std in 0.8 must check with a project that declares nothing"

# a library records the language it was built in, and a program of another one can use it
printf 'namespace versioned;\n\npublic i32 answer() {\n    return 42;\n}\n' > "$out/lib/src/lib.djinn"
library() { # name, extra lines of the compiler: section
    printf 'project: "versioned"\nversion: "0.1.0"\n\ncompiler:\n%b  library-mode: true\n  libs: []\n' "$2" > "$out/lib/djinn.proj"
    "$compiler" "$out/lib" -o "$out/$1.djlib" "${flags[@]}" > "$out/log" 2>&1 || fail "the library $1 must build"
    "$compiler" --inspect-lib "$out/$1.djlib" --sections-only | tr -d '\r' > "$out/$1.inspect"
}
library legacy ''
grep -q "language: *0\.7\$" "$out/legacy.inspect" || fail "a library that declares nothing is in 0.7"
if grep -q "feature:" "$out/legacy.inspect"; then fail "0.7 turns no feature on"; fi
library named '  language-features: ["namespace-externs"]\n'
grep -q "language: *0\.7\$" "$out/named.inspect" || fail "naming a feature keeps the version"
grep -q "feature: *namespace-externs\$" "$out/named.inspect" || fail "--inspect-lib must list a named feature"
library modern '  language: "0.8"\n'
grep -q "language: *0\.8\$" "$out/modern.inspect" || fail "--inspect-lib must show the language of the library"
grep -q "feature: *namespace-externs\$" "$out/modern.inspect" || fail "--inspect-lib must list the features of the version"

printf 'import versioned;\n\ni32 main() {\n    return answer() - 42;\n}\n' > "$out/app/src/main.djinn"
for name in legacy named modern; do
    project ''
    "$compiler" "$out/app" --lib "$out/$name.djlib" -o "$out/uses_$name$exe" "${flags[@]}" > "$out/log" 2>&1 || fail "a 0.7 program must use the $name library"
    "$out/uses_$name$exe" || fail "the program that uses the $name library must exit with 0"
    project '  language: "0.8"\n'
    check --lib "$out/$name.djlib" || fail "a 0.8 program must use the $name library"
done

echo "versioning: ok"
