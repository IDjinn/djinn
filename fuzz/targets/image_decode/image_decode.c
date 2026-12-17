// The runtime's picture decoding (stb_image for PNG, libjpeg-turbo, libwebp, and the code around them that sizes,
// orients, crops and enlarges) over any bytes. Every pixel buffer it returns is read to its last byte.
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include "djinn_image.h"

static volatile uint8_t sink;

// A lossless WebP of one colour is a valid picture of any size in under 100 bytes, and decoding it costs what its pixels
// cost: five decodes of 11M pixels outlast the timeout on a throttled machine (#337). Larger pictures are only probed.
#define MOST_DECODED_PIXELS ((int64_t)1 << 21)

static void touch(uint8_t* pixels, int width, int height, int max_width, int max_height)
{
    if (pixels == NULL) return;
    if (width <= 0 || height <= 0 || (max_width > 0 && width > max_width * 4) || (max_height > 0 && height > max_height * 4)) abort();
    sink ^= pixels[0];
    sink ^= pixels[(size_t)width * (size_t)height * 4 - 1];
    djinn_image_free(pixels);
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 2) return 0;
    int box = 16 + data[0] % 200;
    int anchor = data[1] * 4;
    data += 2;
    size -= 2;
    int width = 0, height = 0, orientation = 0;
    int kind = djinn_image_probe(data, size, &width, &height, &orientation);
    if (kind < 0 || kind > 3) abort();
    if ((int64_t)width * height > MOST_DECODED_PIXELS) return 0;
    touch(djinn_image_decode(data, size, box, box, &width, &height), width, height, 0, 0);
    touch(djinn_image_decode_within(data, size, box, box, box / 2, box / 3, &width, &height), width, height, 0, 0);
    float part[4];
    touch(djinn_image_decode_cover(data, size, box, box / 2 + 1, 8, anchor % 1001, (anchor * 7) % 1001, box * 2, box * 2, &width, &height, part),
        width, height, 0, 0);
    touch(djinn_image_decode_region(data, size, box, box, 0.25f, 0.125f, 0.5f, 0.5f, box * 2, box * 2, &width, &height, part), width, height, 0, 0);
    touch(djinn_image_placeholder(data, size, box, box, &width, &height), width, height, 0, 0);
    return 0;
}
