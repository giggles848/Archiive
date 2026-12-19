#ifndef IMAGE_H
#define IMAGE_H
#include <grrlib.h>
typedef struct { GRRLIB_texImg *tex; int w, h; } Img;      /* tex may be larger than w x h (padded to a multiple of 4) */
/* JPEG (shrunk while decoding so big scans fit in memory) or a small PNG. Returns false and fills err if it cannot be shown. */
bool img_load(const unsigned char *data, size_t len, int maxdim, Img *out, char *err, size_t errlen);
void img_free(Img *im);
#endif
