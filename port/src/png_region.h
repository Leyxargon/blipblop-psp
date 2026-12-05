#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int read_png_size(const char* path, int* width, int* height);
int read_png_region(const char* path, int x, int y, int width, int height, void* pixels, int pitch);

#ifdef __cplusplus
}
#endif
