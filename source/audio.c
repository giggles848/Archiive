#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>
#include <gccore.h>
#include <ogc/machine/processor.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <tremor/ivorbisfile.h>
#include "audio.h"

#define NBUF 24
#define CHUNK 8192                       /* bytes: 2048 stereo frames (about 43 ms) */
#define NSV 6
static lwp_t thr; static volatile bool running, hw_up, primed, finished, paused, thr_live;
static u8 *bufs[NBUF], *dma[3]; static volatile int rd, wr, filled; static int hwi;
static volatile int vol = 4; static volatile bool music_on;
static AudioSrc cur; static volatile u32 played;
volatile int audio_gaps, audio_peak; static volatile int next_tag, cur_tag;
void audio_tag_next(int t) { next_tag = t; }
int audio_cur_tag(void) { return music_on ? cur_tag : 0; }
typedef struct { const s16 *d; u32 n, pos, step; } SV;
static SV sv[NSV];

static void fill_dma(u8 *out)
{
    s16 *o = (s16 *)out; const int frames = CHUNK / 4, samples = CHUNK / 2;
    if (music_on && !paused && primed && filled > 0) {
        memcpy(out, bufs[rd], CHUNK); rd = (rd + 1) % NBUF; filled--; played += frames;
        int v = vol * 51; if (v != 255) for (int i = 0; i < samples; i++) o[i] = (s16)((o[i] * v) >> 8);
    } else {
        memset(out, 0, CHUNK);
        if (music_on && !paused && primed && !finished) audio_gaps++;
    }
    for (int k = 0; k < NSV; k++) {
        SV *s = &sv[k]; if (!s->d) continue;
        for (int f = 0; f < frames; f++) {
            u32 p = s->pos >> 16; if (p >= s->n) { s->d = NULL; break; }
            int x = (s->d[p] * 230) >> 8, l = o[2 * f] + x, r = o[2 * f + 1] + x;
            o[2 * f] = (s16)(l > 32767 ? 32767 : l < -32768 ? -32768 : l); o[2 * f + 1] = (s16)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
            s->pos += s->step;
        }
    }
    DCFlushRange(out, CHUNK);
}
/* Three DMA buffers. The hardware plays one and has the next one queued, so the ISR must only ever
   rewrite the third buffer. (The old two-buffer version rewrote a buffer the DMA was already reading,
   which put a click at every chunk boundary, once per 2048 frames.) */
static void dma_cb(void) { hwi = (hwi + 1) % 3; AUDIO_InitDMA((u32)dma[hwi], CHUNK); fill_dma(dma[(hwi + 1) % 3]); }

void audio_init_once(void)
{
    if (hw_up) return;
    for (int i = 0; i < 3; i++) { dma[i] = memalign(32, CHUNK); memset(dma[i], 0, CHUNK); DCFlushRange(dma[i], CHUNK); }
    AUDIO_Init(NULL); AUDIO_SetDSPSampleRate(AI_SAMPLERATE_48KHZ); AUDIO_RegisterDMACallback(dma_cb);
    hwi = 0; AUDIO_InitDMA((u32)dma[0], CHUNK); AUDIO_StartDMA(); hw_up = true;
}
void audio_play_pcm(const s16 *d, u32 frames, int pitch)
{
    if (!hw_up) return;
    u32 level; _CPU_ISR_Disable(level);
    for (int k = 0; k < NSV; k++) if (!sv[k].d) { sv[k].pos = 0; sv[k].n = frames; sv[k].step = (u32)(65536 * pitch / 1000); sv[k].d = d; break; }
    _CPU_ISR_Restore(level);
}

/* ---- resampler: any source rate to 48 kHz, linear ---- */
#define IBN 6000
static s16 ib[IBN * 2]; static int in_n, ipos; static u32 frac, step = 65536; static int cur_rate = 48000; static bool src_end;
static volatile int seek_ms = -1; static volatile float seek_frac = 0;
static void do_seek(void)
{
    int ms = seek_ms; if (ms < 0) return;
    if (cur.seek) cur.seek(&cur, ms, seek_frac);
    in_n = ipos = 0; frac = 0; src_end = false;
    u32 level; _CPU_ISR_Disable(level); rd = wr; filled = 0; played = (u32)((u64)ms * 48); primed = false; finished = false; _CPU_ISR_Restore(level);
    seek_ms = -1;
}
static bool more_input(void)
{
    if (src_end) return false;
    int keep = in_n - ipos; if (keep < 0) keep = 0;
    if (keep) memmove(ib, ib + ipos * 2, keep * 4); in_n = keep; ipos = 0;
    for (int tries = 0; running; ) {
        int rate = cur_rate, r = cur.decode(&cur, ib + in_n * 2, IBN - in_n > 2400 ? 2400 : IBN - in_n, &rate);
        if (r == -2) { if (seek_ms >= 0) { do_seek(); tries = 0; continue; } if (++tries > 2000) { src_end = true; return false; } usleep(5000); continue; }
        if (r <= 0) { src_end = true; return false; }
        if (rate > 0 && rate != cur_rate) { cur_rate = rate; step = (u32)(((u64)rate << 16) / 48000); }
        in_n += r; return true;
    }
    return false;
}
static bool next_pair(s16 *l, s16 *r)
{
    while (ipos + 1 >= in_n) { if (!more_input()) { if (ipos < in_n) { *l = ib[ipos * 2]; *r = ib[ipos * 2 + 1]; ipos++; return true; } return false; } }
    int a = ib[ipos * 2], b = ib[ipos * 2 + 2], c = ib[ipos * 2 + 1], d = ib[ipos * 2 + 3]; int f = (int)(frac >> 1);
    *l = (s16)(a + (((b - a) * f) >> 15)); *r = (s16)(c + (((d - c) * f) >> 15));
    frac += step; ipos += frac >> 16; frac &= 0xFFFF; return true;
}
static void *decode_thread(void *arg)
{
    (void)arg;
    while (running) {
        if (seek_ms >= 0) do_seek();
        if (filled >= NBUF - 1) { usleep(4000); continue; }
        s16 *o = (s16 *)bufs[wr]; bool ended = false;
        for (int i = 0; i < CHUNK / 4; i++) { s16 l, r; if (!ended && next_pair(&l, &r)) { o[2 * i] = l; o[2 * i + 1] = r; } else { ended = true; o[2 * i] = o[2 * i + 1] = 0; } }
        { int pk = audio_peak; for (int i = 0; i < CHUNK / 2; i += 7) { int v = o[i] < 0 ? -o[i] : o[i]; if (v > pk) pk = v; } audio_peak = pk; }
        DCFlushRange(o, CHUNK); wr = (wr + 1) % NBUF;
        u32 level; _CPU_ISR_Disable(level); filled++; _CPU_ISR_Restore(level);
        if (!primed && filled >= 6) primed = true;
        if (ended) { finished = true; primed = true; while (running && filled > 0) usleep(20000); break; }
    }
    return NULL;
}
bool audio_music_start(AudioSrc *src)
{
    audio_music_stop();
    cur_tag = next_tag; next_tag = 0;
    cur = *src; in_n = ipos = 0; frac = 0; cur_rate = 48000; step = 65536; src_end = false;
    played = 0; audio_gaps = 0; finished = false; primed = false; paused = false;
    for (int i = 0; i < NBUF; i++) if (!bufs[i]) bufs[i] = memalign(32, CHUNK);
    rd = wr = filled = 0; running = true; music_on = true;
    audio_init_once();
    thr_live = (LWP_CreateThread(&thr, decode_thread, NULL, NULL, 64 * 1024, 100) == 0);
    return thr_live;
}
void audio_music_stop(void)
{
    music_on = false;
    if (thr_live) { running = false; LWP_JoinThread(thr, NULL); thr_live = false; if (cur.close) cur.close(&cur); memset(&cur, 0, sizeof cur); }
    running = false;
}
void audio_music_pause(bool p) { paused = p; }
bool audio_music_seek(int ms, float frac)
{
    if (!music_on || !running || !thr_live || finished) return false;
    seek_frac = frac < 0 ? 0 : frac > 1 ? 1 : frac; seek_ms = ms < 0 ? 0 : ms;
    for (int i = 0; i < 400 && seek_ms >= 0 && running; i++) usleep(5000);
    return seek_ms < 0;
}
void audio_set_ms(int ms) { played = (u32)((u64)(ms < 0 ? 0 : ms) * 48); }
void audio_music_volume(int v) { vol = v < 0 ? 0 : v > 5 ? 5 : v; }
int audio_seconds(void) { return (int)(played / 48000); }
int audio_ms(void) { return (int)((u64)played * 1000 / 48000); }
bool audio_done(void) { return finished && filled == 0; }

/* ---- MP3 from a file (FFmpeg's mp3 decoder) ---- */
typedef struct { AVFormatContext *fc; AVCodecContext *cc; AVPacket *pk; AVFrame *fr; int si; long fsize; bool flushed; } Mp3;
static s16 clip16(float v) { v *= 32768.0f; return v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : (s16)v; }
static int mp3_decode(AudioSrc *s, s16 *out, int max, int *rate)
{
    Mp3 *m = s->ctx; (void)max;
    for (;;) {
        int r = avcodec_receive_frame(m->cc, m->fr);
        if (r == 0) {
            int n = m->fr->nb_samples; if (n > 1152) n = 1152;
            int ch = m->fr->ch_layout.nb_channels; enum AVSampleFormat f = (enum AVSampleFormat)m->fr->format;
            for (int i = 0; i < n; i++) {
                s16 l, rr;
                if (f == AV_SAMPLE_FMT_FLTP) { l = clip16(((float *)m->fr->extended_data[0])[i]); rr = ch > 1 ? clip16(((float *)m->fr->extended_data[1])[i]) : l; }
                else if (f == AV_SAMPLE_FMT_FLT) { l = clip16(((float *)m->fr->data[0])[i * ch]); rr = ch > 1 ? clip16(((float *)m->fr->data[0])[i * ch + 1]) : l; }
                else if (f == AV_SAMPLE_FMT_S16P) { l = ((s16 *)m->fr->extended_data[0])[i]; rr = ch > 1 ? ((s16 *)m->fr->extended_data[1])[i] : l; }
                else if (f == AV_SAMPLE_FMT_S16) { l = ((s16 *)m->fr->data[0])[i * ch]; rr = ch > 1 ? ((s16 *)m->fr->data[0])[i * ch + 1] : l; }
                else { l = rr = 0; }
                out[2 * i] = l; out[2 * i + 1] = rr;
            }
            *rate = m->fr->sample_rate; return n;
        }
        if (r != AVERROR(EAGAIN)) return 0;
        if (av_read_frame(m->fc, m->pk) < 0) { if (m->flushed) return 0; m->flushed = true; avcodec_send_packet(m->cc, NULL); continue; }
        if (m->pk->stream_index == m->si) avcodec_send_packet(m->cc, m->pk);
        av_packet_unref(m->pk);
    }
}
static bool mp3_seek(AudioSrc *s, int ms, float frac)
{
    Mp3 *m = s->ctx; (void)ms; if (!m || m->fsize < 4096) return false;
    long pos = (long)(frac * (float)m->fsize); if (pos < 0) pos = 0; if (pos > m->fsize - 2048) pos = m->fsize - 2048;
    if (av_seek_frame(m->fc, m->si, pos, AVSEEK_FLAG_BYTE) < 0) return false;
    avcodec_flush_buffers(m->cc); m->flushed = false; return true;
}
static void mp3_close(AudioSrc *s)
{
    Mp3 *m = s->ctx; if (!m) return;
    if (m->fr) av_frame_free(&m->fr); if (m->pk) av_packet_free(&m->pk); if (m->cc) avcodec_free_context(&m->cc); if (m->fc) avformat_close_input(&m->fc);
    free(m); s->ctx = NULL;
}
bool src_mp3_open(const char *path, AudioSrc *out)
{
    Mp3 *m = calloc(1, sizeof *m); if (!m) return false;
    char url[300]; snprintf(url, sizeof url, "file:%s", path);
    if (avformat_open_input(&m->fc, url, NULL, NULL) < 0) { free(m); return false; }
    if (avformat_find_stream_info(m->fc, NULL) < 0) { avformat_close_input(&m->fc); free(m); return false; }
    m->si = av_find_best_stream(m->fc, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    const AVCodec *c = m->si >= 0 ? avcodec_find_decoder(m->fc->streams[m->si]->codecpar->codec_id) : NULL;
    if (c) m->cc = avcodec_alloc_context3(c);
    if (!c || !m->cc || avcodec_parameters_to_context(m->cc, m->fc->streams[m->si]->codecpar) < 0 || avcodec_open2(m->cc, c, NULL) < 0) { mp3_close(&(AudioSrc){ .ctx = m }); return false; }
    m->pk = av_packet_alloc(); m->fr = av_frame_alloc();
    if (!m->pk || !m->fr) { mp3_close(&(AudioSrc){ .ctx = m }); return false; }
    m->fsize = m->fc->pb ? (long)avio_size(m->fc->pb) : 0;
    out->decode = mp3_decode; out->close = mp3_close; out->seek = mp3_seek; out->ctx = m; out->total_seconds = -1; return true;
}

/* ---- Ogg Vorbis from a file (Tremor, integer decoder) ---- */
typedef struct { FILE *f; OggVorbis_File vf; bool open; s16 mono[2400]; const u8 *mem; size_t len, pos; } Ogg;
static int ogg_decode(AudioSrc *s, s16 *out, int max, int *rate)
{
    Ogg *g = s->ctx; int bs; vorbis_info *vi = ov_info(&g->vf, -1); if (!vi) return 0;
    int ch = vi->channels; *rate = (int)vi->rate;
    int want = max > 1200 ? 1200 : max; /* frames */
    char *dst = (char *)(ch == 1 ? g->mono : out);
    long r = ov_read(&g->vf, dst, want * ch * 2, &bs);
    if (r == OV_HOLE) return -2; if (r <= 0) return 0;
    int frames = (int)(r / (ch * 2));
    if (ch == 1) for (int i = 0; i < frames; i++) { out[2 * i] = g->mono[i]; out[2 * i + 1] = g->mono[i]; }
    else if (ch > 2) { /* keep the first two channels */ s16 *src = (s16 *)dst; for (int i = 0; i < frames; i++) { out[2 * i] = src[i * ch]; out[2 * i + 1] = src[i * ch + 1]; } }
    return frames;
}
static bool ogg_seek(AudioSrc *s, int ms, float frac) { Ogg *g = s->ctx; (void)frac; return g && g->open && ov_time_seek(&g->vf, (ogg_int64_t)ms) == 0; }
static void ogg_close(AudioSrc *s) { Ogg *g = s->ctx; if (!g) return; if (g->open) ov_clear(&g->vf); else if (g->f) fclose(g->f); free(g); s->ctx = NULL; }
bool src_ogg_open(const char *path, AudioSrc *out)
{
    Ogg *g = calloc(1, sizeof *g); if (!g) return false;
    g->f = fopen(path, "rb"); if (!g->f) { free(g); return false; }
    if (ov_open(g->f, &g->vf, NULL, 0) < 0) { fclose(g->f); free(g); return false; }
    g->open = true; out->decode = ogg_decode; out->close = ogg_close; out->seek = ogg_seek; out->ctx = g;
    long ms = (long)ov_time_total(&g->vf, -1); out->total_seconds = ms > 0 ? (int)(ms / 1000) : -1; return true;
}

/* ---- Ogg Vorbis from a block of memory (background music: nothing is read from the SD card while it plays) ---- */
static size_t mem_read(void *p, size_t sz, size_t n, void *ds) { Ogg *g = ds; size_t want = sz * n, left = g->len - g->pos; if (want > left) want = left; memcpy(p, g->mem + g->pos, want); g->pos += want; return sz ? want / sz : 0; }
static int mem_seek(void *ds, ogg_int64_t off, int wh) { Ogg *g = ds; ogg_int64_t np = wh == SEEK_SET ? off : wh == SEEK_CUR ? (ogg_int64_t)g->pos + off : (ogg_int64_t)g->len + off; if (np < 0 || np > (ogg_int64_t)g->len) return -1; g->pos = (size_t)np; return 0; }
static int mem_close(void *ds) { (void)ds; return 0; }
static long mem_tell(void *ds) { Ogg *g = ds; return (long)g->pos; }
bool src_ogg_mem_open(const u8 *data, size_t len, AudioSrc *out)
{
    Ogg *g = calloc(1, sizeof *g); if (!g) return false;
    g->mem = data; g->len = len; ov_callbacks cb = { mem_read, mem_seek, mem_close, mem_tell };
    if (ov_open_callbacks(g, &g->vf, NULL, 0, cb) < 0) { free(g); return false; }
    g->open = true; out->decode = ogg_decode; out->close = ogg_close; out->seek = NULL; out->ctx = g; out->total_seconds = -1; return true;
}

/* MP3 length: Xing/Info or VBRI frame count when present, otherwise file size over the first frame's bitrate. */
int audio_mp3_seconds(const char *path)
{
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    fseek(f, 0, SEEK_END); long fsz = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char b[4096]; size_t n = fread(b, 1, sizeof b, f); long base = 0; int secs = 0;
    if (n >= 10 && !memcmp(b, "ID3", 3)) { base = 10 + ((b[6] & 127) << 21 | (b[7] & 127) << 14 | (b[8] & 127) << 7 | (b[9] & 127)); if (base < fsz) { fseek(f, base, SEEK_SET); n = fread(b, 1, sizeof b, f); } else n = 0; }
    for (size_t i = 0; i + 4 < n; i++) {
        if (b[i] != 0xFF || (b[i + 1] & 0xE0) != 0xE0) continue;
        int ver = (b[i + 1] >> 3) & 3, lay = (b[i + 1] >> 1) & 3, br = b[i + 2] >> 4, sr = (b[i + 2] >> 2) & 3, mono = ((b[i + 3] >> 6) & 3) == 3;
        if (ver == 1 || lay != 1 || br == 0 || br == 15 || sr == 3) continue;
        static const int br1[16] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 }, br2[16] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
        static const int rt[3] = { 44100, 48000, 32000 };
        int mpeg1 = ver == 3, rate = rt[sr] >> (mpeg1 ? 0 : (ver == 2 ? 1 : 2)), kbps = mpeg1 ? br1[br] : br2[br], spf = mpeg1 ? 1152 : 576;
        size_t xo = i + 4 + (mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17));
        if (xo + 12 <= n && (!memcmp(b + xo, "Xing", 4) || !memcmp(b + xo, "Info", 4)) && (b[xo + 7] & 1)) {
            unsigned long fr = (unsigned long)b[xo + 8] << 24 | b[xo + 9] << 16 | b[xo + 10] << 8 | b[xo + 11]; secs = (int)((double)fr * spf / rate); }
        else if (i + 36 + 18 <= n && !memcmp(b + i + 36, "VBRI", 4)) {
            unsigned long fr = (unsigned long)b[i + 36 + 14] << 24 | b[i + 36 + 15] << 16 | b[i + 36 + 16] << 8 | b[i + 36 + 17]; secs = (int)((double)fr * spf / rate); }
        else if (kbps > 0) secs = (int)((double)(fsz - base - (long)i) * 8.0 / (kbps * 1000.0));
        break;
    }
    fclose(f); return secs > 0 && secs < 86400 ? secs : 0;
}
