#!/usr/bin/env bash
set -eu
compiler="${1:?usage: spans.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/spans"
rm -rf "$out"
mkdir -p "$out"
cd "$root"

fail() { echo "FAIL spans: $1"; cat "$out/$2.log"; exit 1; }

check() {
    set +e; "$compiler" "$out/$1.djinn" --check --runtime-dir "$runtime" "${@:2}" > "$out/$1.log" 2>&1; set -e
}

# the text a text diagnostic underlines: the source cut at the columns of the '^~~~'
underlined() {
    awk -v code="[$2]" -v want="$3" '
        index($0, code) { getline source; getline marks
            start = index(marks, "^"); width = length(marks) - start + 1
            if (substr(source, start, width) == want) found = 1 }
        END { exit !found }' "$out/$1.log"
}

cat > "$out/names.djinn" <<'SOURCE'
struct Point {
    i32 x;

    i32 move_to(u32 first, i32 x) {
        return x;
    }
}

struct Box {
    i32 size;

    i32 take() {
        Box* size = this;
        return 1;
    }
}
SOURCE
cat > "$out/members.djinn" <<'SOURCE'
struct Box {
    i32 value;
}

i32 use(Box* box) {
    i32 a = box.missing;
    i32 b = box.nothing(2, "q)");
    i32 c = undefined_name + 1;
    return "string value";
}
SOURCE
check names --library
underlined names E6017 x || fail "a parameter should be underlined by its name" names
underlined names E6017 size || fail "a local should be underlined by its name, not its type" names
check members
underlined members E3017 missing || fail "an unknown field is the member" members
underlined members E3027 nothing || fail "an unknown method is the member" members
underlined members E3002 undefined_name || fail "an undefined name" members
underlined members E3053 '"string value"' || fail "a string literal is underlined whole" members

cat > "$out/fixes.djinn" <<'SOURCE'
i32 add(i32 a, i32 b) throws(Overflow) {
    return a + (b * 2);
}
SOURCE
check fixes --diagnostics-format=json
grep -q '"line":2,"column":12,"length":11' "$out/fixes.log" || fail "the whole operation should be covered" fixes
grep -q '"old":"","text":"(i32w)"' "$out/fixes.log" || fail "a parenthesized operand takes the cast as it is" fixes

cat > "$out/colons.djinn" <<'SOURCE'
struct Meter {
    i32 value;

    public static Meter of(i32 value) {
        return { .value = value };
    }
}

i32 use() {
    Meter m = Meter::of(1);
    return m.value + Meter::missing();
}
SOURCE
check colons
grep -q "'of' is a static method, call it with '.' instead of '::': 'Meter.of'" "$out/colons.log" || fail "'::' on a static method should suggest '.'" colons
grep -q "function 'Meter::missing' is not declared" "$out/colons.log" || fail "an unknown method gets no suggestion" colons
grep -q "E3053" "$out/colons.log" && fail "the suggested call should not report a type mismatch too" colons

echo "PASS spans"
