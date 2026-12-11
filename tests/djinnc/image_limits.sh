#!/usr/bin/env bash
# The runtime's image decoders on hostile input: a PNG whose chunk declares more bytes than the file has is refused
# before stb_image allocates what the chunk claims (#300: 66 bytes asked for 512 MB; #314: the same from a
# header in the last 11 bytes), and a valid PNG still decodes.
# Every allocation of the runtime is measured through the linker's --wrap, so this runs on Linux.
set -eu
compiler="${1:?usage: image_limits.sh <djinnc> <runtime lib> [runtime dir]}"
runtime_lib="${2:?usage: image_limits.sh <djinnc> <runtime lib> [runtime dir]}"
runtime="${3:-runtime}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/unit/image_limits"
rm -rf "$out"
mkdir -p "$out"
cd "$root"

fail() { echo "FAIL image_limits: $1"; exit 1; }

if [ "$(uname -s)" != Linux ]; then
    echo "PASS image_limits (skipped: allocations are measured with ld --wrap on Linux)"
    exit 0
fi
clang="${DJINN_CLANG:-clang}"

cat > "$out/main.c" <<'C'
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "djinn_image.h"

void* __real_malloc(size_t size);
void* __real_realloc(void* pointer, size_t size);
void* __real_calloc(size_t count, size_t size);
static size_t largest;

void* __wrap_malloc(size_t size) { if (size > largest) largest = size; return __real_malloc(size); }
void* __wrap_realloc(void* pointer, size_t size) { if (size > largest) largest = size; return __real_realloc(pointer, size); }
void* __wrap_calloc(size_t count, size_t size) { if (count * size > largest) largest = count * size; return __real_calloc(count, size); }

// 4x3 RGB: IHDR, then an IDAT that declares 536870950 bytes and holds 38 (found by the image_decode fuzzer)
static const uint8_t claims_512_mb[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x04,
    0x00, 0x00, 0x00, 0x03, 0x08, 0x02, 0x00, 0x00, 0x00, 0x3b, 0x56, 0x50, 0x38, 0x20, 0x00, 0x00, 0x26, 0x49, 0x44, 0x41,
    0x54, 0x78, 0x9c, 0x63, 0x60, 0xd0, 0x08, 0xa8, 0x58, 0x70, 0xe2, 0x83, 0x36, 0x43, 0xc6, 0x00, 0x00, 0x00, 0x49, 0xba,
    0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

// 4x4670804 RGB: an IDAT of 38 bytes, then 11 more that open an IDAT declaring 973 MB (found by the http_upload fuzzer)
static const uint8_t claims_973_mb_at_the_end[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x04,
    0x00, 0x47, 0x45, 0x54, 0x08, 0x02, 0x00, 0x00, 0x00, 0x3b, 0x96, 0x39, 0x91, 0x00, 0x00, 0x00, 0x26, 0x49, 0x44, 0x41,
    0x54, 0x78, 0x9c, 0x63, 0xa0, 0x2f, 0x71, 0x48, 0x54, 0x54, 0x50, 0x2f, 0x84, 0x1d, 0x31, 0x31, 0x2e, 0x14, 0x22, 0x36,
    0x29, 0x3d, 0x5b, 0xee, 0xb0, 0xe8, 0x54, 0x72, 0x61, 0x6e, 0x73, 0x66, 0x65, 0x72, 0x2d, 0x45, 0x6e, 0x63, 0x6f, 0x64,
    0x69, 0x6e, 0x67, 0x3a, 0x00, 0x10, 0x00, 0x49, 0x44, 0x41, 0x54, 0xae, 0x42, 0x60};

// 2x1 RGBA: red, green
static const uint8_t valid[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02,
    0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf4, 0x22, 0x7f, 0x8a, 0x00, 0x00, 0x00, 0x0e, 0x49, 0x44, 0x41,
    0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x1f, 0x04, 0x01, 0x10, 0xf8, 0x03, 0xfd, 0x4e, 0x95, 0xc1, 0x6f, 0x00,
    0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

int main(void)
{
    int width = 0, height = 0, orientation = 0;
    if (djinn_image_probe(claims_512_mb, sizeof claims_512_mb, &width, &height, &orientation) != DJINN_IMAGE_UNKNOWN) {
        puts("the PNG whose IDAT is longer than the file was accepted by the probe");
        return 1;
    }
    if (djinn_image_decode(claims_512_mb, sizeof claims_512_mb, 64, 64, &width, &height) != NULL) {
        puts("the PNG whose IDAT is longer than the file decoded");
        return 2;
    }
    if (largest > ((size_t)1 << 20)) {
        printf("decoding 66 bytes allocated %zu bytes at once\n", largest);
        return 3;
    }
    if (djinn_image_probe(claims_973_mb_at_the_end, sizeof claims_973_mb_at_the_end, &width, &height, &orientation) != DJINN_IMAGE_UNKNOWN
        || djinn_image_decode(claims_973_mb_at_the_end, sizeof claims_973_mb_at_the_end, 64, 64, &width, &height) != NULL) {
        puts("the PNG that ends in a chunk header longer than the file was accepted");
        return 6;
    }
    if (largest > ((size_t)1 << 20)) {
        printf("decoding 94 bytes allocated %zu bytes at once\n", largest);
        return 7;
    }
    uint8_t* pixels = djinn_image_decode(valid, sizeof valid, 64, 64, &width, &height);
    if (pixels == NULL || width != 2 || height != 1) {
        puts("the valid PNG did not decode to 2x1");
        return 4;
    }
    if (pixels[0] != 255 || pixels[1] != 0 || pixels[4] != 0 || pixels[5] != 255) {
        puts("the valid PNG decoded to the wrong pixels");
        return 5;
    }
    djinn_image_free(pixels);
    return 0;
}
C

"$clang" -O1 -I "$runtime/image" "$out/main.c" "$runtime_lib" -lm -lpthread -ldl \
    -Wl,--wrap=malloc -Wl,--wrap=realloc -Wl,--wrap=calloc -o "$out/image_limits" > "$out/build.log" 2>&1 \
    || { cat "$out/build.log"; fail "the test program does not build"; }
if ! "$out/image_limits" > "$out/run.log" 2>&1; then
    cat "$out/run.log"
    fail "the decoders do not hold their limits"
fi
echo "PASS image_limits"
