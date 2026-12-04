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

// The same as djinn_image_decode, and then no larger than bound_width x bound_height as the picture stands (0 for no
// bound), the proportions kept: a picture that covers the box but would not fit where it is to be stored comes out smaller.
uint8_t* djinn_image_decode_within(const uint8_t* data, size_t size, int max_width, int max_height, int bound_width, int bound_height,
    int* width, int* height);

// For a box of width x height that the picture covers ('object-fit: cover'): decoded to cover it, then cut to what shows,
// placed by anchor_x and anchor_y (per mille, 500 in the middle), and kept inside the bound. The box stands for all boxes
// up to 'slack' px smaller on either side: the part kept holds what any of them shows. Of a picture of iw x ih (upright)
// that part is min(1, width * ih / ((height - slack) * iw)) across and min(1, height * iw / ((width - slack) * ih)) down,
// in whole pixels of the decode. 'part' gets where it is: left, top, width and height as fractions of the picture.
uint8_t* djinn_image_decode_cover(const uint8_t* data, size_t size, int box_width, int box_height, int slack, int anchor_x,
    int anchor_y, int bound_width, int bound_height, int* width, int* height, float* part);

// The part of the picture at left, top, of part_width x part_height (fractions of it as it stands, upright), decoded to cover
// width x height px, never past its own pixels, and kept inside the bound: what a view that is zoomed in shows. 'part'
// gets the part the pixels hold, in whole pixels of the decode.
uint8_t* djinn_image_decode_region(const uint8_t* data, size_t size, int width, int height, float left, float top, float part_width,
    float part_height, int bound_width, int bound_height, int* out_width, int* out_height, float* part);

// A tiny picture (at most 256 px a side) shown while the real one is on its way: enlarged with bilinear filtering until it
// covers max_width x max_height, its proportions kept and no side past 384 px. Null for a larger or unreadable picture.
uint8_t* djinn_image_placeholder(const uint8_t* data, size_t size, int max_width, int max_height, int* width, int* height);

// A smaller copy of RGBA8 pixels (area average), to free with djinn_image_free; null when a new side is larger than the old
// one or there is no memory.
uint8_t* djinn_image_shrink(const uint8_t* pixels, int width, int height, int new_width, int new_height);

void djinn_image_free(uint8_t* pixels);

// Asynchronous loading on worker threads (djinn_image_loader.c). A ticket (never 0) comes back at once; djinn_image_poll
// collects finished requests one at a time (0 when none). status: 1 decoded, 2 unreadable file, 3 not a supported picture, 4 size only (a probe).
uint64_t djinn_image_request_file(const char* path, int max_width, int max_height);
uint64_t djinn_image_request_bytes(const uint8_t* data, size_t size, int max_width, int max_height);
uint64_t djinn_image_request_probe(const char* path);
// djinn_image_decode_cover of the file at path, within the bounds of djinn_image_set_bounds.
uint64_t djinn_image_request_cover(const char* path, int width, int height, int slack, int anchor_x, int anchor_y);
// djinn_image_decode_region of the file at path, within the bounds of djinn_image_set_bounds.
uint64_t djinn_image_request_region(const char* path, int width, int height, float left, float top, float part_width,
    float part_height);
// A "data:image/...;base64,..." url of 'length' bytes (at most 64 KB) through djinn_image_placeholder, ahead of the queued
// requests. 0 when the text is not such a url.
uint64_t djinn_image_request_placeholder(const char* url, size_t length, int max_width, int max_height);
// No decoded picture of the requests made from now on is larger than this (djinn_image_decode_within); 0 x 0 for no bound.
void djinn_image_set_bounds(int width, int height);
void djinn_image_cancel(uint64_t ticket);

// Sources that are not files: a path that starts with "content://" or "djinn-thumb:" is read by the opener a platform sets
// (Android: the media store). It returns malloc'd bytes and their size, or NULL. Called on the worker threads.
typedef uint8_t* (*djinn_image_opener)(const char* path, size_t* size);
void djinn_image_set_opener(djinn_image_opener opener);
// Which part of the picture the pixels of the last polled request hold (left, top, width, height as fractions): all of it
// except after djinn_image_request_cover and djinn_image_request_region.
void djinn_image_polled_part(float* part);
uint64_t djinn_image_poll(int* status, int* width, int* height, int* stored_width, int* stored_height, uint8_t** pixels);

#endif
