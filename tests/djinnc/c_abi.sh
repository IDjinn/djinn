#!/usr/bin/env bash
# Structs and narrow integers passed to and from code built by a C compiler.
set -eu
compiler="${1:?usage: c_abi.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: c_abi.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/c_abi"
rm -rf "$out"
mkdir -p "$out/native"
cd "$root"

fail() { echo "FAIL c_abi: $1"; exit 1; }

flags=(--lib-dir "$root/build/unit/libs" --std-dir "$root/std" --runtime-dir "$runtime" --runtime-lib "$runtime_lib")
if [ -n "${DJINN_USE_LLD:-}" ]; then
    flags+=(--lld)
fi
cc="${CC:-clang}"
if ! command -v "$cc" > /dev/null 2>&1; then
    echo "PASS c_abi (skipped: no C compiler '$cc')"
    exit 0
fi
native="build/unit/c_abi/native"
exe=""
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) archive="$native/cabi.lib"; exe=".exe"; pic="" ;;
    *) archive="$native/libcabi.a"; pic="-fPIC" ;;
esac
ar_tool=ar
command -v llvm-ar > /dev/null 2>&1 && ar_tool=llvm-ar

cat > "$native/cabi.c" <<'EOF'
typedef struct { signed char a, b, c; } Three;
typedef struct { int a, b; } Pair;
typedef struct { long long a, b; } Wide;
typedef struct { float a, b, c, d; } Floats;
typedef struct { double a; int b; } Mixed;
typedef struct { long long a, b, c, d; } Big;

Three bump_three(Three v) { v.a++; v.b++; v.c++; return v; }
Pair bump_pair(Pair v) { v.a++; v.b++; return v; }
Wide bump_wide(Wide v) { v.a++; v.b++; return v; }
Floats bump_floats(Floats v) { v.a++; v.b++; v.c++; v.d++; return v; }
Mixed bump_mixed(Mixed v) { v.a++; v.b++; return v; }
Big bump_big(Big v) { v.a++; v.b++; v.c++; v.d++; return v; }

/* Enough arguments to run out of registers, so the last structs travel on the stack. */
double gather(Three a, long long x, Pair b, double y, Wide c, Floats d, int z, Mixed e, Big f, Three g, Pair h) {
    double values[] = { a.a, a.b, a.c, x, b.a, b.b, y, c.a, c.b, d.a, d.b, d.c, d.d, z, e.a, e.b,
                        f.a, f.b, f.c, f.d, g.a, g.b, g.c, h.a, h.b };
    double sum = 0;
    for (int i = 0; i < 25; i++) sum += (i + 1) * values[i];
    return sum;
}

_Bool narrow(_Bool flag, signed char x, unsigned char y, short z, unsigned short w) {
    long long a = x, b = y, c = z, d = w;
    return flag == 1 && a == -5 && b == 250 && c == -3000 && d == 65000;
}
signed char low_byte(int v) { return (signed char)v; }
unsigned short low_half(int v) { return (unsigned short)v; }
int drive(signed char (*callback)(signed char, _Bool, unsigned short)) { return callback(-9, 1, 60000) == -4; }
EOF
"$cc" -c -O2 $pic "$native/cabi.c" -o "$native/cabi.o" > "$out/cc.log" 2>&1 || { cat "$out/cc.log"; fail "the C object must build"; }
"$ar_tool" rcs "$archive" "$native/cabi.o" > "$out/ar.log" 2>&1 || { cat "$out/ar.log"; fail "the C static library must build"; }

cat > "$out/main.djinn" <<'EOF'
struct Three { mut i8 a; mut i8 b; mut i8 c; }
struct Pair { mut i32 a; mut i32 b; }
struct Wide { mut i64 a; mut i64 b; }
struct Floats { mut f32 a; mut f32 b; mut f32 c; mut f32 d; }
struct Mixed { mut f64 a; mut i32 b; }
struct Big { mut i64 a; mut i64 b; mut i64 c; mut i64 d; }

extern "C" {
    Three bump_three(Three v);
    Pair bump_pair(Pair v);
    Wide bump_wide(Wide v);
    Floats bump_floats(Floats v);
    Mixed bump_mixed(Mixed v);
    Big bump_big(Big v);
    f64 gather(Three a, i64 x, Pair b, f64 y, Wide c, Floats d, i32 z, Mixed e, Big f, Three g, Pair h);
    bool narrow(bool flag, i8 x, u8 y, i16 z, u16 w);
    i8 low_byte(i32 v);
    u16 low_half(i32 v);
    i32 drive(void* callback);
}

[Abi(C)]
i8 handler(i8 x, bool flag, u16 w) {
    if (x == (i8)(-9) && flag && w == (u16)60000) { return (i8)(-4); }
    return (i8)0;
}

i32 main() {
    mut Three three = Three();
    three.a = (i8)1; three.b = (i8)(-2); three.c = (i8)3;
    mut Pair pair = Pair();
    pair.a = 5; pair.b = -6;
    mut Wide wide = Wide();
    wide.a = 8; wide.b = 9;
    mut Floats floats = Floats();
    floats.a = (f32)0.5; floats.b = (f32)1.5; floats.c = (f32)2.5; floats.d = (f32)3.5;
    mut Mixed mixed = Mixed();
    mixed.a = 11.0; mixed.b = 12;
    mut Big big = Big();
    big.a = 13; big.b = 14; big.c = 15; big.d = 16;
    mut Three last_three = Three();
    last_three.a = (i8)17; last_three.b = (i8)18; last_three.c = (i8)19;
    mut Pair last_pair = Pair();
    last_pair.a = 20; last_pair.b = 21;
    unsafe {
        Three t = bump_three(three);
        if (t.a != (i8)2 || t.b != (i8)(-1) || t.c != (i8)4) { return 1; }
        Pair p = bump_pair(pair);
        if (p.a != 6 || p.b != -5) { return 2; }
        Wide w = bump_wide(wide);
        if (w.a != 9 || w.b != 10) { return 3; }
        Floats f = bump_floats(floats);
        if (f.a != (f32)1.5 || f.b != (f32)2.5 || f.c != (f32)3.5 || f.d != (f32)4.5) { return 4; }
        Mixed m = bump_mixed(mixed);
        if (m.a != 12.0 || m.b != 13) { return 5; }
        Big g = bump_big(big);
        if (g.a != 14 || g.b != 15 || g.c != 16 || g.d != 17) { return 6; }
        if (gather(three, 4, pair, 7.0, wide, floats, -10, mixed, big, last_three, last_pair) != 3792.0) { return 7; }
        if (!narrow(true, (i8)(-5), (u8)250, (i16)(-3000), (u16)65000)) { return 8; }
        if ((i32)low_byte(-77) != -77) { return 9; }
        if ((i32)low_half(-1) != 65535) { return 10; }
        if (drive(&handler) != 1) { return 11; }
    }
    return 0;
}
EOF

for level in -O0 -O2; do
    "$compiler" "$out/main.djinn" -o "$out/app$level$exe" $level "-L$native" -lcabi "${flags[@]}" > "$out/build.log" 2>&1 || { cat "$out/build.log"; fail "the program must build at $level"; }
    "$out/app$level$exe" && status=0 || status=$?
    [ "$status" = 0 ] || fail "check $status failed at $level"
done

echo "PASS c_abi"
