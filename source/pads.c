#include "pads.h"
#include <math.h>
#include <string.h>

/* {button on the controller, Wii Remote button that does the same job} */
typedef struct { u32 from, to; } Map;

static const Map CLASSIC[] = {      /* the Pro Controller reports itself as a Classic Controller */
    { WPAD_CLASSIC_BUTTON_A, WPAD_BUTTON_A },        { WPAD_CLASSIC_BUTTON_B, WPAD_BUTTON_B },
    { WPAD_CLASSIC_BUTTON_X, WPAD_BUTTON_1 },        { WPAD_CLASSIC_BUTTON_Y, WPAD_BUTTON_2 },
    { WPAD_CLASSIC_BUTTON_PLUS, WPAD_BUTTON_PLUS },  { WPAD_CLASSIC_BUTTON_MINUS, WPAD_BUTTON_MINUS },
    { WPAD_CLASSIC_BUTTON_FULL_R, WPAD_BUTTON_PLUS },{ WPAD_CLASSIC_BUTTON_FULL_L, WPAD_BUTTON_MINUS },
    { WPAD_CLASSIC_BUTTON_ZR, WPAD_BUTTON_PLUS },    { WPAD_CLASSIC_BUTTON_ZL, WPAD_BUTTON_MINUS },
    { WPAD_CLASSIC_BUTTON_HOME, WPAD_BUTTON_HOME },
    { WPAD_CLASSIC_BUTTON_UP, WPAD_BUTTON_UP },      { WPAD_CLASSIC_BUTTON_DOWN, WPAD_BUTTON_DOWN },
    { WPAD_CLASSIC_BUTTON_LEFT, WPAD_BUTTON_LEFT },  { WPAD_CLASSIC_BUTTON_RIGHT, WPAD_BUTTON_RIGHT },
};
static const Map GAMECUBE[] = {     /* there is no HOME button on this one, so START opens the menu */
    { PAD_BUTTON_A, WPAD_BUTTON_A },      { PAD_BUTTON_B, WPAD_BUTTON_B },
    { PAD_BUTTON_X, WPAD_BUTTON_1 },      { PAD_BUTTON_Y, WPAD_BUTTON_2 },
    { PAD_TRIGGER_R, WPAD_BUTTON_PLUS },  { PAD_TRIGGER_L, WPAD_BUTTON_MINUS },
    { PAD_BUTTON_START, WPAD_BUTTON_HOME },
    { PAD_BUTTON_UP, WPAD_BUTTON_UP },    { PAD_BUTTON_DOWN, WPAD_BUTTON_DOWN },
    { PAD_BUTTON_LEFT, WPAD_BUTTON_LEFT },{ PAD_BUTTON_RIGHT, WPAD_BUTTON_RIGHT },
};
static int scroll_wait;             /* frames until a held right stick scrolls again */

static u32 translate(const Map *m, size_t n, u32 bits)
{
    u32 out = 0;
    for (size_t i = 0; i < n; i++) if (bits & m[i].from) out |= m[i].to;
    return out;
}
#define TRANSLATE(map, bits) translate(map, sizeof map / sizeof map[0], bits)

/* Stick position to -1..1, ignoring the small wobble around the middle. */
static float axis(int pos, int center, int reach)
{
    if (reach <= 0) return 0;
    float v = (float)(pos - center) / (float)reach, a = fabsf(v);
    if (a < 0.2f) return 0;
    a = (a - 0.2f) / 0.75f; if (a > 1) a = 1;
    return v < 0 ? -a : a;
}

/* Keeps whichever stick is pushed furthest, so a resting controller never cancels one in use. */
static void take(float *to, float v) { if (fabsf(v) > fabsf(*to)) *to = v; }

void pads_init(void) { PAD_Init(); }

void pads_read(Pads *p)
{
    memset(p, 0, sizeof *p);
    float scroll = 0;
    WPAD_ScanPads();
    u32 gc = PAD_ScanPads();
    for (int c = 0; c < WPAD_MAX_WIIMOTES; c++) {
        u32 type;
        if (WPAD_Probe(c, &type) != WPAD_ERR_NONE) continue;
        u32 down = WPAD_ButtonsDown(c), held = WPAD_ButtonsHeld(c);
        p->down |= down & 0xFFFF; p->held |= held & 0xFFFF;     /* the low half is the Wii Remote itself */
        if (type != WPAD_EXP_CLASSIC) continue;                 /* a Nunchuk uses the same high bits */
        down = TRANSLATE(CLASSIC, down); held = TRANSLATE(CLASSIC, held);
        p->down |= down; p->held |= held;
        WPADData *d = WPAD_Data(c);
        const struct joystick_t *l = &d->exp.classic.ljs, *r = &d->exp.classic.rjs;
        float x = axis(l->pos.x, l->center.x, l->max.x - l->center.x);
        float y = -axis(l->pos.y, l->center.y, l->max.y - l->center.y);
        float ry = -axis(r->pos.y, r->center.y, r->max.y - r->center.y);
        take(&p->x, x); take(&p->y, y); take(&scroll, ry);
        if (down || held || x || y || ry) p->used = true;
    }
    for (int c = 0; c < PAD_CHANMAX; c++) {
        if (!(gc & (1u << c))) continue;
        u32 down = TRANSLATE(GAMECUBE, PAD_ButtonsDown(c)), held = TRANSLATE(GAMECUBE, PAD_ButtonsHeld(c));
        float x = axis(PAD_StickX(c), 0, 72), y = -axis(PAD_StickY(c), 0, 72), ry = -axis(PAD_SubStickY(c), 0, 60);
        p->down |= down; p->held |= held;
        take(&p->x, x); take(&p->y, y); take(&scroll, ry);
        if (down || held || x || y || ry) p->used = true;
    }
    /* The right stick scrolls long text: one step, then repeats while it is held. */
    if (scroll == 0) scroll_wait = 0;
    else if (scroll_wait > 0) scroll_wait--;
    else { p->scroll = scroll < 0 ? -1 : 1; p->down |= scroll < 0 ? WPAD_BUTTON_UP : WPAD_BUTTON_DOWN; scroll_wait = 6; }
}
