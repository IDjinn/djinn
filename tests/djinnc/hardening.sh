#!/usr/bin/env bash
# The hardening levels and sanitizers on ELF targets (Linux x86-64 and arm64): the program links and runs at every
# level and with every linker, the protections are visible in the code and in the binary, and the sanitizers catch.
set -eu
compiler="${1:?usage: hardening.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: hardening.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/hardening"
rm -rf "$out"
mkdir -p "$out"
cd "$root"

fail() { echo "FAIL hardening: $1"; exit 1; }
show() { cat "$1"; fail "$2"; }

if [ "$(uname -s)" != Linux ]; then
    echo "PASS hardening (skipped: ELF checks run on Linux)"
    exit 0
fi

machine="$(uname -m)"
case "$machine" in
    x86_64) markers='endbr64' ;;
    aarch64) markers='paciasp|[[:space:]]bti[[:space:]]|hint[[:space:]]+#(25|34)' ;;
    *) echo "PASS hardening (skipped: no checks for $machine)"; exit 0 ;;
esac
readelf="$(command -v llvm-readelf || command -v readelf)" || fail "no readelf"

cat > "$out/main.djinn" <<'EOF'
extern "C" {
    i32 atoi(i8* text);
}

[NoInline]
unsafe i32 sum(i32 n) {
    i8* digits = i8[32];
    digits[0] = 51;
    digits[1] = 57;
    digits[2] = 0;
    return atoi(digits) + n;
}

unsafe i32 main() {
    return sum(3);
}
EOF

lib_flags=(--runtime-dir "$runtime" --runtime-lib "$runtime_lib")
source_flags=(--runtime-dir "$runtime")

build() { # <name> <djinnc options...>
    local name="$1"; shift
    "$compiler" "$out/main.djinn" -o "$out/$name" "$@" > "$out/$name.log" 2>&1 || show "$out/$name.log" "$name must build ($*)"
}
runs() { # <name> <exit status>
    local status=0
    "$out/$1" > "$out/$1.run" 2>&1 || status=$?
    [ "$status" = "$2" ] || show "$out/$1.run" "$1 must exit with $2, got $status"
}
elf() { "$readelf" -W "$@" 2>/dev/null; }

for level in off basic standard strict; do
    build "lib_$level" --harden=$level "${lib_flags[@]}"
    runs "lib_$level" 42
    build "source_$level" --harden=$level "${source_flags[@]}"
    runs "source_$level" 42
    build "lld_$level" --harden=$level --lld "${lib_flags[@]}"
    runs "lld_$level" 42
    build "lld_shared_$level.so" --harden=$level --lld --link-arg -shared "${lib_flags[@]}"
    elf -h "$out/lld_shared_$level.so" | grep -q 'Type:.*DYN' || fail "--lld -shared at $level must make a shared object"
    build "shared_lib_$level.so" --harden=$level --link-arg -shared "${lib_flags[@]}"
    build "shared_$level.so" --harden=$level --link-arg -shared "${source_flags[@]}"
    elf -h "$out/shared_$level.so" | grep -q 'Type:.*DYN' || fail "-shared at $level must make a shared object"
    elf --dyn-syms "$out/shared_$level.so" | grep -qw main || fail "the shared object of $level must export main"
done

for name in lib source lld; do
    for level in basic standard strict; do
        binary="$out/${name}_$level"
        elf -h "$binary" | grep -q 'Type:.*DYN' || fail "${name}_$level must be position independent"
        elf -l "$binary" | grep -q 'GNU_RELRO' || fail "${name}_$level must have RELRO"
        elf -d "$binary" | grep -qE 'BIND_NOW|FLAGS.*NOW' || fail "${name}_$level must bind symbols at load"
        elf -l "$binary" | grep 'GNU_STACK' | grep -q 'RWE' && fail "${name}_$level must not have an executable stack"
    done
done
elf -d "$out/shared_standard.so" | grep -qE 'BIND_NOW|FLAGS.*NOW' || fail "a hardened shared object must bind symbols at load"

# The protections of the Djinn code itself, read from its assembly.
for level in off basic standard strict; do
    build "asm_$level" --emit-asm --harden=$level "${lib_flags[@]}"
    asm="$(ls "$out"/asm_$level*.s "$out"/asm_$level 2>/dev/null | head -1)"
    [ -n "$asm" ] || fail "--emit-asm --harden=$level wrote nothing"
    case "$level" in
        off|basic)
            grep -qE "$markers" "$asm" && fail "--harden=$level must not add branch markers"
            grep -q '__stack_chk_fail' "$asm" && fail "--harden=$level must not add stack protectors"
            ;;
        *)
            grep -qE "$markers" "$asm" || fail "--harden=$level must add branch markers"
            grep -q '__stack_chk_fail' "$asm" || fail "--harden=$level must protect the stack"
            ;;
    esac
done

# The runtime compiled from source carries the same markers and canaries.
objdump="$(command -v llvm-objdump || command -v objdump)" || fail "no objdump"
"$objdump" -d "$out/source_standard" > "$out/source_standard.dis"
grep -qE "$markers" "$out/source_standard.dis" || fail "the linked program must contain branch markers"
elf -s "$out/source_standard" | grep -q '__stack_chk_fail' || fail "the linked program must use the stack protector"

# The sanitizers link and report: a heap overflow under address, an unsynchronized global under thread.
cat > "$out/overflow.djinn" <<'EOF'
extern "C" {
    void* malloc(u64 size);
    void free(void* block);
}

[NoInline]
unsafe void write_at(u8* block, i32 index) {
    block[index] = (u8)1;
}

unsafe i32 main() {
    u8* block = (u8*)malloc((u64)8);
    write_at(block, 8);
    free((void*)block);
    return 0;
}
EOF
cat > "$out/race.djinn" <<'EOF'
extern "C" {
    i32 pthread_create(u64* thread, void* attributes, void* start, void* argument);
    i32 pthread_join(u64 thread, void* result);
}

unsafe static mut i64 counter = 0;

unsafe void* bump(void* argument) {
    for (mut i32 i = 0; i < 100000; i = i + 1) {
        counter = counter + 1;
    }
    return argument;
}

unsafe i32 main() {
    mut u64 first = (u64)0;
    mut u64 second = (u64)0;
    pthread_create(&first, (void*)null, (void*)&bump, (void*)null);
    pthread_create(&second, (void*)null, (void*)&bump, (void*)null);
    pthread_join(first, (void*)null);
    pthread_join(second, (void*)null);
    return 0;
}
EOF

sanitized() { # <name> <source> <sanitizer> <runtime flags...>
    local name="$1" source="$2" sanitizer="$3"; shift 3
    "$compiler" "$source" -o "$out/$name" --sanitize=$sanitizer "$@" > "$out/$name.log" 2>&1 || show "$out/$name.log" "$name must build"
}
reports() { # <name> <text of the report>
    local status=0
    "$out/$1" > "$out/$1.run" 2>&1 || status=$?
    [ "$status" != 0 ] || show "$out/$1.run" "$1 must fail"
    grep -q "$2" "$out/$1.run" || show "$out/$1.run" "$1 must report '$2'"
}

for sanitizer in address thread; do
    DJINN_SANITIZE=$sanitizer bash tools/build_runtime.sh --out "$out/runtime_$sanitizer" > "$out/runtime_$sanitizer.log" 2>&1 || show "$out/runtime_$sanitizer.log" "DJINN_SANITIZE=$sanitizer must build the runtime"
    instrumented=(--runtime-dir "$runtime" --runtime-lib "$out/runtime_$sanitizer/libdjinn_runtime.a")
    sanitized "${sanitizer}_clean_source" "$out/main.djinn" $sanitizer "${source_flags[@]}"
    runs "${sanitizer}_clean_source" 42
    sanitized "${sanitizer}_clean_lib" "$out/main.djinn" $sanitizer "${instrumented[@]}"
    runs "${sanitizer}_clean_lib" 42
done
sanitized overflow_source "$out/overflow.djinn" address "${source_flags[@]}"
reports overflow_source heap-buffer-overflow
sanitized overflow_lib "$out/overflow.djinn" address --runtime-dir "$runtime" --runtime-lib "$out/runtime_address/libdjinn_runtime.a"
reports overflow_lib heap-buffer-overflow
sanitized race_source "$out/race.djinn" thread "${source_flags[@]}"
reports race_source 'data race'
sanitized race_lib "$out/race.djinn" thread --runtime-dir "$runtime" --runtime-lib "$out/runtime_thread/libdjinn_runtime.a"
reports race_lib 'data race'

echo "PASS hardening"
