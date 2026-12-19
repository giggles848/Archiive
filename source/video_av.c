/* The sound counter runs ahead of what you hear: 2 to 3 DMA chunks (43 ms each) are queued. */
#define AUDIO_LAT_MS 105
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <malloc.h>
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#include <ogc/mutex.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/mem.h>
#include <libavutil/log.h>
#include <libavutil/pixdesc.h>
#include <libavutil/channel_layout.h>
#include "audio.h"
#include "video_av.h"
#include "store.h"

static void vlog(const char *fmt, ...)
{
    static int n = 0; (void)n;
    FILE *f = fopen("sd:/apps/archiive/log.txt", "a"); if (!f) return;
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap); fputc('\n', f); fclose(f);
}
#define PQN 256
#define PQ_MAXBYTES (4u * 1024 * 1024)
#define FIFO_N 262144                      /* stereo frames of decoded sound waiting for the output (about 5 s) */
#define RING_MAX 6                         /* pictures decoded ahead of the clock, plus the one on screen */
struct VAv {
    int is_av;                             /* always 1: lets video.c tell this player from the Ogg one */
    AVFormatContext *fc; AVCodecContext *vc, *ac; int vi, ai; AVRational vtb, atb; double vstart, astart;
    lwp_t thr, dthr; bool dlive; volatile bool run, eof, vdone, paused, audio_on, started, bad, hold, hold_ack, aresync, flushed;
    int dec, ow, oh; volatile int seek_req; volatile float seek_frac; double dur;
    s16 *fifo; volatile u32 fw, fr; int rate; AudioSrc src;
    GRRLIB_texImg *tex[RING_MAX]; int nslot; u8 used[RING_MAX]; int qs[RING_MAX]; s64 qdue[RING_MAX]; int qn, shown; mutex_t rmx; int pw, ph;
    u64 t0, pause_t, first_wall, open_wall; bool wall_ok; int la; u64 la_wall; u64 last_push; int nshown, nlate, nforce;
    int level, bad_run, good_run, base_lf; u64 lvl_wall, lvl_down_wall, hold_ms, quiet_until;     /* how hard the decoder is cutting corners, see adapt() */
    float wl[8], wr[8]; int nch; bool a0_set; int a0_ms; float sar;                  /* sound mix-down weights, first sound time, pixel shape */
    AVPacket *q[PQN]; volatile u32 qw, qr; volatile size_t qbytes; volatile bool ready;
    AVFrame *vf, *af; double last_t; long long nframe;
};

/* "sd:/..." looks like a URL scheme to FFmpeg, so paths go in as "file:sd:/..." */
static void furl(char *o, size_t n, const char *path) { snprintf(o, n, "file:%s", path); }

static int fifo_avail(VAv *v) { return (int)(v->fw - v->fr); }
static int fifo_decode(AudioSrc *s, s16 *out, int max, int *rate)
{
    VAv *v = s->ctx; int n = fifo_avail(v);
    if (n <= 0) return v->eof ? 0 : -2;
    if (n > max) n = max; if (n > 1200) n = 1200;
    for (int i = 0; i < n; i++) { u32 k = (v->fr + i) & (FIFO_N - 1); out[2 * i] = v->fifo[2 * k]; out[2 * i + 1] = v->fifo[2 * k + 1]; }
    v->fr += n; *rate = v->rate; return n;
}
static void fifo_close(AudioSrc *s) { (void)s; }
static bool fifo_seek(AudioSrc *s, int ms, float frac) { VAv *v = s->ctx; (void)ms; (void)frac; v->fr = v->fw; return true; }

static u64 clock_ms(VAv *v)
{
    u64 now = ticks_to_millisecs(gettime());
    if (v->audio_on) {
        int a = audio_ms();
        if (a != v->la) { v->la = a; v->la_wall = now; }
        u64 e = now - v->la_wall; if (e > 60) e = 60; s64 c = (s64)a + (s64)e + set_avsync - AUDIO_LAT_MS; return c > 0 ? (u64)c : 0;
    }
    if (!v->wall_ok) {                     /* a file with sound: the picture waits for the sound to start (up to 2 s) so both begin together */
        if (v->first_wall == 0 || now - v->first_wall <= 2000) return 0;
        v->t0 = now; v->wall_ok = true;
    }
    return (v->paused ? v->pause_t : now) - v->t0;
}

/* One sample of channel c as a float in -1..1, for any layout FFmpeg's sound decoders hand out. */
static inline float samp(const AVFrame *f, int c, int i, int ch)
{
    switch (f->format) {
        case AV_SAMPLE_FMT_FLTP: return ((const float *)f->extended_data[c])[i];
        case AV_SAMPLE_FMT_FLT:  return ((const float *)f->data[0])[i * ch + c];
        case AV_SAMPLE_FMT_S16P: return ((const s16 *)f->extended_data[c])[i] * (1.0f / 32768.0f);
        case AV_SAMPLE_FMT_S16:  return ((const s16 *)f->data[0])[i * ch + c] * (1.0f / 32768.0f);
        case AV_SAMPLE_FMT_S32P: return ((const s32 *)f->extended_data[c])[i] * (1.0f / 2147483648.0f);
        case AV_SAMPLE_FMT_S32:  return ((const s32 *)f->data[0])[i * ch + c] * (1.0f / 2147483648.0f);
        case AV_SAMPLE_FMT_DBLP: return (float)((const double *)f->extended_data[c])[i];
        case AV_SAMPLE_FMT_DBL:  return (float)((const double *)f->data[0])[i * ch + c];
        case AV_SAMPLE_FMT_U8P:  return (((const u8 *)f->extended_data[c])[i] - 128) * (1.0f / 128.0f);
        case AV_SAMPLE_FMT_U8:   return (((const u8 *)f->data[0])[i * ch + c] - 128) * (1.0f / 128.0f);
        default: return 0.0f;
    }
}
static bool samp_ok(int fmt)
{
    switch (fmt) {
        case AV_SAMPLE_FMT_FLTP: case AV_SAMPLE_FMT_FLT: case AV_SAMPLE_FMT_S16P: case AV_SAMPLE_FMT_S16: case AV_SAMPLE_FMT_S32P: case AV_SAMPLE_FMT_S32:
        case AV_SAMPLE_FMT_DBLP: case AV_SAMPLE_FMT_DBL: case AV_SAMPLE_FMT_U8P: case AV_SAMPLE_FMT_U8: return true;
        default: return false;
    }
}
/* Two speakers only: work out how much of every channel goes left and right. Front left/right pass straight through, the centre (where
   the dialogue sits in 5.1 films) goes into both sides at -3 dB, the rear pair at half level, the bass channel is dropped. */
static void mix_setup(VAv *v)
{
    AVChannelLayout *cl = &v->ac->ch_layout; int n = cl->nb_channels; if (n > 8) n = 8; v->nch = n;
    for (int i = 0; i < 8; i++) v->wl[i] = v->wr[i] = 0;
    if (n <= 1) { v->wl[0] = v->wr[0] = 1.0f; return; }
    if (n == 2) { v->wl[0] = 1.0f; v->wr[1] = 1.0f; return; }
    for (int i = 0; i < n; i++) {
        switch (av_channel_layout_channel_from_index(cl, i)) {
            case AV_CHAN_FRONT_LEFT: case AV_CHAN_FRONT_LEFT_OF_CENTER: v->wl[i] = 1.0f; break;
            case AV_CHAN_FRONT_RIGHT: case AV_CHAN_FRONT_RIGHT_OF_CENTER: v->wr[i] = 1.0f; break;
            case AV_CHAN_FRONT_CENTER: v->wl[i] = v->wr[i] = 0.707f; break;
            case AV_CHAN_BACK_LEFT: case AV_CHAN_SIDE_LEFT: v->wl[i] = 0.5f; break;
            case AV_CHAN_BACK_RIGHT: case AV_CHAN_SIDE_RIGHT: v->wr[i] = 0.5f; break;
            case AV_CHAN_BACK_CENTER: v->wl[i] = v->wr[i] = 0.35f; break;
            default: break;                                    /* bass and anything unknown */
        }
    }
    float sl = 0, sr = 0; for (int i = 0; i < n; i++) { sl += v->wl[i]; sr += v->wr[i]; }
    if (sl <= 0 || sr <= 0) { for (int i = 0; i < 8; i++) v->wl[i] = v->wr[i] = 0; v->wl[0] = 1.0f; v->wr[1] = 1.0f; return; }     /* layout not labeled: first two channels */
    for (int i = 0; i < n; i++) { v->wl[i] *= 0.6f; v->wr[i] *= 0.6f; }      /* head room for the sum */
}
static void push_audio(VAv *v, AVFrame *f)
{
    int n = f->nb_samples, ch = f->ch_layout.nb_channels; if (ch < 1 || !samp_ok(f->format)) return;
    if (ch > 8) ch = 8;
    for (int i = 0; i < n; i++) {
        while (fifo_avail(v) >= FIFO_N - 2 && v->run && v->seek_req < 0) usleep(5000);
        if (!v->run || v->seek_req >= 0) return;
        float l = 0, r = 0;
        if (ch == v->nch) { for (int c = 0; c < ch; c++) { float x = samp(f, c, i, f->ch_layout.nb_channels); l += x * v->wl[c]; r += x * v->wr[c]; } }
        else { l = samp(f, 0, i, f->ch_layout.nb_channels); r = ch > 1 ? samp(f, 1, i, f->ch_layout.nb_channels) : l; }
        int li = (int)(l * 32767.0f), ri = (int)(r * 32767.0f);
        if (li > 32767) li = 32767; else if (li < -32768) li = -32768; if (ri > 32767) ri = 32767; else if (ri < -32768) ri = -32768;
        u32 k = v->fw & (FIFO_N - 1); v->fifo[2 * k] = (s16)li; v->fifo[2 * k + 1] = (s16)ri; v->fw++;
    }
}
static void audio_packet(VAv *v, AVPacket *pk)
{
    if (!v->ac || avcodec_send_packet(v->ac, pk) < 0) return;
    while (v->run && v->seek_req < 0 && avcodec_receive_frame(v->ac, v->af) == 0) {
        if (!v->a0_set || v->aresync) {
            if (v->af->pts != AV_NOPTS_VALUE) {
                double t = v->af->pts * av_q2d(v->atb) - v->astart;
                if (!v->a0_set) { v->a0_set = true; v->a0_ms = t > 0 ? (int)(t * 1000) : 0; }       /* the sound may start later than the picture */
                if (v->aresync) audio_set_ms((int)(t * 1000) - 40);
            }
            v->aresync = false;
        }
        v->rate = v->af->sample_rate > 0 ? v->af->sample_rate : 44100;
        push_audio(v, v->af);
    }
    /* Start the sound only once the first pictures are ready (or after a short wait), so the picture does not begin behind the sound. */
    u64 aw = ticks_to_millisecs(gettime());
    bool pics_ready = v->qn >= 3 || v->vdone || (v->first_wall && aw - v->first_wall > 1500) || aw - v->open_wall > 4000;
    if (!v->audio_on && fifo_avail(v) > 16384 && pics_ready) {
        v->src.decode = fifo_decode; v->src.close = fifo_close; v->src.seek = fifo_seek; v->src.ctx = v; v->src.total_seconds = -1;
        v->audio_on = audio_music_start(&v->src); v->started = true;
        if (v->audio_on && v->a0_ms > 40) audio_set_ms(v->a0_ms - 40);     /* start the sound clock where the first sound really is */
    }
}
static void enqueue(VAv *v, AVPacket *pk)
{
    while (v->run && v->seek_req < 0 && (v->qw - v->qr >= PQN || v->qbytes > PQ_MAXBYTES)) usleep(4000);
    if (!v->run || v->seek_req >= 0) return;
    AVPacket *c = av_packet_alloc(); if (!c) return; av_packet_move_ref(c, pk);
    v->qbytes += c->size; v->q[v->qw % PQN] = c; v->qw++;
}

/* Pictures are decoded and converted ahead of time into a small ring of textures. The main thread (vav_frame) puts the right one
   on screen when its time comes, so one slow picture no longer makes the next one late. */
static int take_slot(VAv *v)
{
    int s = -1; LWP_MutexLock(v->rmx);
    for (int i = 0; i < v->nslot; i++) if (!v->used[i]) { v->used[i] = 1; s = i; break; }
    LWP_MutexUnlock(v->rmx); return s;
}
static void push_slot(VAv *v, int s, s64 due)
{
    LWP_MutexLock(v->rmx); v->qs[v->qn] = s; v->qdue[v->qn] = due; v->qn++; LWP_MutexUnlock(v->rmx);
}
static void ring_clear(VAv *v)
{
    LWP_MutexLock(v->rmx); for (int i = 0; i < v->qn; i++) v->used[v->qs[i]] = 0; v->qn = 0; LWP_MutexUnlock(v->rmx);
}
static void present(VAv *v)
{
    s64 now = (s64)clock_ms(v); LWP_MutexLock(v->rmx);
    int pick = -1, k = 0;
    while (k < v->qn && v->qdue[k] <= now) { if (pick >= 0) v->used[pick] = 0; pick = v->qs[k]; k++; }      /* every picture whose time has come: the newest one wins */
    if (k) { for (int i = k; i < v->qn; i++) { v->qs[i - k] = v->qs[i]; v->qdue[i - k] = v->qdue[i]; } v->qn -= k; }
    if (pick >= 0) { if (v->shown >= 0) v->used[v->shown] = 0; v->shown = pick; v->nshown++; }
    LWP_MutexUnlock(v->rmx);
}
static void apply_level(VAv *v)
{
    v->vc->skip_frame = v->level >= 1 ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;       /* level 1: leave out pictures nothing else is built on */
    v->vc->skip_loop_filter = v->level >= 2 ? AVDISCARD_ALL : v->base_lf;            /* level 2: no deblocking either */
}
/* Called for every decoded picture with how far behind the clock it is (negative: ahead). The decoder cuts corners in steps and stays
   at a step for a while, instead of switching every picture, which is what made the motion stutter. */
static void adapt(VAv *v, s64 late)
{
    u64 wall = ticks_to_millisecs(gettime()); if (wall < v->quiet_until) return;       /* just after a jump the decoder is catching up on purpose */
    if (late > 150) {
        v->good_run = 0;
        if (++v->bad_run >= 2 && v->level < 2) {
            v->level++; v->bad_run = 0; v->lvl_wall = wall;
            if (v->lvl_down_wall && wall - v->lvl_down_wall < 15000 && v->hold_ms < 60000) v->hold_ms *= 2;     /* came back down too early: wait longer next time */
            apply_level(v); vlog("level up %d late=%d", v->level, (int)late);
        }
    } else {
        v->bad_run = 0;
        if (late < -60) v->good_run++; else v->good_run = 0;
        if (v->level > 0 && v->good_run >= 20 && wall - v->lvl_wall > v->hold_ms) {
            v->level--; v->good_run = 0; v->lvl_wall = wall; v->lvl_down_wall = wall; apply_level(v); vlog("level down %d", v->level);
        }
    }
}
static void show_frame(VAv *v, AVFrame *f)
{
    int64_t ts = f->best_effort_timestamp; double t;
    if (ts == AV_NOPTS_VALUE) t = v->last_t + 1.0 / 25; else t = ts * av_q2d(v->vtb) - v->vstart;
    v->last_t = t; v->nframe++; if (v->nframe <= 3 || v->nframe % 25 == 0) vlog("frame %d t=%.2f clock=%d shown=%d late=%d forced=%d level=%d audio=%d fifo=%d q=%d", (int)v->nframe, t, (int)clock_ms(v), v->nshown, v->nlate, v->nforce, v->level, (int)v->audio_on, (int)fifo_avail(v), v->qn);
    u64 wall = ticks_to_millisecs(gettime());
    if (v->first_wall == 0) { v->first_wall = wall ? wall : 1; if (v->ai < 0) { v->t0 = wall; v->wall_ok = true; } v->started = true; }
    s64 due = (s64)(t * 1000.0), late = (s64)clock_ms(v) - due;
    adapt(v, late);
    if (f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_YUVJ420P) return;
    if (late > 100) { v->nlate++; if (wall - v->last_push < 120) return; v->nforce++; }     /* far behind: skip this picture, but never leave the screen unchanged for long */
    int s = -1; while (v->run && !v->hold && (s = take_slot(v)) < 0) usleep(2000);          /* the ring is full: the decoder is far enough ahead, wait for room */
    if (s < 0) return;
    GRRLIB_texImg *t2 = v->tex[s];
    if (v->dec == 2) video_convert420_half(f->data[0], f->linesize[0], f->data[1], f->linesize[1], f->data[2], f->linesize[2], v->ow, v->oh, t2); else video_convert420(f->data[0], f->linesize[0], f->data[1], f->linesize[1], f->data[2], f->linesize[2], v->pw, v->ph, t2);
    if (!v->run || v->hold) { LWP_MutexLock(v->rmx); v->used[s] = 0; LWP_MutexUnlock(v->rmx); return; }
    v->last_push = ticks_to_millisecs(gettime()); push_slot(v, s, due);
}
static void *dthread(void *arg)
{
    VAv *v = arg;
    while (v->run) {
        if (v->hold) { v->hold_ack = true; usleep(2000); continue; }
        v->hold_ack = false;
        if (!v->ready) { usleep(2000); continue; }
        if (v->qr == v->qw) {
            if (v->eof) {
                if (!v->flushed) { avcodec_send_packet(v->vc, NULL); v->flushed = true; while (v->run && !v->hold && avcodec_receive_frame(v->vc, v->vf) == 0) show_frame(v, v->vf); }
                v->vdone = true;
            }
            usleep(2000); continue;
        }
        v->vdone = false;
        AVPacket *pk = v->q[v->qr % PQN]; int sr = avcodec_send_packet(v->vc, pk); if (sr < 0 && sr != AVERROR(EAGAIN)) vlog("send_packet err %d", sr);
        v->q[v->qr % PQN] = NULL; v->qbytes -= pk->size; v->qr++; av_packet_free(&pk);
        if (sr < 0 && sr != AVERROR(EAGAIN)) continue;
        { int rr = 0; while (v->run && !v->hold && (rr = avcodec_receive_frame(v->vc, v->vf)) == 0) show_frame(v, v->vf); if (rr < 0 && rr != AVERROR(EAGAIN)) vlog("receive_frame err %d", rr); }
        while (v->run && v->paused && !v->hold) usleep(20000);
    }
    v->vdone = true; return NULL;
}
static void do_seek(VAv *v)
{
    int ms = v->seek_req; float fr = v->seek_frac;
    v->hold = true; for (int i = 0; i < 1500 && !v->hold_ack && v->run; i++) usleep(2000);
    ring_clear(v); v->quiet_until = ticks_to_millisecs(gettime()) + 1500; v->bad_run = v->good_run = 0;
    while (v->qr != v->qw) { AVPacket *p = v->q[v->qr % PQN]; v->qbytes -= p->size; av_packet_free(&p); v->q[v->qr % PQN] = NULL; v->qr++; }
    av_seek_frame(v->fc, -1, (int64_t)ms * 1000 + (v->fc->start_time != AV_NOPTS_VALUE ? v->fc->start_time : 0), AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(v->vc); if (v->ac) avcodec_flush_buffers(v->ac);
    v->aresync = v->ac != NULL; v->eof = false; v->vdone = false; v->flushed = false;
    if (v->audio_on) audio_music_seek(ms, fr); else if (!v->paused) v->t0 = ticks_to_millisecs(gettime()) - ms; else v->t0 = v->pause_t - ms;
    v->hold = false; v->seek_req = -1;
}
static void *vthread(void *arg)
{
    VAv *v = arg; AVPacket *pk = av_packet_alloc(); if (!pk) { v->bad = true; v->vdone = true; return NULL; }
    while (v->run) {
        if (v->seek_req >= 0 && v->ready) { do_seek(v); continue; }
        if (v->paused && v->seek_req < 0) { usleep(20000); continue; }
        int r = av_read_frame(v->fc, pk);
        if (r < 0) { vlog("read end %d", r);                                                  /* end of file: stay ready in case the viewer jumps back */
            v->eof = true; while (v->run && v->seek_req < 0) usleep(20000);
            continue;
        }
        if (pk->stream_index == v->vi) enqueue(v, pk);
        else if (pk->stream_index == v->ai) { audio_packet(v, pk); av_packet_unref(pk); }
        else av_packet_unref(pk);
    }
    av_packet_free(&pk); v->eof = true; return NULL;
}

VAv *vav_open(const char *path, char *err, size_t errlen)
{
    VAv *v = calloc(1, sizeof *v); if (!v) { snprintf(err, errlen, "Out of memory"); return NULL; }
    v->is_av = 1; v->seek_req = -1; v->rate = 44100; v->shown = -1; v->vi = v->ai = -1; v->hold_ms = 3000; LWP_MutexInit(&v->rmx, false); v->open_wall = ticks_to_millisecs(gettime()); v->quiet_until = v->open_wall + 2500;
    av_log_set_level(AV_LOG_QUIET);
    char url[300]; furl(url, sizeof url, path);
    if (avformat_open_input(&v->fc, url, NULL, NULL) < 0) { snprintf(err, errlen, "Could not open this video file"); LWP_MutexDestroy(v->rmx); free(v); return NULL; }
    vlog("vav_open: opened"); if (avformat_find_stream_info(v->fc, NULL) < 0) { snprintf(err, errlen, "Could not read this video file"); goto fail; } vlog("vav_open: stream info ok");
    v->vi = av_find_best_stream(v->fc, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0); v->ai = av_find_best_stream(v->fc, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    { double org = v->fc->start_time != AV_NOPTS_VALUE ? (double)v->fc->start_time / AV_TIME_BASE : 0; v->vstart = v->astart = org; }       /* one common zero for picture and sound */
    vlog("fmt %s streams %d vi %d ai %d", v->fc->iformat ? v->fc->iformat->name : "?", (int)v->fc->nb_streams, v->vi, v->ai);
    for (unsigned i = 0; i < v->fc->nb_streams; i++) vlog(" stream %u type %d codec %s", i, (int)v->fc->streams[i]->codecpar->codec_type, avcodec_get_name(v->fc->streams[i]->codecpar->codec_id));
    if (v->vi < 0) { snprintf(err, errlen, "No video found in this file"); goto fail; }
    { AVStream *s = v->fc->streams[v->vi]; const AVCodec *c = avcodec_find_decoder(s->codecpar->codec_id);
      if (!c) { snprintf(err, errlen, "The Wii can't decode this video type (%s)", avcodec_get_name(s->codecpar->codec_id)); goto fail; }
      v->vc = avcodec_alloc_context3(c); if (!v->vc) goto fail; avcodec_parameters_to_context(v->vc, s->codecpar);
      v->vc->skip_loop_filter = AVDISCARD_NONREF; v->vc->flags2 |= AV_CODEC_FLAG2_FAST; v->vc->thread_count = 1;     /* the cheap settings: no deblocking on frames nothing depends on */
      if (avcodec_open2(v->vc, c, NULL) < 0) { snprintf(err, errlen, "Could not start the %s decoder", c->name); goto fail; }
      v->vtb = s->time_base;
      v->pw = v->vc->width; v->ph = v->vc->height;
      { AVRational sr = s->sample_aspect_ratio; if (sr.num <= 0 || sr.den <= 0) sr = v->vc->sample_aspect_ratio; v->sar = (sr.num > 0 && sr.den > 0) ? (float)sr.num / sr.den : 1.0f; if (v->sar < 0.5f || v->sar > 3.0f) v->sar = 1.0f; } vlog("vav_open: decoder open %dx%d fmt %d", v->pw, v->ph, (int)v->vc->pix_fmt);
      if ((long)v->pw * v->ph > 720L * 576 + 4096) { snprintf(err, errlen, "Too big for the Wii: %dx%d (up to 480p)", v->pw, v->ph); goto fail; }
      if (v->pw > 2048 || v->ph > 2048) { snprintf(err, errlen, "Too big for the Wii: %dx%d (up to 480p)", v->pw, v->ph); goto fail; }
      v->dec = (v->pw > 1024 || v->ph > 1024) ? 2 : 1; v->ow = v->pw / v->dec; v->oh = v->ph / v->dec;
      if ((long)v->pw * v->ph > 854L * 480) v->vc->skip_loop_filter = AVDISCARD_ALL;
      v->base_lf = v->vc->skip_loop_filter;      /* big picture: no deblocking at all, the Wii cannot keep up otherwise */
      if (v->pw < 8 || v->ph < 8) { snprintf(err, errlen, "This video is too small to play"); goto fail; }
      if (v->vc->pix_fmt != AV_PIX_FMT_YUV420P && v->vc->pix_fmt != AV_PIX_FMT_YUVJ420P) { snprintf(err, errlen, "Unsupported picture format (%s)", av_get_pix_fmt_name(v->vc->pix_fmt) ? av_get_pix_fmt_name(v->vc->pix_fmt) : "unknown"); goto fail; } }
    if (v->ai >= 0) { AVStream *s = v->fc->streams[v->ai]; const AVCodec *c = avcodec_find_decoder(s->codecpar->codec_id);
      if (c) { v->ac = avcodec_alloc_context3(c); if (v->ac) { avcodec_parameters_to_context(v->ac, s->codecpar); if (avcodec_open2(v->ac, c, NULL) < 0) { avcodec_free_context(&v->ac); } } }
      v->atb = s->time_base; if (!v->ac) v->ai = -1; else { mix_setup(v); v->aresync = false; } }
    v->dur = v->fc->duration != AV_NOPTS_VALUE ? (double)v->fc->duration / AV_TIME_BASE : 0;
    v->vf = av_frame_alloc(); v->af = av_frame_alloc(); v->fifo = malloc(FIFO_N * 4);
    if (!v->vf || !v->af || !v->fifo) { snprintf(err, errlen, "Out of memory"); goto fail; }
    { long each = (long)((v->ow + 3) & ~3) * ((v->oh + 3) & ~3) * 2; int want = (int)(3400000L / each); if (want > RING_MAX) want = RING_MAX; if (want < 3) want = 3;
      for (int i = 0; i < want; i++) { v->tex[i] = GRRLIB_CreateEmptyTextureFmt((v->ow + 3) & ~3, (v->oh + 3) & ~3, GX_TF_RGB565); if (!v->tex[i]) break; v->nslot++; }
      if (v->nslot < 3) { snprintf(err, errlen, "Out of memory"); goto fail; } }
    vlog("vav_open: textures %dx%d dec %d slots %d sar %.2f", v->ow, v->oh, v->dec, v->nslot, v->sar); v->ready = true; v->run = true;
    if (LWP_CreateThread(&v->dthr, dthread, v, NULL, 128 * 1024, 62) == 0) v->dlive = true;
    if (LWP_CreateThread(&v->thr, vthread, v, NULL, 128 * 1024, 58) != 0) { snprintf(err, errlen, "Could not start the video thread"); v->run = false; goto fail; }
    vlog("vav_open: threads started"); return v;
fail:
    if (v->dlive) { v->run = false; LWP_JoinThread(v->dthr, NULL); }
    for (int i = 0; i < RING_MAX; i++) if (v->tex[i]) GRRLIB_FreeTexture(v->tex[i]);
    LWP_MutexDestroy(v->rmx);
    if (v->vc) avcodec_free_context(&v->vc); if (v->ac) avcodec_free_context(&v->ac);
    av_frame_free(&v->vf); av_frame_free(&v->af); free(v->fifo); avformat_close_input(&v->fc); free(v); return NULL;
}
GRRLIB_texImg *vav_frame(VAv *v, int *w, int *h) { *w = v->ow; *h = v->oh; present(v); return v->shown >= 0 ? v->tex[v->shown] : NULL; }
float vav_sar(VAv *v) { return v->sar > 0 ? v->sar : 1.0f; }
void vav_pause(VAv *v, bool p) { if (p && !v->paused) v->pause_t = ticks_to_millisecs(gettime()); if (!p && v->paused) v->t0 += ticks_to_millisecs(gettime()) - v->pause_t; v->paused = p; audio_music_pause(p); }
bool vav_failed(VAv *v) { return v->bad; }
bool vav_done(VAv *v) { return v->vdone && (v->audio_on ? (audio_done() || fifo_avail(v) == 0) : v->qn == 0); }
int  vav_seconds(VAv *v) { return (int)(clock_ms(v) / 1000); }
void vav_seek(VAv *v, float frac, int ms) { if (!v || !v->ready || v->seek_req >= 0) return; v->seek_frac = frac < 0 ? 0 : frac > 1 ? 1 : frac; v->seek_req = ms < 0 ? 0 : ms; }
void vav_close(VAv *v)
{
    if (!v) return;
    v->run = false; audio_music_stop();
    LWP_JoinThread(v->thr, NULL); if (v->dlive) LWP_JoinThread(v->dthr, NULL);
    while (v->qr != v->qw) { AVPacket *p = v->q[v->qr % PQN]; av_packet_free(&p); v->qr++; }
    for (int i = 0; i < RING_MAX; i++) if (v->tex[i]) GRRLIB_FreeTexture(v->tex[i]);
    LWP_MutexDestroy(v->rmx);
    if (v->vc) avcodec_free_context(&v->vc); if (v->ac) avcodec_free_context(&v->ac);
    av_frame_free(&v->vf); av_frame_free(&v->af); free(v->fifo); avformat_close_input(&v->fc); free(v);
}
int vav_file_seconds(const char *path)
{
    AVFormatContext *fc = NULL; int s = 0; av_log_set_level(AV_LOG_QUIET);
    char url[300]; furl(url, sizeof url, path);
    if (avformat_open_input(&fc, url, NULL, NULL) < 0) return 0;
    avformat_find_stream_info(fc, NULL);
    if (fc->duration != AV_NOPTS_VALUE && fc->duration > 0) s = (int)(fc->duration / AV_TIME_BASE + 0.5);
    avformat_close_input(&fc); return s > 0 && s < 86400 ? s : 0;
}

/* h2645_sei.o in libavcodec calls this for AV1 film grain, which only HEVC streams carry. The file that defines it
   (aom_film_grain.c) is left out of our minimal build, and H.264 never sets the data it would free, so this does nothing. */
void ff_aom_uninit_film_grain_params(void *p) { (void)p; }
