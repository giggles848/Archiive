/* Wii Remote, Classic Controller, Wii U Pro Controller and GameCube controller, read as one.
   Every button comes back as the Wii Remote button that does the same job, so the screens only check WPAD_BUTTON_*. */
#pragma once
#include <gccore.h>
#include <wiiuse/wpad.h>

typedef struct {
    u32 down, held;       /* WPAD_BUTTON_* bits */
    float x, y;           /* left stick, -1 to 1, up is negative */
    int scroll;           /* right stick: -1 up, 1 down, 0 nothing, repeating while held */
    bool used;            /* a Classic, Pro or GameCube controller was touched this frame */
} Pads;

void pads_init(void);     /* call after WPAD_Init */
void pads_read(Pads *p);
