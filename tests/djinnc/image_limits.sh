#!/usr/bin/env bash
# The runtime's image decoders on hostile input: a PNG whose chunk declares more bytes than the file has is refused
# before stb_image allocates what the chunk claims (#300: 66 bytes asked for 512 MB; #314: the same from a
# header in the last 11 bytes), a JPEG far larger than its bytes can cover or with endless scans is refused (#316,
# #317, #318: 136 bytes, 80M pixels; #329: the same arithmetic coded), and valid pictures still decode, a large one of a
# few bytes too (#337).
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
#include <string.h>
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

// A grey progressive JPEG of side x side whose DC scan carries 'data' bytes (a bit per block: the least a Huffman coded
// file can spend), repeated 'scans' times.
static size_t grey_jpeg(uint8_t* out, int side, int scans, size_t data)
{
    static const uint8_t table[] = {0xff, 0xd8, 0xff, 0xdb, 0x00, 0x43, 0x00};
    static const uint8_t frame[] = {0xff, 0xc2, 0x00, 0x0b, 0x08};
    static const uint8_t huffman[] = {0x01, 0x01, 0x11, 0x00, 0xff, 0xc4, 0x00, 0x14, 0x00, 0x01};
    static const uint8_t scan[] = {0xff, 0xda, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00};
    size_t n = 0;
    memcpy(out, table, sizeof table); n += sizeof table;
    memset(out + n, 1, 64); n += 64;
    memcpy(out + n, frame, sizeof frame); n += sizeof frame;
    for (int i = 0; i < 2; i++) { out[n++] = (uint8_t)(side >> 8); out[n++] = (uint8_t)side; }
    memcpy(out + n, huffman, sizeof huffman); n += sizeof huffman;
    memset(out + n, 0, 16); n += 16; // no longer codes, and the one symbol: a zero difference
    for (int i = 0; i < scans; i++) {
        memcpy(out + n, scan, sizeof scan); n += sizeof scan;
        memset(out + n, 0, data); n += data;
    }
    out[n++] = 0xff;
    out[n++] = 0xd9;
    return n;
}

// 64000 x 1267 grey, progressive and arithmetic coded: the frame of another decoder than the Huffman one below, with the
// same price for the missing blocks (found by the image_decode fuzzer, #329)
static const uint8_t claims_81m_pixels_arithmetic[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x00, 0x48, 0x48, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x24, 0x80, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x24, 0x80, 0x24, 0x80, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01, 0x01, 0x00, 0x00, 0x10, 0x00, 0x00, 0x01, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46, 0x49, 0xda, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xca, 0x00, 0x0b, 0x08, 0x04, 0xf3, 0xfa, 0x00, 0x01, 0x01, 0x11, 0x00, 0xff, 0xc4, 0x00, 0x14, 0x10, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xda,
    0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x56, 0x50, 0x34, 0x4c, 0x31, 0x10};

// 11265 x 1027 of one colour in 91 bytes: a valid lossless WebP, so it decodes (found by the image_decode fuzzer, #337)
static const uint8_t lossless_11m_pixels[] = {
    0x52, 0x49, 0x46, 0x46, 0x1a, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x4c, 0x0d, 0x00, 0x00, 0x00,
    0x2f, 0x00, 0xac, 0x00, 0x11, 0x28, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x2d, 0x66, 0x92, 0x99, 0x66, 0x6e, 0x66,
    0xd3, 0x00, 0x5d, 0xfd, 0x10, 0x00, 0x0d, 0x49, 0xff, 0xff, 0x48, 0x44, 0x52, 0xff, 0xff, 0xff, 0xaf, 0xf7, 0x40, 0xf7,
    0xf7, 0xf7, 0xf7, 0x00, 0x09, 0x09, 0x09, 0x09, 0xf7, 0x0d, 0xf7, 0x11, 0x28, 0x88, 0x56, 0x42, 0x50, 0x56, 0xeb, 0xeb,
    0xeb, 0xeb, 0xeb, 0x3d, 0xeb, 0xbf, 0xeb, 0xeb, 0xeb, 0xeb, 0xeb};

static int jpeg_limits(void)
{
    static uint8_t file[16384];
    int width = 0, height = 0, orientation = 0;
    // 8192 x 8192 in a file of a few bytes
    size_t size = grey_jpeg(file, 8192, 1, 1);
    largest = 0;
    if (djinn_image_probe(file, size, &width, &height, &orientation) != DJINN_IMAGE_UNKNOWN
        || djinn_image_decode(file, size, 64, 64, &width, &height) != NULL || largest > ((size_t)1 << 20)) {
        puts("the JPEG far larger than its bytes was accepted");
        return 8;
    }
    largest = 0;
    if (djinn_image_probe(claims_81m_pixels_arithmetic, sizeof claims_81m_pixels_arithmetic, &width, &height, &orientation) != DJINN_IMAGE_UNKNOWN
        || djinn_image_decode(claims_81m_pixels_arithmetic, sizeof claims_81m_pixels_arithmetic, 64, 64, &width, &height) != NULL
        || largest > ((size_t)1 << 20)) {
        puts("the arithmetic coded JPEG far larger than its bytes was accepted");
        return 12;
    }
    // 2048 x 2048 (over the size any file may claim) with its 65536 blocks in 8192 bytes
    size = grey_jpeg(file, 2048, 1, 8192);
    uint8_t* pixels = djinn_image_decode(file, size, 0, 0, &width, &height);
    if (pixels == NULL || width != 2048 || height != 2048) {
        puts("the complete 2048 x 2048 JPEG did not decode");
        return 9;
    }
    djinn_image_free(pixels);
    size = grey_jpeg(file, 8, 10, 1);
    pixels = djinn_image_decode(file, size, 0, 0, &width, &height);
    if (pixels == NULL) {
        puts("the JPEG of 10 scans did not decode");
        return 10;
    }
    djinn_image_free(pixels);
    size = grey_jpeg(file, 8, 101, 1);
    if (djinn_image_decode(file, size, 0, 0, &width, &height) != NULL) {
        puts("the JPEG of 101 scans decoded");
        return 11;
    }
    return 0;
}

int main(void)
{
    int jpeg = jpeg_limits();
    if (jpeg != 0) return jpeg;
    largest = 0;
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
    pixels = djinn_image_decode(lossless_11m_pixels, sizeof lossless_11m_pixels, 48, 48, &width, &height);
    if (pixels == NULL || width != 527 || height != 48) {
        puts("the large lossless WebP of a few bytes did not decode");
        return 13;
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
