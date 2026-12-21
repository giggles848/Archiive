#include <stdlib.h>
#include <gccore.h>
#include "assets.h"
#include "audio.h"
#include "sfx.h"

typedef struct { const unsigned char *d; unsigned n; } Clip;
static Clip clips[5][6];
static int nclip[5] = { 3, 3, 3, 3, 6 };
static int last[5];
static bool on = true, ready;

void sfx_init(void)
{
    clips[0][0] = (Clip){ sfx_select_1_raw, sfx_select_1_raw_size };
    clips[0][1] = (Clip){ sfx_select_2_raw, sfx_select_2_raw_size };
    clips[0][2] = (Clip){ sfx_select_3_raw, sfx_select_3_raw_size };
    clips[1][0] = (Clip){ sfx_page_1_raw, sfx_page_1_raw_size };
    clips[1][1] = (Clip){ sfx_page_2_raw, sfx_page_2_raw_size };
    clips[1][2] = (Clip){ sfx_page_3_raw, sfx_page_3_raw_size };
    clips[2][0] = (Clip){ sfx_back_1_raw, sfx_back_1_raw_size };
    clips[2][1] = (Clip){ sfx_back_2_raw, sfx_back_2_raw_size };
    clips[2][2] = (Clip){ sfx_back_3_raw, sfx_back_3_raw_size };
    clips[3][0] = (Clip){ sfx_toggle_1_raw, sfx_toggle_1_raw_size };
    clips[3][1] = (Clip){ sfx_toggle_2_raw, sfx_toggle_2_raw_size };
    clips[3][2] = (Clip){ sfx_toggle_3_raw, sfx_toggle_3_raw_size };
    clips[4][0] = (Clip){ sfx_key_1_raw, sfx_key_1_raw_size };
    clips[4][1] = (Clip){ sfx_key_2_raw, sfx_key_2_raw_size };
    clips[4][2] = (Clip){ sfx_key_3_raw, sfx_key_3_raw_size };
    clips[4][3] = (Clip){ sfx_key_4_raw, sfx_key_4_raw_size };
    clips[4][4] = (Clip){ sfx_key_5_raw, sfx_key_5_raw_size };
    clips[4][5] = (Clip){ sfx_key_6_raw, sfx_key_6_raw_size };
    audio_init_once();
    ready = true;
}

void sfx_enable(bool v) { on = v; }

void sfx_play(int kind)
{
    if (!on || !ready || kind < 0 || kind > 4) return;
    int n = nclip[kind], t = rand() % n;
    if (t == last[kind]) t = (t + 1 + rand() % (n - 1)) % n;       /* never the same take twice in a row */
    last[kind] = t;
    int pitch = 1000 + ((rand() % 61) - 30);                 /* up to 3 percent pitch drift */
    audio_play_pcm((const s16 *)clips[kind][t].d, clips[kind][t].n / 2, pitch);
}
