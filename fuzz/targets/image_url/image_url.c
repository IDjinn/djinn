// The placeholder a page sends as a "data:image/...;base64,..." url, through the loader as a program uses it: the url is
// read on the caller's thread, its picture decoded and enlarged on a worker. An odd second byte puts the start of such a
// url before the input, so the base64 reader and the decoders are reached without libFuzzer having to spell it.
#include <sched.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "djinn_image.h"

static volatile uint8_t sink;

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 2) return 0;
    int box = data[0] * 4;
    const char* start = (data[1] & 1) ? "data:image/x;base64," : "";
    size_t before = strlen(start), rest = size - 2, length = before + rest;
    char* url = (char*)malloc(length ? length : 1); // exactly as long as the url, so a read past it is seen
    if (url == NULL) return 0;
    memcpy(url, start, before);
    memcpy(url + before, data + 2, rest);
    uint64_t ticket = djinn_image_request_placeholder(url, length, box, box);
    free(url);
    if (ticket == 0) return 0;
    int status = 0, width = 0, height = 0, stored_width = 0, stored_height = 0;
    uint8_t* pixels = NULL;
    uint64_t got;
    while ((got = djinn_image_poll(&status, &width, &height, &stored_width, &stored_height, &pixels)) == 0) sched_yield();
    if (got != ticket || (status != 1 && status != 3) || (status == 1) != (pixels != NULL)) abort();
    if (pixels != NULL) {
        if (width <= 0 || height <= 0 || width > 384 || height > 384) abort();
        sink ^= pixels[0];
        sink ^= pixels[(size_t)width * (size_t)height * 4 - 1];
        djinn_image_free(pixels);
    }
    return 0;
}
