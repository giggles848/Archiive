#ifndef VIDEO_AV_H
#define VIDEO_AV_H
#include <grrlib.h>
/* MP4 / MOV (H.264 video, AAC or MP3 sound) through FFmpeg's libavcodec and libavformat, built without GPL parts.
   Same job and same calls as the Ogg player in video.c, which hands over to this one when the file is not Ogg. */
typedef struct VAv VAv;
VAv *vav_open(const char *path, char *err, size_t errlen);
void vav_close(VAv *v);
GRRLIB_texImg *vav_frame(VAv *v, int *w, int *h);
void vav_pause(VAv *v, bool p);
bool vav_done(VAv *v);
bool vav_failed(VAv *v);
int  vav_seconds(VAv *v);
void vav_seek(VAv *v, float frac, int ms);
int  vav_file_seconds(const char *path);
float vav_sar(VAv *v);                         /* shape of one pixel (width / height), 1.0 for square */
/* shared with video.c: YUV 4:2:0 planes (picture starts at 0,0) to the RGB565 texture */
void video_convert420(const unsigned char *Y, int ys, const unsigned char *U, int us, const unsigned char *V, int vs, int w, int h, GRRLIB_texImg *t);
void video_convert420_half(const unsigned char *Y, int ys, const unsigned char *U, int us, const unsigned char *V, int vs, int ow, int oh, GRRLIB_texImg *t);
#endif
