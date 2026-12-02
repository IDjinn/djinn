// Only 8-bit samples are built (the UI decodes photos to RGBA8). jdmaster.c still names the 12 and 16-bit entry points; they
// are never reached because djinn_image.c rejects any other precision before starting a decode.
#include "jinclude.h"
#include "jpeglib.h"

#define UNUSED_PRECISION(name) void name(void) { abort(); }

UNUSED_PRECISION(j12init_1pass_quantizer)
UNUSED_PRECISION(j12init_2pass_quantizer)
UNUSED_PRECISION(j12init_color_deconverter)
UNUSED_PRECISION(j12init_d_coef_controller)
UNUSED_PRECISION(j12init_d_diff_controller)
UNUSED_PRECISION(j12init_d_main_controller)
UNUSED_PRECISION(j12init_d_post_controller)
UNUSED_PRECISION(j12init_inverse_dct)
UNUSED_PRECISION(j12init_lossless_decompressor)
UNUSED_PRECISION(j12init_merged_upsampler)
UNUSED_PRECISION(j12init_upsampler)
UNUSED_PRECISION(j16init_color_deconverter)
UNUSED_PRECISION(j16init_d_diff_controller)
UNUSED_PRECISION(j16init_d_main_controller)
UNUSED_PRECISION(j16init_d_post_controller)
UNUSED_PRECISION(j16init_lossless_decompressor)
UNUSED_PRECISION(j16init_upsampler)
