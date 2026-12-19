#ifndef AUDIO_H
#define AUDIO_H
#include <stdbool.h>
#include <stddef.h>
#include <gctypes.h>
/* One 48 kHz stereo output (AI DMA). Music comes from a pluggable decoder; click sounds are mixed on top. */
typedef struct AudioSrc {
    /* Fill out[] with up to max stereo frames (L,R,L,R...). Return frames made, 0 = end, -1 = error, -2 = nothing yet (try again). *rate = sample rate of those frames. */
    int  (*decode)(struct AudioSrc *s, s16 *out, int max, int *rate);
    void (*close)(struct AudioSrc *s);
    void *ctx;
    int  total_seconds;            /* -1 if unknown */
    bool (*seek)(struct AudioSrc *s, int ms, float frac);   /* optional: jump to ms (frac = same spot as 0..1 of the file) */
} AudioSrc;
void audio_init_once(void);
void audio_play_pcm(const s16 *mono_be, u32 frames, int pitch_permille);   /* one-shot click sound */
bool audio_music_start(AudioSrc *src);        /* takes ownership; closed by audio_music_stop */
void audio_music_stop(void);
void audio_music_pause(bool p);
void audio_music_volume(int v0_5);
int  audio_seconds(void);                     /* seconds actually played */
int  audio_ms(void);                          /* same, in milliseconds (about 40 ms steps) */
bool audio_done(void);
int  audio_mp3_seconds(const char *path);          /* length of an MP3 file in seconds, 0 if unknown */
bool audio_music_seek(int ms, float frac);    /* jump inside what is playing; waits until done, false if it cannot */
void audio_set_ms(int ms);                    /* correct the position shown after a jump */
void audio_tag_next(int t);            /* label the next audio_music_start (1 = background music) */
int audio_cur_tag(void);               /* label of what is playing now, 0 if none or not labeled */
extern volatile int audio_gaps, audio_peak;               /* times the player ran out of decoded audio */
/* decoders; all stream from a file on the SD card */
bool src_mp3_open(const char *path, AudioSrc *out);
bool src_ogg_open(const char *path, AudioSrc *out);
bool src_ogg_mem_open(const u8 *data, size_t len, AudioSrc *out);
#endif
