#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <jpeglib.h>
#include "image.h"

typedef struct { struct jpeg_error_mgr pub; jmp_buf jb; } JErr;
static void jerr_exit(j_common_ptr c) { longjmp(((JErr *)c->err)->jb, 1); }
static void jerr_msg(j_common_ptr c, int lvl) { (void)c; (void)lvl; }

static void put_px(GRRLIB_texImg *t, int x, int y, u8 r, u8 g, u8 b)
{
    /* RGBA8 texture, 4x4 tiles of 64 bytes: AR pairs then GB pairs */
    int w4 = (t->w + 3) & ~3; u8 *tile = (u8 *)t->data + ((y >> 2) * (w4 >> 2) + (x >> 2)) * 64; int i = ((y & 3) << 2) | (x & 3);
    tile[i * 2] = 255; tile[i * 2 + 1] = r; tile[32 + i * 2] = g; tile[32 + i * 2 + 1] = b;
}
void img_free(Img *im) { if (im->tex) GRRLIB_FreeTexture(im->tex); im->tex = NULL; im->w = im->h = 0; }

bool img_load(const unsigned char *d, size_t len, int maxdim, Img *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof *out);
    if (len > 3 && d[0] == 0xFF && d[1] == 0xD8) {
        struct jpeg_decompress_struct ci; JErr je; ci.err = jpeg_std_error(&je.pub); je.pub.error_exit = jerr_exit; je.pub.emit_message = jerr_msg;
        GRRLIB_texImg *tex = NULL; int w = 0, h = 0; JSAMPARRAY row = NULL;
        if (setjmp(je.jb)) { jpeg_destroy_decompress(&ci); if (tex) GRRLIB_FreeTexture(tex); snprintf(err, errlen, "This picture could not be decoded"); return false; }
        jpeg_create_decompress(&ci); jpeg_mem_src(&ci, d, (unsigned long)len); jpeg_read_header(&ci, TRUE);
        int denom = 1; while (denom < 8 && (int)(ci.image_width > ci.image_height ? ci.image_width : ci.image_height) / denom > maxdim) denom *= 2;
        ci.scale_num = 1; ci.scale_denom = denom; ci.out_color_space = JCS_RGB; ci.dct_method = JDCT_IFAST; ci.do_fancy_upsampling = FALSE;
        jpeg_start_decompress(&ci); w = (int)ci.output_width; h = (int)ci.output_height;
        tex = GRRLIB_CreateEmptyTexture((w + 3) & ~3, (h + 3) & ~3);
        if (!tex) { jpeg_destroy_decompress(&ci); snprintf(err, errlen, "Out of memory"); return false; }
        row = (*ci.mem->alloc_sarray)((j_common_ptr)&ci, JPOOL_IMAGE, ci.output_width * 3, 1);
        while ((int)ci.output_scanline < h) { int y = ci.output_scanline; jpeg_read_scanlines(&ci, row, 1); for (int x = 0; x < w; x++) put_px(tex, x, y, row[0][x * 3], row[0][x * 3 + 1], row[0][x * 3 + 2]); }
        jpeg_finish_decompress(&ci); jpeg_destroy_decompress(&ci);
        GRRLIB_FlushTex(tex); out->tex = tex; out->w = w; out->h = h; return true;
    }
    if (len > 24 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) {
        unsigned pw = (d[16] << 24) | (d[17] << 16) | (d[18] << 8) | d[19], ph = (d[20] << 24) | (d[21] << 16) | (d[22] << 8) | d[23];
        if (pw > 1600 || ph > 1600 || pw * ph > 1200000u) { snprintf(err, errlen, "This PNG is too large for the Wii (%ux%u)", pw, ph); return false; }
        GRRLIB_texImg *t = GRRLIB_LoadTexturePNG(d); if (!t) { snprintf(err, errlen, "This picture could not be decoded"); return false; }
        out->tex = t; out->w = (int)pw; out->h = (int)ph; return true;
    }
    snprintf(err, errlen, "This picture format is not supported yet"); return false;
}
