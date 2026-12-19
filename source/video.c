/* The sound counter runs ahead of what you hear: 2 to 3 DMA chunks (43 ms each) are queued. */
#define AUDIO_LAT_MS 105
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <malloc.h>
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#include <ogg/ogg.h>
#include <theora/theoradec.h>
#include <tremor/ivorbiscodec.h>
#include "audio.h"
#include "video.h"
#include "video_av.h"
#include "store.h"

#define PQN 512
#define PQ_MAXBYTES (6u * 1024 * 1024)
#define FIFO_N 65536                       /* stereo frames of decoded sound waiting for the output */
struct Video {
    int is_av;                                          /* 0 here; the MP4 player in video_av.c starts with a 1 */
    FILE *f; lwp_t thr; volatile bool run, eof, vdone, paused, audio_on, started, bad; char path[200];
    ogg_sync_state sy; ogg_stream_state tos, vos; bool have_t, have_v, t_init, v_init;
    th_info ti; th_comment tc; th_setup_info *ts; th_dec_ctx *td;
    vorbis_info vi; vorbis_comment vc; vorbis_dsp_state vd; vorbis_block vb; int vh;          /* vorbis header packets seen */
    int th_hdr_done;
    s16 *fifo; volatile u32 fw, fr;                    /* write/read counters (frames) */
    int rate; AudioSrc src;
    GRRLIB_texImg *tex[2]; volatile int shown, back; volatile bool fresh; int pw, ph;
    u64 t0; u64 pause_t; double last_t; int la; u64 la_wall;
    volatile int seek_req; volatile float seek_frac; volatile bool hold, hold_ack, need_key, aresync; double toff, qt[PQN]; ogg_int64_t pg_gp; long fsize;
    lwp_t dthr; bool dlive; ogg_packet q[PQN]; volatile u32 qw, qr; volatile size_t qbytes; volatile bool td_ready;
};
static Video *V;

static int fifo_avail(Video *v) { return (int)(v->fw - v->fr); }
static int fifo_decode(AudioSrc *s, s16 *out, int max, int *rate)
{
    Video *v = s->ctx; int n = fifo_avail(v);
    if (n <= 0) return v->eof ? 0 : -2;
    if (n > max) n = max; if (n > 1200) n = 1200;
    for (int i = 0; i < n; i++) { u32 k = (v->fr + i) & (FIFO_N - 1); out[2 * i] = v->fifo[2 * k]; out[2 * i + 1] = v->fifo[2 * k + 1]; }
    v->fr += n; *rate = v->rate; return n;
}
static void fifo_close(AudioSrc *s) { (void)s; }
static bool fifo_seek(AudioSrc *s, int ms, float frac) { Video *v = s->ctx; (void)ms; (void)frac; v->fr = v->fw; return true; }

/* Color conversion, kept as cheap as possible: the Wii's CPU also has to decode the picture.
   The texture is RGB565 (half the memory traffic of RGBA8), every multiplication comes from a table, and the four pixels
   of a 2x2 block share one color lookup. */
static int ytab[256], crv[256], cbu[256], cgu[256], cgv[256]; static u16 cR[768], cG[768], cB[768]; static bool lut_ok = false;
static void lut_init(void)
{
    if (lut_ok) return;
    for (int i = 0; i < 256; i++) {
        ytab[i] = (298 * (i - 16) + 128) >> 8; crv[i] = (409 * (i - 128) + 128) >> 8; cbu[i] = (516 * (i - 128) + 128) >> 8;
        cgu[i] = -100 * (i - 128); cgv[i] = -208 * (i - 128);
    }
    for (int i = 0; i < 768; i++) { int c = i - 256; c = c < 0 ? 0 : c > 255 ? 255 : c; cR[i] = (u16)((c & 0xF8) << 8); cG[i] = (u16)((c & 0xFC) << 3); cB[i] = (u16)(c >> 3); }
    lut_ok = true;
}
static void convert(Video *v, th_ycbcr_buffer yb, GRRLIB_texImg *t)
{
    int px = v->ti.pic_x, py = v->ti.pic_y, w = v->pw, h = v->ph, w4 = (t->w + 3) & ~3;
    const u8 *Yp = yb[0].data, *Up = yb[1].data, *Vp = yb[2].data; int ys = yb[0].stride, us = yb[1].stride, vs = yb[2].stride;
    bool fast = v->ti.pixel_fmt == TH_PF_420 && !(px & 1) && !(py & 1) && !(w & 3) && !(h & 3);
    if (fast) {
        for (int ty = 0; ty < h; ty += 4) {
            const u8 *y0 = Yp + (py + ty) * ys + px, *u0 = Up + ((py + ty) >> 1) * us + (px >> 1), *v0 = Vp + ((py + ty) >> 1) * vs + (px >> 1);
            for (int tx = 0; tx < w; tx += 4) {
                u16 *tile = (u16 *)((u8 *)t->data + ((ty >> 2) * (w4 >> 2) + (tx >> 2)) * 32);
                for (int jp = 0; jp < 2; jp++) {
                    const u8 *ur = u0 + jp * us + (tx >> 1), *vr = v0 + jp * vs + (tx >> 1);
                    const u8 *ya = y0 + (2 * jp) * ys + tx, *yb2 = ya + ys; u16 *ta = tile + jp * 8, *tb = ta + 4;
                    for (int ip = 0; ip < 2; ip++) {
                        int u = ur[ip], vv = vr[ip]; int rc = crv[vv] + 256, bc = cbu[u] + 256, gc = ((cgu[u] + cgv[vv] + 128) >> 8) + 256;
                        int a0 = ytab[ya[2 * ip]], a1 = ytab[ya[2 * ip + 1]], b0 = ytab[yb2[2 * ip]], b1 = ytab[yb2[2 * ip + 1]];
                        ta[2 * ip]     = cR[a0 + rc] | cG[a0 + gc] | cB[a0 + bc];  ta[2 * ip + 1] = cR[a1 + rc] | cG[a1 + gc] | cB[a1 + bc];
                        tb[2 * ip]     = cR[b0 + rc] | cG[b0 + gc] | cB[b0 + bc];  tb[2 * ip + 1] = cR[b1 + rc] | cG[b1 + gc] | cB[b1 + bc];
                    }
                }
            }
        }
    } else {                                                           /* odd sizes and other pixel layouts: slower, same result */
        int cxs = (v->ti.pixel_fmt == TH_PF_444) ? 0 : 1, cys = (v->ti.pixel_fmt == TH_PF_420) ? 1 : 0;
        for (int ty = 0; ty < h; ty += 4) for (int tx = 0; tx < w; tx += 4) {
            u16 *tile = (u16 *)((u8 *)t->data + ((ty >> 2) * (w4 >> 2) + (tx >> 2)) * 32);
            for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) {
                int x = tx + i, y = ty + j; if (x >= w) x = w - 1; if (y >= h) y = h - 1;
                int Y = ytab[Yp[(py + y) * ys + px + x]]; int cx = (px + x) >> cxs, cy = (py + y) >> cys;
                int u = Up[cy * us + cx], vv = Vp[cy * vs + cx];
                tile[(j << 2) | i] = cR[Y + crv[vv] + 256] | cG[Y + ((cgu[u] + cgv[vv] + 128) >> 8) + 256] | cB[Y + cbu[u] + 256];
            }
        }
    }
    DCFlushRange(t->data, GX_GetTexBufferSize(t->w, t->h, t->format, 0, 0));
}

void video_convert420(const unsigned char *Yp, int ys, const unsigned char *Up, int us, const unsigned char *Vp, int vs, int w, int h, GRRLIB_texImg *t)
{
    lut_init(); int w4 = (t->w + 3) & ~3;
    for (int ty = 0; ty < h; ty += 4) for (int tx = 0; tx < w; tx += 4) {
        u16 *tile = (u16 *)((u8 *)t->data + ((ty >> 2) * (w4 >> 2) + (tx >> 2)) * 32);
        if (ty + 4 <= h && tx + 4 <= w) {
            for (int jp = 0; jp < 2; jp++) {
                const u8 *ur = Up + ((ty >> 1) + jp) * us + (tx >> 1), *vr = Vp + ((ty >> 1) + jp) * vs + (tx >> 1);
                const u8 *ya = Yp + (ty + 2 * jp) * ys + tx, *yb2 = ya + ys; u16 *ta = tile + jp * 8, *tb = ta + 4;
                for (int ip = 0; ip < 2; ip++) {
                    int u = ur[ip], vv = vr[ip]; int rc = crv[vv] + 256, bc = cbu[u] + 256, gc = ((cgu[u] + cgv[vv] + 128) >> 8) + 256;
                    int a0 = ytab[ya[2 * ip]], a1 = ytab[ya[2 * ip + 1]], b0 = ytab[yb2[2 * ip]], b1 = ytab[yb2[2 * ip + 1]];
                    ta[2 * ip]     = cR[a0 + rc] | cG[a0 + gc] | cB[a0 + bc];  ta[2 * ip + 1] = cR[a1 + rc] | cG[a1 + gc] | cB[a1 + bc];
                    tb[2 * ip]     = cR[b0 + rc] | cG[b0 + gc] | cB[b0 + bc];  tb[2 * ip + 1] = cR[b1 + rc] | cG[b1 + gc] | cB[b1 + bc];
                }
            }
        } else {
            for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) {
                int x = tx + i, y = ty + j; if (x >= w) x = w - 1; if (y >= h) y = h - 1;
                int Y = ytab[Yp[y * ys + x]]; int u = Up[(y >> 1) * us + (x >> 1)], vv = Vp[(y >> 1) * vs + (x >> 1)];
                tile[(j << 2) | i] = cR[Y + crv[vv] + 256] | cG[Y + ((cgu[u] + cgv[vv] + 128) >> 8) + 256] | cB[Y + cbu[u] + 256];
            }
        }
    }
    DCFlushRange(t->data, GX_GetTexBufferSize(t->w, t->h, t->format, 0, 0));
}

/* Same as video_convert420 but takes every second pixel and line, so a picture up to 2048 wide fits the Wii's 1024 pixel textures and costs less to convert. ow, oh are the output size. */
void video_convert420_half(const unsigned char *Yp, int ys, const unsigned char *Up, int us, const unsigned char *Vp, int vs, int ow, int oh, GRRLIB_texImg *t)
{
    lut_init(); int w4 = (t->w + 3) & ~3;
    for (int ty = 0; ty < oh; ty += 4) for (int tx = 0; tx < ow; tx += 4) {
        u16 *tile = (u16 *)((u8 *)t->data + ((ty >> 2) * (w4 >> 2) + (tx >> 2)) * 32);
        for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) {
            int x = tx + i, y = ty + j; if (x >= ow) x = ow - 1; if (y >= oh) y = oh - 1;
            int Y = ytab[Yp[(y << 1) * ys + (x << 1)]]; int u = Up[y * us + x], vv = Vp[y * vs + x];
            tile[(j << 2) | i] = cR[Y + crv[vv] + 256] | cG[Y + ((cgu[u] + cgv[vv] + 128) >> 8) + 256] | cB[Y + cbu[u] + 256];
        }
    }
    DCFlushRange(t->data, GX_GetTexBufferSize(t->w, t->h, t->format, 0, 0));
}

static u64 clock_ms(Video *v)
{
    if (v->audio_on) {            /* the sound position only moves in steps of about 40 ms, so fill in between the steps for an even picture rhythm */
        u64 now = ticks_to_millisecs(gettime()); int a = audio_ms();
        if (a != v->la) { v->la = a; v->la_wall = now; }
        u64 e = now - v->la_wall; if (e > 60) e = 60; s64 c = (s64)a + (s64)e + set_avsync - AUDIO_LAT_MS; return c > 0 ? (u64)c : 0;
    }
    u64 now = ticks_to_millisecs(gettime()); return (v->paused ? v->pause_t : now) - v->t0;
}
static void push_vorbis(Video *v, ogg_packet *op)
{
    if (vorbis_synthesis(&v->vb, op) == 0) vorbis_synthesis_blockin(&v->vd, &v->vb);
    ogg_int32_t **pcm; int n;
    while ((n = vorbis_synthesis_pcmout(&v->vd, &pcm)) > 0) {
        int ch = v->vi.channels;
        for (int i = 0; i < n; i++) {
            while (fifo_avail(v) >= FIFO_N - 2 && v->run && v->seek_req < 0) usleep(5000);
            if (!v->run || v->seek_req >= 0) return;
            int l = pcm[0][i] >> 9, r = (ch > 1 ? pcm[1][i] : pcm[0][i]) >> 9;
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768; if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
            u32 k = v->fw & (FIFO_N - 1); v->fifo[2 * k] = (s16)l; v->fifo[2 * k + 1] = (s16)r; v->fw++;
        }
        vorbis_synthesis_read(&v->vd, n);
    }
    if (!v->audio_on && (fifo_avail(v) > 16384)) { v->src.decode = fifo_decode; v->src.close = fifo_close; v->src.seek = fifo_seek; v->src.ctx = v; v->src.total_seconds = -1; v->audio_on = audio_music_start(&v->src); v->started = true; }
}
static void show_theora(Video *v, ogg_packet *op, double qt)
{
    ogg_int64_t gp = -1;
    if (th_decode_packetin(v->td, op, &gp) != 0) return;
    double t = th_granule_time(v->td, gp);
    if (qt >= 0) { v->toff = qt - t; t = qt; } else t += v->toff;       /* after a jump the true time comes from the page, not from the decoder's own count */
    v->last_t = t;
    if (!v->audio_on && !v->started) { v->t0 = ticks_to_millisecs(gettime()); v->started = true; }
    u64 due = (u64)(t * 1000.0);
    if (clock_ms(v) > due + 120) return;                              /* running late: skip the color convert and the picture */
    th_ycbcr_buffer yb; if (th_decode_ycbcr_out(v->td, yb) != 0) return;
    GRRLIB_texImg *t2 = v->tex[v->back]; convert(v, yb, t2);          /* convert first, then wait, so the picture appears exactly on time */
    while (v->run && !v->hold && clock_ms(v) < due) usleep(1000);
    if (!v->run || v->hold) return;
    v->shown = v->back; v->back ^= 1; v->fresh = true;
}
static void enqueue(Video *v, const ogg_packet *op, double qt)
{
    while (v->run && v->seek_req < 0 && (v->qw - v->qr >= PQN || v->qbytes > PQ_MAXBYTES)) usleep(4000);       /* video packets wait in a queue so the sound keeps flowing */
    if (!v->run || v->seek_req >= 0) return;
    ogg_packet *d = &v->q[v->qw % PQN]; *d = *op; d->packet = malloc(op->bytes ? op->bytes : 1); if (!d->packet) return; memcpy(d->packet, op->packet, op->bytes);
    v->qt[v->qw % PQN] = qt; v->qbytes += op->bytes; v->qw++;
}
static void handle_packet(Video *v, ogg_stream_state *os, bool is_theora)
{
    ogg_packet op;
    if (is_theora && v->need_key) {            /* right after a jump: wait for a key frame and work out its time from the page */
        ogg_packet pk[64]; int n = 0, r;
        while (n < 64 && (r = ogg_stream_packetout(os, &pk[n])) != 0) if (r > 0) n++;
        if (n == 0 || v->pg_gp < 0) return;
        ogg_int64_t fl = th_granule_frame(v->td, v->pg_gp); double first = -1;
        for (int j = 0; j < n && v->run && v->seek_req < 0; j++) {
            if (v->need_key) { if (th_packet_iskeyframe(&pk[j]) != 1) continue; v->need_key = false; first = (double)(fl - (n - 1 - j) + 1) * v->ti.fps_denominator / v->ti.fps_numerator; }
            enqueue(v, &pk[j], first); first = -1;
        }
        return;
    }
    while (v->run && v->seek_req < 0 && ogg_stream_packetout(os, &op) > 0) {
        if (!is_theora) { push_vorbis(v, &op); continue; }
        enqueue(v, &op, -1);
    }
}
static void *dthread(void *arg)
{
    Video *v = arg;
    while (v->run) {
        if (v->hold) { v->hold_ack = true; usleep(2000); continue; }
        v->hold_ack = false;
        if (!v->td_ready || v->qr == v->qw) { if (v->eof && v->qr == v->qw) v->vdone = true; usleep(2000); continue; }
        v->vdone = false;
        ogg_packet *p = &v->q[v->qr % PQN]; double qt = v->qt[v->qr % PQN]; show_theora(v, p, qt);
        if (v->hold) continue;                                         /* a jump is waiting: the packet stays in the queue, which it flushes */
        free(p->packet); v->qbytes -= p->bytes; v->qr++;
        while (v->run && v->paused && !v->hold) usleep(20000);
    }
    v->vdone = true; return NULL;
}
static void do_vseek(Video *v)
{
    int ms = v->seek_req; float fr = v->seek_frac;
    v->hold = true; for (int i = 0; i < 300 && !v->hold_ack && v->run; i++) usleep(2000);
    while (v->qr != v->qw) { free(v->q[v->qr % PQN].packet); v->qbytes -= v->q[v->qr % PQN].bytes; v->qr++; }
    long pos = (long)(fr * (float)v->fsize); if (pos > v->fsize - 8192) pos = v->fsize - 8192; if (pos < 0) pos = 0;
    fseek(v->f, pos, SEEK_SET); ogg_sync_reset(&v->sy);
    if (v->have_t) ogg_stream_reset(&v->tos);
    if (v->have_v) { ogg_stream_reset(&v->vos); if (v->vh == 3) vorbis_synthesis_restart(&v->vd); }
    v->need_key = true; v->aresync = v->have_v && v->vh == 3; v->pg_gp = -1; v->toff = 0; v->eof = false; v->vdone = false;
    if (v->audio_on) audio_music_seek(ms, fr); else if (!v->paused) v->t0 = ticks_to_millisecs(gettime()) - ms; else v->t0 = v->pause_t - ms;
    v->hold = false; v->seek_req = -1;
}
static void *vthread(void *arg)
{
    Video *v = arg; ogg_page og; ogg_packet op; u8 *buf;
    while (v->run) {
        if (v->seek_req >= 0 && v->td_ready) { do_vseek(v); continue; }
        while (ogg_sync_pageout(&v->sy, &og) > 0) {
            if (v->seek_req >= 0 && v->td_ready) break;
            if (!v->t_init && !v->v_init && !ogg_page_bos(&og) && v->th_hdr_done >= 1) { /* data pages before headers finished: handled below */ }
            int sn = ogg_page_serialno(&og);
            if (ogg_page_bos(&og)) {
                ogg_stream_state tmp; ogg_stream_init(&tmp, sn); ogg_stream_pagein(&tmp, &og);
                if (ogg_stream_packetpeek(&tmp, &op) > 0) {
                    if (!v->have_t && th_decode_headerin(&v->ti, &v->tc, &v->ts, &op) >= 0) { memcpy(&v->tos, &tmp, sizeof tmp); v->have_t = true; v->t_init = true; ogg_stream_packetout(&v->tos, NULL); v->th_hdr_done = 1; continue; }
                    if (!v->have_v && vorbis_synthesis_idheader(&op)) { memcpy(&v->vos, &tmp, sizeof tmp); v->have_v = true; v->v_init = true; vorbis_info_init(&v->vi); vorbis_comment_init(&v->vc); vorbis_synthesis_headerin(&v->vi, &v->vc, &op); ogg_stream_packetout(&v->vos, NULL); v->vh = 1; continue; }
                }
                ogg_stream_clear(&tmp); continue;
            }
            if (v->have_t && sn == v->tos.serialno) { v->pg_gp = ogg_page_granulepos(&og); ogg_stream_pagein(&v->tos, &og); }
            if (v->have_v && sn == v->vos.serialno) {
                if (v->aresync) { ogg_int64_t g = ogg_page_granulepos(&og); if (g >= 0 && v->rate > 0) { audio_set_ms((int)(g * 1000 / v->rate) - 40); v->aresync = false; } }
                ogg_stream_pagein(&v->vos, &og);
            }
            /* finish headers */
            if (v->have_t && v->th_hdr_done < 3) {
                while (v->th_hdr_done < 3 && ogg_stream_packetpeek(&v->tos, &op) > 0) { int r = th_decode_headerin(&v->ti, &v->tc, &v->ts, &op); if (r < 0) { v->run = false; break; } ogg_stream_packetout(&v->tos, NULL); v->th_hdr_done++; }
            }
            if (v->have_v && v->vh < 3) {
                while (v->vh < 3 && ogg_stream_packetpeek(&v->vos, &op) > 0) { if (vorbis_synthesis_headerin(&v->vi, &v->vc, &op) < 0) { v->have_v = false; break; } ogg_stream_packetout(&v->vos, NULL); v->vh++; }
                if (v->vh == 3) { vorbis_synthesis_init(&v->vd, &v->vi); vorbis_block_init(&v->vd, &v->vb); v->rate = (int)v->vi.rate; }
            }
            if (v->have_t && v->th_hdr_done >= 3 && !v->td) {
                v->td = th_decode_alloc(&v->ti, v->ts); { int pp = 0; th_decode_ctl(v->td, TH_DECCTL_SET_PPLEVEL, &pp, sizeof pp); } v->pw = v->ti.pic_width; v->ph = v->ti.pic_height;
                if (v->pw > 1024 || v->ph > 1024 || v->pw < 8) { v->bad = true; v->run = false; break; }
                for (int i = 0; i < 2; i++) v->tex[i] = GRRLIB_CreateEmptyTextureFmt((v->pw + 3) & ~3, (v->ph + 3) & ~3, GX_TF_RGB565);
                v->td_ready = true;
            }
            if (v->td) handle_packet(v, &v->tos, true);
            if (v->have_v && v->vh == 3) handle_packet(v, &v->vos, false);
        }
        buf = (u8 *)ogg_sync_buffer(&v->sy, 16384);
        size_t n = fread(buf, 1, 16384, v->f);
        if (n == 0) {                                                  /* end of file: stay ready in case the viewer jumps back */
            v->eof = true; if (!v->td_ready) break;
            while (v->run && v->seek_req < 0) usleep(20000);
            continue;
        }
        ogg_sync_wrote(&v->sy, (long)n);
        while (v->run && v->paused && v->seek_req < 0) usleep(20000);
    }
    v->eof = true; if (!v->td_ready) v->vdone = true; return NULL;
}
static bool is_ogg_file(const char *path) { FILE *f = fopen(path, "rb"); if (!f) return true; char m[4] = { 0 }; size_t n = fread(m, 1, 4, f); fclose(f); return n < 4 || !memcmp(m, "OggS", 4); }
Video *video_open(const char *path, char *err, size_t errlen)
{
    if (!is_ogg_file(path)) return (Video *)vav_open(path, err, errlen);
    Video *v = calloc(1, sizeof *v); if (!v) { snprintf(err, errlen, "Out of memory"); return NULL; }
    snprintf(v->path, sizeof v->path, "%s", path); v->f = fopen(path, "rb"); if (!v->f) { snprintf(err, errlen, "Cannot open the video file"); free(v); return NULL; }
    v->fifo = malloc(FIFO_N * 4); if (!v->fifo) { snprintf(err, errlen, "Out of memory"); fclose(v->f); free(v); return NULL; }
    lut_init(); v->seek_req = -1; fseek(v->f, 0, SEEK_END); v->fsize = ftell(v->f); fseek(v->f, 0, SEEK_SET); ogg_sync_init(&v->sy); th_info_init(&v->ti); th_comment_init(&v->tc); v->rate = 44100; v->back = 0; v->shown = 1;
    v->run = true; V = v;
    if (LWP_CreateThread(&v->dthr, dthread, v, NULL, 64 * 1024, 62) == 0) v->dlive = true;
    if (LWP_CreateThread(&v->thr, vthread, v, NULL, 96 * 1024, 58) != 0) { snprintf(err, errlen, "Could not start the video thread"); video_close(v); return NULL; }
    return v;
}
GRRLIB_texImg *video_frame(Video *v, int *w, int *h)
{
    if (v->is_av) return vav_frame((VAv *)v, w, h);
    if (!v->td || !v->tex[0]) return NULL;
    *w = v->pw; *h = v->ph; if (!v->fresh && !v->started) return NULL;
    return v->tex[v->shown];
}
void video_pause(Video *v, bool p) { if (v->is_av) { vav_pause((VAv *)v, p); return; } if (p && !v->paused) v->pause_t = ticks_to_millisecs(gettime()); if (!p && v->paused) v->t0 += ticks_to_millisecs(gettime()) - v->pause_t; v->paused = p; audio_music_pause(p); }
bool video_failed(Video *v) { return v->is_av ? vav_failed((VAv *)v) : v->bad; }
bool video_done(Video *v) { if (v->is_av) return vav_done((VAv *)v); return v->vdone && (!v->audio_on || audio_done()); }
int  video_seconds(Video *v) { if (v->is_av) return vav_seconds((VAv *)v); return (int)(clock_ms(v) / 1000); }
void video_close(Video *v)
{
    if (!v) return;
    if (v->is_av) { vav_close((VAv *)v); return; }
    v->run = false; audio_music_stop();
    LWP_JoinThread(v->thr, NULL); if (v->dlive) LWP_JoinThread(v->dthr, NULL);
    while (v->qr != v->qw) { free(v->q[v->qr % PQN].packet); v->qr++; }
    if (v->td) th_decode_free(v->td); if (v->ts) th_setup_free(v->ts);
    th_comment_clear(&v->tc); th_info_clear(&v->ti);
    if (v->vh == 3) { vorbis_block_clear(&v->vb); vorbis_dsp_clear(&v->vd); } if (v->v_init) { vorbis_comment_clear(&v->vc); vorbis_info_clear(&v->vi); ogg_stream_clear(&v->vos); }
    if (v->t_init) ogg_stream_clear(&v->tos);
    ogg_sync_clear(&v->sy); for (int i = 0; i < 2; i++) if (v->tex[i]) GRRLIB_FreeTexture(v->tex[i]);
    if (v->f) fclose(v->f); free(v->fifo); free(v); V = NULL;
}

float video_sar(Video *v) { return v && v->is_av ? vav_sar((VAv *)v) : 1.0f; }
void video_seek(Video *v, float frac, int ms)
{
    if (v && v->is_av) { vav_seek((VAv *)v, frac, ms); return; }
    if (!v || !v->td_ready || v->seek_req >= 0 || v->fsize < 16384) return;
    v->seek_frac = frac < 0 ? 0 : frac > 1 ? 1 : frac; v->seek_req = ms < 0 ? 0 : ms;
}

int video_file_seconds(const char *path)
{
    if (!is_ogg_file(path)) return vav_file_seconds(path);
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    unsigned char h[4096]; size_t hn = fread(h, 1, sizeof h, f);
    unsigned long tser = 0, vser = 0; bool ht = false, hv = false; int shift = 0; double fps_n = 0, fps_d = 1; double rate = 0;
    for (size_t i = 0; i + 60 < hn; i++) {
        if (memcmp(h + i, "OggS", 4) || h[i + 5] != 2) continue;     /* first page of a stream */
        unsigned long ser = (unsigned long)h[i + 14] | h[i + 15] << 8 | h[i + 16] << 16 | (unsigned long)h[i + 17] << 24; const unsigned char *p = h + i + 27 + h[i + 26];
        if (p + 42 > h + hn) continue;
        if (p[0] == 0x80 && !memcmp(p + 1, "theora", 6)) { ht = true; tser = ser; fps_n = (double)((unsigned long)p[22] << 24 | p[23] << 16 | p[24] << 8 | p[25]); fps_d = (double)((unsigned long)p[26] << 24 | p[27] << 16 | p[28] << 8 | p[29]); shift = (((p[40] << 8) | p[41]) >> 5) & 31; }
        else if (p[0] == 1 && !memcmp(p + 1, "vorbis", 6)) { hv = true; vser = ser; rate = (double)((unsigned long)p[12] | p[13] << 8 | p[14] << 16 | (unsigned long)p[15] << 24); }
    }
    double best = 0;
    fseek(f, 0, SEEK_END); long fsz = ftell(f); long from = fsz > 65536 ? fsz - 65536 : 0; fseek(f, from, SEEK_SET);
    unsigned char *t = malloc(65536); size_t tn = t ? fread(t, 1, 65536, f) : 0; fclose(f);
    bool gt = false, gv = false;
    for (long i = (long)tn - 27; i >= 0 && !(gt && gv); i--) {
        if (memcmp(t + i, "OggS", 4)) continue;
        unsigned long ser = (unsigned long)t[i + 14] | t[i + 15] << 8 | t[i + 16] << 16 | (unsigned long)t[i + 17] << 24; long long gp = 0; for (int k = 7; k >= 0; k--) gp = (gp << 8) | t[i + 6 + k];
        if (gp < 0) continue;
        if (ht && !gt && ser == tser && fps_n > 0) { long long fr = (gp >> shift) + (gp & ((1LL << shift) - 1)); double s = (double)(fr + 1) * fps_d / fps_n; if (s > best) best = s; gt = true; }
        if (hv && !gv && ser == vser && rate > 0) { double s = (double)gp / rate; if (s > best) best = s; gv = true; }
    }
    free(t); return best > 0 && best < 86400 ? (int)(best + 0.5) : 0;
}
