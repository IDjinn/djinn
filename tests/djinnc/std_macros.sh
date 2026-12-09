#!/usr/bin/env bash
# libs/std_macros: json! builds a JsonDocument from a literal checked while compiling, and a malformed literal is a
# compile error that names the problem.
set -eu
compiler="${1:?usage: std_macros.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: std_macros.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/std_macros"
libs="$root/build/unit/libs"
mkdir -p "$out" "$libs"
cd "$root"

fail() { echo "FAIL std_macros: $1"; exit 1; }

flags=(--lib-dir "$libs" --std-dir "$root/std" --runtime-dir "$runtime" --runtime-lib "$runtime_lib")
if [ -n "${DJINN_USE_LLD:-}" ]; then
    flags+=(--lld)
fi
exe=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=".exe" ;; esac

"$compiler" libs/std_macros -o "$libs/std_macros.djlib" "${flags[@]}" > "$out/lib.log" 2>&1 || { cat "$out/lib.log"; fail "std_macros must build"; }

cat > "$out/app.djinn" <<'SOURCE'
import std::types;
import std::util;
import std::macros;
namespace app;
i32 main() {
    JsonDocument config = json!{ "name": "api \"v1\"\n", "port": 8080, "ratio": -1.5e-3, "tags": ["a", "b"], "debug": false, "none": null, "nested": { "deep": [1, [2, {}]] } };
    if (!config.ok()) { return 1; }
    JsonValue root = config.root();
    if (root.get("name").as_str() != "api \"v1\"\n") { return 2; }
    if (root.get("port").as_i64() != (i64)8080) { return 3; }
    if (root.get("ratio").as_f64() != -0.0015) { return 4; }
    if (root.get("tags").at(1).as_str() != "b" || root.get("debug").as_bool() || !root.get("none").is_null()) { return 5; }
    if (!root.get("nested").get("deep").at(1).at(1).is_object()) { return 6; }
    JsonDocument list = json!([1, 2, 3]);
    if (list.root().length() != 3 || list.root().at(2).as_i64() != (i64)3) { return 7; }
    JsonDocument empty = json!{};
    if (!empty.root().is_object() || empty.root().length() != 0) { return 8; }
    JsonDocument text = json!("x");
    if (text.root().as_str() != "x") { return 9; }
    return 0;
}
SOURCE
"$compiler" "$out/app.djinn" --lib "$libs/std_macros.djlib" -o "$out/app$exe" "${flags[@]}" > "$out/app.log" 2>&1 || { cat "$out/app.log"; fail "a program using json! must build"; }
status=0
"$out/app$exe" || status=$?
[ "$status" = 0 ] || fail "json! must expand to the document written (exit $status)"

check_error() {
    local literal="$1" message="$2"
    printf 'import std::util;\nimport std::macros;\nnamespace app;\ni32 main() {\n    std::util::JsonDocument d = json!%s;\n    return 0;\n}\n' "$literal" > "$out/bad.djinn"
    if "$compiler" "$out/bad.djinn" --lib "$libs/std_macros.djlib" -o "$out/bad$exe" "${flags[@]}" > "$out/bad.log" 2>&1; then
        fail "json!$literal must not compile"
    fi
    grep -q "$message" "$out/bad.log" || { cat "$out/bad.log"; fail "json!$literal must report '$message'"; }
}
check_error '{ "a": 1, }' "trailing comma"
check_error '{ "a": 01 }' "not a JSON number"
check_error '{ "a": 0x10 }' "not a JSON number"
check_error '{ "a": .5 }' "expected a JSON value"
check_error '{ "a": 1, "a": 2 }' "duplicate key"
check_error '{ a: 1 }' "key must be a string"
check_error '{ "a": (1 + 2) }' "values are constants"
check_error '{ "a": 1 "b": 2 }' "expected ','"
check_error '([1] [2])' "unexpected tokens after the JSON value"

echo "PASS std_macros"
