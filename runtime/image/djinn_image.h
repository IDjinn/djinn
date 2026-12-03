#ifndef DJINN_IMAGE_H
#define DJINN_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#define DJINN_IMAGE_UNKNOWN 0
#define DJINN_IMAGE_PNG 1
#define DJINN_IMAGE_JPEG 2
#define DJINN_IMAGE_WEBP 3

// The format of the data, and its stored size and EXIF orientation (1..8, 1 when there is none) without decoding the pixels.
int djinn_image_probe(const uint8_t* data, size_t size, int* width, int* height, int* orientation);

// Decodes to straight-alpha RGBA8, rotated upright by the EXIF orientation. When max_width and max_height are above 0
// the result is the smallest decode that still covers them (negative limits fit inside -max_width x -max_height instead) (a JPEG is scaled by 1/2, 1/4 or 1/8 while decoding, a WebP is
// scaled by the decoder, a PNG is reduced after decoding), never larger than the stored size. Returns null on failure;
// free the pixels with djinn_image_free.
uint8_t* djinn_image_decode(const uint8_t* data, size_t size, int max_width, int max_height, int* width, int* height);

// The same, and then no larger than bound_width x bound_height as the picture stands (0 for no bound), the proportions
// kept: a picture that covers the box but would not fit where it is to be stored comes out smaller.
uint8_t* djinn_image_decode_within(const uint8_t* data, size_t size, int max_width, int max_height, int bound_width, int bound_height,
    int* width, int* height);

// A cheap first look at a JPEG (DCT scaled by 1/8) or a WebP (scaled to 1/8 by the decoder): enlarged with bilinear
// filtering to exactly the size djinn_image_decode_within gives for the same limits, so the caller swaps one for the other.
// Null for a PNG (it has no reduced decode), when the full decode is about that small anyway, or on failure.
uint8_t* djinn_image_preview(const uint8_t* data, size_t size, int max_width, int max_height, int bound_width, int bound_height,
    int* width, int* height);

// A smaller copy of RGBA8 pixels (area average), to free with djinn_image_free; null when a new side is larger than the old
// one or there is no memory.
uint8_t* djinn_image_shrink(const uint8_t* pixels, int width, int height, int new_width, int new_height);

void djinn_image_free(uint8_t* pixels);

// Asynchronous loading on worker threads (djinn_image_loader.c). A ticket (never 0) comes back at once; djinn_image_poll
// collects finished requests one at a time (0 when none). status: 1 decoded, 2 unreadable file, 3 not a supported picture, 4 size only (a probe),
// 5 a preview (pixels set): the same ticket comes again later with the picture. With 'preview' not 0 a status 5 comes first
// where djinn_image_preview makes one; a request that fits 64 x 64 px never has one.
uint64_t djinn_image_request_file(const char* path, int max_width, int max_height, int preview);
uint64_t djinn_image_request_bytes(const uint8_t* data, size_t size, int max_width, int max_height, int preview);
uint64_t djinn_image_request_probe(const char* path);
// No decoded picture of the requests made from now on is larger than this (djinn_image_decode_within); 0 x 0 for no bound.
void djinn_image_set_bounds(int width, int height);
void djinn_image_cancel(uint64_t ticket);

// Sources that are not files: a path that starts with "content://" or "djinn-thumb:" is read by the opener a platform sets
// (Android: the media store). It returns malloc'd bytes and their size, or NULL. Called on the worker threads.
typedef uint8_t* (*djinn_image_opener)(const char* path, size_t* size);
void djinn_image_set_opener(djinn_image_opener opener);
uint64_t djinn_image_poll(int* status, int* width, int* height, int* stored_width, int* stored_height, uint8_t** pixels);

#endif
