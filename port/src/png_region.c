#include "resource_file.h"

#include "png_region.h"

#include <limits.h>
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static png_uint_32 read_be32(const unsigned char* p) {
    return ((png_uint_32)p[0] << 24) | ((png_uint_32)p[1] << 16) | ((png_uint_32)p[2] << 8) | p[3];
}

int read_png_size(const char* path, int* width, int* height) {
    FILE* file = pspOpenResource(path);
    if (!file) return 0;
    unsigned char header[24];
    size_t bytes = fread(header, 1, sizeof(header), file);
    fclose(file);

    if (bytes != sizeof(header) || png_sig_cmp(header, 0, 8) ||
        read_be32(header + 8) != 13 || memcmp(header + 12, "IHDR", 4) != 0) return 0;
    png_uint_32 w = read_be32(header + 16);
    png_uint_32 h = read_be32(header + 20);
    if (!w || !h || w > INT_MAX / 4 || h > INT_MAX) return 0;
    *width = (int)w;
    *height = (int)h;
    return 1;
}

int read_png_region(const char* path, int x, int y, int width, int height, void* pixels, int pitch) {
    int image_width, image_height;
    if (!read_png_size(path, &image_width, &image_height) || x < 0 || y < 0 ||
        width <= 0 || height <= 0 || width > image_width - x || height > image_height - y ||
        pitch < width * 4) return 0;

    FILE* file = pspOpenResource(path);
    if (!file) return 0;
    unsigned char* row = malloc((size_t)image_width * 4);
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    int ok = 0;
    if (row && info && !setjmp(png_jmpbuf(png))) {
        png_init_io(png, file);
        png_read_info(png, info);
        if (png_get_interlace_type(png, info) == PNG_INTERLACE_NONE) {
            int color = png_get_color_type(png, info);
            int depth = png_get_bit_depth(png, info);
            int transparent = png_get_valid(png, info, PNG_INFO_tRNS) != 0;
            if (depth == 16) png_set_strip_16(png);
            if (color == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
            if (color == PNG_COLOR_TYPE_GRAY && depth < 8) png_set_expand_gray_1_2_4_to_8(png);
            if (transparent) png_set_tRNS_to_alpha(png);
            if (!(color & PNG_COLOR_MASK_COLOR)) png_set_gray_to_rgb(png);
            if (!(color & PNG_COLOR_MASK_ALPHA) && !transparent) png_set_filler(png, 255, PNG_FILLER_AFTER);
            // RGBA bytes match SDL ABGR8888 on the little-endian PSP.
            png_read_update_info(png, info);
            if (png_get_rowbytes(png, info) == (size_t)image_width * 4 &&
                png_get_image_height(png, info) == (png_uint_32)image_height) {
                for (int i = 0; i < y + height; ++i) {
                    png_read_row(png, row, NULL);
                    if (i >= y) memcpy((unsigned char*)pixels + (size_t)(i - y) * pitch, row + x * 4, (size_t)width * 4);
                }
                ok = 1;
            }
        }
    }
    if (png) png_destroy_read_struct(&png, info ? &info : NULL, NULL);
    free(row);
    fclose(file);
    return ok;
}
