// Image decoding for the UI: PNG (stb_image), JPEG (libjpeg-turbo) and WebP (libwebp), with decode-time downscaling
// and the EXIF orientation applied. Thread safe: no global state, so it can run off the UI thread.
#include "djinn_image.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "../third_party/stb/stb_image.h"

#include "../third_party/libjpeg-turbo/jpeglib.h"
#include "../third_party/libwebp/src/webp/decode.h"

// A larger image is refused before any pixel memory is allocated (about 400 MB of RGBA).
#define DJINN_IMAGE_MAX_PIXELS ((int64_t)100000000)

// libjpeg fills the blocks a file is missing with grey, so a 136 byte header that claims 80M pixels costs as much as a
// real photo of that size. A Huffman coded file spends at least a bit on every 8 x 8 block: above this many pixels a JPEG
// with less than that is refused (a smaller one still decodes truncated, which a partial download can use).
#define DJINN_IMAGE_JPEG_ANY_SIZE_PIXELS ((int64_t)4000000)

// A progressive file takes about ten scans; each one walks every block again, and a scan can be a few bytes long.
#define DJINN_IMAGE_JPEG_MAX_SCANS 100

static int is_png(const uint8_t* d, size_t n)
{
    static const uint8_t magic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    return n >= 8 && memcmp(d, magic, 8) == 0;
}

// stb_image sizes its IDAT buffer from the length a chunk declares before it reads the chunk, so 68 bytes that claim a
// 512 MB chunk cost 512 MB. The data of every chunk header up to IEND has to be there, the last one too: 8 bytes of
// length and type are all stb needs to believe it (a truncated file fails in stb all the same).
static int png_chunks_fit(const uint8_t* d, size_t n)
{
    size_t at = 8;
    while (n - at >= 8) {
        uint32_t length = ((uint32_t)d[at] << 24) | ((uint32_t)d[at + 1] << 16) | ((uint32_t)d[at + 2] << 8) | d[at + 3];
        if (length > n - at - 8) return 0;
        if (memcmp(d + at + 4, "IEND", 4) == 0 || n - at - 8 - length < 4) return 1; // the end, or a cut off CRC
        at += 12 + (size_t)length;
    }
    return 1;
}

static int is_jpeg(const uint8_t* d, size_t n) { return n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF; }

static int is_webp(const uint8_t* d, size_t n) { return n >= 12 && memcmp(d, "RIFF", 4) == 0 && memcmp(d + 8, "WEBP", 4) == 0; }

static uint32_t rd16(const uint8_t* p, int big) { return big ? (uint32_t)(p[0] << 8 | p[1]) : (uint32_t)(p[1] << 8 | p[0]); }

static uint32_t rd32(const uint8_t* p, int big)
{
    return big ? ((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3])
               : ((uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]);
}

// The orientation tag (0x0112) of the first IFD of an Exif APP1 payload (libjpeg-turbo found the segment); 1 when absent or malformed.
static int exif_orientation(const uint8_t* seg, size_t seg_size)
{
    if (seg_size < 14 || memcmp(seg, "Exif\0\0", 6) != 0) return 1;
    const uint8_t* tiff = seg + 6;
    size_t tiff_size = seg_size - 6;
    int big;
    if (tiff[0] == 'M' && tiff[1] == 'M') big = 1;
    else if (tiff[0] == 'I' && tiff[1] == 'I') big = 0;
    else return 1;
    uint32_t ifd = rd32(tiff + 4, big);
    if ((size_t)ifd + 2 > tiff_size) return 1;
    uint32_t count = rd16(tiff + ifd, big);
    for (uint32_t k = 0; k < count; k++) {
        size_t at = (size_t)ifd + 2 + (size_t)k * 12;
        if (at + 12 > tiff_size) return 1;
        if (rd16(tiff + at, big) == 0x0112) {
            uint32_t value = rd16(tiff + at + 8, big);
            return (value >= 1 && value <= 8) ? (int)value : 1;
        }
    }
    return 1;
}

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf escape;
} jpeg_failure;

static void jpeg_fail(j_common_ptr cinfo) { longjmp(((jpeg_failure*)cinfo->err)->escape, 1); }

static void jpeg_quiet(j_common_ptr cinfo, int level) { (void)cinfo; (void)level; }

static void jpeg_limit_scans(j_common_ptr cinfo)
{
    if (((j_decompress_ptr)cinfo)->input_scan_number > DJINN_IMAGE_JPEG_MAX_SCANS) jpeg_fail(cinfo);
}

static int jpeg_data_covers(size_t size, int w, int h)
{
    if ((int64_t)w * h <= DJINN_IMAGE_JPEG_ANY_SIZE_PIXELS) return 1;
    int64_t blocks = (int64_t)((w + 7) / 8) * ((h + 7) / 8);
    return (uint64_t)size >= (uint64_t)(blocks / 8);
}

static int probe_jpeg(const uint8_t* data, size_t size, int* width, int* height, int* orientation)
{
    struct jpeg_decompress_struct cinfo;
    jpeg_failure failure;
    cinfo.err = jpeg_std_error(&failure.pub);
    failure.pub.error_exit = jpeg_fail;
    failure.pub.emit_message = jpeg_quiet;
    if (setjmp(failure.escape)) {
        jpeg_destroy_decompress(&cinfo);
        return 0;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, data, (unsigned long)size);
    jpeg_save_markers(&cinfo, JPEG_APP0 + 1, 0xFFFF);
    jpeg_read_header(&cinfo, TRUE);
    *width = (int)cinfo.image_width;
    *height = (int)cinfo.image_height;
    *orientation = 1;
    for (jpeg_saved_marker_ptr m = cinfo.marker_list; m != NULL; m = m->next) {
        if (m->marker == JPEG_APP0 + 1 && exif_orientation(m->data, m->data_length) > 1) {
            *orientation = exif_orientation(m->data, m->data_length);
            break;
        }
    }
    jpeg_destroy_decompress(&cinfo);
    return 1;
}

int djinn_image_probe(const uint8_t* data, size_t size, int* width, int* height, int* orientation)
{
    int w = 0, h = 0, o = 1, format = DJINN_IMAGE_UNKNOWN;
    if (data == NULL) return DJINN_IMAGE_UNKNOWN;
    if (is_png(data, size)) {
        int comp;
        if (png_chunks_fit(data, size) && stbi_info_from_memory(data, (int)size, &w, &h, &comp)) format = DJINN_IMAGE_PNG;
    } else if (is_jpeg(data, size)) {
        if (probe_jpeg(data, size, &w, &h, &o) && jpeg_data_covers(size, w, h)) format = DJINN_IMAGE_JPEG;
    } else if (is_webp(data, size)) {
        if (WebPGetInfo(data, size, &w, &h)) format = DJINN_IMAGE_WEBP;
    }
    if (format == DJINN_IMAGE_UNKNOWN) return format;
    if (w <= 0 || h <= 0 || (int64_t)w * h > DJINN_IMAGE_MAX_PIXELS) return DJINN_IMAGE_UNKNOWN;
    if (width) *width = w;
    if (height) *height = h;
    if (orientation) *orientation = o;
    return format;
}

// The size to decode to, never an upscale. Positive limits cover max_width x max_height (the image is at least that big
// in both directions, which is what a "cover" crop needs); negative limits fit inside -max_width x -max_height.
static void target_size(int w, int h, int max_w, int max_h, int* out_w, int* out_h)
{
    *out_w = w;
    *out_h = h;
    if (max_w == 0 || max_h == 0) return;
    int fit = max_w < 0 || max_h < 0;
    if (max_w < 0) max_w = -max_w;
    if (max_h < 0) max_h = -max_h;
    double rw = (double)max_w / (double)w;
    double rh = (double)max_h / (double)h;
    double r = fit ? (rw < rh ? rw : rh) : (rw > rh ? rw : rh);
    if (r >= 1.0) return;
    int tw = (int)(w * r + 0.999999);
    int th = (int)(h * r + 0.999999);
    if (fit) {
        if (tw > max_w) tw = max_w;
        if (th > max_h) th = max_h;
    }
    *out_w = tw < 1 ? 1 : tw;
    *out_h = th < 1 ? 1 : th;
}

// A size that does not go beyond bound_w x bound_h (0 for no bound), the proportions kept.
static void bounded(int w, int h, int bound_w, int bound_h, int* out_w, int* out_h)
{
    *out_w = w;
    *out_h = h;
    if (bound_w <= 0 || bound_h <= 0 || (w <= bound_w && h <= bound_h)) return;
    double rw = (double)bound_w / (double)w;
    double rh = (double)bound_h / (double)h;
    double r = rw < rh ? rw : rh;
    int nw = (int)(w * r + 0.5), nh = (int)(h * r + 0.5);
    if (nw > bound_w) nw = bound_w;
    if (nh > bound_h) nh = bound_h;
    *out_w = nw < 1 ? 1 : nw;
    *out_h = nh < 1 ? 1 : nh;
}

static uint8_t* decode_jpeg(const uint8_t* data, size_t size, int max_w, int max_h, int* width, int* height)
{
    struct jpeg_decompress_struct cinfo;
    jpeg_failure failure;
    uint8_t* volatile pixels = NULL;
    cinfo.err = jpeg_std_error(&failure.pub);
    failure.pub.error_exit = jpeg_fail;
    failure.pub.emit_message = jpeg_quiet;
    if (setjmp(failure.escape)) {
        jpeg_destroy_decompress(&cinfo);
        free(pixels);
        return NULL;
    }
    jpeg_create_decompress(&cinfo);
    struct jpeg_progress_mgr progress = {.progress_monitor = jpeg_limit_scans};
    cinfo.progress = &progress;
    jpeg_mem_src(&cinfo, data, (unsigned long)size);
    jpeg_read_header(&cinfo, TRUE);
    if (cinfo.data_precision != 8) jpeg_fail((j_common_ptr)&cinfo);
    if (cinfo.jpeg_color_space == JCS_CMYK || cinfo.jpeg_color_space == JCS_YCCK) jpeg_fail((j_common_ptr)&cinfo);
    cinfo.out_color_space = JCS_EXT_RGBA;
    int want_w, want_h;
    target_size((int)cinfo.image_width, (int)cinfo.image_height, max_w, max_h, &want_w, &want_h);
    unsigned denom = 1;
    for (unsigned candidate = 8; candidate > 1; candidate /= 2) {
        if ((cinfo.image_width + candidate - 1) / candidate >= (unsigned)want_w && (cinfo.image_height + candidate - 1) / candidate >= (unsigned)want_h) {
            denom = candidate;
            break;
        }
    }
    cinfo.scale_num = 1;
    cinfo.scale_denom = denom;
    jpeg_start_decompress(&cinfo);
    int w = (int)cinfo.output_width, h = (int)cinfo.output_height;
    pixels = (uint8_t*)malloc((size_t)w * (size_t)h * 4);
    if (pixels == NULL) jpeg_fail((j_common_ptr)&cinfo);
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = pixels + (size_t)cinfo.output_scanline * (size_t)w * 4;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    *width = w;
    *height = h;
    return pixels;
}

static uint8_t* decode_webp(const uint8_t* data, size_t size, int max_w, int max_h, int bound_w, int bound_h, int* width,
    int* height)
{
    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config)) return NULL;
    if (WebPGetFeatures(data, size, &config.input) != VP8_STATUS_OK) return NULL;
    int w = config.input.width, h = config.input.height;
    int want_w, want_h;
    target_size(w, h, max_w, max_h, &want_w, &want_h);
    bounded(want_w, want_h, bound_w, bound_h, &want_w, &want_h);
    config.output.colorspace = MODE_RGBA;
    if (want_w != w || want_h != h) {
        config.options.use_scaling = 1;
        config.options.scaled_width = want_w;
        config.options.scaled_height = want_h;
        w = want_w;
        h = want_h;
    }
    config.options.use_threads = 0;
    if (WebPDecode(data, size, &config) != VP8_STATUS_OK) {
        WebPFreeDecBuffer(&config.output);
        return NULL;
    }
    *width = w;
    *height = h;
    return config.output.u.RGBA.rgba;
}

// Area average (weighted by alpha) down to dw x dh.
static uint8_t* reduce(uint8_t* src, int sw, int sh, int dw, int dh)
{
    uint8_t* dst = (uint8_t*)malloc((size_t)dw * (size_t)dh * 4);
    if (dst == NULL) return NULL;
    for (int y = 0; y < dh; y++) {
        int y0 = (int)((int64_t)y * sh / dh);
        int y1 = (int)((int64_t)(y + 1) * sh / dh);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < dw; x++) {
            int x0 = (int)((int64_t)x * sw / dw);
            int x1 = (int)((int64_t)(x + 1) * sw / dw);
            if (x1 <= x0) x1 = x0 + 1;
            uint64_t r = 0, g = 0, b = 0, a = 0, count = 0;
            for (int j = y0; j < y1; j++) {
                const uint8_t* p = src + ((size_t)j * (size_t)sw + (size_t)x0) * 4;
                for (int i = x0; i < x1; i++, p += 4) {
                    r += (uint64_t)p[0] * p[3];
                    g += (uint64_t)p[1] * p[3];
                    b += (uint64_t)p[2] * p[3];
                    a += p[3];
                    count++;
                }
            }
            uint8_t* q = dst + ((size_t)y * (size_t)dw + (size_t)x) * 4;
            if (a == 0) {
                q[0] = q[1] = q[2] = q[3] = 0;
            } else {
                q[0] = (uint8_t)(r / a);
                q[1] = (uint8_t)(g / a);
                q[2] = (uint8_t)(b / a);
                q[3] = (uint8_t)(a / count);
            }
        }
    }
    return dst;
}

// Rotates and flips the pixels so that the image is upright for an EXIF orientation 2..8.
static uint8_t* orient(uint8_t* src, int w, int h, int orientation, int* out_w, int* out_h)
{
    int swap = orientation >= 5;
    int nw = swap ? h : w, nh = swap ? w : h;
    uint8_t* dst = (uint8_t*)malloc((size_t)nw * (size_t)nh * 4);
    if (dst == NULL) return NULL;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int dx, dy;
            switch (orientation) {
                case 2: dx = w - 1 - x; dy = y; break;
                case 3: dx = w - 1 - x; dy = h - 1 - y; break;
                case 4: dx = x; dy = h - 1 - y; break;
                case 5: dx = y; dy = x; break;
                case 6: dx = h - 1 - y; dy = x; break;
                case 7: dx = h - 1 - y; dy = w - 1 - x; break;
                default: dx = y; dy = w - 1 - x; break;
            }
            memcpy(dst + ((size_t)dy * (size_t)nw + (size_t)dx) * 4, src + ((size_t)y * (size_t)w + (size_t)x) * 4, 4);
        }
    }
    *out_w = nw;
    *out_h = nh;
    return dst;
}

static int opaque(const uint8_t* pixels, size_t count)
{
    uint8_t all = 255;
    for (size_t i = 0; i < count; i++) all &= pixels[i * 4 + 3];
    return all == 255;
}

// Where pixel i of 'to' falls among 'from' pixels (centres on centres): the one before it and the weight (0..255) of the next.
static void sample_at(int i, int from, int to, int* index, uint32_t* weight)
{
    int64_t at = ((int64_t)(2 * i + 1) * from * 128) / to - 128;
    if (at < 0) at = 0;
    if (at > (int64_t)(from - 1) * 256) at = (int64_t)(from - 1) * 256;
    *index = (int)(at >> 8);
    *weight = (uint32_t)(at & 255);
}

// Bilinear up from sw x sh to dw x dh, in two passes per row: the two source rows are mixed into a line of premultiplied
// values, then the line is sampled across. A JPEG is opaque, which spares the divisions.
static uint8_t* enlarge(const uint8_t* src, int sw, int sh, int dw, int dh)
{
    int solid = opaque(src, (size_t)sw * (size_t)sh);
    uint8_t* dst = (uint8_t*)malloc((size_t)dw * (size_t)dh * 4);
    uint32_t* line = (uint32_t*)malloc((size_t)(sw + 1) * 4 * sizeof(uint32_t));
    int* column = (int*)malloc((size_t)dw * sizeof(int));
    uint32_t* mix = (uint32_t*)malloc((size_t)dw * sizeof(uint32_t));
    if (!dst || !line || !column || !mix) {
        free(dst);
        free(line);
        free(column);
        free(mix);
        return NULL;
    }
    for (int x = 0; x < dw; x++) sample_at(x, sw, dw, &column[x], &mix[x]);
    for (int y = 0; y < dh; y++) {
        int y0;
        uint32_t down;
        sample_at(y, sh, dh, &y0, &down);
        const uint8_t* top = src + (size_t)y0 * (size_t)sw * 4;
        const uint8_t* bottom = src + (size_t)(y0 + 1 < sh ? y0 + 1 : y0) * (size_t)sw * 4;
        for (int i = 0; i < sw * 4; i += 4) {
            uint32_t a = solid ? 1 : top[i + 3], c = solid ? 1 : bottom[i + 3];
            for (int k = 0; k < 3; k++) line[i + k] = top[i + k] * a * (256 - down) + bottom[i + k] * c * down;
            line[i + 3] = top[i + 3] * (256 - down) + bottom[i + 3] * down;
        }
        memcpy(line + sw * 4, line + (sw - 1) * 4, 4 * sizeof(uint32_t)); // the pixel after the last one repeats it
        uint8_t* q = dst + (size_t)y * (size_t)dw * 4;
        for (int x = 0; x < dw; x++, q += 4) {
            const uint32_t* p = line + (size_t)column[x] * 4;
            uint32_t right = mix[x], left = 256 - right;
            uint32_t alpha = (uint32_t)(((uint64_t)p[3] * left + (uint64_t)p[7] * right + 32768) >> 16);
            for (int k = 0; k < 3; k++) {
                uint64_t sum = (uint64_t)p[k] * left + (uint64_t)p[k + 4] * right;
                if (solid) {
                    q[k] = (uint8_t)((sum + 32768) >> 16);
                } else {
                    uint64_t weight = (uint64_t)p[3] * left + (uint64_t)p[7] * right; // the sum of the alphas used
                    q[k] = weight == 0 ? 0 : (uint8_t)((sum + weight / 2) / weight);
                }
            }
            q[3] = (uint8_t)alpha;
        }
    }
    free(line);
    free(column);
    free(mix);
    return dst;
}

uint8_t* djinn_image_decode(const uint8_t* data, size_t size, int max_width, int max_height, int* width, int* height)
{
    return djinn_image_decode_within(data, size, max_width, max_height, 0, 0, width, height);
}

uint8_t* djinn_image_shrink(const uint8_t* pixels, int width, int height, int new_width, int new_height)
{
    if (pixels == NULL || new_width < 1 || new_height < 1 || new_width > width || new_height > height) return NULL;
    return reduce((uint8_t*)pixels, width, height, new_width, new_height);
}

// The pixels reduced to stay inside the bound (the given buffer is consumed); null when out of memory.
static uint8_t* within(uint8_t* pixels, int* width, int* height, int bound_w, int bound_h)
{
    if (pixels == NULL) return NULL;
    int w, h;
    bounded(*width, *height, bound_w, bound_h, &w, &h);
    if (w == *width && h == *height) return pixels;
    uint8_t* smaller = reduce(pixels, *width, *height, w, h);
    free(pixels);
    *width = w;
    *height = h;
    return smaller;
}

uint8_t* djinn_image_decode_within(const uint8_t* data, size_t size, int max_width, int max_height, int bound_width, int bound_height,
    int* width, int* height)
{
    int w = 0, h = 0, orientation = 1;
    int format = djinn_image_probe(data, size, &w, &h, &orientation);
    if (format == DJINN_IMAGE_UNKNOWN || w <= 0 || h <= 0) return NULL;
    if (orientation >= 5) {
        int t = max_width;
        max_width = max_height;
        max_height = t;
        t = bound_width;
        bound_width = bound_height;
        bound_height = t;
    }
    uint8_t* pixels = NULL;
    int dw = 0, dh = 0;
    if (format == DJINN_IMAGE_JPEG) {
        // the DCT scaling that covers the box may still be beyond the bound
        pixels = decode_jpeg(data, size, max_width, max_height, &dw, &dh);
        pixels = within(pixels, &dw, &dh, bound_width, bound_height);
    } else if (format == DJINN_IMAGE_WEBP) {
        pixels = decode_webp(data, size, max_width, max_height, bound_width, bound_height, &dw, &dh);
    } else {
        int comp;
        pixels = stbi_load_from_memory(data, (int)size, &dw, &dh, &comp, 4);
        if (pixels != NULL) {
            int want_w, want_h;
            target_size(dw, dh, max_width, max_height, &want_w, &want_h);
            bounded(want_w, want_h, bound_width, bound_height, &want_w, &want_h);
            if (want_w != dw || want_h != dh) {
                uint8_t* smaller = reduce(pixels, dw, dh, want_w, want_h);
                stbi_image_free(pixels);
                pixels = smaller;
                dw = want_w;
                dh = want_h;
            }
        }
    }
    if (pixels == NULL) return NULL;
    if (orientation > 1) {
        int nw, nh;
        uint8_t* upright = orient(pixels, dw, dh, orientation, &nw, &nh);
        free(pixels);
        if (upright == NULL) return NULL;
        pixels = upright;
        dw = nw;
        dh = nh;
    }
    *width = dw;
    *height = dh;
    return pixels;
}

static double at_most_one(double value) { return value < 1.0 ? value : 1.0; }

uint8_t* djinn_image_decode_cover(const uint8_t* data, size_t size, int box_width, int box_height, int slack, int anchor_x,
    int anchor_y, int bound_width, int bound_height, int* width, int* height, float* part)
{
    part[0] = part[1] = 0.0f;
    part[2] = part[3] = 1.0f;
    int iw = 0, ih = 0, orientation = 1;
    if (box_width <= 0 || box_height <= 0 || djinn_image_probe(data, size, &iw, &ih, &orientation) == DJINN_IMAGE_UNKNOWN) return NULL;
    if (orientation >= 5) {
        int t = iw;
        iw = ih;
        ih = t;
    }
    double narrowest = box_width - slack > 1 ? box_width - slack : 1;
    double lowest = box_height - slack > 1 ? box_height - slack : 1;
    double across = at_most_one((double)box_width * ih / (lowest * iw));
    double down = at_most_one((double)box_height * iw / (narrowest * ih));
    // the bound is for what is kept, so the whole picture may be larger by as much as is cut away
    int whole_w = bound_width > 0 ? (int)(bound_width / across) : 0;
    int whole_h = bound_height > 0 ? (int)(bound_height / down) : 0;
    int w = 0, h = 0;
    uint8_t* pixels = djinn_image_decode_within(data, size, box_width, box_height, whole_w, whole_h, &w, &h);
    if (pixels == NULL) return NULL;
    int kw = (int)(w * across + 0.5), kh = (int)(h * down + 0.5);
    if (kw < 1) kw = 1;
    if (kh < 1) kh = 1;
    if (kw < w || kh < h) {
        if (anchor_x < 0 || anchor_x > 1000) anchor_x = 500;
        if (anchor_y < 0 || anchor_y > 1000) anchor_y = 500;
        int left = (int)((w - kw) * (anchor_x / 1000.0) + 0.5);
        int top = (int)((h - kh) * (anchor_y / 1000.0) + 0.5);
        // moved to the front of the same buffer: every row lands before where it was read
        for (int row = 0; row < kh; row++)
            memmove(pixels + (size_t)row * kw * 4, pixels + ((size_t)(top + row) * w + left) * 4, (size_t)kw * 4);
        uint8_t* fitted = (uint8_t*)realloc(pixels, (size_t)kw * kh * 4);
        if (fitted) pixels = fitted;
        part[0] = (float)left / (float)w;
        part[1] = (float)top / (float)h;
        part[2] = (float)kw / (float)w;
        part[3] = (float)kh / (float)h;
        w = kw;
        h = kh;
    }
    pixels = within(pixels, &w, &h, bound_width, bound_height);
    if (pixels == NULL) return NULL;
    *width = w;
    *height = h;
    return pixels;
}

static float inside_picture(float value) { return value > 0.0f ? (value < 1.0f ? value : 1.0f) : 0.0f; }

uint8_t* djinn_image_decode_region(const uint8_t* data, size_t size, int width, int height, float left, float top, float part_width,
    float part_height, int bound_width, int bound_height, int* out_width, int* out_height, float* part)
{
    part[0] = part[1] = 0.0f;
    part[2] = part[3] = 1.0f;
    left = inside_picture(left);
    top = inside_picture(top);
    part_width = inside_picture(part_width);
    part_height = inside_picture(part_height);
    if (part_width > 1.0f - left) part_width = 1.0f - left;
    if (part_height > 1.0f - top) part_height = 1.0f - top;
    if (width <= 0 || height <= 0 || part_width <= 0.0f || part_height <= 0.0f) return NULL;
    // the whole picture is decoded as large as it takes for the part to cover the size asked for
    double most = 1 << 20;
    double want_w = width / (double)part_width, want_h = height / (double)part_height;
    double whole_w = bound_width > 0 ? bound_width / (double)part_width : 0;
    double whole_h = bound_height > 0 ? bound_height / (double)part_height : 0;
    int w = 0, h = 0;
    uint8_t* pixels = djinn_image_decode_within(data, size, (int)(want_w < most ? want_w + 0.5 : most),
        (int)(want_h < most ? want_h + 0.5 : most), (int)(whole_w < most ? whole_w : most), (int)(whole_h < most ? whole_h : most),
        &w, &h);
    if (pixels == NULL) return NULL;
    int x = (int)(left * (double)w), y = (int)(top * (double)h);
    int right = (int)((left + (double)part_width) * w + 0.999), bottom = (int)((top + (double)part_height) * h + 0.999);
    if (x > w - 1) x = w - 1;
    if (y > h - 1) y = h - 1;
    if (right > w) right = w;
    if (bottom > h) bottom = h;
    int kw = right - x < 1 ? 1 : right - x, kh = bottom - y < 1 ? 1 : bottom - y;
    // moved to the front of the same buffer: every row lands before where it was read
    for (int row = 0; row < kh; row++)
        memmove(pixels + (size_t)row * kw * 4, pixels + ((size_t)(y + row) * w + x) * 4, (size_t)kw * 4);
    uint8_t* fitted = (uint8_t*)realloc(pixels, (size_t)kw * kh * 4);
    if (fitted) pixels = fitted;
    part[0] = (float)x / (float)w;
    part[1] = (float)y / (float)h;
    part[2] = (float)kw / (float)w;
    part[3] = (float)kh / (float)h;
    pixels = within(pixels, &kw, &kh, bound_width, bound_height);
    if (pixels == NULL) return NULL;
    *out_width = kw;
    *out_height = kh;
    return pixels;
}

// A placeholder is a tiny picture: one with a longer side than this is refused, and none is enlarged past PLACEHOLDER_SHOWN.
#define PLACEHOLDER_STORED 256
#define PLACEHOLDER_SHOWN 384

uint8_t* djinn_image_placeholder(const uint8_t* data, size_t size, int max_width, int max_height, int* width, int* height)
{
    int w = 0, h = 0, orientation = 1;
    if (djinn_image_probe(data, size, &w, &h, &orientation) == DJINN_IMAGE_UNKNOWN) return NULL;
    if (w > PLACEHOLDER_STORED || h > PLACEHOLDER_STORED) return NULL;
    int sw = 0, sh = 0;
    uint8_t* small = djinn_image_decode(data, size, 0, 0, &sw, &sh);
    if (small == NULL) return NULL;
    int longer = sw > sh ? sw : sh;
    double most = (double)PLACEHOLDER_SHOWN / (double)longer;
    double r = most;
    if (max_width > 0 && max_height > 0) {
        double rw = (double)max_width / (double)sw, rh = (double)max_height / (double)sh;
        r = rw > rh ? rw : rh;
        if (r > most) r = most;
    }
    int dw = (int)(sw * r + 0.5), dh = (int)(sh * r + 0.5);
    if (r <= 1.0 || dw < sw || dh < sh) {
        *width = sw;
        *height = sh;
        return small;
    }
    uint8_t* pixels = enlarge(small, sw, sh, dw, dh);
    free(small);
    if (pixels == NULL) return NULL;
    *width = dw;
    *height = dh;
    return pixels;
}

void djinn_image_free(uint8_t* pixels) { free(pixels); }
