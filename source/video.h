#ifndef VIDEO_H
#define VIDEO_H
#include <grrlib.h>
/* Ogg Theora + Vorbis from a file on the SD card. A worker thread decodes; the audio clock drives the picture. */
typedef struct Video Video;
Video *video_open(const char *path, char *err, size_t errlen);
void   video_close(Video *v);
/* main thread: returns the newest finished frame (or NULL until the first one), with its picture size */
GRRLIB_texImg *video_frame(Video *v, int *w, int *h);
void   video_pause(Video *v, bool p);
bool   video_done(Video *v);
bool   video_failed(Video *v);
int    video_seconds(Video *v);
int    video_file_seconds(const char *path);   /* length of an Ogg file in seconds from its last page, 0 if unknown */
float  video_sar(Video *v);                    /* shape of one pixel (width / height) */
void   video_seek(Video *v, float frac, int ms);   /* jump to ms (frac = same spot as 0..1 of the file) */
#endif
