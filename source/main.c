#define _GNU_SOURCE 1
/* Archiive: browse Internet Archive on a Wii. Not affiliated with Internet Archive. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <stdarg.h>
#include <unistd.h>
#include <grrlib.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <wiiuse/wpad.h>
#include <ogc/conf.h>
#include <ogc/system.h>
#include <ogc/lwp_watchdog.h>
#include <jansson.h>
#include <fat.h>
#include <sys/stat.h>
#include "assets.h"
#include "selfupdate.h"
#include "audio.h"
#include "pads.h"
#include "sfx.h"
#include "net.h"
#include "store.h"
#include "image.h"
#include "video.h"
#include "qrcodegen.h"
#include <dirent.h>
#include <ctype.h>
#include <wiikeyboard/keyboard.h>

#define RGB(r, g, b) RGBA(r, g, b, 255)
/* Colors follow the Light/Dark setting. WHITE means "main text color": white in dark mode, near black in light mode. */
static u32 C_BG, C_PANEL, C_PANEL2, C_TX, C_MUTED, C_LINE, C_HI;
#define BGC    C_BG
#define PANEL  C_PANEL
#define PANEL2 C_PANEL2
#define WHITE  C_TX
#define MUTED  C_MUTED
#define LINEC  C_LINE
#define HI     C_HI
#define PURE   RGB(255, 255, 255)
#define HDBAR  RGB(26, 26, 26)
static void apply_theme(void)
{
    if (set_dark) { C_BG = RGB(58, 60, 66); C_PANEL = RGB(72, 75, 82); C_PANEL2 = RGB(84, 88, 96); C_TX = RGB(255, 255, 255); C_MUTED = RGB(190, 195, 205); C_LINE = RGB(110, 114, 124); C_HI = RGB(255, 255, 255); }
    else { C_BG = RGB(255, 255, 255); C_PANEL = RGB(240, 240, 240); C_PANEL2 = RGB(222, 222, 222); C_TX = RGB(27, 27, 27); C_MUTED = RGB(85, 85, 85); C_LINE = RGB(190, 190, 190); C_HI = RGB(28, 95, 158); }
}

static float W = 640, OFX = 0;
static float LM = 32, RM = 608, CX = 320;
#define CWD (RM - LM)
static float mx = 0, my = 0;

static int pad_x(void) { return set_padx >= 0 ? set_padx : 0; }
static int pad_y(void) { return set_pady >= 0 ? set_pady : 0; }
static void fit_apply(int px, int py) { mx = W * px / 100.0f; my = 480.0f * py / 100.0f; }
static void apply_view(void)
{
    Mtx44 p;
    guOrtho(p, -my, 480 + my, -mx, W + mx, 0, 1000);
    GX_LoadProjectionMtx(p, GX_ORTHOGRAPHIC);
}

/* ------------------------------------------------------------------ text */
enum { F_BLACK, F_BOLD, F_SEMI };
static FT_Library ft;
static FT_Face faces[3];
static int cur_face = -1, cur_size = -1;

static void set_face(int f, int sz)
{
    if (f != cur_face || sz != cur_size) { FT_Set_Pixel_Sizes(faces[f], 0, sz); cur_face = f; cur_size = sz; }
}

/* Loading and rendering a glyph through FreeType is slow on the Wii (tens of microseconds or more each),
   so every glyph is loaded once per font and size and then kept. Text is built from these saved copies. */
typedef struct { unsigned char *bm; short w, h, left, top, adv; } Glyph;
#define GSZ 40
static Glyph gcache[3][GSZ][128];
static bool gdone[3][GSZ][128];

static const Glyph *get_glyph(int f, int sz, unsigned char ch)
{
    static Glyph tmp;                                  /* for anything outside the cache */
    bool cacheable = sz < GSZ && ch < 128;
    if (cacheable && gdone[f][sz][ch]) return &gcache[f][sz][ch];
    Glyph *g = cacheable ? &gcache[f][sz][ch] : &tmp;
    memset(g, 0, sizeof *g);
    set_face(f, sz);
    if (!FT_Load_Char(faces[f], ch, FT_LOAD_RENDER)) {
        FT_GlyphSlot sl = faces[f]->glyph;
        g->adv = sl->advance.x >> 6; g->w = sl->bitmap.width; g->h = sl->bitmap.rows;
        g->left = sl->bitmap_left; g->top = sl->bitmap_top;
        if (g->w && g->h) {
            g->bm = malloc((size_t)g->w * g->h);
            if (g->bm) for (int r = 0; r < g->h; r++) memcpy(g->bm + r * g->w, sl->bitmap.buffer + r * sl->bitmap.pitch, g->w);
        }
    }
    if (cacheable) gdone[f][sz][ch] = true;
    return g;
}

/* Text widths are remembered too, by (font, size, text). */
typedef struct { unsigned long long key; short w; } WEnt;
static WEnt wcache[2048];

static float tw(int f, int sz, const char *s)
{
    unsigned long long k = 1469598103934665603ULL ^ (unsigned)(f * 131 + sz);
    for (const char *p = s; *p; p++) { k ^= (unsigned char)*p; k *= 1099511628211ULL; }
    if (!k) k = 1;
    WEnt *e = &wcache[(k >> 7) & 2047];
    if (e->key == k) return e->w;
    int w = 0;
    for (const char *p = s; *p; p++) w += get_glyph(f, sz, (unsigned char)*p)->adv;
    e->key = k; e->w = (short)w;
    return w;
}

static void fit(char *out, size_t cap, int f, int sz, const char *s, float maxw)
{
    snprintf(out, cap, "%s", s);
    if (tw(f, sz, out) <= maxw) return;
    size_t n = strlen(out);
    while (n > 1) {
        n--;
        char t[96]; snprintf(t, sizeof t, "%.*s...", (int)n, s);
        if (tw(f, sz, t) <= maxw) { snprintf(out, cap, "%s", t); return; }
    }
}

typedef struct { u32 hash; u8 f, sz; char *s; GRRLIB_texImg *tex; int w, h, asc; } TEnt;
#define MAXT 420
static TEnt tcache[MAXT];
static int ntc = 0;

static u32 hash_str(const char *s, int f, int sz)
{
    u32 h = 2166136261u ^ (f * 131 + sz);
    while (*s) { h ^= (unsigned char)*s++; h *= 16777619u; }
    return h;
}

static void tcache_purge(void)
{
    for (int i = 0; i < ntc; i++) { GRRLIB_FreeTexture(tcache[i].tex); free(tcache[i].s); }
    ntc = 0;
}

static TEnt *tget(int f, int sz, const char *s)
{
    u32 h = hash_str(s, f, sz);
    for (int i = 0; i < ntc; i++)
        if (tcache[i].hash == h && tcache[i].f == f && tcache[i].sz == sz && !strcmp(tcache[i].s, s)) return &tcache[i];
    if (ntc >= MAXT) return NULL;

    set_face(f, sz);
    FT_Face face = faces[f];
    int asc = (face->size->metrics.ascender + 63) >> 6;
    int desc = (-face->size->metrics.descender + 63) >> 6;
    int width = (int)tw(f, sz, s) + 4;
    int bw = (width + 3) & ~3, bh = ((asc + desc + 2) + 3) & ~3;
    GRRLIB_texImg *t = GRRLIB_CreateEmptyTexture(bw, bh);
    if (!t) return NULL;
    for (int y = 0; y < bh; y++) for (int x = 0; x < bw; x++) GRRLIB_SetPixelTotexImg(x, y, t, 0xFFFFFF00);
    int pen = 1;
    for (const char *p = s; *p; p++) {
        const Glyph *g = get_glyph(f, sz, (unsigned char)*p);
        int gx = pen + g->left, gy = asc - g->top;
        for (int r = 0; r < g->h; r++)
            for (int c = 0; c < g->w; c++) {
                int px = gx + c, py = gy + r;
                if (px < 0 || py < 0 || px >= bw || py >= bh) continue;
                unsigned a = g->bm[r * g->w + c];
                if (a) GRRLIB_SetPixelTotexImg(px, py, t, 0xFFFFFF00 | a);
            }
        pen += g->adv;
    }
    GRRLIB_FlushTex(t);
    TEnt *e = &tcache[ntc++];
    e->hash = h; e->f = f; e->sz = sz; e->s = strdup(s); e->tex = t; e->w = pen; e->h = asc + desc; e->asc = asc;
    return e;
}

/* ------------------------------------------------------------------ drawing helpers */

static inline float X(float x) { return x + OFX; }
static void rect(float x, float y, float w, float h, u32 c) { GRRLIB_Rectangle(X(x), y, w, h, c, true); }

/* GRRLIB_Circle calls sincos for every vertex, which is far too slow for dozens of rounded boxes per frame.
   This version uses a precomputed table and a short triangle fan. */
static void circ(float cx, float cy, float r, u32 c)
{
    enum { SEG = 20 };
    static float ct[SEG + 1], st[SEG + 1];
    static bool init = false;
    if (!init) { for (int i = 0; i <= SEG; i++) { ct[i] = cosf(i * 2 * (float)M_PI / SEG); st[i] = sinf(i * 2 * (float)M_PI / SEG); } init = true; }
    guVector v[SEG + 2]; u32 col[SEG + 2];
    float x0 = X(cx);
    v[0].x = x0; v[0].y = cy; v[0].z = 0; col[0] = c;
    for (int i = 0; i <= SEG; i++) { v[i + 1].x = x0 + r * ct[i]; v[i + 1].y = cy + r * st[i]; v[i + 1].z = 0; col[i + 1] = c; }
    GRRLIB_NGoneFilled(v, col, SEG + 2);
}

/* A rounded box is one polygon (one draw call) instead of three rectangles and four circles. */
static void rrect(float x, float y, float w, float h, float r, u32 c)
{
    enum { ARC = 6 };                               /* points per corner */
    static float ct[ARC], st[ARC];
    static bool init = false;
    if (!init) { for (int i = 0; i < ARC; i++) { float a = (float)M_PI / 2 * i / (ARC - 1); ct[i] = cosf(a); st[i] = sinf(a); } init = true; }
    if (r > h / 2) r = h / 2;
    if (r > w / 2) r = w / 2;
    float x0 = X(x), x1 = X(x + w), y0 = y, y1 = y + h;
    if (r < 1) { GRRLIB_Rectangle(x0, y0, w, h, c, true); return; }
    guVector v[4 * ARC + 2]; u32 col[4 * ARC + 2];
    int n = 0;
    v[n].x = (x0 + x1) / 2; v[n].y = (y0 + y1) / 2; v[n].z = 0; col[n++] = c;
    /* corners in order: top left, top right, bottom right, bottom left; each arc sweeps a quarter turn */
    const float cx[4] = { x0 + r, x1 - r, x1 - r, x0 + r }, cy[4] = { y0 + r, y0 + r, y1 - r, y1 - r };
    const int sx[4] = { -1, 1, 1, -1 }, sy[4] = { -1, -1, 1, 1 };
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < ARC; i++) {
            /* even corners run from the horizontal edge to the vertical edge, odd corners the other way round */
            float px_ = (k & 1) ? st[i] : ct[i], py_ = (k & 1) ? ct[i] : st[i];
            v[n].x = cx[k] + sx[k] * r * px_; v[n].y = cy[k] + sy[k] * r * py_; v[n].z = 0; col[n++] = c;
        }
    v[n] = v[1]; col[n++] = c;
    GRRLIB_NGoneFilled(v, col, n);
}

static void rrect_o(float x, float y, float w, float h, float r, float b, u32 outc, u32 inc)
{
    rrect(x, y, w, h, r, outc);
    rrect(x + b, y + b, w - 2 * b, h - 2 * b, r > b ? r - b : 0, inc);
}

static void icon(GRRLIB_texImg *t, float cx, float cy, float size, u32 col)
{
    float s = size / 64.0f;
    GRRLIB_DrawImg(floorf(X(cx) - size / 2), floorf(cy - size / 2), t, 0, s, s, col);
}

static void text(int f, int sz, const char *s, float x, float y, u32 col, const char *anchor)
{
    if (!s[0]) return;
    TEnt *e = tget(f, sz, s);
    if (!e) return;
    float dx = x, dy = y;
    if (anchor[0] == 'm') dx -= e->w / 2.0f; else if (anchor[0] == 'r') dx -= e->w;
    if (anchor[1] == 'm') dy -= e->h / 2.0f; else if (anchor[1] == 's') dy -= e->asc;
    GRRLIB_DrawImg(floorf(X(dx) - 1), floorf(dy), e->tex, 0, 1, 1, col);
}

/* ------------------------------------------------------------------ input */
static float px = 320, py = 240;           /* pointer, content space */
static bool pad_has_pointer; static float pad_ir_x, pad_ir_y, stick_x, stick_y; static int stick_scroll;
static float pang = 0;                     /* hand tilt in degrees: follows how far the Wii Remote is rolled */
static bool pvalid = false;
static u32 pressed = 0, held = 0;
static bool clickA = false;

/* Every widget that tests the pointer is remembered for one frame, so the arrow keys can jump the pointer to the next widget. */
typedef struct { float x, y, w, h; } Rect;
static Rect reg[2][160]; static int reg_n[2], reg_base[2], reg_cur;
static bool kbd_nav_on; static float nav_ir_x, nav_ir_y, last_ir_x, last_ir_y; static bool last_ir_ok;
static bool hit(float x, float y, float w, float h)
{
    Rect *r = reg[reg_cur]; int n = reg_n[reg_cur];
    if (w < 700 || h < 300) { if (!(n && r[n - 1].x == x && r[n - 1].y == y && r[n - 1].w == w && r[n - 1].h == h) && n < 160) { r[n].x = x; r[n].y = y; r[n].w = w; r[n].h = h; reg_n[reg_cur] = n + 1; } }
    return pvalid && px >= x && px < x + w && py >= y && py < y + h;
}
static int sfx_kind = -1;                  /* sound chosen this frame; played once at the end of the frame */
static bool sfx_explicit = false;
static void sfx_note(int kind) { sfx_kind = kind; sfx_explicit = true; }
static bool click(float x, float y, float w, float h)
{
    if (!(clickA && hit(x, y, w, h))) return false;
    if (!sfx_explicit) sfx_kind = SFX_SELECT;
    return true;
}

/* USB keyboard (libwiikeyboard). Arrow keys act like the D-pad and typed characters go to the text screen; Esc, Page Up/Down, Space and / are handled in kbd_apply. */
static bool kbd_on, kbd_seen, kbd_new; static u16 kq[24];
/* Keys that are down (or were just tapped) are remembered so the on-screen keyboard can light the same key. */
typedef struct { u8 code; u16 sym; int t; bool down; } LitKey;
static LitKey lit_keys[8]; static u16 kbd_mods; static bool shift_l, shift_r;   /* shift keys are HID codes 225 and 229 */
static void lit_age(void) { for (int i = 0; i < 8; i++) if (lit_keys[i].sym && !lit_keys[i].down && --lit_keys[i].t <= 0) lit_keys[i].sym = 0; }
static void lit_event(const keyboard_event *e, bool dn)
{
    int free_i = -1;
    for (int i = 0; i < 8; i++) {
        if (lit_keys[i].sym && lit_keys[i].code == e->keycode) { if (dn) { lit_keys[i].sym = e->symbol; lit_keys[i].t = 8; lit_keys[i].down = true; } else { lit_keys[i].down = false; if (lit_keys[i].t < 6) lit_keys[i].t = 6; } return; }
        if (!lit_keys[i].sym && free_i < 0) free_i = i;
    }
    if (dn && free_i >= 0 && e->symbol) { lit_keys[free_i].code = e->keycode; lit_keys[free_i].sym = e->symbol; lit_keys[free_i].t = 8; lit_keys[free_i].down = true; }
}
static bool kbd_lit_sym(u16 a, u16 b) { for (int i = 0; i < 8; i++) if (lit_keys[i].sym && (lit_keys[i].sym == a || (b && lit_keys[i].sym == b))) return true; return false; }
static bool kbd_lit_ch(char c)
{
    for (int i = 0; i < 8; i++) { u16 y = lit_keys[i].sym; if (!y || y > 126) continue; if (tolower((int)y) == tolower((int)(unsigned char)c)) return true; }
    return false;
}
static bool kbd_shift_down(void) { return shift_l || shift_r || (kbd_mods & (MOD_SHIFT_L | MOD_SHIFT_R | MOD_SHIFTLOCK | MOD_CAPSLOCK)) || kbd_lit_sym(KS_Shift_L, KS_Shift_R); }
 static int kq_n; static u32 kbd_press, kbd_hold; static u8 arrow_code[4];
static const u32 ARROW_BTN[4] = { WPAD_BUTTON_UP, WPAD_BUTTON_DOWN, WPAD_BUTTON_LEFT, WPAD_BUTTON_RIGHT };
static const u16 ARROW_SYM[4] = { KS_Up, KS_Down, KS_Left, KS_Right };
static void kbd_poll(void)
{
    kbd_press = 0; kq_n = 0;
    lit_age();
    if (!kbd_on) return;
    keyboard_event ke;
    for (int n = 0; n < 32 && KEYBOARD_GetEvent(&ke); n++) {
        if (ke.type == KEYBOARD_CONNECTED) { kbd_seen = true; kbd_new = true; continue; }
        if (ke.type == KEYBOARD_DISCONNECTED) { kbd_hold = 0; kbd_mods = 0; shift_l = shift_r = false; memset(lit_keys, 0, sizeof lit_keys); continue; }
        bool dn = ke.type == KEYBOARD_PRESSED;
        kbd_mods = ke.modifiers; lit_event(&ke, dn);
        if (ke.keycode == 225) shift_l = dn; else if (ke.keycode == 229) shift_r = dn;
        for (int i = 0; i < 4; i++) {
            if (dn && ke.symbol == ARROW_SYM[i]) { arrow_code[i] = ke.keycode; kbd_hold |= ARROW_BTN[i]; kbd_press |= ARROW_BTN[i]; }
            else if (!dn && (kbd_hold & ARROW_BTN[i]) && ke.keycode == arrow_code[i]) kbd_hold &= ~ARROW_BTN[i];
        }
        if (!dn || !ke.symbol || (ke.modifiers & (MOD_CONTROL_L | MOD_CONTROL_R)) || kq_n >= (int)(sizeof kq / sizeof kq[0])) continue;
        kq[kq_n++] = ke.symbol;
    }
}

static void read_input(void)
{
    reg_cur ^= 1; reg_n[reg_cur] = 0; reg_base[reg_cur] = 0;
    Pads pad;
    pads_read(&pad);
    pressed = pad.down;
    held = pad.held;
    stick_x = pad.x; stick_y = pad.y; stick_scroll = pad.scroll;
    kbd_poll();
    clickA = (pressed & WPAD_BUTTON_A) != 0;
    ir_t ir;
    memset(&ir, 0, sizeof ir);
    for (int c = 0; c < WPAD_MAX_WIIMOTES && !ir.valid; c++) WPAD_IR(c, &ir);     /* any remote can point */
    last_ir_ok = ir.valid; if (ir.valid) { last_ir_x = ir.x; last_ir_y = ir.y; }
    /* A controller with sticks takes the pointer over until a pointing Wii Remote is moved again. */
    if (pad.used) {
        if (!pad_has_pointer) { pad_ir_x = ir.valid ? ir.x : -9999; pad_ir_y = ir.valid ? ir.y : -9999; }
        pad_has_pointer = true;
        if (pad.x || pad.y) kbd_nav_on = false;
    }
    if (pad_has_pointer && ir.valid && fabsf(ir.x - pad_ir_x) + fabsf(ir.y - pad_ir_y) > 24) pad_has_pointer = false;
    if (ir.valid && !pad_has_pointer) {
        float l = -mx, r = W + mx, t = -my, b = 480 + my;
        if (kbd_nav_on && fabsf(ir.x - nav_ir_x) + fabsf(ir.y - nav_ir_y) > 24) kbd_nav_on = false;   /* the Wii Remote moved, so it takes the pointer back */
        if (!kbd_nav_on) {
        px = l + ir.x / 640.0f * (r - l) - OFX;
        py = t + ir.y / 480.0f * (b - t);
        }
        float a = ir.angle; if (a > 180) a -= 360; if (a < -180) a += 360;          /* the angle is jittery, so ease toward it */
        float d = a - pang; if (d > 180) d -= 360; if (d < -180) d += 360;
        pang += d * 0.3f; if (pang > 90) pang = 90; if (pang < -90) pang = -90;
        pvalid = true;
    } else {
        pang *= 0.8f;
        /* no pointer: D-pad drives a virtual one */
        if (held & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN)) kbd_nav_on = false;
        if (held & WPAD_BUTTON_LEFT)  px -= 6;
        if (held & WPAD_BUTTON_RIGHT) px += 6;
        if (held & WPAD_BUTTON_UP)    py -= 6;
        if (held & WPAD_BUTTON_DOWN)  py += 6;
        px += pad.x * fabsf(pad.x) * 10;          /* squared, so small tilts give fine control */
        py += pad.y * fabsf(pad.y) * 10;
        px = px < 0 ? 0 : px > W ? W : px;
        py = py < 0 ? 0 : py > 480 ? 480 : py;
        pvalid = true;
    }
}


/* ------------------------------------------------------------------ icons */
enum { I_MUSIC, I_FILM, I_IMAGE, I_BOOK, I_STAR, I_HIST, I_GEAR, I_USER, I_DOWN, I_SEARCH, I_BACK, I_WARN, I_WIFI, I_CLOUD, I_HOUR, I_SHIELD,
       I_LOCK, I_NO, I_KEY, I_PLAY, I_PAUSE, I_PREV, I_NEXT, I_SPK, I_BKSP, I_SHIFT, I_X, I_OK, I_SPIN, I_HOUSE, I_TRASH, I_UPLOAD, I_CHAT, I_FILE, I_INFO, I_FOLDER,
       I_WAVE, I_TVS, I_CAMERA, I_BOOKS, I_RADIO, I_VINYL, I_CASSETTE, I_MICST, I_HEAD, I_FEATHER, I_NEWS, I_CHALK, I_TRANS, I_CHURCH, I_FIRE, I_ALL, I_SLATE, I_REEL, I_SMILEY, I_GRAD,
       I_BALL, I_PALETTE, I_GAME, I_ROCKET, I_APERT, I_FLAG, I_BKMARK, I_BANK, I_NEWSCL, I_WRENCH, I_GLOBE, I_LEAF, I_ARTICLE, I_SUN, I_MOON, I_FLOPPY, I_GUITAR, I_DB, I_FOLDERS, I_BROWSER, I_MORE, I_DESKTOP, I_DISC, I_JOY, I_COUNT };
static GRRLIB_texImg *IC[I_COUNT], *T_logo300, *T_logo118, *T_cursor;
static GRRLIB_texImg *ld(const unsigned char *d) { return GRRLIB_LoadTexturePNG(d); }
static void icon_c(int i, float cx, float cy, float size, u32 col)
{
    float s = size / 64.0f;
    if (!IC[i]) return;
    if (set_dark) { u32 r = col >> 24, a = col & 255; if (r >= 128) col = RGBA(255, 255, 255, a * r / 255); }   /* light tints: white with less opacity, so they never go dark */
    GRRLIB_DrawImg(floorf(X(cx) - size / 2), floorf(cy - size / 2), IC[i], 0, s, s, col);
}

/* ------------------------------------------------------------------ text helpers */
static const char *SANITIZE_NOTE = "";
static void ascii_fold(const char *in, char *out, size_t n)
{
    static const char L1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    size_t o = 0; const unsigned char *p = (const unsigned char *)in; int intag = 0;
    while (*p && o + 4 < n) {
        unsigned cp; int len;
        if (*p < 0x80) { cp = *p; len = 1; }
        else if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) { cp = ((*p & 0x1F) << 6) | (p[1] & 0x3F); len = 2; }
        else if ((*p & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) { cp = ((*p & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); len = 3; }
        else if ((*p & 0xF8) == 0xF0) { cp = 0xFFFF; len = 4; }
        else { cp = 0xFFFF; len = 1; }
        for (int i = 1; i < len; i++) if (!p[i]) { len = i; break; }
        p += len;
        if (cp == '<') { intag = 1; continue; } if (cp == '>' && intag) { intag = 0; if (o && out[o - 1] != ' ') out[o++] = ' '; continue; } if (intag) continue;
        char c;
        if (cp == '\n' || cp == '\r' || cp == '\t') c = ' ';
        else if (cp >= 32 && cp < 127) c = (char)cp;
        else if (cp >= 0xC0 && cp <= 0xFF) c = L1[cp - 0xC0];
        else if (cp == 0x2018 || cp == 0x2019) c = '\'';
        else if (cp == 0x201C || cp == 0x201D) c = '"';
        else if (cp == 0x2013 || cp == 0x2014) c = '-';
        else c = '?';
        if ((c == '?' && o && out[o - 1] == '?') || (c == ' ' && (!o || out[o - 1] == ' '))) continue;
        out[o++] = c;
    }
    out[o] = 0;
}

static int wrap_lines(char lines[][80], int maxl, int f, int sz, const char *s, float maxw)
{
    int n = 0; char cur[80] = ""; char word[80];
    const char *p = s;
    while (*p && n < maxl) {
        int k = 0; while (*p && *p != ' ' && k < 78) word[k++] = *p++; word[k] = 0; while (*p == ' ') p++;
        char t[160]; snprintf(t, sizeof t, "%s%s%s", cur, cur[0] ? " " : "", word);
        if (!cur[0] || (tw(f, sz, t) <= maxw && strlen(t) < 79)) snprintf(cur, sizeof cur, "%s", t);
        else { snprintf(lines[n++], 80, "%s", cur); snprintf(cur, sizeof cur, "%s", word); }
    }
    if (cur[0] && n < maxl) snprintf(lines[n++], 80, "%s", cur);
    return n;
}

/* ------------------------------------------------------------------ widgets */
static void screen_fill(u32 c) { GRRLIB_Rectangle(-mx - 4, -my - 4, W + 2 * mx + 8, 480 + 2 * my + 8, c, true); }
/* Button hints: the words A, B, +, -, Up, Down, Left, Right and D-pad are drawn as the real Wii Remote button pictures
   (Xelu's free controller prompts, CC0), the rest stays as text. */
enum { G_A, G_B, G_PLUS, G_MINUS, G_HOME, G_DPAD, G_UP, G_DOWN, G_LEFT, G_RIGHT, G_COUNT };
static GRRLIB_texImg *WG[G_COUNT], *WGL[G_COUNT];
static int glyph_word(const char *w)
{
    static const struct { const char *n; int g; } M[] = { { "A", G_A }, { "B", G_B }, { "+", G_PLUS }, { "-", G_MINUS }, { "Up", G_UP }, { "Down", G_DOWN }, { "Left", G_LEFT }, { "Right", G_RIGHT }, { "D-pad", G_DPAD }, { "Arrow", G_DPAD } };
    char b[12]; size_t n = strlen(w); if (n >= sizeof b) return -1; memcpy(b, w, n + 1); if (n > 1 && b[n - 1] == ':') b[n - 1] = 0;
    for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) if (!strcmp(b, M[i].n)) return M[i].g;
    return -1;
}
static void keyrun(const char *l, float x, float y, int sz, u32 col, bool darkbg, const char *anchor)
{
    struct { int g; char t[96]; float w, gap; } sg[28]; int n = 0; float gs = (float)sz + 10;
    const char *p = l;
    while (*p && n < 27) {
        int sp = 0; while (*p == ' ') { sp++; p++; } if (!*p) break;
        char wd[40]; int k = 0; while (*p && *p != ' ' && k < 39) wd[k++] = *p++; wd[k] = 0;
        int g = glyph_word(wd);
        if (g >= 0) { sg[n].g = g; sg[n].t[0] = 0; sg[n].w = gs; sg[n].gap = n ? (sp >= 2 ? 24.0f : 7.0f) : 0; n++; }
        else if (n && sg[n - 1].g < 0 && sp < 2) { size_t cl = strlen(sg[n - 1].t); snprintf(sg[n - 1].t + cl, sizeof sg[0].t - cl, " %s", wd); }
        else { sg[n].g = -1; snprintf(sg[n].t, sizeof sg[0].t, "%s", wd); sg[n].gap = n ? (sp >= 2 ? 24.0f : 7.0f) : 0; n++; }
    }
    float tot = 0; for (int i = 0; i < n; i++) { if (sg[i].g < 0) sg[i].w = tw(F_SEMI, sz, sg[i].t); tot += sg[i].w + sg[i].gap; }
    float cx = anchor[0] == 'r' ? x - tot : anchor[0] == 'm' ? x - tot / 2 : x;
    for (int i = 0; i < n; i++) {
        cx += sg[i].gap;
        if (sg[i].g >= 0) { GRRLIB_texImg *gt = (darkbg || set_dark) ? WG[sg[i].g] : WGL[sg[i].g]; if (gt) GRRLIB_DrawImg(floorf(X(cx)), floorf(y - gs / 2), gt, 0, gs / 48.0f, gs / 48.0f, RGB(255, 255, 255)); }
        else text(F_SEMI, sz, sg[i].t, cx, y, col, "lm");
        cx += sg[i].w;
    }
}
static void hint(const char *l) { keyrun(l, CX, 448, 14, MUTED, false, "mm"); }

static bool btn_lit;                       /* set just before a btn() call to draw it pressed (a typed key on the keyboard screen) */
static bool btn(float x, float y, float w, float h, const char *label, int ic, bool primary)
{
    bool hv = hit(x, y, w, h);
    bool lit = hv || btn_lit || (primary && !pvalid); btn_lit = false;
    rrect(x, y, w, h, h / 2, lit ? WHITE : PANEL2);
    u32 col = lit ? BGC : WHITE;
    if (ic >= 0) { icon_c(ic, x + 20, y + h / 2, 18, col); text(F_BOLD, 16, label, x + 34, y + h / 2, col, "lm"); }
    else text(F_BOLD, 16, label, x + w / 2, y + h / 2, col, "mm");
    return click(x, y, w, h);
}
static float btn_w(const char *label, bool ic) { return tw(F_BOLD, 16, label) + 40 + (ic ? 22 : 0); }

static void nav_media(int m); static void nav_misc(int k); static int hdr_active(void);
static bool hdr_slim = false;   /* home screen: the tiles already cover the media nav and search, so only the logo and the right-hand icons show */
static void header(bool with_search, bool *search_hit)
{
    GRRLIB_Rectangle(-mx - 4, -my - 4, W + 2 * mx + 8, 64 + my, HDBAR, true);
    if (T_logo118) GRRLIB_DrawImg(X(LM), 30 - T_logo118->h / 2, T_logo118, 0, 1, 1, PURE); else text(F_BLACK, 22, "Archiive", LM, 30, PURE, "lm");
    static const char *NM[4] = { "AUDIO", "VIDEO", "IMAGES", "BOOKS" }; static const int NI[4] = { I_WAVE, I_TVS, I_CAMERA, I_BOOKS };
    float nx = CX - 123, pitch = 54; int act = hdr_active();
    for (int i = 0; i < 4 && !hdr_slim; i++) {
        float x = nx + i * pitch; bool hv = hit(x, 2, pitch - 4, 56), on = i == act; u32 c = (on || hv) ? PURE : RGB(170, 170, 170);
        icon_c(NI[i], x + (pitch - 4) / 2, 20, 22, c); text(F_BOLD, 11, NM[i], x + (pitch - 4) / 2, 44, c, "mm");
        if (on) rect(x + 4, 55, pitch - 12, 3, PURE);
        if (click(x, 2, pitch - 4, 56)) nav_media(i);
    }
    if (with_search && !hdr_slim) {
        float x = nx + 4 * pitch + 2; bool hv = hit(x, 8, 28, 44);
        icon_c(I_SEARCH, x + 14, 30, 22, hv ? PURE : RGB(220, 220, 220));
        if (search_hit) *search_hit = click(x, 8, 28, 44);
    }
    static const int RI[5] = { I_STAR, I_HIST, I_DOWN, I_USER, I_GEAR };
    for (int i = 0; i < 5; i++) { float x = RM - 150 + i * 30; bool hv = hit(x, 8, 30, 44); icon_c(RI[i], x + 15, 30, 20, hv ? PURE : RGB(190, 190, 190)); if (click(x, 8, 30, 44)) nav_misc(i); }
}
static void topbar(const char *title, int ic, const char *right, bool *back_hit)
{
    bool hv = hit(32, 20, 48, 40);
    icon_c(I_BACK, 44, 38, 22, hv ? WHITE : MUTED);
    float x = 72;
    if (ic >= 0) { icon_c(ic, 84, 38, 24, WHITE); x = 104; }
    text(F_BLACK, 22, title, x, 38, WHITE, "lm");
    if (right) text(F_SEMI, 12, right, RM, 38, MUTED, "rm");
    rect(32, 64, W - 64, 1, LINEC);
    if (back_hit) *back_hit = click(32, 20, 48, 40);
}

/* ------------------------------------------------------------------ app state */
enum { S_TITLE, S_HOME, S_KEYB, S_RESULTS, S_ITEM, S_FILES, S_LOADING, S_PLAYER, S_VIDEO, S_IMAGE, S_BORROW, S_REVIEWS, S_RWRITE,
       S_DOWNLOADS, S_SETTINGS, S_ACCOUNT, S_UPPICK, S_UPFORM, S_CONFIRM, S_DONE, S_ERROR, S_CATS, S_MORE, S_WAYBACK, S_FOLDER, S_FIT, S_EDIT, S_UPDATE, S_CHECK };
static int scr = S_CHECK;
static bool running = true; static int exit_kind = 0; static bool menu_open = false;
static char toast[80] = ""; static int toast_t = 0;
static void say(const char *m) { snprintf(toast, sizeof toast, "%s", m); toast_t = 150; }
static void on_power(void) { exit_kind = 1; running = false; }
static void on_reset(u32 irq, void *ctx) { (void)irq; (void)ctx; exit_kind = 0; running = false; }
static void on_wpad_power(s32 chan) { (void)chan; exit_kind = 1; running = false; }
static int app_t = 0;
static bool log_on = false; static int log_n = 0;
static void LOG(const char *fmt, ...)
{
    if (!log_on) return; log_n++;
    FILE *f = fopen(ROOT "/log.txt", "a"); if (!f) return;
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap); fputc('\n', f); fclose(f);
}

/* ---- data */
enum { M_AUDIO, M_VIDEO, M_IMAGE, M_BOOK, M_SOFT, M_LIVE, M_DATA, M_COLL, NM };
static const char *MNAME[NM] = { "Audio", "Video", "Images", "Books", "Software", "Live Music", "Data", "Collections" };
static const int MICON[NM] = { I_WAVE, I_TVS, I_CAMERA, I_BOOKS, I_FLOPPY, I_GUITAR, I_DB, I_FOLDERS };
static int mtype = M_AUDIO;
enum { RM_SEARCH, RM_FAV, RM_HIST };
static int rlist = RM_SEARCH;
#define MAX_RES 30
typedef struct { char id[100], title[72], creator[48], year[8]; } Res;
static Res res[MAX_RES]; static int nres = 0, rpage = 0; static long numfound = 0;
static char coll[100] = "", way_site[64] = ""; static char query[48] = ""; static bool browse = true; static int cat = 0, apg = 1, cat_page = 0; static bool pend_last = false;

enum { K_OTHER, K_MP3, K_OGGA, K_OGV, K_JPG, K_PNG, K_MP4 };
#define IS_VID(k) ((k) == K_OGV || (k) == K_MP4)
#define MAXF 80
#define MAXR 12
typedef struct { char name[110]; long long size; int kind; int len; int w, h; } IFile;     /* w, h: picture size from archive.org, 0 when it does not say */
#define VID_TOO_BIG(f) ((f)->kind == K_MP4 && (f)->w > 0 && (f)->h > 0 && (long)(f)->w * (f)->h > 720L * 576 + 4096)   /* above 480p the Wii cannot decode it smoothly */
typedef struct { char title[60]; int stars; char by[28]; char body[300]; } Rev;
typedef struct {
    char id[100], title[72], creator[48], year[8], desc[360], mtype[16], server[44], dir[100];
    int imagecount; bool restricted; IFile f[MAXF]; int nf; Rev rv[MAXR]; int nrev;
} Item;
static Item it;
static char meta_id[100]; static int item_back = S_RESULTS;
static int plist[MAXF], np = 0, ilist[MAXF], ni = 0, play_pos = 0;

static int kind_of(const char *n)
{
    const char *d = strrchr(n, '.'); if (!d) return K_OTHER;
    if (!strcasecmp(d, ".mp3")) return K_MP3; if (!strcasecmp(d, ".ogg") || !strcasecmp(d, ".oga")) return K_OGGA; if (!strcasecmp(d, ".ogv")) return K_OGV; if (!strcasecmp(d, ".mp4") || !strcasecmp(d, ".m4v") || !strcasecmp(d, ".mov") || !strcasecmp(d, ".avi") || !strcasecmp(d, ".mkv") || !strcasecmp(d, ".webm") || !strcasecmp(d, ".mpg") || !strcasecmp(d, ".mpeg") || !strcasecmp(d, ".flv") || !strcasecmp(d, ".wmv") || !strcasecmp(d, ".asf") || !strcasecmp(d, ".vob") || !strcasecmp(d, ".ts")) return K_MP4;
    if (!strcasecmp(d, ".jpg") || !strcasecmp(d, ".jpeg")) return K_JPG; if (!strcasecmp(d, ".png")) return K_PNG;
    return K_OTHER;
}
static const char *kind_label(int k, int mt)
{
    (void)mt;
    switch (k) { case K_MP3: case K_OGGA: return "Plays on Wii"; case K_OGV: case K_MP4: return "Plays on Wii"; case K_JPG: case K_PNG: return "Opens on Wii"; default: return "Download only"; }
}
static void enc_path(const char *in, char *out, size_t n)       /* percent-encode but keep the slashes of a path */
{
    size_t o = 0; char seg[300];
    while (*in && o + 8 < n) {
        size_t k = strcspn(in, "/"); if (k >= sizeof seg) k = sizeof seg - 1; memcpy(seg, in, k); seg[k] = 0;
        char e[900]; url_encode(seg, e, sizeof e); size_t l = strlen(e); if (o + l + 2 >= n) break; memcpy(out + o, e, l); o += l; in += k;
        if (*in == '/') { out[o++] = '/'; in++; }
    }
    out[o] = 0;
}
static void strip_tags(const char *in, char *out, size_t n)
{
    size_t o = 0; bool tag = false;
    for (; *in && o + 2 < n; in++) {
        if (*in == '<') { tag = true; if (o && out[o - 1] != ' ') out[o++] = ' '; continue; }
        if (*in == '>') { tag = false; continue; } if (tag) continue;
        if (*in == '&') {
            if (!strncmp(in, "&amp;", 5)) { out[o++] = '&'; in += 4; continue; } if (!strncmp(in, "&lt;", 4)) { out[o++] = '<'; in += 3; continue; }
            if (!strncmp(in, "&gt;", 4)) { out[o++] = '>'; in += 3; continue; } if (!strncmp(in, "&quot;", 6)) { out[o++] = '"'; in += 5; continue; }
            if (!strncmp(in, "&#39;", 5)) { out[o++] = '\''; in += 4; continue; } if (!strncmp(in, "&nbsp;", 6)) { out[o++] = ' '; in += 5; continue; }
        }
        if (*in == '\n' || *in == '\r' || *in == '\t') { if (o && out[o - 1] != ' ') out[o++] = ' '; continue; }
        out[o++] = *in;
    }
    out[o] = 0;
}
static void clean_text(const char *in, char *out, size_t n)
{
    char tmp[1500]; strip_tags(in, tmp, sizeof tmp); ascii_fold(tmp, out, n);
    int q = 0, l = (int)strlen(out); for (int i = 0; i < l; i++) if (out[i] == '?') q++;
    if (l > 0 && q * 3 > l) out[0] = 0;               /* mostly non-Latin text shows as ?????, so show nothing instead */
}

/* ------------------------------------------------------------------ network jobs (own thread so the screen keeps moving) */
enum { J_NET, J_SEARCH, J_META, J_FETCH, J_IMG, J_KEYCHK, J_REVPOST, J_UPLOAD, J_FAVSYNC, J_EDIT, J_SELF };
static volatile int job_state = 0;           /* 0 idle, 1 running, 2 finished */
static int job_kind, job_rc, job_status; static char job_err[220]; static volatile size_t job_got; static volatile double job_total;
static char job_msg[48]; static lwp_t jthr; static bool jthr_live = false; static bool cancelled = false; static int load_back = S_HOME;
static void dl_prog(size_t got, double total) { job_got = got; job_total = total; }


typedef struct { const char *name, *clause; } Cat;
static const char *BASEQ[NM] = { "mediatype:audio AND format:MP3", "mediatype:movies AND (format:\"Ogg Video\" OR format:\"h.264\" OR format:\"512Kb MPEG4\")", "mediatype:image AND format:JPEG", "mediatype:texts AND -access-restricted-item:true",
    "mediatype:software", "mediatype:etree AND format:\"VBR MP3\"", "mediatype:data", "mediatype:collection" };
static const Cat CATS_A[] = { { "Popular mix", "collection:oldtimeradio OR collection:78rpm OR collection:netlabels OR collection:audio_music" }, { "Old time radio", "collection:oldtimeradio" },
    { "78 rpm records", "collection:78rpm" }, { "Net label music", "collection:netlabels" }, { "Podcasts", "collection:podcasts" }, { "Audiobooks", "collection:librivoxaudio" },
    { "Poetry and spoken word", "collection:audio_bookspoetry" }, { "Radio news", "collection:audio_news" }, { "Tech talks", "collection:audio_tech" },
    { "Other languages", "collection:audio_foreign" }, { "Faith and sermons", "collection:audio_religion" }, { "Everything", "" } };
static const Cat CATS_V[] = { { "Popular mix", "collection:prelinger OR collection:classic_tv OR collection:feature_films OR collection:animationandcartoons OR collection:silent_films" },
    { "Classic films", "collection:prelinger" }, { "Classic TV", "collection:classic_tv" }, { "Feature films", "collection:feature_films" }, { "Cartoons", "collection:animationandcartoons" },
    { "Silent films", "collection:silent_films" }, { "Home movies", "collection:home_movies" }, { "Educational films", "collection:educationalfilms" }, { "Sports", "collection:sports" },
    { "Arts and music", "collection:artsandmusicvideos" }, { "Game videos", "collection:gamevideos" }, { "NASA videos", "collection:nasa" }, { "Everything", "" } };
static const Cat CATS_I[] = { { "Popular mix", "collection:nasa OR collection:flickrcommons OR collection:flickr-ows" }, { "NASA", "collection:nasa" },
    { "Flickr Commons", "collection:flickrcommons" }, { "Flickr photos", "collection:flickr-ows" }, { "Everything", "" } };
static const Cat CATS_B[] = { { "Popular mix", "collection:americana OR collection:gutenberg OR collection:library_of_congress" }, { "Americana", "collection:americana" },
    { "Project Gutenberg", "collection:gutenberg" }, { "Library of Congress", "collection:library_of_congress" }, { "Magazines", "collection:magazine_rack" }, { "Comics", "collection:comics" },
    { "Manuals", "collection:manuals" }, { "National Geographic", "collection:pub_national-geographic" }, { "Nature and science", "collection:biodiversity" },
    { "Smithsonian", "collection:smithsonian" }, { "Newspapers", "collection:newspapers" }, { "Journals", "collection:journals" }, { "Everything", "" } };
static const Cat CATS_S[] = { { "Popular mix", "collection:internetarcade OR collection:softwarelibrary_msdos_games OR collection:tucows OR collection:softwarelibrary_apple" },
    { "Internet Arcade", "collection:internetarcade" }, { "MS-DOS games", "collection:softwarelibrary_msdos_games" }, { "Apple II", "collection:softwarelibrary_apple" },
    { "Windows 3.x games", "collection:softwarelibrary_win3_games" }, { "Commodore 64", "collection:softwarelibrary_c64" }, { "Tucows shareware", "collection:tucows" }, { "Everything", "" } };
static const Cat CATS_L[] = { { "Popular mix", "collection:etree" }, { "Grateful Dead", "collection:GratefulDead" }, { "Everything", "" } };
static const Cat CATS_D[] = { { "Everything", "" } };
static const Cat CATS_C[] = { { "Everything", "" } };
static const Cat *CATS[NM] = { CATS_A, CATS_V, CATS_I, CATS_B, CATS_S, CATS_L, CATS_D, CATS_C };
/* one icon per category, matched to what it holds (radio icon for radio, vinyl for 78s, and so on) */
static const int CICON[NM][13] = {
    { I_FIRE, I_RADIO, I_VINYL, I_CASSETTE, I_MICST, I_HEAD, I_FEATHER, I_NEWS, I_CHALK, I_TRANS, I_CHURCH, I_ALL, 0 },
    { I_FIRE, I_SLATE, I_TVS, I_REEL, I_SMILEY, I_FILM, I_HOUSE, I_GRAD, I_BALL, I_PALETTE, I_GAME, I_ROCKET, I_ALL },
    { I_FIRE, I_ROCKET, I_APERT, I_CAMERA, I_ALL, 0, 0, 0, 0, 0, 0, 0, 0 },
    { I_FIRE, I_FLAG, I_BKMARK, I_BANK, I_NEWSCL, I_SMILEY, I_WRENCH, I_GLOBE, I_LEAF, I_BANK, I_NEWS, I_ARTICLE, I_ALL },
    { I_FIRE, I_JOY, I_DESKTOP, I_FLOPPY, I_GAME, I_DISC, I_FLOPPY, I_ALL, 0, 0, 0, 0, 0 },
    { I_FIRE, I_GUITAR, I_ALL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { I_ALL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { I_ALL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } };
static const int NCATS[NM] = { (int)(sizeof CATS_A / sizeof CATS_A[0]), (int)(sizeof CATS_V / sizeof CATS_V[0]), (int)(sizeof CATS_I / sizeof CATS_I[0]), (int)(sizeof CATS_B / sizeof CATS_B[0]),
    (int)(sizeof CATS_S / sizeof CATS_S[0]), (int)(sizeof CATS_L / sizeof CATS_L[0]), (int)(sizeof CATS_D / sizeof CATS_D[0]), (int)(sizeof CATS_C / sizeof CATS_C[0]) };
static void build_query(char *q, size_t n)
{
    if (browse && coll[0]) {                                  /* inside one collection */
        char cid[100]; size_t co = 0; for (const char *p = coll; *p && co < sizeof cid - 1; p++) if (isalnum((unsigned char)*p) || *p == '-' || *p == '_' || *p == '.') cid[co++] = *p; cid[co] = 0;
        snprintf(q, n, "collection:%s AND -title:(sex OR sexual OR erotic OR nude OR porn OR xxx)", cid); return;
    }
    if (browse) {
        const Cat *c = &CATS[mtype][cat < NCATS[mtype] ? cat : 0];
        if (c->clause[0]) snprintf(q, n, "(%s) AND %s AND -title:(sex OR sexual OR erotic OR nude OR porn OR xxx)", c->clause, BASEQ[mtype]);
        else snprintf(q, n, "%s AND -title:(sex OR sexual OR erotic OR nude OR porn OR xxx)", BASEQ[mtype]);
        return;
    }
    char t[64]; size_t o = 0;                                   /* keep only letters, digits, space and a few marks so the text cannot change the search itself */
    for (const char *p = query; *p && o < sizeof t - 1; p++) if (isalnum((unsigned char)*p) || *p == ' ' || *p == '-' || *p == '\'' || *p == '.') t[o++] = *p;
    t[o] = 0;
    static const char *T[NM] = { "mediatype:audio", "mediatype:movies", "mediatype:image", "mediatype:texts",   /* typed searches show everything; the item page says what the Wii can play */
        "mediatype:software", "mediatype:etree", "mediatype:data", "mediatype:collection" };
    snprintf(q, n, "(%s) AND %s", t, T[mtype]);
}
static int do_search(void)
{
    char q[420], enc[900], url[1300]; u8 *body; size_t bl;
    build_query(q, sizeof q); url_encode(q, enc, sizeof enc);
    snprintf(url, sizeof url, "https://archive.org/advancedsearch.php?q=%s&fl%%5B%%5D=identifier&fl%%5B%%5D=title&fl%%5B%%5D=creator&fl%%5B%%5D=year&rows=%d&page=%d&output=json%s",
             enc, MAX_RES, apg, browse ? "&sort%5B%5D=downloads+desc" : "");
    int rc = http_get(url, 512 * 1024, &body, &bl, dl_prog, job_err, sizeof job_err);
    if (rc) return rc;
    json_error_t je; json_t *root = json_loads((char *)body, 0, &je); free(body);
    if (!root) { snprintf(job_err, sizeof job_err, "Could not read the answer: %s", je.text); return -102; }
    json_t *resp = json_object_get(root, "response"), *docs = json_object_get(resp, "docs");
    numfound = (long)json_integer_value(json_object_get(resp, "numFound"));
    nres = 0;
    for (size_t i = 0; docs && i < json_array_size(docs) && nres < MAX_RES; i++) {
        json_t *d = json_array_get(docs, i); Res *r = &res[nres]; memset(r, 0, sizeof *r);
        const char *id = json_string_value(json_object_get(d, "identifier")); if (!id) continue;
        snprintf(r->id, sizeof r->id, "%s", id);
        #define STR(key, dst, n) do { json_t *v = json_object_get(d, key); if (json_is_array(v)) v = json_array_get(v, 0); const char *s = json_string_value(v); if (s) ascii_fold(s, dst, n); } while (0)
        STR("title", r->title, sizeof r->title); STR("creator", r->creator, sizeof r->creator);
        { json_t *v = json_object_get(d, "year"); if (json_is_integer(v)) snprintf(r->year, sizeof r->year, "%d", (int)json_integer_value(v)); else if (json_is_string(v)) snprintf(r->year, sizeof r->year, "%.4s", json_string_value(v)); }
        if (!r->title[0]) snprintf(r->title, sizeof r->title, "%s", id);
        nres++;
    }
    json_decref(root);
    if (!nres) { snprintf(job_err, sizeof job_err, "No results"); return -1; }
    return 0;
}
static int do_meta(void)
{
    char url[400], enc[300]; u8 *body; size_t bl;
    url_encode(meta_id, enc, sizeof enc); snprintf(url, sizeof url, "https://archive.org/metadata/%s", enc);
    int rc = http_get(url, 1200 * 1024, &body, &bl, dl_prog, job_err, sizeof job_err);
    if (rc == -601) { snprintf(job_err, sizeof job_err, "This item has too many files to list on a Wii"); return -302; }
    if (rc) return rc;
    json_error_t je; json_t *root = json_loads((char *)body, 0, &je); free(body);
    if (!root) { snprintf(job_err, sizeof job_err, "Could not read the answer: %s", je.text); return -102; }
    json_t *m = json_object_get(root, "metadata");
    if (!m) { json_decref(root); snprintf(job_err, sizeof job_err, "Item not found"); return -201; }
    memset(&it, 0, sizeof it); snprintf(it.id, sizeof it.id, "%s", meta_id);
    #define MS(key, dst) do { json_t *v = json_object_get(m, key); if (json_is_array(v)) v = json_array_get(v, 0); if (json_is_string(v)) clean_text(json_string_value(v), dst, sizeof dst); } while (0)
    MS("title", it.title); MS("creator", it.creator); MS("description", it.desc); MS("mediatype", it.mtype);
    { json_t *v = json_object_get(m, "year"); if (!v) v = json_object_get(m, "date"); if (json_is_string(v)) snprintf(it.year, sizeof it.year, "%.4s", json_string_value(v)); }
    { json_t *v = json_object_get(m, "imagecount"); if (json_is_string(v)) it.imagecount = atoi(json_string_value(v)); else if (json_is_integer(v)) it.imagecount = (int)json_integer_value(v); }
    { json_t *v = json_object_get(m, "access-restricted-item"); it.restricted = json_is_string(v) && !strcasecmp(json_string_value(v), "true"); }
    { const char *s = json_string_value(json_object_get(root, "server")), *d = json_string_value(json_object_get(root, "dir")); if (s) snprintf(it.server, sizeof it.server, "%s", s); if (d) snprintf(it.dir, sizeof it.dir, "%s", d); }
    if (!it.title[0]) snprintf(it.title, sizeof it.title, "%s", meta_id);
    json_t *files = json_object_get(root, "files");
    for (size_t i = 0; files && i < json_array_size(files) && it.nf < MAXF; i++) {
        json_t *f = json_array_get(files, i); const char *n = json_string_value(json_object_get(f, "name")); if (!n || strlen(n) >= sizeof it.f[0].name) continue;
        size_t nl = strlen(n);
        #define ENDS(s) (nl >= strlen(s) && !strcmp(n + nl - strlen(s), s))
        if (ENDS("_meta.xml") || ENDS("_files.xml") || ENDS("_meta.sqlite") || ENDS("__ia_thumb.jpg") || ENDS("_archive.torrent") || strstr(n, ".thumbs/") || ENDS("_thumb.jpg")) continue;
        const char *sz = json_string_value(json_object_get(f, "size")); long long s = sz ? strtoll(sz, NULL, 10) : 0; if (json_is_integer(json_object_get(f, "size"))) s = (long long)json_integer_value(json_object_get(f, "size"));   /* 64-bit: long is 32 bits and would wrap past 2 GiB */
        if (s <= 0) continue;
        IFile *x = &it.f[it.nf++]; snprintf(x->name, sizeof x->name, "%s", n); x->size = s; x->kind = kind_of(n); x->len = 0; x->w = x->h = 0;
        { json_t *wj = json_object_get(f, "width"), *hj = json_object_get(f, "height"); x->w = json_is_string(wj) ? atoi(json_string_value(wj)) : (int)json_integer_value(wj); x->h = json_is_string(hj) ? atoi(json_string_value(hj)) : (int)json_integer_value(hj); }
        { json_t *lj = json_object_get(f, "length"); const char *ls = json_string_value(lj); double lv = 0;
          if (ls) { const char *c1 = strchr(ls, ':'); if (c1) { const char *c2 = strchr(c1 + 1, ':'); lv = c2 ? atoi(ls) * 3600 + atoi(c1 + 1) * 60 + atof(c2 + 1) : atoi(ls) * 60 + atof(c1 + 1); } else lv = atof(ls); }
          else if (json_is_number(lj)) lv = json_number_value(lj);
          if (lv > 0 && lv < 360000) x->len = (int)(lv + 0.5); }
    }
    json_t *rv = json_object_get(root, "reviews");
    for (size_t i = 0; rv && i < json_array_size(rv) && it.nrev < MAXR; i++) {
        json_t *r = json_array_get(rv, i); Rev *o = &it.rv[it.nrev++];
        const char *t = json_string_value(json_object_get(r, "reviewtitle")), *b = json_string_value(json_object_get(r, "reviewbody")), *w = json_string_value(json_object_get(r, "reviewer"));
        json_t *st = json_object_get(r, "stars"); o->stars = json_is_string(st) ? atoi(json_string_value(st)) : (int)json_integer_value(st);
        if (t) clean_text(t, o->title, sizeof o->title); if (w) ascii_fold(w, o->by, sizeof o->by); if (b) clean_text(b, o->body, sizeof o->body);
    }
    json_decref(root);
    return 0;
}

/* download target */
enum { F_PLAY, F_VIDEO, F_SAVE };
static int fx_idx, fx_mode; static char fx_path[260], fx_url[900];
static char *g_mem = NULL; static size_t g_memlen = 0; static char img_url[900];
static char ks_user[64];
static char ed_id[100], ed_title[100], ed_desc[300];
static char up_path[200], up_id[100], up_title[100]; static int up_stars = 0; static char rv_title[60], rv_body[300];

static void clear_cache(void)
{
    DIR *d = opendir(ROOT "/cache"); if (!d) return; struct dirent *e;
    while ((e = readdir(d))) { if (e->d_name[0] == '.') continue; char p[300]; snprintf(p, sizeof p, ROOT "/cache/%s", e->d_name); remove(p); }
    closedir(d);
}
static int do_fetch(void)
{
    if (!store_ok()) { snprintf(job_err, sizeof job_err, "No SD card found"); return -401; }
    snprintf(job_msg, sizeof job_msg, fx_mode == F_SAVE ? "Saving to your SD card" : "Downloading");
    job_got = 0; job_total = it.f[fx_idx].size;
    return http_save(fx_url, fx_path, dl_prog, job_err, sizeof job_err);
}
static int do_img(void)
{
    snprintf(job_msg, sizeof job_msg, "Loading picture"); job_got = 0; job_total = -1;
    free(g_mem); g_mem = NULL; g_memlen = 0;
    int rc = http_get(img_url, 25u * 1024 * 1024, (u8 **)&g_mem, &g_memlen, dl_prog, job_err, sizeof job_err);
    if (rc == -601 && strstr(job_err, "bytes")) { snprintf(job_err, sizeof job_err, "This picture is too big to load. Save it to the SD card instead."); return -302; }
    return rc;
}
static int do_keychk(void)
{
    char auth[120]; snprintf(auth, sizeof auth, "LOW %s:%s", keys_access, keys_secret);
    u8 *body = NULL; size_t bl = 0; HttpReq q = { .method = "GET", .url = "https://s3.us.archive.org/?check_auth=1", .auth = auth, .max_bytes = 16384, .out = &body, .outlen = &bl, .keep_error_body = true, .err = job_err, .errlen = sizeof job_err };
    int rc = http_do(&q); ks_user[0] = 0;
    if (!body) return rc ? rc : -102;
    json_t *root = json_loads((char *)body, 0, NULL); free(body);
    if (!root) return rc ? rc : -102;
    json_t *au = json_object_get(root, "authorized"); const char *un = json_string_value(json_object_get(root, "username"));
    bool bad = (au && json_is_false(au)) || !un;
    if (!bad) { ascii_fold(un, ks_user, sizeof ks_user); json_decref(root); return 0; }
    json_decref(root); snprintf(job_err, sizeof job_err, "Internet Archive did not accept these keys"); return -202;
}
static EList afavs; static bool afav_loaded = false;      /* favorites from the signed-in account, kept in memory only */
static int do_favsync(void)
{
    char q[160], enc[320], url[500]; size_t o = 0; char fid[110] = "fav-"; o = 4;
    for (const char *c = keys_profile; *c && o < sizeof fid - 1; c++) { if (*c == '@') continue; fid[o++] = isalnum((unsigned char)*c) ? (char)tolower((unsigned char)*c) : '_'; } fid[o] = 0;
    snprintf(q, sizeof q, "collection:%s", fid); url_encode(q, enc, sizeof enc);
    snprintf(url, sizeof url, "https://archive.org/advancedsearch.php?q=%s&fl%%5B%%5D=identifier&fl%%5B%%5D=title&rows=%d&page=1&output=json", enc, LIST_MAX);
    u8 *body; size_t bl; int rc = http_get(url, 256 * 1024, &body, &bl, dl_prog, job_err, sizeof job_err); if (rc) return rc;
    json_error_t je; json_t *root = json_loads((char *)body, 0, &je); free(body);
    if (!root) { snprintf(job_err, sizeof job_err, "Could not read the answer: %s", je.text); return -102; }
    json_t *docs = json_object_get(json_object_get(root, "response"), "docs"); afavs.n = 0;
    for (size_t i = 0; docs && i < json_array_size(docs) && afavs.n < LIST_MAX; i++) {
        json_t *d = json_array_get(docs, i); const char *id = json_string_value(json_object_get(d, "identifier")); if (!id) continue;
        json_t *v = json_object_get(d, "title"); if (json_is_array(v)) v = json_array_get(v, 0); const char *t = json_string_value(v);
        Entry *e = &afavs.e[afavs.n]; memset(e, 0, sizeof *e); snprintf(e->id, sizeof e->id, "%s", id); if (t) ascii_fold(t, e->title, sizeof e->title); if (!e->title[0]) snprintf(e->title, sizeof e->title, "%s", id);
        afavs.n++;
    }
    json_decref(root); return 0;
}
static int do_edit(void)
{
    char auth[120]; snprintf(auth, sizeof auth, "LOW %s:%s", keys_access, keys_secret);
    json_t *ops = json_array();
    if (ed_title[0]) json_array_append_new(ops, json_pack("{s:s,s:s,s:s}", "op", "add", "path", "/title", "value", ed_title));
    if (ed_desc[0]) json_array_append_new(ops, json_pack("{s:s,s:s,s:s}", "op", "add", "path", "/description", "value", ed_desc));
    char *js = json_dumps(ops, JSON_COMPACT); json_decref(ops); if (!js) return -601;
    static char enc[1400], body[1600], url[220], eid[200];
    url_encode(js, enc, sizeof enc); free(js); url_encode(ed_id, eid, sizeof eid);
    snprintf(url, sizeof url, "https://archive.org/metadata/%s", eid); snprintf(body, sizeof body, "-target=metadata&-patch=%s", enc);
    u8 *rb = NULL; size_t bl = 0;
    HttpReq q = { .method = "POST", .url = url, .auth = auth, .ctype = "application/x-www-form-urlencoded", .body = (u8 *)body, .body_len = strlen(body), .max_bytes = 16384, .out = &rb, .outlen = &bl, .keep_error_body = true, .err = job_err, .errlen = sizeof job_err };
    int rc = http_do(&q); job_status = q.status;
    bool okj = false; char em[120] = ""; if (rb) { json_t *r = json_loads((char *)rb, 0, NULL); if (r) { okj = json_is_true(json_object_get(r, "success")); const char *e = json_string_value(json_object_get(r, "error")); if (e) ascii_fold(e, em, sizeof em); json_decref(r); } free(rb); }
    if (rc == 0 && okj) return 0;
    if (q.status == 401 || q.status == 403) { snprintf(job_err, sizeof job_err, "Internet Archive said you cannot edit this item. It must be one of yours."); return -202; }
    if (q.status == 429) { snprintf(job_err, sizeof job_err, "Internet Archive is busy. Try again in a minute."); return -102; }
    if (em[0]) { snprintf(job_err, sizeof job_err, "Internet Archive said: %s", em); return -102; }
    if (rc == 0 || rc == -102) { snprintf(job_err, sizeof job_err, "Internet Archive did not accept the change (HTTP %d)", q.status); return -102; }
    return rc;
}
static int do_revpost(void)
{
    char auth[120], url[300], enc[200]; snprintf(auth, sizeof auth, "LOW %s:%s", keys_access, keys_secret);
    url_encode(it.id, enc, sizeof enc); snprintf(url, sizeof url, "https://archive.org/services/reviews.php?identifier=%s", enc);
    json_t *o = json_pack("{s:s,s:s,s:i}", "title", rv_title, "body", rv_body, "stars", up_stars); char *js = json_dumps(o, JSON_COMPACT); json_decref(o);
    if (!js) return -601;
    u8 *body = NULL; size_t bl = 0;
    HttpReq q = { .method = "POST", .url = url, .auth = auth, .ctype = "application/json", .body = (u8 *)js, .body_len = strlen(js), .max_bytes = 16384, .out = &body, .outlen = &bl, .keep_error_body = true, .err = job_err, .errlen = sizeof job_err };
    int rc = http_do(&q); free(js); job_status = q.status;
    bool okj = false; if (body) { json_t *r = json_loads((char *)body, 0, NULL); if (r) { okj = json_is_true(json_object_get(r, "success")); json_decref(r); } free(body); }
    if (rc == 0 && okj) return 0;
    if (q.status == 401 || q.status == 403) { snprintf(job_err, sizeof job_err, "Internet Archive said these keys cannot post reviews"); return -202; }
    if (rc == 0 || rc == -102) { snprintf(job_err, sizeof job_err, "Internet Archive did not accept the review (HTTP %d)", q.status); return -102; }
    return rc;
}
static int do_upload(void)
{
    if (!store_ok()) { snprintf(job_err, sizeof job_err, "No SD card found"); return -401; }
    char auth[120], url[500], fn[160], encf[300], hdr[900]; snprintf(auth, sizeof auth, "LOW %s:%s", keys_access, keys_secret);
    const char *base = strrchr(up_path, '/'); base = base ? base + 1 : up_path; safe_name(base, fn, sizeof fn); enc_path(fn, encf, sizeof encf);
    snprintf(url, sizeof url, "https://s3.us.archive.org/%s/%s", up_id, encf);
    int k = kind_of(fn); const char *mt = "data", *col = "opensource";
    if (k == K_MP3 || k == K_OGGA || strcasestr(fn, ".wav") || strcasestr(fn, ".flac")) { mt = "audio"; col = "opensource_audio"; }
    else if (IS_VID(k) || strcasestr(fn, ".mp4") || strcasestr(fn, ".webm") || strcasestr(fn, ".mkv")) { mt = "movies"; col = "opensource_movies"; }
    else if (k == K_JPG || k == K_PNG || strcasestr(fn, ".gif")) { mt = "image"; col = "opensource_image"; }
    else if (strcasestr(fn, ".pdf") || strcasestr(fn, ".epub") || strcasestr(fn, ".txt")) { mt = "texts"; col = "opensource"; }
    char tt[110]; size_t o = 0; for (const char *p = up_title; *p && o < sizeof tt - 1; p++) tt[o++] = (isprint((unsigned char)*p) && *p != '\r' && *p != '\n') ? *p : ' '; tt[o] = 0;
    snprintf(hdr, sizeof hdr, "x-amz-auto-make-bucket: 1\r\nx-archive-meta-mediatype: %s\r\nx-archive-meta01-collection: %s\r\nx-archive-meta-title: %s\r\nx-archive-interactive-priority: 1\r\n", mt, col, tt);
    snprintf(job_msg, sizeof job_msg, "Uploading"); job_got = 0; job_total = -1;
    HttpReq q = { .method = "PUT", .url = url, .auth = auth, .extra_hdrs = hdr, .ctype = "application/octet-stream", .body_path = up_path, .max_bytes = 16384, .prog = dl_prog, .keep_error_body = true, .err = job_err, .errlen = sizeof job_err };
    u8 *body = NULL; size_t bl = 0; q.out = &body; q.outlen = &bl;
    int rc = http_do(&q); job_status = q.status; free(body);
    if (rc == 0) return 0;
    if (q.status == 401 || q.status == 403) { snprintf(job_err, sizeof job_err, "Internet Archive refused the upload (HTTP %d). The name may be taken, or the keys cannot upload.", q.status); return -202; }
    if (q.status == 400 || q.status == 409) { snprintf(job_err, sizeof job_err, "Internet Archive did not accept this name or file (HTTP %d)", q.status); return -102; }
    return rc;
}

/* the app's own update */
static Release newer; static bool have_newer, self_done;
static volatile int self_phase; static volatile long long self_got, self_total;
static void self_dl(size_t got, double total) { self_got = (long long)got; self_total = total > 0 ? (long long)total : 0; }
static void self_sha(long long done, long long total) { self_got = done; self_total = total; }
static void self_unz(int done, int total) { self_got = done; self_total = total; }

static void *job_thread(void *arg)
{
    (void)arg; job_err[0] = 0; job_status = 0;
    if (job_kind == J_NET) { job_rc = net_setup(job_err, sizeof job_err); if (!job_rc) have_newer = selfupdate_check(&newer); }
    else if (job_kind == J_SELF) job_rc = selfupdate_install(&newer, &self_phase, self_dl, self_sha, self_unz, job_err, sizeof job_err);
    else {
        int tries = (job_kind == J_SEARCH || job_kind == J_META || job_kind == J_KEYCHK) ? 3 : 1;
        for (int t = 0; t < tries; t++) {              /* a first connection sometimes stalls; try again before giving up */
            job_err[0] = 0;
            switch (job_kind) {
            case J_SEARCH: job_rc = do_search(); break; case J_META: job_rc = do_meta(); break; case J_FETCH: job_rc = do_fetch(); break;
            case J_IMG: job_rc = do_img(); break; case J_KEYCHK: job_rc = do_keychk(); break; case J_REVPOST: job_rc = do_revpost(); break; case J_FAVSYNC: job_rc = do_favsync(); break; case J_EDIT: job_rc = do_edit(); break; default: job_rc = do_upload(); break;
            }
            if ((job_rc != -103 && job_rc != -102) || net_cancel) break;
            usleep(500000);
        }
    }
    job_state = 2; return NULL;
}
static void job_start(int kind)
{
    if (jthr_live) { LWP_JoinThread(jthr, NULL); jthr_live = false; }
    job_kind = kind; job_state = 1; job_got = 0; job_total = -1; job_msg[0] = 0; net_cancel = 0; cancelled = false;
    LWP_CreateThread(&jthr, job_thread, NULL, NULL, 256 * 1024, 64);
    jthr_live = true;
}
static void go_load(int kind, int back) { load_back = back; scr = S_LOADING; job_start(kind); }

/* ------------------------------------------------------------------ errors */
static int err_code = 0, err_retry = -1, err_back = S_HOME;
static void show_error(int rc, int retry_kind, int back) { err_code = rc; err_retry = retry_kind; err_back = back; scr = S_ERROR; sfx_note(SFX_BACK); }

/* ------------------------------------------------------------------ small helpers for screens */
static void fmt_size(long long b, char *o, size_t n)
{
    if (b >= 1073741824LL) snprintf(o, n, "%.2f GB", b / 1073741824.0); else if (b >= 1048576) snprintf(o, n, "%.1f MB", b / 1048576.0); else if (b >= 1024) snprintf(o, n, "%lld KB", b / 1024); else snprintf(o, n, "%lld bytes", b);
}
static void qr_draw(const char *txt, float cx, float cy, int mod)
{
    static uint8_t tmp[qrcodegen_BUFFER_LEN_MAX], qr[qrcodegen_BUFFER_LEN_MAX];
    if (!qrcodegen_encodeText(txt, tmp, qr, qrcodegen_Ecc_LOW, 1, 12, qrcodegen_Mask_AUTO, true)) return;
    int n = qrcodegen_getSize(qr); float tot = (float)((n + 8) * mod), x0 = floorf(cx - tot / 2), y0 = floorf(cy - tot / 2);
    rect(x0, y0, tot, tot, PURE);
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) if (qrcodegen_getModule(qr, x, y)) rect(x0 + (x + 4) * mod, y0 + (y + 4) * mod, (float)mod, (float)mod, RGB(20, 20, 24));
}
static u32 mixc(u32 a, u32 b, float t)
{
    u32 r = 0; for (int k = 0; k < 3; k++) { int sh = 24 - 8 * k; float va = (a >> sh) & 255, vb = (b >> sh) & 255; r |= (u32)(va + (vb - va) * t) << sh; }
    return r | 255;
}
static void spinner(float cx, float cy)
{
    /* Twelve dots on a circle around (cx, cy). The circle never moves, only the bright dot and its fading tail do,
       so it stays exactly on the spot it is given. */
    const int N = 12; int head = (app_t / 4) % N;
    for (int i = 0; i < N; i++) {
        float a = i * 2.0f * 3.14159265f / N, fade = ((head - i + N) % N) / (float)(N - 1);
        float t = 1.0f - fade * 0.88f;
        circ(cx + sinf(a) * 24.0f, cy - cosf(a) * 24.0f, 2.6f + 1.6f * t, mixc(BGC, WHITE, t));
    }
}
static void item_caps(void)
{
    np = ni = 0; int nm = 0, no = 0;
    for (int i = 0; i < it.nf; i++) { if (it.f[i].kind == K_MP3) nm++; if (it.f[i].kind == K_OGGA) no++; }
    for (int i = 0; i < it.nf; i++) {
        if ((nm && it.f[i].kind == K_MP3) || (!nm && no && it.f[i].kind == K_OGGA)) plist[np++] = i;
        if (it.f[i].kind == K_JPG || it.f[i].kind == K_PNG) ilist[ni++] = i;
    }
}
static int best_video(void)
{
    int b = -1; for (int i = 0; i < it.nf; i++) if (it.f[i].kind == K_OGV && (b < 0 || it.f[i].size < it.f[b].size)) b = i;
    if (b >= 0) return b;
    for (int i = 0; i < it.nf; i++) if (it.f[i].kind == K_MP4 && !VID_TOO_BIG(&it.f[i]) && it.f[i].size > 0 && (b < 0 || it.f[i].size < it.f[b].size)) b = i;     /* no Ogg: the smallest MP4 (archive.org keeps a small one next to the original) */
    return b;
}
static int cur_icon = -1;
/* ---- cover pictures: archive.org's own small thumbnail, fetched in the background and decoded for the Wii */
#include "image.h"
typedef struct { Img im; volatile int st; char *data; size_t len; } Thumb;      /* st: 0 none, 1 wanted, 2 data ready, 3 shown, 4 failed, 5 loading */
static mutex_t th_mx = LWP_MUTEX_NULL;
static Thumb thm[MAX_RES + 1]; static volatile int th_gen = 0; static volatile bool th_run = false; static lwp_t th_t;
static void thumbs_reset(void) { th_gen++; for (int i = 0; i <= MAX_RES; i++) { if (thm[i].im.tex) img_free(&thm[i].im); if (thm[i].st != 1 || 1) { free(thm[i].data); thm[i].data = NULL; } thm[i].st = 0; } }
static void thumb_want(int i) { if (thm[i].st == 0) thm[i].st = 1; }
static const Img *thumb_get(int i)
{
    Thumb *t = &thm[i];
    if (t->st == 2 && t->data) { char e[60]; if (img_load((u8 *)t->data, t->len, 256, &t->im, e, sizeof e)) t->st = 3; else t->st = 4; free(t->data); t->data = NULL; }
    return t->st == 3 ? &t->im : NULL;
}
static void *th_thread(void *a)
{
    (void)a;
    while (th_run) {
        int pick = -1; LWP_MutexLock(th_mx); for (int i = 0; i <= MAX_RES; i++) if (thm[i].st == 1) { pick = i; thm[i].st = 5; break; } LWP_MutexUnlock(th_mx);
        if (pick < 0) { usleep(20000); continue; }
        if (scr == S_VIDEO || scr == S_PLAYER) { thm[pick].st = 1; usleep(60000); continue; }
        if (job_state == 1) { thm[pick].st = 1; usleep(100000); continue; }      /* a search or download is running: let it have the connection first */
        int gen = th_gen; char id[100], eid[300], url[420];
        snprintf(id, sizeof id, "%s", pick == MAX_RES ? it.id : res[pick].id); if (!id[0]) { thm[pick].st = 4; continue; }
        url_encode(id, eid, sizeof eid); snprintf(url, sizeof url, "https://archive.org/services/img/%s", eid);
        u8 *body = NULL; size_t bl = 0; char err[80]; int rc = http_get(url, 300 * 1024, &body, &bl, NULL, err, sizeof err);
        if (gen != th_gen) { free(body); continue; }      /* the list changed while it was loading: reset already cleared the slot */
        if (rc == 0 && body && bl > 100) { thm[pick].data = (char *)body; thm[pick].len = bl; thm[pick].st = 2; }
        else { free(body); thm[pick].st = (net_cancel || rc == -102 || rc == -103) ? 1 : 4; if (thm[pick].st == 1) usleep(400000); }
    }
    return NULL;
}
static lwp_t th_t2;
static void thumbs_start(void) { if (th_run) return; th_run = true; LWP_MutexInit(&th_mx, false); LWP_CreateThread(&th_t, th_thread, NULL, NULL, 128 * 1024, 40); LWP_CreateThread(&th_t2, th_thread, NULL, NULL, 128 * 1024, 40); }      /* two at a time */
static void thumb_draw(const Img *im, float bx, float by, float bw, float bh)       /* fit inside the box, centered */
{
    float sc = fminf(bw / im->w, bh / im->h), dw = im->w * sc, dh = im->h * sc;
    GRRLIB_DrawImg(floorf(X(bx + (bw - dw) / 2)), floorf(by + (bh - dh) / 2), im->tex, 0, sc, sc, PURE);
}
static void open_item(const char *id, int back) { cur_icon = -1; item_back = back; snprintf(meta_id, sizeof meta_id, "%s", id); go_load(J_META, scr); }
static void thumbs_reset(void);
static void lists_to_res(EList *l)
{
    thumbs_reset();
    nres = 0; for (int i = 0; i < l->n && nres < MAX_RES; i++) { memset(&res[nres], 0, sizeof res[0]); snprintf(res[nres].id, sizeof res[0].id, "%s", l->e[i].id); snprintf(res[nres].title, sizeof res[0].title, "%s", l->e[i].title); nres++; }
    numfound = nres; rpage = 0;
}
static void start_search(void) { rlist = RM_SEARCH; rpage = 0; apg = 1; pend_last = false; go_load(J_SEARCH, scr == S_KEYB ? S_KEYB : S_HOME); }
static void search_page(int d) { apg += d; pend_last = d < 0; go_load(J_SEARCH, S_RESULTS); }
static void nav_media(int m) { mtype = m; coll[0] = 0; browse = true; cat = NCATS[m] - 1; cat_page = 0; query[0] = 0; start_search(); sfx_note(SFX_PAGE); }   /* straight to "Everything", most played first */
static int hdr_active(void) { return (scr == S_RESULTS || scr == S_CATS || scr == S_ITEM) && rlist == RM_SEARCH ? mtype : -1; }

/* keyboard (search text, keys, review, upload names) */
enum { K_SEARCH, K_ACCESS, K_SECRET, K_RTITLE, K_RBODY, K_UPID, K_UPTITLE, K_WAY, K_NEWDIR, K_EDID, K_EDTITLE, K_EDDESC, K_PROFILE };
static char fp_path[160]; static char fp_names[80][48]; static int fp_n, fp_page; static bool fp_dirty = true; static int fp_save = -1, fp_back = S_ITEM;   /* fp_save: file waiting for a folder choice */
static int kb_ctx, kb_back, kb_max; static char kb_buf[320], kb_head[40], kb_label[64]; static bool kb_shift, kb_secret, kb_show, kb_multi;
static EList fav_all;
static void show_favs(void)                  /* favorites saved on this SD card first, then the ones from the signed-in account */
{
    fav_all.n = 0; fav_all.file = NULL;
    for (int i = 0; i < favs.n && fav_all.n < LIST_MAX; i++) fav_all.e[fav_all.n++] = favs.e[i];
    for (int i = 0; afav_loaded && i < afavs.n && fav_all.n < LIST_MAX; i++) { bool dup = false; for (int k = 0; k < favs.n; k++) if (!strcmp(favs.e[k].id, afavs.e[i].id)) dup = true; if (!dup) fav_all.e[fav_all.n++] = afavs.e[i]; }
    lists_to_res(&fav_all); rlist = RM_FAV; rpage = 0; scr = S_RESULTS;
}
static void nav_misc(int k)
{
    if (k == 0) { if (keys_user[0] && keys_profile[0] && !afav_loaded) go_load(J_FAVSYNC, S_HOME); else { if (keys_user[0] && !keys_profile[0]) say("Add your profile name in Account to see account favorites"); show_favs(); } }
    else if (k == 1) { lists_to_res(&hist); rlist = RM_HIST; rpage = 0; scr = S_RESULTS; }
    else if (k == 2) scr = S_DOWNLOADS; else if (k == 3) scr = S_ACCOUNT; else scr = S_SETTINGS;
    sfx_note(SFX_PAGE);
}
static void kb_open(int ctx, const char *head, const char *label, const char *init, int max, bool secret, bool multi, int back)
{
    kb_ctx = ctx; kb_back = back; kb_max = max < (int)sizeof kb_buf - 1 ? max : (int)sizeof kb_buf - 1; kb_secret = secret; kb_multi = multi; kb_shift = false; kb_show = false;
    snprintf(kb_head, sizeof kb_head, "%s", head); snprintf(kb_label, sizeof kb_label, "%s", label); snprintf(kb_buf, sizeof kb_buf, "%s", init); scr = S_KEYB;
}
static void kb_finish(void)
{
    switch (kb_ctx) {
    case K_SEARCH: snprintf(query, sizeof query, "%s", kb_buf); coll[0] = 0; browse = false; start_search(); break;
    case K_WAY: { size_t o = 0; const char *b = kb_buf; if (!strncasecmp(b, "https://", 8)) b += 8; else if (!strncasecmp(b, "http://", 7)) b += 7;
        for (const char *p = b; *p && o < sizeof way_site - 1; p++) if (isalnum((unsigned char)*p) || *p == '.' || *p == '-' || *p == '_') way_site[o++] = *p; way_site[o] = 0; scr = way_site[0] ? S_WAYBACK : S_MORE; break; }
    case K_ACCESS: snprintf(keys_access, sizeof keys_access, "%s", kb_buf); scr = S_ACCOUNT; break;
    case K_SECRET: snprintf(keys_secret, sizeof keys_secret, "%s", kb_buf); scr = S_ACCOUNT; break;
    case K_RTITLE: snprintf(rv_title, sizeof rv_title, "%s", kb_buf); scr = S_RWRITE; break;
    case K_RBODY: snprintf(rv_body, sizeof rv_body, "%s", kb_buf); scr = S_RWRITE; break;
    case K_UPID: snprintf(up_id, sizeof up_id, "%s", kb_buf); scr = S_UPFORM; break;
    case K_PROFILE: { size_t o = 0; for (const char *p = kb_buf; *p && o < sizeof keys_profile - 1; p++) if (isalnum((unsigned char)*p) || *p == '_' || *p == '-') keys_profile[o++] = *p; keys_profile[o] = 0; keys_save(); afav_loaded = false; scr = S_ACCOUNT; break; }
    case K_EDID: snprintf(ed_id, sizeof ed_id, "%s", kb_buf); scr = S_EDIT; break;
    case K_EDTITLE: snprintf(ed_title, sizeof ed_title, "%s", kb_buf); scr = S_EDIT; break;
    case K_EDDESC: snprintf(ed_desc, sizeof ed_desc, "%s", kb_buf); scr = S_EDIT; break;
    case K_UPTITLE: snprintf(up_title, sizeof up_title, "%s", kb_buf); scr = S_UPFORM; break;
    case K_NEWDIR: { char nm[40]; safe_name(kb_buf, nm, sizeof nm); if (nm[0] && strlen(fp_path) + strlen(nm) + 2 < sizeof fp_path) { char np[200]; snprintf(np, sizeof np, "%s%s%s", fp_path, fp_path[strlen(fp_path) - 1] == '/' ? "" : "/", nm); mkdir(np, 0777); snprintf(fp_path, sizeof fp_path, "%s", np); fp_page = 0; fp_dirty = true; } scr = S_FOLDER; break; }
    }
}
static void tail_fit(char *out, size_t n, int f, int sz, const char *s, float maxw)
{
    snprintf(out, n, "%s", s); while (out[0] && tw(f, sz, out) > maxw) memmove(out, out + 1, strlen(out));
}
static bool kbd_char_ok(int ctx, char c)             /* what a USB keyboard may type into each box */
{
    if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.') return true;
    if (ctx == K_ACCESS || ctx == K_SECRET || ctx == K_EDID || ctx == K_UPID || ctx == K_PROFILE) return false;
    if (ctx == K_WAY) return c == '/' || c == ':';
    return true;                                      /* search, titles, descriptions, reviews, folder names: any printable ASCII */
}
static int arrow_t[4];
static void kbd_nav(int dir)                          /* 0 up, 1 down, 2 left, 3 right: jump the pointer to the nearest widget that way */
{
    int cur = reg_cur ^ 1, n = reg_n[cur], base = menu_open ? reg_base[cur] : 0;
    float ox = px, oy = py, area = 1e9f;
    for (int i = base; i < n; i++) { Rect *r = &reg[cur][i]; if (px >= r->x && px < r->x + r->w && py >= r->y && py < r->y + r->h && r->w * r->h < area) { area = r->w * r->h; ox = r->x + r->w / 2; oy = r->y + r->h / 2; } }
    int bi = -1; float bs = 1e9f;
    for (int i = base; i < n; i++) {
        Rect *r = &reg[cur][i]; float cx = r->x + r->w / 2, cy = r->y + r->h / 2;
        if (ox >= r->x && ox < r->x + r->w && oy >= r->y && oy < r->y + r->h) continue;          /* the current widget, or one around it */
        float along = dir == 0 ? oy - cy : dir == 1 ? cy - oy : dir == 2 ? ox - cx : cx - ox;
        float across = dir < 2 ? fmaxf(0, fmaxf(r->x - ox, ox - (r->x + r->w))) : fmaxf(0, fmaxf(r->y - oy, oy - (r->y + r->h)));    /* how far the target sits off to the side of the current spot */
        if (along < 2) continue;
        float sc = along + 2.5f * across; if (sc < bs) { bs = sc; bi = i; }
    }
    if (bi < 0) return;
    Rect *r = &reg[cur][bi]; px = r->x + r->w / 2; py = r->y + r->h / 2; pvalid = true;
    kbd_nav_on = true; nav_ir_x = last_ir_ok ? last_ir_x : -9999; nav_ir_y = last_ir_ok ? last_ir_y : -9999;
    sfx_note(SFX_SELECT);
}
static void kbd_apply(void)                           /* keys that act like Wii Remote buttons */
{
    if (kbd_new) { kbd_new = false; say("Keyboard connected"); }
    bool dpad_screen = (scr == S_PLAYER || scr == S_VIDEO || scr == S_IMAGE || scr == S_FIT) && !menu_open;
    if (dpad_screen) { pressed |= kbd_press; held |= kbd_hold; }                     /* seek, volume, pan: arrows are the D-pad here */
    else for (int i = 0; i < 4; i++) {
        if (kbd_hold & ARROW_BTN[i]) { arrow_t[i]++; if ((kbd_press & ARROW_BTN[i]) || (arrow_t[i] > 18 && (arrow_t[i] - 18) % 5 == 0)) kbd_nav(i); }
        else arrow_t[i] = 0;
    }
    for (int i = 0; i < kq_n; i++) {
        u16 c = kq[i];
        if (c == KS_Escape) pressed |= WPAD_BUTTON_B;
        else if (c == KS_Home) pressed |= WPAD_BUTTON_HOME;                 /* opens or closes the HOME menu, even while typing */
        else if (scr == S_KEYB) continue;             /* typing is read in s_keyb */
        else if (c == KS_BackSpace) pressed |= WPAD_BUTTON_B;
        else if (c == KS_Return || c == KS_KP_Enter) { pressed |= WPAD_BUTTON_A; clickA = true; }      /* click where the pointer is */
        else if (c == KS_Prior) pressed |= WPAD_BUTTON_MINUS;
        else if (c == KS_Next) pressed |= WPAD_BUTTON_PLUS;
        else if (c == ' ' && (scr == S_PLAYER || scr == S_VIDEO)) pressed |= WPAD_BUTTON_A;
        else if (c == '/' && !menu_open && (scr == S_HOME || scr == S_RESULTS || scr == S_CATS || scr == S_MORE || scr == S_ITEM)) {
            kb_open(K_SEARCH, "Search", "Type what you want to find, then pick what to look in", query, 40, false, false, scr); sfx_note(SFX_PAGE); kq_n = 0; return; }
    }
}
static const char *KR[5] = { "1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm", "-_.'!?@:" };
static void s_keyb(void)
{
    bool bk = false; topbar(kb_head, kb_ctx == K_SEARCH ? I_SEARCH : kb_ctx == K_WAY ? I_BROWSER : kb_ctx == K_NEWDIR ? I_FOLDER : I_KEY, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = kb_back; sfx_note(SFX_BACK); return; }
    for (int i = 0; i < kq_n; i++) {                /* typing on a USB keyboard */
        u16 c = kq[i]; size_t l = strlen(kb_buf);
        if (c == KS_BackSpace) { if (l) { kb_buf[l - 1] = 0; sfx_note(SFX_BACK); } }
        else if (c == KS_Return || c == KS_KP_Enter) { if ((kb_ctx == K_SEARCH || kb_ctx == K_WAY) && !kb_buf[0]) say("Type something first"); else { kb_finish(); return; } }
        else if (c >= 32 && c < 127 && kbd_char_ok(kb_ctx, (char)c) && (int)l < kb_max) { kb_buf[l] = (char)c; kb_buf[l + 1] = 0; sfx_note(SFX_KEY); }
    }
    if (kb_ctx != K_SEARCH) text(F_SEMI, 12, kb_label, LM, 80, MUTED, "lm");
    float fh = kb_multi ? 74 : 36, fy = 90;
    rrect_o(LM, fy, CWD, fh, 8, 2, WHITE, PANEL);
    char shown[340]; size_t n = strlen(kb_buf);
    if (kb_secret && !kb_show) { memset(shown, '*', n); shown[n] = 0; } else snprintf(shown, sizeof shown, "%s", kb_buf);
    if (kb_multi) {
        char lines[10][80]; int c = wrap_lines(lines, 10, F_SEMI, 15, shown[0] ? shown : " ", CWD - 24); int st = c > 3 ? c - 3 : 0;
        for (int i = st; i < c; i++) text(F_SEMI, 15, lines[i], LM + 12, fy + 14 + (i - st) * 21, WHITE, "lm");
        char cn[40]; snprintf(cn, sizeof cn, "%d / %d", (int)n, kb_max); text(F_SEMI, 11, cn, RM - 8, fy + fh + 12, MUTED, "rm");
    } else {
        char t[340]; strcat(shown, (app_t / 30) % 2 ? "|" : " "); tail_fit(t, sizeof t, F_SEMI, 17, shown, CWD - 26); text(F_SEMI, 17, t, LM + 12, fy + fh / 2, WHITE, "lm");
    }
    if (kb_ctx == K_SEARCH) {                       /* what to search in */
        float x = LM, y = 134, all = -6;
        for (int i = 0; i < NM; i++) all += tw(F_BOLD, 12, MNAME[i]) + 26;
        x = CX - all / 2;
        for (int i = 0; i < NM; i++) { float w = tw(F_BOLD, 12, MNAME[i]) + 20; bool sel = mtype == i, hv = hit(x, y, w, 28);
            rrect(x, y, w, 28, 14, sel ? WHITE : hv ? PANEL2 : PANEL); text(F_BOLD, 12, MNAME[i], x + w / 2, y + 14, sel ? BGC : WHITE, "mm");
            if (click(x, y, w, 28)) mtype = i; x += w + 6; }
    }
    bool phys_shift = kbd_shift_down();
    float gap = 6, kw = (CWD - 9 * gap) / 10, kh = 30, y0 = 176;
    for (int r = 0; r < 5; r++) {
        float off = (10 - (int)strlen(KR[r])) * (kw + gap) / 2;      /* every row of keys is centered */
        for (int c = 0; KR[r][c]; c++) {
            float x = LM + off + c * (kw + gap), y = y0 + r * 35; bool hv = hit(x, y, kw, kh);
            char ch[2] = { KR[r][c], 0 }; if ((kb_shift || phys_shift) && isalpha((unsigned char)ch[0])) ch[0] = (char)toupper((unsigned char)ch[0]);
            bool lk = kbd_lit_ch(KR[r][c]);
            rrect(x, y + (lk ? 1 : 0), kw, kh, 6, hv || lk ? WHITE : PANEL); text(F_BOLD, 17, ch, x + kw / 2, y + (lk ? 1 : 0) + kh / 2, hv || lk ? BGC : WHITE, "mm");
            if (click(x, y, kw, kh) && (int)strlen(kb_buf) < kb_max) { size_t l = strlen(kb_buf); kb_buf[l] = ch[0]; kb_buf[l + 1] = 0; sfx_note(SFX_KEY); }
        }
    }
    float y = y0 + 5 * 35 + 2; float sw = 90, dw = 100, spw = 150, ow = 130, shw = 90;
    float x = CX - (shw + 6 + spw + 6 + dw + 6 + (kb_secret ? sw + 6 : 0) + (kb_multi ? sw + 6 : 0) + ow) / 2;
    btn_lit = kb_shift || phys_shift;
    if (btn(x, y, shw, kh, "Shift", I_SHIFT, false)) { kb_shift = !kb_shift; } x += shw + 6;
    btn_lit = kbd_lit_sym(' ', 0);
    if (btn(x, y, spw, kh, "Space", -1, false)) { size_t l = strlen(kb_buf); if ((int)l < kb_max && l) { kb_buf[l] = ' '; kb_buf[l + 1] = 0; sfx_note(SFX_KEY); } } x += spw + 6;
    btn_lit = kbd_lit_sym(KS_BackSpace, 0);
    if (btn(x, y, dw, kh, "Delete", I_BKSP, false) || (pressed & WPAD_BUTTON_MINUS)) { size_t l = strlen(kb_buf); if (l) kb_buf[l - 1] = 0; sfx_note(SFX_BACK); } x += dw + 6;
    if (kb_secret) { if (btn(x, y, sw, kh, kb_show ? "Hide" : "Show", -1, false)) kb_show = !kb_show; x += sw + 6; }
    if (kb_multi) { if (btn(x, y, sw, kh, "Line", -1, false)) { size_t l = strlen(kb_buf); if ((int)l < kb_max) { kb_buf[l] = ' '; kb_buf[l + 1] = 0; } } x += sw + 6; }
    const char *okl = kb_ctx == K_SEARCH ? "Search" : "Done";
    btn_lit = kbd_lit_sym(KS_Return, KS_KP_Enter);
    if (btn(x, y, ow, kh, okl, kb_ctx == K_SEARCH ? I_SEARCH : I_OK, true) || (pressed & WPAD_BUTTON_PLUS)) {
        if ((kb_ctx == K_SEARCH || kb_ctx == K_WAY) && !kb_buf[0]) say("Type something first"); else kb_finish();
    }
    hint(kbd_seen ? "Type on the keyboard   Enter Done   Esc Cancel" : "A Type   - Delete   + Done   B Cancel");
}

/* ------------------------------------------------------------------ error + title + home */
static void s_error(void)
{
    int ic = I_WARN; const char *t = "Something went wrong", *m = ""; int code = -err_code;
    switch (err_code) {
    case -101: ic = I_WIFI; t = "No internet connection"; m = "Your Wii is not connected to the internet. Check Wii Settings."; break;
    case -102: ic = I_CLOUD; t = "Can't reach Internet Archive"; m = "No usable reply from the site. It may be down, or your connection dropped."; break;
    case -103: ic = I_HOUR; t = "That took too long"; m = "Internet Archive was slow to answer."; break;
    case -104: ic = I_SHIELD; t = "Secure connection failed"; m = "Archiive could not make a safe connection, so nothing was loaded. Check that your Wii's clock is set correctly."; break;
    case -105: ic = I_HOUR; t = "Internet Archive is busy"; m = "Internet Archive is asking for a pause. Wait a minute."; break;
    case -201: ic = I_NO; t = "This item isn't available"; m = "It was removed or is restricted by Internet Archive."; break;
    case -202: ic = I_LOCK; t = "Request refused"; m = "This needs an account, or a loan through Internet Archive. If you tried to post or upload, check your keys in Account."; break;
    case -302: ic = I_FILE; t = "Too big to open here"; m = "This file is too large for the Wii to open. You can still save it to your SD card from the file list."; break;
    case -401: ic = I_FOLDER; t = "SD card problem"; m = "Archiive could not read or write your SD card. Make sure it is in the slot and not locked."; break;
    case -402: ic = I_FOLDER; t = "Can't save this file"; m = "There is not enough room on the SD card, or the file is 4 GB or bigger, which SD cards formatted as FAT32 cannot hold."; break;
    case -404: ic = I_DOWN; t = "Transfer stopped"; m = "The connection dropped before the file finished."; break;
    case -601: ic = I_WARN; t = "Out of memory"; m = "This is too big to open on a Wii. Try a smaller one."; break;
    case -603: ic = I_FILE; t = "Can't open this file"; m = "The Wii could not play or show this file."; break;
    case -1: ic = I_SEARCH; t = "Nothing found"; m = "No results for that search. Try fewer or different words."; code = 0; break;
    default: break;
    }
    float pw = 500, ph = 300, x = CX - pw / 2, y = 90;
    rrect_o(x, y, pw, ph, 14, 2, LINEC, PANEL);
    icon_c(ic, CX, y + 46, 44, WHITE);
    text(F_BLACK, 22, t, CX, y + 92, WHITE, "mm");
    char lines[4][80]; int n = wrap_lines(lines, 4, F_SEMI, 14, m, pw - 70);
    for (int i = 0; i < n; i++) text(F_SEMI, 14, lines[i], CX, y + 122 + i * 20, MUTED, "mm");
    if (job_err[0]) { char fe[100]; fit(fe, sizeof fe, F_SEMI, 11, job_err, pw - 50); text(F_SEMI, 11, fe, CX, y + ph - 82, LINEC, "mm"); }
    bool retry = err_retry >= 0, bor = err_code == -202 && it.id[0] && err_retry != J_KEYCHK && err_retry != J_REVPOST && err_retry != J_UPLOAD && err_retry != J_EDIT;
    float w1 = btn_w("Try again", false), w2 = btn_w("Back", false), w3 = btn_w("On Internet Archive", false);
    float tot = (retry ? w1 + 10 : 0) + (bor ? w3 + 10 : 0) + w2, bx = CX - tot / 2, by = y + ph - 62;
    if (retry) { if (btn(bx, by, w1, 38, "Try again", -1, true)) { if (err_retry == J_NET) scr = S_CHECK; else scr = S_LOADING; job_start(err_retry); } bx += w1 + 10; }
    if (bor) { if (btn(bx, by, w3, 38, "On Internet Archive", -1, false)) scr = S_BORROW; bx += w3 + 10; }
    if (btn(bx, by, w2, 38, "Back", -1, !retry) || (pressed & WPAD_BUTTON_B)) { scr = err_back; sfx_note(SFX_BACK); }
    if (code) { char cd[32]; snprintf(cd, sizeof cd, "Error AR-%d", code); text(F_SEMI, 11, cd, CX, y + ph + 16, LINEC, "mm"); }
    hint("A Select   B Back");
}
#define FA(c, a) (((c) & 0xFFFFFF00u) | (u32)(a))
static float ramp(int from, int len) { float t = (app_t - from) / (float)len; return t < 0 ? 0 : t > 1 ? 1 : t; }
static float ease_out_back(float t) { const float c1 = 1.9f, c3 = c1 + 1; float u = t - 1; return 1 + c3 * u * u * u + c1 * u * u; }
/* Before the title screen: connects and looks for a newer version. */
static void s_check(void)
{
    spinner(CX, 219);
    text(F_BOLD, 18, "Checking for updates", CX, 278, WHITE, "mm");
    if (job_state == 2) {
        if (jthr_live) { LWP_JoinThread(jthr, NULL); jthr_live = false; }
        job_state = 0; scr = S_TITLE; app_t = 0;                    /* the title's opening runs from its start */
    }
}
static void s_title(void)
{
    /* opening: fade up from black (30 frames), then the logo pops out with a small overshoot, then the text fades in */
    float sc = ease_out_back(ramp(26, 26)); int al = (int)(255 * ramp(52, 16));
    if (T_logo300) { if (sc > 0.02f) { float lw = T_logo300->w, lh = T_logo300->h; GRRLIB_DrawImg(floorf(X(CX - lw * sc / 2)), floorf(130 + lh / 2 - lh * sc / 2), T_logo300, 0, sc, sc, WHITE); } }
    else text(F_BLACK, 40, "Archiive", CX, 160, WHITE, "mm");
    text(F_BLACK, 18, "Browse Internet Archive on your Wii!", CX, 232, FA(MUTED, al), "mm");
    rrect(CX - 70, 290, 140, 40, 20, FA(hit(CX - 70, 290, 140, 40) ? PANEL2 : PANEL, al)); text(F_BOLD, 16, "Press A", CX, 310, FA(WHITE, al), "mm");
    if (click(CX - 70, 290, 140, 40) || (pressed & (WPAD_BUTTON_A | WPAD_BUTTON_B | WPAD_BUTTON_1 | WPAD_BUTTON_2 | WPAD_BUTTON_PLUS))) {
        sfx_note(SFX_PAGE);
        if (job_kind == J_NET && job_rc) { show_error(job_rc, J_NET, S_TITLE); return; }     /* no connection at start-up */
        thumbs_start(); scr = have_newer ? S_UPDATE : S_HOME;
    }
    text(F_SEMI, 11, "Music: \"Cipher\" Kevin MacLeod (incompetech.com)", CX, 380, FA(MUTED, al), "mm");
    text(F_SEMI, 11, "Licensed under Creative Commons: By Attribution 4.0", CX, 396, FA(MUTED, al), "mm");
    text(F_SEMI, 11, "https://creativecommons.org/licenses/by/4.0/", CX, 411, FA(MUTED, al), "mm");
    text(F_SEMI, 11, "Not affiliated with Internet Archive", CX, 448, FA(LINEC, al), "mm");
}
static void s_home(void)
{
    bool sh = false; hdr_slim = true; header(true, &sh); hdr_slim = false;
    if (sh) { kb_open(K_SEARCH, "Search", "Type what you want to find, then pick what to look in", query, 40, false, false, S_HOME); sfx_note(SFX_PAGE); }
    { float x = LM, y = 74, w = CWD, h = 38; bool hv = hit(x, y, w, h);
      rrect_o(x, y, w, h, 19, 2, hv ? HI : LINEC, BGC); icon_c(I_SEARCH, x + 24, y + h / 2, 18, MUTED); text(F_SEMI, 15, "Search Internet Archive", x + 44, y + h / 2, MUTED, "lm");
      if (click(x, y, w, h)) { kb_open(K_SEARCH, "Search", "Type what you want to find, then pick what to look in", query, 40, false, false, S_HOME); sfx_note(SFX_PAGE); } }
    static const struct { const char *n; int ic; } B[5] = { { "Audio", I_WAVE }, { "Video", I_TVS }, { "Images", I_CAMERA }, { "Books", I_BOOKS }, { "More", I_MORE } };
    float gx = 12, bw = (CWD - gx * 4) / 5, bh = 104;
    for (int i = 0; i < 5; i++) {
        float x = LM + i * (bw + gx), y = 160; bool hv = hit(x, y, bw, bh);
        if (hv) rrect_o(x, y, bw, bh, 8, 3, HI, PANEL2); else rrect(x, y, bw, bh, 8, PANEL);
        icon_c(B[i].ic, x + bw / 2, y + 40, 40, WHITE); text(F_BOLD, 17, B[i].n, x + bw / 2, y + 82, WHITE, "mm");
        if (click(x, y, bw, bh)) { if (i == 4) { scr = S_MORE; sfx_note(SFX_PAGE); } else nav_media(i); }
    }
    static const struct { const char *n; int ic; } Y[5] = { { "Favorites", I_STAR }, { "History", I_HIST }, { "Downloads", I_DOWN }, { "Account", I_USER }, { "Settings", I_GEAR } };
    float yw = (CWD - 12 * 4) / 5, yh = 92;
    for (int i = 0; i < 5; i++) {
        float x = LM + i * (yw + 12), y = 292; bool hv = hit(x, y, yw, yh);
        if (hv) rrect_o(x, y, yw, yh, 8, 3, HI, PANEL2); else rrect(x, y, yw, yh, 8, PANEL);
        icon_c(Y[i].ic, x + yw / 2, y + 34, 30, WHITE); text(F_BOLD, 14, Y[i].n, x + yw / 2, y + 70, WHITE, "mm");
        if (click(x, y, yw, yh)) nav_misc(i);
    }
    hint("A Select");
}

/* ------------------------------------------------------------------ more from archive.org */
static void s_more(void)
{
    bool sh = false; header(true, &sh);
    if (sh) { kb_open(K_SEARCH, "Search", "Type what you want to find, then pick what to look in", query, 40, false, false, S_MORE); sfx_note(SFX_PAGE); return; }
    if (pressed & WPAD_BUTTON_B) { scr = S_HOME; sfx_note(SFX_BACK); return; }
    static const struct { const char *n; int ic, m; } M[5] = { { "Software", I_FLOPPY, M_SOFT }, { "Live Music", I_GUITAR, M_LIVE }, { "Data", I_DB, M_DATA }, { "Collections", I_FOLDERS, M_COLL }, { "Web", I_BROWSER, -1 } };
    float gx = 14, tw3 = (CWD - gx * 2) / 3, th = 118;
    for (int i = 0; i < 5; i++) {
        float x = LM + (i % 3) * (tw3 + gx) + (i >= 3 ? (tw3 + gx) / 2 : 0), y = 119 + (i / 3) * (th + 14); bool hv = hit(x, y, tw3, th);
        if (hv) rrect_o(x, y, tw3, th, 8, 3, HI, PANEL2); else rrect(x, y, tw3, th, 8, PANEL);
        icon_c(M[i].ic, x + tw3 / 2, y + 44, 44, WHITE); text(F_BOLD, 18, M[i].n, x + tw3 / 2, y + 94, WHITE, "mm");
        if (click(x, y, tw3, th)) {
            if (M[i].m >= 0) nav_media(M[i].m);
            else { kb_open(K_WAY, "Wayback Machine", "Type a website, like example.com", way_site, 60, false, false, S_MORE); sfx_note(SFX_PAGE); }
        }
    }
    hint("A Select   B Back");
}
static void s_wayback(void)
{
    bool bk = false; topbar("Wayback Machine", I_BROWSER, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_MORE; sfx_note(SFX_BACK); return; }
    char url[160]; snprintf(url, sizeof url, "https://web.archive.org/web/2/%s", way_site);
    qr_draw(url, LM + 130, 230, 5);
    float tx = LM + 290; char lines[6][80]; char msg[200]; snprintf(msg, sizeof msg, "Open this page on a phone or computer to see saved copies of %s.", way_site);
    int n = wrap_lines(lines, 6, F_SEMI, 15, msg, RM - tx);
    for (int i = 0; i < n; i++) text(F_SEMI, 15, lines[i], tx, 130 + i * 22, WHITE, "lm");
    char fs[120]; fit(fs, sizeof fs, F_BOLD, 12, url, RM - tx); text(F_BOLD, 12, fs, tx, 130 + n * 22 + 20, MUTED, "lm");
    if (btn(tx, 330, btn_w("Another site", false), 38, "Another site", I_BROWSER, true)) { kb_open(K_WAY, "Wayback Machine", "Type a website, like example.com", way_site, 60, false, false, S_MORE); sfx_note(SFX_PAGE); }
    hint("B Back");
}

/* ------------------------------------------------------------------ category picker */
static void s_cats(void)
{
    bool sh = false; header(true, &sh);
    if (sh) { kb_open(K_SEARCH, "Search", "Type what you want to find, then pick what to look in", query, 40, false, false, S_CATS); sfx_note(SFX_PAGE); return; }
    if (pressed & WPAD_BUTTON_B) { scr = S_RESULTS; sfx_note(SFX_BACK); return; }
    int n = NCATS[mtype], per = 12, pages = (n + per - 1) / per; if (cat_page >= pages) cat_page = pages - 1;
    { float w = tw(F_BOLD, 13, MNAME[mtype]) + 28; rrect(LM, 74, w, 28, 14, WHITE); text(F_BOLD, 13, MNAME[mtype], LM + w / 2, 88, BGC, "mm"); }
    float gx = 12, bw = (CWD - gx) / 2, bh = 42;
    for (int i = 0; i < per; i++) {
        int k = cat_page * per + i; if (k >= n) break;
        float x = LM + (i % 2) * (bw + gx), y = 112 + (i / 2) * (bh + 8); bool hv = hit(x, y, bw, bh);
        if (hv) rrect_o(x, y, bw, bh, 10, 2, HI, PANEL2); else rrect(x, y, bw, bh, 10, PANEL);
        icon_c(CICON[mtype][k], x + 26, y + bh / 2, 22, WHITE);
        char t[64]; fit(t, sizeof t, F_BOLD, 15, CATS[mtype][k].name, bw - 64); text(F_BOLD, 15, t, x + 48, y + bh / 2, WHITE, "lm");
        if (click(x, y, bw, bh)) { cat = k; browse = true; start_search(); }
    }
    if (pages > 1) {
        char pg[64]; snprintf(pg, sizeof pg, "Page %d of %d", cat_page + 1, pages); text(F_SEMI, 12, pg, CX, 425, MUTED, "mm");
        if ((pressed & WPAD_BUTTON_PLUS) && cat_page < pages - 1) { cat_page++; sfx_note(SFX_PAGE); }
        if ((pressed & WPAD_BUTTON_MINUS) && cat_page > 0) { cat_page--; sfx_note(SFX_PAGE); }
    }
    hint(pages > 1 ? "A Open   B Back   + - Page" : "A Open   B Back");
}

/* ------------------------------------------------------------------ results and item */
static void s_results(void)
{
    bool sh = false; header(true, &sh);
    if (sh) { kb_open(K_SEARCH, "Search", "Type what you want to find, then pick what to look in", query, 40, false, false, S_RESULTS); sfx_note(SFX_PAGE); return; }
    int backto = rlist != RM_SEARCH ? S_HOME : browse ? S_HOME : S_KEYB;
    if (pressed & WPAD_BUTTON_B) { if (backto == S_KEYB) kb_open(K_SEARCH, "Search", "Type what you want to find, then pick what to look in", query, 40, false, false, S_HOME); else scr = backto; sfx_note(SFX_BACK); return; }
    bool cchip = browse && rlist == RM_SEARCH && !coll[0];
    const char *chip = rlist == RM_FAV ? "Favorites" : rlist == RM_HIST ? "History" : coll[0] ? coll : browse ? CATS[mtype][cat].name : MNAME[mtype];
    { float w = fminf(tw(F_BOLD, 13, chip) + 28 + (cchip ? 22 : 0), 330); bool hvc = cchip && hit(LM, 74, w, 28);
      rrect(LM, 74, w, 28, 14, hvc ? HI : WHITE); { char cf[100]; fit(cf, sizeof cf, F_BOLD, 13, chip, w - 28 - (cchip ? 22 : 0)); text(F_BOLD, 13, cf, LM + 14, 88, BGC, "lm"); } if (cchip) icon_c(I_ALL, LM + w - 18, 88, 14, BGC);
      if (cchip && click(LM, 74, w, 28)) { scr = S_CATS; sfx_note(SFX_PAGE); return; } }
    char cnt[64]; if (rlist == RM_SEARCH) { if (browse) snprintf(cnt, sizeof cnt, "%ld results", numfound); else snprintf(cnt, sizeof cnt, "%ld results in %s", numfound, MNAME[mtype]); } else snprintf(cnt, sizeof cnt, "%d saved", nres);
    if (nres) text(F_SEMI, 12, cnt, RM, 88, MUTED, "rm");
    if (!nres) { text(F_BLACK, 20, rlist == RM_FAV ? "No favorites yet" : rlist == RM_HIST ? "No history yet" : "Nothing here", CX, 250, WHITE, "mm"); }
    int per = 5, pages = (nres + per - 1) / per; if (rpage >= pages) rpage = pages - 1; if (rpage < 0) rpage = 0;
    int mi = rlist == RM_SEARCH ? mtype : -1; int rowic = rlist != RM_SEARCH ? I_STAR : browse ? CICON[mtype][cat < NCATS[mtype] ? cat : 0] : MICON[mtype]; (void)mi;
    for (int i = 0; i < per; i++) {
        int k = rpage * per + i; if (k >= nres) break;
        float y = 112 + i * 60; bool hv = hit(LM, y, CWD, 54);
        if (hv) rrect_o(LM, y, CWD, 54, 8, 2, HI, PANEL2); else rrect(LM, y, CWD, 54, 8, PANEL);
        rrect(LM + 6, y + 3, 48, 48, 6, PANEL2); { const Img *tm = NULL; { thumb_want(k); tm = thumb_get(k); } if (tm) thumb_draw(tm, LM + 7, y + 4, 46, 46); else icon_c(rowic, LM + 30, y + 27, 24, MUTED); }
        char t[96]; fit(t, sizeof t, F_BOLD, 15, res[k].title, CWD - 100); text(F_BOLD, 15, t, LM + 64, y + 19, HI == RGB(255,255,255) ? WHITE : C_HI, "lm");
        char sub[120]; if (rlist == RM_SEARCH) snprintf(sub, sizeof sub, "%s%s%s", res[k].creator, res[k].creator[0] && res[k].year[0] ? "  -  " : "", res[k].year); else snprintf(sub, sizeof sub, "%s", res[k].id);
        char fs[120]; fit(fs, sizeof fs, F_SEMI, 12, sub[0] ? sub : MNAME[mtype], CWD - 100); text(F_SEMI, 12, fs, LM + 64, y + 39, MUTED, "lm");
        if (click(LM, y, CWD, 54)) {
            if (mtype == M_COLL && rlist == RM_SEARCH && !coll[0]) { snprintf(coll, sizeof coll, "%s", res[k].id); browse = true; start_search(); sfx_note(SFX_PAGE); return; }
            open_item(res[k].id, S_RESULTS); cur_icon = rowic; }
    }
    {
        bool more = rlist == RM_SEARCH && (long)apg * MAX_RES < numfound, less = rlist == RM_SEARCH && apg > 1;
        if (pages > 1 || more || less) {
            char pg[80]; long tot = rlist == RM_SEARCH ? (numfound + 4) / 5 : pages; long cur = rlist == RM_SEARCH ? (long)(apg - 1) * (MAX_RES / 5) + rpage + 1 : rpage + 1;
            snprintf(pg, sizeof pg, "Page %ld of %ld", cur, tot); text(F_SEMI, 12, pg, CX, 424, MUTED, "mm");
            if (pressed & WPAD_BUTTON_PLUS) { if (rpage < pages - 1) { rpage++; sfx_note(SFX_PAGE); } else if (more) { search_page(1); return; } }
            if (pressed & WPAD_BUTTON_MINUS) { if (rpage > 0) { rpage--; sfx_note(SFX_PAGE); } else if (less) { search_page(-1); return; } }
        }
        hint(!nres ? "B Back" : pages > 1 || more || less ? "A Open   B Back   + - Page" : "A Open   B Back");
    }
}

static int pl_len = 0, pl_len_pend = 0; static char pl_title[100]; static bool pl_from_item = true; static char pl_path[260];
static void start_fetch(int idx, int mode)
{
    IFile *f = &it.f[idx]; char enc_id[300], enc_n[900], nm[160], idn[100]; if (mode == F_PLAY || mode == F_VIDEO) pl_len_pend = f->len;
    url_encode(it.id, enc_id, sizeof enc_id); enc_path(f->name, enc_n, sizeof enc_n);
    if (strlen(enc_id) + strlen(enc_n) > 700) { snprintf(job_err, sizeof job_err, "The file name is too long"); show_error(-302, -1, scr); return; }
    snprintf(fx_url, sizeof fx_url, "https://archive.org/download/%s/%s", enc_id, enc_n);
    const char *base = strrchr(f->name, '/'); base = base ? base + 1 : f->name; safe_name(base, nm, sizeof nm); if (!nm[0]) snprintf(nm, sizeof nm, "file");
    if (!store_ok()) { snprintf(job_err, sizeof job_err, "No SD card found"); show_error(-401, -1, scr); return; }
    if (mode == F_SAVE) {
        if (f->size >= 4294967295LL) { snprintf(job_err, sizeof job_err, "FAT32 cannot hold a file this big"); show_error(-402, -1, scr); return; }
        safe_name(it.id, idn, sizeof idn); snprintf(fx_path, sizeof fx_path, "%s/%s", dl_dir, idn); mkdirs(fx_path); snprintf(fx_path, sizeof fx_path, "%s/%s/%s", dl_dir, idn, nm);
    } else {
        if (f->size >= 4294967295LL) { snprintf(job_err, sizeof job_err, "FAT32 cannot hold a file this big"); show_error(-402, -1, scr); return; }   /* only the SD card's own limit */
        clear_cache(); snprintf(fx_path, sizeof fx_path, ROOT "/cache/%s", nm);
    }
    fx_idx = idx; fx_mode = mode; go_load(J_FETCH, scr == S_FILES ? S_FILES : S_ITEM);
}
static int img_mode = 0, ipos = 0, bpage = 0;       /* 0 item pictures, 1 book pages, 2 file from SD */
static Img cur_img; static bool have_img = false; static int zoom = 0; static float panx = 0, pany = 0; static char img_title[100];
static void start_image(int pos)           /* pos indexes ilist */
{
    ipos = pos; img_mode = 0; IFile *f = &it.f[ilist[pos]]; char eid[300], en[900]; url_encode(it.id, eid, sizeof eid); enc_path(f->name, en, sizeof en);
    snprintf(img_url, sizeof img_url, "https://archive.org/download/%s/%s", eid, en); snprintf(img_title, sizeof img_title, "%s", it.title);
    /* Big pictures: JPEGs up to 24 MB are shrunk while they decode. Anything bigger, and big PNGs the Wii cannot decode, use archive.org's own smaller copy of the cover. */
    if (f->size > 24L * 1048576 || (f->kind == K_PNG && f->size > 1500L * 1024)) {
        snprintf(img_url, sizeof img_url, "https://archive.org/services/img/%s", eid); say("Showing a smaller copy, the original is too big for the Wii");
    }
    go_load(J_IMG, have_img ? S_IMAGE : (scr == S_FILES ? S_FILES : S_ITEM));
}
static void start_page(int n)
{
    if (n < 0 || n >= it.imagecount) return; bpage = n; img_mode = 1; char eid[300]; url_encode(it.id, eid, sizeof eid);
    snprintf(img_url, sizeof img_url, "https://%s/BookReader/BookReaderImages.php?id=%s&itemPath=%s&server=%s&page=n%d&scale=2", it.server, eid, it.dir, it.server, n);
    snprintf(img_title, sizeof img_title, "%s", it.title);
    go_load(J_IMG, have_img ? S_IMAGE : S_ITEM);
}
static bool start_audio_file(const char *path, const char *title, bool from_item)
{
    AudioSrc s; size_t l = strlen(path); bool ok = false;
    if (l > 4 && !strcasecmp(path + l - 4, ".mp3")) ok = src_mp3_open(path, &s); else ok = src_ogg_open(path, &s);
    if (!ok) return false;
    audio_music_stop(); if (!audio_music_start(&s)) return false;
    pl_len = s.total_seconds > 0 ? s.total_seconds : from_item ? pl_len_pend : 0; if (pl_len <= 0 && l > 4 && !strcasecmp(path + l - 4, ".mp3")) pl_len = audio_mp3_seconds(path); audio_peak = 0; audio_music_volume(set_volume); snprintf(pl_title, sizeof pl_title, "%s", title); pl_from_item = from_item; snprintf(pl_path, sizeof pl_path, "%s", path); scr = S_PLAYER; return true;
}
static int vid_len = 0; static Video *vid = NULL; static int vid_t = 0; static bool vid_paused = false; static char vid_err[100];
static bool start_video_file(const char *path)
{
    if (vid) { video_close(vid); vid = NULL; }
    vid = video_open(path, vid_err, sizeof vid_err); if (!vid) { snprintf(job_err, sizeof job_err, "%s", vid_err); return false; }
    vid_paused = false; vid_t = 0; scr = S_VIDEO; return true;
}

static void s_item(void)
{
    bool sh = false; header(true, &sh); if (sh) { kb_open(K_SEARCH, "Search", "Type what you want to find, then pick what to look in", query, 40, false, false, S_ITEM); return; }
    int mt = !strcmp(it.mtype, "audio") ? M_AUDIO : !strcmp(it.mtype, "movies") ? M_VIDEO : !strcmp(it.mtype, "image") ? M_IMAGE : !strcmp(it.mtype, "texts") ? M_BOOK : !strcmp(it.mtype, "software") ? M_SOFT : !strcmp(it.mtype, "etree") ? M_LIVE : !strcmp(it.mtype, "data") ? M_DATA : !strcmp(it.mtype, "collection") ? M_COLL : -1;
    rrect(LM, 96, 200, 200, 6, PANEL2); { thumb_want(MAX_RES); const Img *cv = thumb_get(MAX_RES); if (cv) thumb_draw(cv, LM + 4, 100, 192, 192); else icon_c(cur_icon >= 0 ? cur_icon : mt >= 0 ? MICON[mt] : I_FILE, LM + 100, 196, 80, MUTED); }
    float tx = LM + 220, tw_ = RM - tx;
    char t[96]; fit(t, sizeof t, F_BLACK, 24, it.title, tw_); text(F_BLACK, 24, t, tx, 112, WHITE, "lm");
    char sub[140]; snprintf(sub, sizeof sub, "%s%s%s%s%s", it.creator, it.creator[0] && it.year[0] ? "  -  " : "", it.year, (it.creator[0] || it.year[0]) ? "  -  " : "", mt >= 0 ? MNAME[mt] : it.mtype);
    char fs[140]; fit(fs, sizeof fs, F_SEMI, 13, sub, tw_); text(F_SEMI, 13, fs, tx, 144, MUTED, "lm");
    char lines[5][80]; int n = wrap_lines(lines, 5, F_SEMI, 14, it.desc[0] ? it.desc : "No description.", tw_);
    for (int i = 0; i < n && i < 4; i++) text(F_SEMI, 14, lines[i], tx, 172 + i * 20, WHITE, "lm");
    /* what can this device do with it */
    int big_vid = -1; for (int i = 0; i < it.nf; i++) if (VID_TOO_BIG(&it.f[i]) && (big_vid < 0 || (long)it.f[i].w * it.f[i].h < (long)it.f[big_vid].w * it.f[big_vid].h)) big_vid = i;
    int vi = best_video(); const char *cap = ""; const char *plabel = NULL; int pic = I_PLAY; int pact = 0;
    if (it.restricted) { cap = "Lent by Internet Archive"; plabel = "Borrow"; pic = I_LOCK; pact = 9; }
    else if (mt == M_AUDIO && np) { plabel = "Play"; pact = 1; }
    else if (mt == M_VIDEO && vi >= 0) { if (it.f[vi].kind == K_MP4 && it.f[vi].w * it.f[vi].h > 854 * 480) cap = "Large video, it may be choppy"; plabel = "Watch"; pic = I_FILM; pact = 2; }
    else if (mt == M_IMAGE && ni) { plabel = "View"; pic = I_IMAGE; pact = 3; }
    else if (mt == M_BOOK && it.imagecount > 0 && it.server[0]) { plabel = "Read"; pic = I_BOOK; pact = 4; }
    else if (mt == M_VIDEO && big_vid >= 0) { static char bc[120]; snprintf(bc, sizeof bc, "Too big to play (%dx%d). Up to 480p plays.", it.f[big_vid].w, it.f[big_vid].h); cap = bc; }
    else if (mt == M_VIDEO || mt == M_AUDIO || mt == M_IMAGE) cap = "The Wii can't play this one";
    text(F_SEMI, 12, cap, tx, 270, MUTED, "lm");
    float by = 290, bx = tx;
    if (plabel) {
        float pw = btn_w(plabel, true);
        if (btn(bx, by, pw, 36, plabel, pic, true) || (pressed & WPAD_BUTTON_2)) {
            if (pact == 1) { play_pos = 0; pl_from_item = true; start_fetch(plist[0], F_PLAY); }
            else if (pact == 2) start_fetch(vi, F_VIDEO); else if (pact == 3) { have_img = false; start_image(0); } else if (pact == 4) { have_img = false; start_page(0); } else scr = S_BORROW;
        }
        bx += pw + 8;
    }
    float fw = btn_w("Files", true); if (btn(bx, by, fw, 36, "Files", I_FILE, !plabel)) { scr = S_FILES; rpage = 0; sfx_note(SFX_PAGE); }
    bx = tx; by = 334;
    char rl[32]; snprintf(rl, sizeof rl, "Reviews (%d)", it.nrev); float rw = btn_w(rl, true);
    if (btn(bx, by, rw, 36, rl, I_CHAT, false)) { rpage = 0; scr = S_REVIEWS; sfx_note(SFX_PAGE); } bx += rw + 8;
    bool fav = elist_has(&favs, it.id); float ffw = btn_w(fav ? "Favorited" : "Favorite", true);
    if (btn(bx, by, ffw, 36, fav ? "Favorited" : "Favorite", I_STAR, false)) { if (fav) elist_remove(&favs, it.id); else elist_add_front(&favs, it.id, it.title); elist_save(&favs); sfx_note(SFX_TOGGLE); } bx += ffw + 8;
    if (pressed & WPAD_BUTTON_B) { scr = item_back == S_RESULTS || item_back == S_HOME ? S_RESULTS : item_back; if (scr == S_RESULTS && rlist == RM_SEARCH && !nres) scr = S_HOME; sfx_note(SFX_BACK); }
    hint("A Select   B Back");
}

/* ------------------------------------------------------------------ files, reviews, borrow */
static void open_file_item(int idx)
{
    IFile *f = &it.f[idx];
    if (f->kind == K_MP3 || f->kind == K_OGGA) { play_pos = -1; for (int i = 0; i < np; i++) if (plist[i] == idx) play_pos = i; start_fetch(idx, F_PLAY); }
    else if (IS_VID(f->kind)) start_fetch(idx, F_VIDEO);
    else if (f->kind == K_JPG || f->kind == K_PNG) { have_img = false; int p = 0; for (int i = 0; i < ni; i++) if (ilist[i] == idx) p = i; start_image(p); }
    else say("This type is download only. Use the Save button.");
}
static void s_files(void)
{
    bool bk = false; topbar("Files", I_FILE, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_ITEM; sfx_note(SFX_BACK); return; }
    if (it.restricted) { text(F_SEMI, 12, "Lent by Internet Archive. Files may need a loan.", LM, 80, MUTED, "lm"); }
    int per = 5, pages = (it.nf + per - 1) / per; if (rpage >= pages) rpage = pages - 1; if (rpage < 0) rpage = 0;
    if (!it.nf) text(F_SEMI, 15, "No files listed for this item.", CX, 220, MUTED, "mm");
    for (int i = 0; i < per; i++) {
        int k = rpage * per + i; if (k >= it.nf) break; IFile *f = &it.f[k];
        float y = 96 + i * 62, rw = CWD - 60; bool hv = hit(LM, y, rw, 54);
        if (hv) rrect_o(LM, y, rw, 54, 8, 2, HI, PANEL2); else rrect(LM, y, rw, 54, 8, PANEL);
        int ic = (f->kind == K_MP3 || f->kind == K_OGGA) ? I_MUSIC : IS_VID(f->kind) ? I_FILM : (f->kind == K_JPG || f->kind == K_PNG) ? I_IMAGE : I_FILE;
        rrect(LM + 8, y + 7, 40, 40, 6, PANEL2); icon_c(ic, LM + 28, y + 27, 18, MUTED);
        char nm[120]; fit(nm, sizeof nm, F_BOLD, 14, f->name, rw - 76); text(F_BOLD, 14, nm, LM + 60, y + 19, WHITE, "lm");
        char sz[24]; fmt_size(f->size, sz, sizeof sz); char sb[80]; snprintf(sb, sizeof sb, "%s  -  %s", sz, VID_TOO_BIG(f) ? "Too big to play (save only)" : kind_label(f->kind, 0)); text(F_SEMI, 12, sb, LM + 60, y + 38, MUTED, "lm");
        float sx = LM + rw + 8; bool sv = hit(sx, y, 52, 54); rrect(sx, y, 52, 54, 8, sv ? WHITE : PANEL); icon_c(I_DOWN, sx + 26, y + 27, 22, sv ? BGC : WHITE);
        if (click(sx, y, 52, 54)) { if (!store_ok()) { start_fetch(k, F_SAVE); return; } fp_save = k; fp_back = scr; snprintf(fp_path, sizeof fp_path, "%s", dl_dir); fp_page = 0; fp_dirty = true; scr = S_FOLDER; sfx_note(SFX_PAGE); return; }
        if (click(LM, y, rw, 54)) { if (it.restricted) scr = S_BORROW; else open_file_item(k); return; }
    }
    if (pages > 1) {
        char pg[40]; snprintf(pg, sizeof pg, "Page %d of %d", rpage + 1, pages); text(F_SEMI, 12, pg, CX, 418, MUTED, "mm");
        if ((pressed & WPAD_BUTTON_PLUS) && rpage < pages - 1) { rpage++; sfx_note(SFX_PAGE); }
        if ((pressed & WPAD_BUTTON_MINUS) && rpage > 0) { rpage--; sfx_note(SFX_PAGE); }
    }
    hint(pages > 1 ? "A Open   B Back   + - Page" : "A Open   B Back");
}
static void stars_draw(float x, float y, int n, float sz)
{ for (int i = 0; i < 5; i++) icon_c(I_STAR, x + i * (sz + 3) + sz / 2, y, sz, i < n ? WHITE : RGB(120, 124, 133)); }
static void s_reviews(void)
{
    bool bk = false; char right[40]; snprintf(right, sizeof right, "%d reviews", it.nrev); topbar("Reviews", I_CHAT, right, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_ITEM; sfx_note(SFX_BACK); return; }
    int per = 2, pages = (it.nrev + per - 1) / per; if (rpage >= pages) rpage = pages - 1; if (rpage < 0) rpage = 0;
    if (!it.nrev) { text(F_BLACK, 20, "No reviews yet", CX, 190, WHITE, "mm"); text(F_SEMI, 14, "Reviews on Internet Archive are also the comments for an item.", CX, 222, MUTED, "mm"); }
    for (int i = 0; i < per; i++) {
        int k = rpage * per + i; if (k >= it.nrev) break; Rev *r = &it.rv[k]; float y = 80 + i * 126;
        rrect(LM, y, CWD, 118, 8, PANEL);
        stars_draw(LM + 14, y + 20, r->stars, 14);
        char t[100]; fit(t, sizeof t, F_BOLD, 14, r->title[0] ? r->title : "Review", CWD - 180); text(F_BOLD, 14, t, LM + 110, y + 20, WHITE, "lm");
        char by[60]; snprintf(by, sizeof by, "%s", r->by); text(F_SEMI, 12, by, RM - 12, y + 20, MUTED, "rm");
        char lines[6][80]; int n = wrap_lines(lines, 6, F_SEMI, 13, r->body, CWD - 28);
        for (int j = 0; j < n && j < 4; j++) text(F_SEMI, 13, lines[j], LM + 14, y + 46 + j * 18, WHITE, "lm");
    }
    if (pages > 1) { char pg[48]; snprintf(pg, sizeof pg, "Page %d of %d   + -", rpage + 1, pages); text(F_SEMI, 12, pg, CX, 346, MUTED, "mm");
        if ((pressed & WPAD_BUTTON_PLUS) && rpage < pages - 1) { rpage++; sfx_note(SFX_PAGE); } if ((pressed & WPAD_BUTTON_MINUS) && rpage > 0) { rpage--; sfx_note(SFX_PAGE); } }
    float w = btn_w("Write a review", true);
    if (btn(LM, 376, w, 38, "Write a review", I_CHAT, true)) {
        if (!keys_user[0]) { say("Sign in first (Account)"); scr = S_ACCOUNT; }
        else { rv_title[0] = rv_body[0] = 0; up_stars = 0; scr = S_RWRITE; }
    }
    hint("A Select   B Back   + - Page");
}
static int conf_act, conf_back; static char conf_head[60], conf_msg[260], conf_yes[24], conf_arg[260];
enum { C_DELFILE, C_CLEARHIST, C_SIGNOUT, C_POSTREV, C_UPLOAD, C_CLEARCACHE, C_EDIT };
static void confirm(int act, const char *head, const char *msg, const char *yes, const char *arg, int back)
{ conf_act = act; conf_back = back; snprintf(conf_head, sizeof conf_head, "%s", head); snprintf(conf_msg, sizeof conf_msg, "%s", msg); snprintf(conf_yes, sizeof conf_yes, "%s", yes); snprintf(conf_arg, sizeof conf_arg, "%s", arg ? arg : ""); scr = S_CONFIRM; }
static void s_rwrite(void)
{
    bool bk = false; topbar("Write a review", I_CHAT, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_REVIEWS; sfx_note(SFX_BACK); return; }
    char t[100]; fit(t, sizeof t, F_SEMI, 13, it.title, CWD); text(F_SEMI, 13, t, LM, 82, MUTED, "lm");
    text(F_SEMI, 14, "Stars", LM, 116, WHITE, "lm");
    for (int i = 0; i < 5; i++) { float x = LM + 80 + i * 46; bool hv = hit(x - 4, 96, 40, 40); icon_c(I_STAR, x + 16, 116, hv ? 34 : 30, i < up_stars ? WHITE : RGB(120, 124, 133)); if (click(x - 4, 96, 40, 40)) up_stars = i + 1; }
    float w = CWD;
    if (btn(LM, 150, w, 36, rv_title[0] ? rv_title : "Add a title", -1, false)) kb_open(K_RTITLE, "Review title", "Short title for your review", rv_title, 55, false, false, S_RWRITE);
    { bool hv = hit(LM, 196, w, 104); rrect(LM, 196, w, 104, 8, hv ? PANEL2 : PANEL);
      char lines[8][80]; int c = wrap_lines(lines, 8, F_SEMI, 14, rv_body[0] ? rv_body : "Click to write your review", w - 28);
      for (int i = 0; i < c && i < 5; i++) text(F_SEMI, 14, lines[i], LM + 14, 216 + i * 20, rv_body[0] ? WHITE : MUTED, "lm");
      if (click(LM, 196, w, 104)) kb_open(K_RBODY, "Review", "Write what you think (up to 280 characters)", rv_body, 280, false, true, S_RWRITE); }
    char info[120]; snprintf(info, sizeof info, "Posts publicly on Internet Archive under your account name%s%s", keys_profile[0] ? ": " : "", keys_profile); text(F_SEMI, 12, info, LM, 322, MUTED, "lm");
    bool ready = up_stars > 0 && rv_title[0] && rv_body[0]; float pw = btn_w("Post review", true);
    if (btn(LM, 346, pw, 38, ready ? "Post review" : "Fill in all three", ready ? I_OK : -1, ready) && ready) confirm(C_POSTREV, "Post this review?", "It will be public on Internet Archive under your account.", "Post", "", S_RWRITE);
    hint("A Select   B Back");
}
static void s_borrow(void)
{
    bool bk = false; topbar("Borrow on Internet Archive", I_LOCK, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_ITEM; sfx_note(SFX_BACK); return; }
    char url[200]; snprintf(url, sizeof url, "https://archive.org/details/%s", it.id);
    qr_draw(url, LM + 130, 230, 5);
    float tx = LM + 290; char lines[6][80]; int n = wrap_lines(lines, 6, F_SEMI, 15, "Some items are lent through Internet Archive's Borrow program. Open this page on a phone or computer to borrow it.", RM - tx);
    for (int i = 0; i < n; i++) text(F_SEMI, 15, lines[i], tx, 130 + i * 22, WHITE, "lm");
    char fs[120]; fit(fs, sizeof fs, F_BOLD, 12, url, RM - tx); text(F_BOLD, 12, fs, tx, 130 + n * 22 + 20, MUTED, "lm");
    hint("B Back");
}

/* ------------------------------------------------------------------ loading, finishing jobs */
static char done_head[60], done_msg[200], done_url[200]; static int done_next = S_HOME;
static void finish_done(const char *h, const char *m, const char *url, int next) { snprintf(done_head, sizeof done_head, "%s", h); snprintf(done_msg, sizeof done_msg, "%s", m); snprintf(done_url, sizeof done_url, "%s", url ? url : ""); done_next = next; scr = S_DONE; sfx_note(SFX_PAGE); }
static bool dl_dirty = true; static bool vid_from_dl = false;
static void job_finish(void)
{
    if (jthr_live) { LWP_JoinThread(jthr, NULL); jthr_live = false; }
    job_state = 0;
    if (cancelled) { scr = load_back; sfx_note(SFX_BACK); return; }
    if (job_rc) { show_error(job_rc, job_kind, load_back); return; }
    switch (job_kind) {
    case J_FAVSYNC: afav_loaded = true; show_favs(); sfx_note(SFX_PAGE); break;
    case J_SEARCH: thumbs_reset(); scr = S_RESULTS; rpage = pend_last ? (nres + 4) / 5 - 1 : 0; pend_last = false; sfx_note(SFX_PAGE); break;
    case J_META: if (thm[MAX_RES].im.tex) img_free(&thm[MAX_RES].im); free(thm[MAX_RES].data); thm[MAX_RES].data = NULL; thm[MAX_RES].st = 0; th_gen++; item_caps(); elist_add_front(&hist, it.id, it.title); elist_save(&hist); scr = S_ITEM; sfx_note(SFX_PAGE); break;
    case J_FETCH:
        if (fx_mode == F_SAVE) { dl_dirty = true; say("Saved to your SD card"); scr = load_back; }
        else if (fx_mode == F_PLAY) { vid_from_dl = false; if (!start_audio_file(fx_path, it.title, true)) { snprintf(job_err, sizeof job_err, "The audio file could not be opened"); show_error(-603, -1, load_back); } }
        else { vid_from_dl = false; vid_len = pl_len_pend > 0 ? pl_len_pend : video_file_seconds(fx_path); if (!start_video_file(fx_path)) show_error(-603, -1, load_back); }
        break;
    case J_IMG: {
        Img n; char e[100]; bool ok = img_load((u8 *)g_mem, g_memlen, 1024, &n, e, sizeof e); free(g_mem); g_mem = NULL; g_memlen = 0;
        if (!ok) { snprintf(job_err, sizeof job_err, "%s", e); show_error(-603, -1, load_back); break; }
        if (have_img) img_free(&cur_img);
        cur_img = n; have_img = true; zoom = 0; panx = pany = 0; scr = S_IMAGE; sfx_note(SFX_PAGE); break; }
    case J_KEYCHK: afav_loaded = false; snprintf(keys_user, sizeof keys_user, "%s", ks_user); keys_save(); say("Signed in"); scr = S_ACCOUNT; break;
    case J_REVPOST: finish_done("Review posted", "It can take a minute to appear on Internet Archive.", NULL, S_REVIEWS); break;
    case J_EDIT: { char u[200]; snprintf(u, sizeof u, "https://archive.org/details/%s", ed_id); finish_done("Item updated", "Changes can take a few minutes to show on Internet Archive. Scan to open the page.", u, S_HOME); ed_title[0] = ed_desc[0] = 0; break; }
    case J_UPLOAD: { char u[200]; snprintf(u, sizeof u, "https://archive.org/details/%s", up_id); finish_done("Upload sent", "It can take a few minutes to appear on Internet Archive. Scan to open the page.", u, S_HOME); break; }
    }
}
static void s_loading(void)
{
    header(false, NULL);
    const bool xfer = job_kind == J_FETCH || job_kind == J_IMG || job_kind == J_UPLOAD;
    const float cy = xfer ? 160.0f : 214.0f;           /* the whole group (circle, message, bar, button) is centered on the screen */
    spinner(CX, cy);
    const char *msg = cancelled ? "Stopping..." : job_kind == J_SEARCH ? "Searching Internet Archive..." : job_kind == J_META ? "Opening item..." : job_kind == J_KEYCHK ? "Checking your keys..." : job_kind == J_REVPOST ? "Posting review..." : job_msg[0] ? job_msg : "Loading...";
    text(F_BLACK, 22, msg, CX, cy + 62, WHITE, "mm");
    if (xfer && job_got > 0) {
        if (job_total > 0) { float frac = (float)job_got / job_total; if (frac > 1) frac = 1; rrect(CX - 160, cy + 94, 320, 10, 5, PANEL); rrect(CX - 160, cy + 94, fmaxf(10, 320 * frac), 10, 5, WHITE);
            char b[64]; snprintf(b, sizeof b, "%.1f of %.1f MB", job_got / 1048576.0, job_total / 1048576.0); text(F_SEMI, 13, b, CX, cy + 122, MUTED, "mm"); }
        else { char b[64]; snprintf(b, sizeof b, "%.1f MB", job_got / 1048576.0); text(F_SEMI, 13, b, CX, cy + 100, MUTED, "mm"); }
    }
    if (xfer && !cancelled) { float w = btn_w("Cancel", false); if (btn(CX - w / 2, cy + 150, w, 38, "Cancel", -1, false) || (pressed & WPAD_BUTTON_B)) { cancelled = true; net_cancel = 1; } }
    hint(xfer ? "B Cancel" : "Working");
    if (job_state == 2) job_finish();
}

/* ------------------------------------------------------------------ updating the app */
static void s_update(void)
{
    header(false, NULL);
    bool busy = job_kind == J_SELF && job_state != 0;
    if (busy && job_state == 2) {                                   /* finished */
        if (jthr_live) { LWP_JoinThread(jthr, NULL); jthr_live = false; }
        job_state = 0; busy = false;
        if (!job_rc) self_done = true;
        else if (cancelled) say("Update stopped");
        else say(job_rc <= -700 || job_rc == -401 ? job_err : "The update couldn't be downloaded");
        sfx_note(SFX_PAGE);
    }
    float y = 110;
    rrect_o(CX - 240, y, 480, 220, 14, 2, LINEC, PANEL);
    icon_c(self_done ? I_OK : I_DOWN, CX, y + 46, 44, WHITE);
    char t[60];
    if (self_done) snprintf(t, sizeof t, "Updated to %s", newer.version);
    else if (busy) snprintf(t, sizeof t, "%s", cancelled ? "Stopping..." : self_phase == 3 ? "Unpacking..." : self_phase == 2 ? "Checking the download..." : "Downloading...");
    else snprintf(t, sizeof t, "Version %s is out", newer.version);
    text(F_BLACK, 22, t, CX, y + 100, WHITE, "mm");
    if (self_done) {
        if (btn(CX - 90, y + 150, 180, 38, "Exit", -1, false)) running = false;
        hint("A Select");
    } else if (busy) {
        float frac = self_total > 0 ? (float)self_got / self_total : 0; if (frac > 1) frac = 1;
        rrect(CX - 160, y + 128, 320, 10, 5, BGC); rrect(CX - 160, y + 128, fmaxf(10, 320 * frac), 10, 5, WHITE);
        if (self_phase == 1 && !cancelled && (btn(CX - 60, y + 158, 120, 38, "Cancel", -1, false) || (pressed & WPAD_BUTTON_B))) { cancelled = true; net_cancel = 1; }
        hint(self_phase == 1 ? "B Cancel" : "Working");
    } else {
        if (btn(CX - 190, y + 150, 180, 38, "Update", -1, false)) { self_phase = 1; self_got = self_total = 0; job_start(J_SELF); sfx_note(SFX_PAGE); return; }
        if (btn(CX + 10, y + 150, 180, 38, "Not now", -1, false) || (pressed & WPAD_BUTTON_B)) { have_newer = false; scr = S_HOME; sfx_note(SFX_BACK); }
        hint("A Select   B Not now");
    }
}

/* ------------------------------------------------------------------ player, video, image */
static int player_vol_max = 5;
static void leave_player(void) { audio_music_stop(); scr = pl_from_item ? S_ITEM : S_DOWNLOADS; sfx_note(SFX_BACK); }
static bool player_paused = false;
static void s_player(void)
{
    { static int lg; if (audio_seconds() >= 2 && !lg) { lg = 1; LOG("player: peak=%d vol=%d gaps=%d rate_ok", audio_peak, set_volume, audio_gaps); } if (audio_seconds() < 1) lg = 0; }
    rrect(CX - 112, 60, 224, 200, 8, PANEL2); icon_c(I_MUSIC, CX, 160, 90, MUTED);
    char t[96]; fit(t, sizeof t, F_BLACK, 22, pl_title, CWD); text(F_BLACK, 22, t, CX, 290, WHITE, "mm");
    const char *sub = pl_from_item && play_pos >= 0 && np > 1 ? NULL : (it.creator[0] && pl_from_item ? it.creator : "");
    char sb[100]; if (sub) snprintf(sb, sizeof sb, "%s", sub); else snprintf(sb, sizeof sb, "Track %d of %d", play_pos + 1, np);
    char fs[100]; fit(fs, sizeof fs, F_SEMI, 13, sb, CWD); text(F_SEMI, 13, fs, CX, 316, MUTED, "mm");
    if (audio_done()) {
        if (pl_from_item && play_pos >= 0 && play_pos + 1 < np) { audio_music_stop(); play_pos++; start_fetch(plist[play_pos], F_PLAY); return; }
        leave_player(); return;
    }
    int s = audio_seconds(); char tm[32]; snprintf(tm, sizeof tm, "%d:%02d", s / 60, s % 60);
    int plen = pl_len;
    { float bx0 = CX - 240, bw = 480, by0 = 344; rrect(bx0, by0, bw, 6, 3, PANEL2);
      static bool drag = false; static float dfr = 0;
      if (plen > 0) {                                           /* drag the bar (hold A on it) to jump, or use Left and Right for 10 seconds */
          if (!drag && hit(bx0 - 10, by0 - 14, bw + 20, 34) && (pressed & WPAD_BUTTON_A)) drag = true;
          if (drag) { dfr = fminf(1.0f, fmaxf(0.0f, (px - bx0) / bw)); if (!(held & WPAD_BUTTON_A)) { drag = false; audio_music_seek((int)(dfr * plen * 1000), dfr); } }
          else if (pressed & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT)) { int t2 = s + ((pressed & WPAD_BUTTON_RIGHT) ? 10 : -10); if (t2 < 0) t2 = 0; if (t2 > plen - 1) t2 = plen - 1; audio_music_seek(t2 * 1000, (float)t2 / plen); }
      } else drag = false;
      float fr0 = plen > 0 ? (float)s / plen : 0; if (fr0 > 1) fr0 = 1; float fr = drag ? dfr : fr0;
      if (plen > 0) { if (fr > 0) rrect(bx0, by0, fmaxf(6, bw * fr), 6, 3, WHITE); circ(bx0 + bw * fr, by0 + 3, drag ? 9 : 7, WHITE); }
      if (drag) { int ds = (int)(dfr * plen); snprintf(tm, sizeof tm, "%d:%02d", ds / 60, ds % 60); }
      text(F_SEMI, 13, tm, bx0, 368, MUTED, "lm");
      if (plen > 0) { char tl[32]; snprintf(tl, sizeof tl, "%d:%02d", plen / 60, plen % 60); text(F_SEMI, 13, tl, bx0 + bw, 368, MUTED, "rm"); }
      if (player_paused) text(F_SEMI, 13, "Paused", CX, 368, MUTED, "mm"); }
    float by = 414; bool hv = hit(CX - 24, by - 24, 48, 48);
    circ(CX, by, 24, hv ? MUTED : WHITE); icon_c(player_paused ? I_PLAY : I_PAUSE, CX, by, 26, BGC);
    if (click(CX - 24, by - 24, 48, 48) || (pressed & WPAD_BUTTON_A && !pvalid)) { player_paused = !player_paused; audio_music_pause(player_paused); }
    bool multi = pl_from_item && np > 1 && play_pos >= 0;
    u32 gcol = RGB(120, 124, 133);
    bool hp = multi && play_pos > 0 && hit(CX - 110, by - 20, 40, 40), hn = multi && play_pos + 1 < np && hit(CX + 70, by - 20, 40, 40);
    icon_c(I_PREV, CX - 90, by, 26, multi && play_pos > 0 ? (hp ? MUTED : WHITE) : gcol); icon_c(I_NEXT, CX + 90, by, 26, multi && play_pos + 1 < np ? (hn ? MUTED : WHITE) : gcol);
    if (multi && play_pos > 0 && click(CX - 110, by - 20, 40, 40)) { audio_music_stop(); play_pos--; start_fetch(plist[play_pos], F_PLAY); return; }
    if (multi && play_pos + 1 < np && click(CX + 70, by - 20, 40, 40)) { audio_music_stop(); play_pos++; start_fetch(plist[play_pos], F_PLAY); return; }
    icon_c(I_SPK, RM - 90, by, 20, MUTED);
    for (int i = 0; i < 5; i++) { float bx = RM - 70 + i * 14, bh = (i + 1) * 3 + 2; rrect(bx, by + 10 - bh, 9, bh, 2, i < set_volume ? WHITE : PANEL2); if (click(bx - 2, by - 20, 13, 36)) { set_volume = i + 1; audio_music_volume(set_volume); settings_save(); } }
    if ((pressed & WPAD_BUTTON_UP) && set_volume < player_vol_max) { set_volume++; audio_music_volume(set_volume); settings_save(); }
    if ((pressed & WPAD_BUTTON_DOWN) && set_volume > 0) { set_volume--; audio_music_volume(set_volume); settings_save(); }
    keyrun("A Pause    D-pad Up/Down: Volume    D-pad Left/Right: Skip    B Stop", CX, 452, 13, MUTED, false, "mm");
    if (pressed & WPAD_BUTTON_B) leave_player();
}
static int vid_ctl = 0, vid_toast = 0;
static void leave_video(void) { if (vid) { video_close(vid); vid = NULL; } scr = vid_from_dl ? S_DOWNLOADS : S_ITEM; sfx_note(SFX_BACK); }
static void s_video(void)
{
    screen_fill(RGB(0, 0, 0));
    if (!vid) { scr = S_ITEM; return; }
    int w = 0, h = 0; GRRLIB_texImg *t = video_frame(vid, &w, &h);
    if (video_failed(vid)) { snprintf(job_err, sizeof job_err, "This video could not be played on the Wii"); video_close(vid); vid = NULL; show_error(-603, -1, vid_from_dl ? S_DOWNLOADS : S_ITEM); return; }
    if (t && w > 0) { float lw = w * video_sar(vid); float sc = fminf(W / lw, 480.0f / h); float dw = lw * sc, dh = h * sc; GRRLIB_DrawImg(floorf(X((W - dw) / 2)), floorf((480 - dh) / 2), t, 0, dw / w, sc, PURE); }
    else { spinner(CX, 212); text(F_SEMI, 14, "Loading video", CX, 268, RGB(190, 195, 205), "mm"); }
    if (pressed) vid_ctl = 150; if (vid_ctl > 0) vid_ctl--;
    static bool vdrag = false; static float vdfr = 0; bool onbar = false; const float vbx = CX - 144, vbw = 300;
    if (vid_len > 0) {
        onbar = hit(vbx - 10, 394, vbw + 20, 34) && (vid_ctl > 0 || vid_paused);
        int cs = video_seconds(vid);
        if (!vdrag && onbar && (pressed & WPAD_BUTTON_A)) vdrag = true;
        if (vdrag) { vid_ctl = 150; vdfr = fminf(1.0f, fmaxf(0.0f, (px - vbx) / vbw)); if (!(held & WPAD_BUTTON_A)) { vdrag = false; video_seek(vid, vdfr, (int)(vdfr * vid_len * 1000)); } }
        else if (pressed & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT)) { int t2 = cs + ((pressed & WPAD_BUTTON_RIGHT) ? 10 : -10); if (t2 < 0) t2 = 0; if (t2 > vid_len - 2) t2 = vid_len - 2; video_seek(vid, (float)t2 / vid_len, t2 * 1000); }
    } else vdrag = false;
    if (pressed & (WPAD_BUTTON_UP | WPAD_BUTTON_DOWN)) { set_avsync += (pressed & WPAD_BUTTON_UP) ? 20 : -20; if (set_avsync > 300) set_avsync = 300; if (set_avsync < -300) set_avsync = -300; settings_save(); vid_toast = 120; }
    if (vid_toast > 0) { vid_toast--; char sy[64]; if (set_avsync == 0) snprintf(sy, sizeof sy, "Picture and sound in step"); else snprintf(sy, sizeof sy, "Picture %d ms %s", set_avsync < 0 ? -set_avsync : set_avsync, set_avsync > 0 ? "earlier" : "later"); float tw = 300; rrect(CX - tw / 2, 40, tw, 34, 17, RGBA(0, 0, 0, 170)); text(F_SEMI, 14, sy, CX, 57, PURE, "mm"); }
    if (clickA && !onbar && !vdrag) { vid_paused = !vid_paused; video_pause(vid, vid_paused); }
    if (vid_ctl > 0 || vid_paused) {
        rrect(CX - 250, 388, 500, 66, 16, RGBA(0, 0, 0, 170)); icon_c(vid_paused ? I_PLAY : I_PAUSE, CX - 222, 411, 20, PURE);
        int s = video_seconds(vid); if (vdrag) s = (int)(vdfr * vid_len); char tm[32]; snprintf(tm, sizeof tm, "%d:%02d", s / 60, s % 60); text(F_SEMI, 14, tm, CX - 200, 411, PURE, "lm");
        { float bx = vbx, bw = vid_len > 0 ? vbw : 340; rrect(bx, 408, bw, 6, 3, RGBA(255, 255, 255, 70));
          if (vid_len > 0) { float fr = vdrag ? vdfr : (float)s / vid_len; if (fr > 1) fr = 1; if (fr > 0) rrect(bx, 408, fmaxf(6, bw * fr), 6, 3, PURE); circ(bx + bw * fr, 411, vdrag ? 9 : 7, PURE);
              char tl[32]; snprintf(tl, sizeof tl, "%d:%02d", vid_len / 60, vid_len % 60); text(F_SEMI, 14, tl, bx + bw + 12, 411, PURE, "lm"); } }
        keyrun(vid_len > 0 ? "A Pause    D-pad Left/Right: Skip    D-pad Up/Down: Sync    B Stop" : "A Pause    B Stop", CX, 438, 12, RGB(190, 195, 205), true, "mm");
    }
    if (video_done(vid) || (pressed & WPAD_BUTTON_B)) leave_video();
}
static float img_scale(void)
{
    float w = (float)cur_img.w, h = (float)cur_img.h, fit_ = fminf(W / w, 480.0f / h), fw = W / w;
    if (zoom == 0) return fit_; if (zoom == 1) return fmaxf(fw, fit_); return fmaxf(fw * 1.8f, 1.0f);
}
static void leave_image(void) { if (have_img) img_free(&cur_img); have_img = false; scr = img_mode == 2 ? S_DOWNLOADS : S_ITEM; sfx_note(SFX_BACK); }
static void s_image(void)
{
    screen_fill(RGB(22, 23, 26));
    if (!have_img) { scr = S_ITEM; return; }
    float sc = img_scale(), dw = cur_img.w * sc, dh = cur_img.h * sc;
    if (held & WPAD_BUTTON_LEFT) panx -= 10; if (held & WPAD_BUTTON_RIGHT) panx += 10; if (held & WPAD_BUTTON_UP) pany -= 10; if (held & WPAD_BUTTON_DOWN) pany += 10;
    panx += stick_x * 10; pany += stick_y * 10;
    float mxp = fmaxf(0, dw - W) / 2, myp = fmaxf(0, dh - 480) / 2; panx = fmaxf(-mxp, fminf(mxp, panx)); pany = fmaxf(-myp, fminf(myp, pany));
    float x0 = (W - dw) / 2 - panx, y0 = (480 - dh) / 2 - pany;
    GRRLIB_DrawImg(floorf(X(x0)), floorf(y0), cur_img.tex, 0, sc, sc, PURE);
    if (pressed || img_mode == 1) { }
    bool multi = (img_mode == 0 && ni > 1) || (img_mode == 1 && it.imagecount > 1);
    rrect(LM, 428, CWD, 36, 18, RGBA(0, 0, 0, 170));
    char cap[160]; if (img_mode == 1) snprintf(cap, sizeof cap, "Page %d of %d", bpage + 1, it.imagecount); else if (img_mode == 0) snprintf(cap, sizeof cap, "%s%s", ni > 1 ? "" : "", img_title);
    else snprintf(cap, sizeof cap, "%s", img_title);
    char fc[160]; fit(fc, sizeof fc, F_SEMI, 13, cap, 220); text(F_SEMI, 13, fc, LM + 16, 446, PURE, "lm");
    keyrun(multi ? "A Zoom   D-pad Move   + - Page   B Back" : "A Zoom   D-pad Move   B Back", RM - 12, 446, 12, RGB(190, 195, 205), true, "rm");
    if (clickA) { zoom = (zoom + 1) % 3; panx = pany = 0; if (zoom == 1 && img_mode == 1) pany = -(dh / 2); }
    if (multi && (pressed & WPAD_BUTTON_PLUS)) { if (img_mode == 1) start_page(bpage + 1); else if (ipos + 1 < ni) start_image(ipos + 1); }
    if (multi && (pressed & WPAD_BUTTON_MINUS)) { if (img_mode == 1) start_page(bpage - 1); else if (ipos > 0) start_image(ipos - 1); }
    if (pressed & WPAD_BUTTON_B) leave_image();
}

/* ------------------------------------------------------------------ downloads, settings, account, upload, confirm, done */
static DFile dfs[60]; static int ndf = 0; static int dpage = 0;
static void open_download(DFile *d)
{
    int k = kind_of(d->path);
    if (k == K_MP3 || k == K_OGGA) { if (!start_audio_file(d->path, d->label, false)) { snprintf(job_err, sizeof job_err, "The audio file could not be opened"); show_error(-603, -1, S_DOWNLOADS); } }
    else if (IS_VID(k)) { vid_from_dl = true; vid_len = video_file_seconds(d->path); if (!start_video_file(d->path)) show_error(-603, -1, S_DOWNLOADS); }
    else if (k == K_JPG || k == K_PNG) {
        FILE *f = fopen(d->path, "rb"); if (!f) { show_error(-401, -1, S_DOWNLOADS); return; }
        if (d->size > 24L * 1048576) { fclose(f); snprintf(job_err, sizeof job_err, "This picture is over 24 MB"); show_error(-302, -1, S_DOWNLOADS); return; }
        free(g_mem); g_mem = malloc(d->size + 1); if (!g_mem || fread(g_mem, 1, d->size, f) != (size_t)d->size) { fclose(f); free(g_mem); g_mem = NULL; show_error(-601, -1, S_DOWNLOADS); return; } fclose(f);
        Img n; char e[100]; bool ok = img_load((u8 *)g_mem, d->size, 1024, &n, e, sizeof e); free(g_mem); g_mem = NULL;
        if (!ok) { snprintf(job_err, sizeof job_err, "%s", e); show_error(-603, -1, S_DOWNLOADS); return; }
        if (have_img) img_free(&cur_img); cur_img = n; have_img = true; img_mode = 2; zoom = 0; panx = pany = 0; snprintf(img_title, sizeof img_title, "%s", d->label); scr = S_IMAGE; ni = 0;
    } else say("This type can't be opened on the Wii. It is on your SD card.");
}
static void s_downloads(void)
{
    bool bk = false; topbar("Downloads", I_DOWN, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_HOME; sfx_note(SFX_BACK); return; }
    if (dl_dirty) { ndf = store_ok() ? list_downloads(dfs, 60) : 0; dl_dirty = false; }
    if (store_ok()) { char fp[120]; tail_fit(fp, sizeof fp, F_SEMI, 12, dl_dir, CWD - 190); text(F_SEMI, 12, "Saving to", LM, 78, MUTED, "lm"); text(F_BOLD, 12, fp, LM + 64, 78, WHITE, "lm");
        float bw = btn_w("Change folder", true) - 20; if (btn(RM - bw, 64, bw, 28, "Change folder", I_FOLDER, false)) { snprintf(fp_path, sizeof fp_path, "%s", dl_dir); fp_page = 0; fp_dirty = true; scr = S_FOLDER; sfx_note(SFX_PAGE); return; } }
    if (!store_ok()) { text(F_BLACK, 20, "No SD card found", CX, 200, WHITE, "mm"); text(F_SEMI, 14, "Put an SD card in the slot and restart Archiive.", CX, 232, MUTED, "mm"); return; }
    if (!ndf) { text(F_BLACK, 20, "Nothing saved yet", CX, 200, WHITE, "mm"); text(F_SEMI, 14, "Open an item, then Files, then use the Save arrow.", CX, 232, MUTED, "mm"); }
    int per = 5, pages = (ndf + per - 1) / per; if (dpage >= pages) dpage = pages - 1; if (dpage < 0) dpage = 0;
    for (int i = 0; i < per; i++) {
        int k = dpage * per + i; if (k >= ndf) break; DFile *d = &dfs[k]; float y = 104 + i * 58, rw = CWD - 60; bool hv = hit(LM, y, rw, 52);
        if (hv) rrect_o(LM, y, rw, 52, 8, 2, HI, PANEL2); else rrect(LM, y, rw, 52, 8, PANEL);
        int kd = kind_of(d->path); int ic = (kd == K_MP3 || kd == K_OGGA) ? I_MUSIC : IS_VID(kd) ? I_FILM : (kd == K_JPG || kd == K_PNG) ? I_IMAGE : I_FILE;
        rrect(LM + 8, y + 6, 40, 40, 6, PANEL2); icon_c(ic, LM + 28, y + 26, 18, MUTED);
        char nm[100]; fit(nm, sizeof nm, F_BOLD, 14, d->label, rw - 76); text(F_BOLD, 14, nm, LM + 60, y + 18, WHITE, "lm");
        char sz[24]; fmt_size(d->size, sz, sizeof sz); char sb[60]; snprintf(sb, sizeof sb, "%s  -  %s", sz, kind_label(kd, 0)); text(F_SEMI, 12, sb, LM + 60, y + 37, MUTED, "lm");
        float tx = LM + rw + 8; bool tv = hit(tx, y, 52, 52); rrect(tx, y, 52, 52, 8, tv ? WHITE : PANEL); icon_c(I_TRASH, tx + 26, y + 26, 22, tv ? BGC : WHITE);
        if (click(tx, y, 52, 52)) { confirm(C_DELFILE, "Delete this file?", "It will be removed from your SD card.", "Delete", d->path, S_DOWNLOADS); return; }
        if (click(LM, y, rw, 52)) { open_download(d); return; }
    }
    if (pages > 1) { char pg[64]; snprintf(pg, sizeof pg, "Page %d of %d     + next   - back", dpage + 1, pages); text(F_SEMI, 12, pg, CX, 418, MUTED, "mm");
        if ((pressed & WPAD_BUTTON_PLUS) && dpage < pages - 1) { dpage++; sfx_note(SFX_PAGE); } if ((pressed & WPAD_BUTTON_MINUS) && dpage > 0) { dpage--; sfx_note(SFX_PAGE); } }
    hint("A Open   B Back");
}
static void s_folder(void)
{
    bool bk = false; topbar(fp_save >= 0 ? "Save to which folder?" : "Download folder", I_FOLDER, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { if (fp_save >= 0) { fp_save = -1; scr = fp_back; } else scr = S_DOWNLOADS; sfx_note(SFX_BACK); return; }
    if (fp_dirty) { fp_n = list_subdirs(fp_path, fp_names, 80); fp_dirty = false; }
    bool can_up = strlen(fp_path) > 4;
    { char fp[120]; tail_fit(fp, sizeof fp, F_BOLD, 13, fp_path, CWD - 150); text(F_BOLD, 13, fp, LM, 80, WHITE, "lm"); }
    int total = fp_n + (can_up ? 1 : 0), per = 5, pages = (total + per - 1) / per; if (pages < 1) pages = 1; if (fp_page >= pages) fp_page = pages - 1; if (fp_page < 0) fp_page = 0;
    char pg[40]; snprintf(pg, sizeof pg, "Page %d of %d", fp_page + 1, pages); text(F_SEMI, 12, pg, RM, 80, MUTED, "rm");
    if (!fp_n) text(F_SEMI, 14, "No folders in here yet. Use New folder, or pick this one.", CX, 230, MUTED, "mm");
    for (int i = 0; i < per; i++) {
        int k = fp_page * per + i; if (k >= total) break; float y = 98 + i * 50, rw = CWD; bool up = can_up && k == 0; int di = k - (can_up ? 1 : 0);
        bool hv = hit(LM, y, rw, 44); if (hv) rrect_o(LM, y, rw, 44, 8, 2, HI, PANEL2); else rrect(LM, y, rw, 44, 8, PANEL);
        icon_c(up ? I_BACK : I_FOLDER, LM + 28, y + 22, 20, MUTED); char nm[60]; fit(nm, sizeof nm, F_BOLD, 14, up ? "Up one folder" : fp_names[di], rw - 80); text(F_BOLD, 14, nm, LM + 54, y + 22, WHITE, "lm");
        if (click(LM, y, rw, 44)) {
            if (up) { char *s = strrchr(fp_path, '/'); if (s && s > fp_path + 3) *s = 0; else snprintf(fp_path, sizeof fp_path, "sd:/"); }
            else if (strlen(fp_path) + strlen(fp_names[di]) + 2 < sizeof fp_path) { size_t l = strlen(fp_path); snprintf(fp_path + l, sizeof fp_path - l, "%s%s", fp_path[l - 1] == '/' ? "" : "/", fp_names[di]); }
            fp_page = 0; fp_dirty = true; sfx_note(SFX_PAGE); return; }
    }
    if (pages > 1) { if ((pressed & WPAD_BUTTON_PLUS) && fp_page < pages - 1) { fp_page++; sfx_note(SFX_PAGE); } if ((pressed & WPAD_BUTTON_MINUS) && fp_page > 0) { fp_page--; sfx_note(SFX_PAGE); } }
    float bx = LM, by = 398; const char *ul = fp_save >= 0 ? "Save here" : "Use this folder"; float w1 = btn_w(ul, true), w2 = btn_w("New folder", true);
    if (btn(bx, by, w1, 38, ul, I_OK, true)) {
        if (strlen(fp_path) <= 4) say("Pick a folder inside the card first");
        else { snprintf(dl_dir, sizeof dl_dir, "%s", fp_path); mkdirs(dl_dir); settings_save(); dl_dirty = true; sfx_note(SFX_PAGE);
            if (fp_save >= 0) { int k = fp_save; fp_save = -1; start_fetch(k, F_SAVE); return; }
            scr = S_DOWNLOADS; say("New downloads save to this folder"); return; } }
    if (btn(bx + w1 + 10, by, w2, 38, "New folder", I_FOLDER, false)) { kb_open(K_NEWDIR, "New folder", "Type a name for the new folder", "", 30, false, false, S_FOLDER); sfx_note(SFX_PAGE); return; }
    hint("A Select   B Back   + - Page");
}

static int fit_px = 0, fit_py = 0;
static void fit_leave(bool save)
{
    if (save) { set_padx = fit_px; set_pady = fit_py; settings_save(); }
    fit_apply(pad_x(), pad_y()); apply_view(); scr = S_SETTINGS; sfx_note(save ? SFX_TOGGLE : SFX_BACK);
}
static bool step_btn(float cx, float cy, bool plus)
{
    bool hv = hit(cx - 18, cy - 18, 36, 36); rrect(cx - 18, cy - 18, 36, 36, 18, hv ? WHITE : PANEL2);
    text(F_BLACK, 24, plus ? "+" : "-", cx, cy - 1, hv ? BGC : WHITE, "mm"); return click(cx - 18, cy - 18, 36, 36);
}
static void s_fit(void)
{
    const u32 RED = WHITE;
    bool ch = false;
    if (pressed & WPAD_BUTTON_RIGHT) { if (fit_px < 15) fit_px++; ch = true; }
    if (pressed & WPAD_BUTTON_LEFT) { if (fit_px > 0) fit_px--; ch = true; }
    if (pressed & WPAD_BUTTON_UP) { if (fit_py < 15) fit_py++; ch = true; }
    if (pressed & WPAD_BUTTON_DOWN) { if (fit_py > 0) fit_py--; ch = true; }
    if (pressed & WPAD_BUTTON_B) { fit_leave(false); return; }
    /* the bright frame sits on the real edges of the picture */
    float l = -mx - OFX, r = W + mx - OFX, t = -my, b = 480 + my;
    GRRLIB_Rectangle(X(l), t, r - l, 6, RED, true); GRRLIB_Rectangle(X(l), b - 6, r - l, 6, RED, true);
    GRRLIB_Rectangle(X(l), t, 6, b - t, RED, true); GRRLIB_Rectangle(X(r) - 6, t, 6, b - t, RED, true);
    text(F_BLACK, 26, "Adjust screen size", CX, 130, WHITE, "mm");
    text(F_SEMI, 15, "Adjust until the whole white frame is visible.", CX, 182, MUTED, "mm");
    char v[8];
    text(F_BOLD, 18, "Left and right", CX - 148, 250, WHITE, "lm"); snprintf(v, sizeof v, "%d%%", fit_px);
    if (step_btn(CX + 64, 250, false) && fit_px > 0) { fit_px--; ch = true; }
    text(F_BLACK, 22, v, CX + 112, 250, WHITE, "mm");
    if (step_btn(CX + 160, 250, true) && fit_px < 15) { fit_px++; ch = true; }
    text(F_BOLD, 18, "Top and bottom", CX - 148, 302, WHITE, "lm"); snprintf(v, sizeof v, "%d%%", fit_py);
    if (step_btn(CX + 64, 302, false) && fit_py > 0) { fit_py--; ch = true; }
    text(F_BLACK, 22, v, CX + 112, 302, WHITE, "mm");
    if (step_btn(CX + 160, 302, true) && fit_py < 15) { fit_py++; ch = true; }
    if (btn(CX - 168, 354, 160, 40, "Reset", -1, false)) { fit_px = fit_py = 0; ch = true; }
    if (btn(CX + 8, 354, 160, 40, "Done", -1, true)) { fit_leave(true); return; }
    if (ch) { fit_apply(fit_px, fit_py); apply_view(); sfx_note(SFX_PAGE); }
    hint("A Select   B Cancel");
}
static void s_settings(void)
{
    bool bk = false; topbar("Settings", I_GEAR, "Archiive 0.3", &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_HOME; sfx_note(SFX_BACK); return; }
    float y = 74;
    rrect(LM, y, CWD, 52, 8, PANEL); icon_c(I_SPK, LM + 30, y + 26, 22, WHITE); text(F_BOLD, 15, "Volume", LM + 56, y + 26, WHITE, "lm");
    for (int i = 0; i < 5; i++) { float bx = RM - 200 + i * 36, bh = (i + 1) * 5 + 4; rrect(bx, y + 40 - bh, 26, bh, 3, i < set_volume ? WHITE : PANEL2); if (click(bx - 3, y, 32, 52)) { set_volume = i + 1; settings_save(); sfx_note(SFX_TOGGLE); } }
    if (click(RM - 230, y, 24, 52)) { set_volume = 0; settings_save(); }
    y += 56; rrect(LM, y, CWD, 52, 8, PANEL); icon_c(I_MUSIC, LM + 30, y + 26, 22, WHITE); text(F_BOLD, 15, "Click sounds", LM + 56, y + 26, WHITE, "lm");
    { float bx = RM - 90, bw = 70; bool hv = hit(bx, y + 10, bw, 32); rrect(bx, y + 10, bw, 32, 16, set_clicks ? WHITE : hv ? PANEL2 : PANEL2); text(F_BOLD, 14, set_clicks ? "On" : "Off", bx + bw / 2, y + 26, set_clicks ? BGC : WHITE, "mm");
      if (click(bx, y + 10, bw, 32)) { set_clicks = !set_clicks; sfx_enable(set_clicks); settings_save(); } }
    y += 56; rrect(LM, y, CWD, 52, 8, PANEL); icon_c(I_MUSIC, LM + 30, y + 26, 22, WHITE); text(F_BOLD, 15, "Background music", LM + 56, y + 26, WHITE, "lm");
    { float bx = RM - 90, bw = 70; bool hv = hit(bx, y + 10, bw, 32); rrect(bx, y + 10, bw, 32, 16, set_music ? WHITE : hv ? PANEL2 : PANEL2); text(F_BOLD, 14, set_music ? "On" : "Off", bx + bw / 2, y + 26, set_music ? BGC : WHITE, "mm");
      if (click(bx, y + 10, bw, 32)) { set_music = !set_music; settings_save(); sfx_note(SFX_TOGGLE); } }
    y += 56; rrect(LM, y, CWD, 52, 8, PANEL); icon_c(set_dark ? I_MOON : I_SUN, LM + 30, y + 26, 22, WHITE); text(F_BOLD, 15, "Appearance", LM + 56, y + 26, WHITE, "lm");
    { float bx = RM - 110, bw = 90; bool hv = hit(bx, y + 10, bw, 32); rrect(bx, y + 10, bw, 32, 16, hv ? HI : WHITE); text(F_BOLD, 14, set_dark ? "Dark" : "Light", bx + bw / 2, y + 26, BGC, "mm");
      if (click(bx, y + 10, bw, 32)) { set_dark = !set_dark; apply_theme(); settings_save(); sfx_note(SFX_TOGGLE); } }
    y += 56; rrect(LM, y, CWD, 52, 8, PANEL); icon_c(I_IMAGE, LM + 30, y + 26, 22, WHITE); text(F_BOLD, 15, "Screen size", LM + 56, y + 26, WHITE, "lm");
    { float bx = RM - 110, bw = 90; bool hv = hit(bx, y + 10, bw, 32); rrect(bx, y + 10, bw, 32, 16, hv ? HI : PANEL2); text(F_BOLD, 14, "Adjust", bx + bw / 2, y + 26, hv ? BGC : WHITE, "mm");
      if (click(bx, y + 10, bw, 32)) { fit_px = pad_x(); fit_py = pad_y(); scr = S_FIT; sfx_note(SFX_PAGE); } }
    y += 62; { float w = btn_w("Clear history", true), w2 = btn_w("Clear temporary files", true), x0 = CX - (w + 10 + w2) / 2; if (btn(x0, y, w, 38, "Clear history", I_HIST, false)) confirm(C_CLEARHIST, "Clear history?", "The list of items you opened will be erased from your SD card.", "Clear", "", S_SETTINGS);
      if (btn(x0 + w + 10, y, w2, 38, "Clear temporary files", I_TRASH, false)) { clear_cache(); say("Temporary files cleared"); } }
    hint("A Select   B Back");
}
static void s_account(void)
{
    bool bk = false; topbar("Account", I_USER, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_HOME; sfx_note(SFX_BACK); return; }
    if (keys_user[0]) {
        icon_c(I_OK, LM + 20, 110, 30, WHITE); char u[100]; snprintf(u, sizeof u, "Signed in as %s", keys_user); text(F_BLACK, 20, u, LM + 48, 110, WHITE, "lm");
        char lines[4][80]; int n = wrap_lines(lines, 4, F_SEMI, 14, "Your keys are saved on this SD card only. You can write reviews and upload files. Both are public on Internet Archive.", CWD);
        for (int i = 0; i < n; i++) text(F_SEMI, 14, lines[i], LM, 150 + i * 20, MUTED, "lm");
        float w = btn_w("Upload a file", true); if (btn(LM, 250, w, 38, "Upload a file", I_UPLOAD, true)) { scr = S_UPPICK; sfx_note(SFX_PAGE); }
        float w2 = btn_w("Sign out", true); if (btn(LM + w + 10, 250, w2, 38, "Sign out", I_LOCK, false)) confirm(C_SIGNOUT, "Sign out?", "Your saved keys will be deleted from the SD card.", "Sign out", "", S_ACCOUNT);
        float w3 = btn_w("Edit an item", true); if (btn(LM, 298, w3, 38, "Edit an item", I_FILE, true)) { scr = S_EDIT; sfx_note(SFX_PAGE); }
        char pn[120]; snprintf(pn, sizeof pn, "Profile name:  %s", keys_profile[0] ? keys_profile : "click to type (needed for favorites)");
        if (btn(LM, 346, CWD, 36, pn, I_USER, false)) kb_open(K_PROFILE, "Profile name", "The name in archive.org/details/@name", keys_profile, 40, false, false, S_ACCOUNT);
        hint("A Select   B Back"); return;
    }
    char lines[7][80]; int n = wrap_lines(lines, 7, F_SEMI, 14, "To write reviews or upload, sign in with your Internet Archive S3 keys. On a phone or computer, log in to Internet Archive and open the page from the QR code. Copy the two keys, then type them here. They stay on this SD card only.", 330);
    for (int i = 0; i < n; i++) text(F_SEMI, 14, lines[i], LM, 90 + i * 20, WHITE, "lm");
    qr_draw("https://archive.org/account/s3.php", RM - 100, 150, 4);
    text(F_SEMI, 11, "archive.org/account/s3.php", RM - 100, 232, MUTED, "mm");
    float y = 262, w = CWD;
    char a[120]; snprintf(a, sizeof a, "Access key:  %s", keys_access[0] ? keys_access : "click to type");
    if (btn(LM, y, w, 36, a, I_KEY, false)) kb_open(K_ACCESS, "Access key", "Type your S3 access key", keys_access, 40, false, false, S_ACCOUNT);
    char sk[120]; if (keys_secret[0]) { size_t l = strlen(keys_secret); char m[48]; memset(m, '*', l < 40 ? l : 40); m[l < 40 ? l : 40] = 0; snprintf(sk, sizeof sk, "Secret key:  %s", m); } else snprintf(sk, sizeof sk, "Secret key:  click to type");
    if (btn(LM, y + 44, w, 36, sk, I_KEY, false)) kb_open(K_SECRET, "Secret key", "Type your S3 secret key", keys_secret, 40, true, false, S_ACCOUNT);
    bool ready = keys_access[0] && keys_secret[0]; float cw = btn_w("Check and sign in", true);
    if (btn(LM, y + 92, cw, 38, ready ? "Check and sign in" : "Type both keys", ready ? I_OK : -1, ready) && ready) go_load(J_KEYCHK, S_ACCOUNT);
    hint("A Select   B Back");
}
static DFile ups[40]; static int nup = 0; static int upage = 0; static bool up_dirty = true;
static bool id_ok(const char *s) { size_t n = strlen(s); if (n < 3 || n > 80 || !isalnum((unsigned char)s[0])) return false; for (; *s; s++) if (!(isalnum((unsigned char)*s) || *s == '-' || *s == '_' || *s == '.')) return false; return true; }
static void s_uppick(void)
{
    bool bk = false; topbar("Upload a file", I_UPLOAD, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_ACCOUNT; sfx_note(SFX_BACK); return; }
    if (up_dirty) { nup = store_ok() ? list_upload_files(ups, 40) : 0; up_dirty = false; upage = 0; }
    if (!nup) {
        char lines[5][80]; int n = wrap_lines(lines, 5, F_SEMI, 14, "Put the file you want to upload in the folder apps/archiive/upload on your SD card, using a computer. Then come back here.", CWD);
        text(F_BLACK, 20, "No files to upload", CX, 130, WHITE, "mm"); for (int i = 0; i < n; i++) text(F_SEMI, 14, lines[i], CX, 170 + i * 20, MUTED, "mm");
        float w = btn_w("Look again", true); if (btn(CX - w / 2, 290, w, 38, "Look again", I_SPIN, true)) up_dirty = true; hint("A Select   B Back"); return;
    }
    int per = 5, pages = (nup + per - 1) / per; if (upage >= pages) upage = pages - 1;
    for (int i = 0; i < per; i++) {
        int k = upage * per + i; if (k >= nup) break; DFile *d = &ups[k]; float y = 84 + i * 60; bool hv = hit(LM, y, CWD, 52);
        if (hv) rrect_o(LM, y, CWD, 52, 8, 2, HI, PANEL2); else rrect(LM, y, CWD, 52, 8, PANEL);
        rrect(LM + 8, y + 6, 40, 40, 6, PANEL2); icon_c(I_FILE, LM + 28, y + 26, 18, MUTED);
        char nm[100]; fit(nm, sizeof nm, F_BOLD, 14, d->label, CWD - 90); text(F_BOLD, 14, nm, LM + 60, y + 18, WHITE, "lm");
        char sz[24]; fmt_size(d->size, sz, sizeof sz); text(F_SEMI, 12, sz, LM + 60, y + 37, MUTED, "lm");
        if (click(LM, y, CWD, 52)) {
            snprintf(up_path, sizeof up_path, "%s", d->path); char b[100]; const char *base = strrchr(d->label, '/'); base = base ? base + 1 : d->label; safe_name(base, b, sizeof b);
            char *dot = strrchr(b, '.'); if (dot) *dot = 0; for (char *p = b; *p; p++) *p = (char)tolower((unsigned char)*p);
            snprintf(up_id, sizeof up_id, "%s", b); if (strlen(up_id) < 3) strcat(up_id, "-file"); snprintf(up_title, sizeof up_title, "%s", b); scr = S_UPFORM; sfx_note(SFX_PAGE);
        }
    }
    if (pages > 1) { char pg[64]; snprintf(pg, sizeof pg, "Page %d of %d     + next   - back", upage + 1, pages); text(F_SEMI, 12, pg, CX, 418, MUTED, "mm");
        if ((pressed & WPAD_BUTTON_PLUS) && upage < pages - 1) upage++; if ((pressed & WPAD_BUTTON_MINUS) && upage > 0) upage--; }
    hint("A Pick   B Back");
}
static void s_edit(void)
{
    bool bk = false; topbar("Edit an item", I_FILE, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_ACCOUNT; sfx_note(SFX_BACK); return; }
    text(F_SEMI, 12, "Name of the item (the last part of its archive.org address). It must be yours.", LM, 92, MUTED, "lm");
    char a[130]; snprintf(a, sizeof a, "%s", ed_id[0] ? ed_id : "click to type"); if (btn(LM, 104, CWD, 36, a, I_KEY, false)) kb_open(K_EDID, "Item name", "Letters, numbers, - _ .", ed_id, 80, false, false, S_EDIT);
    text(F_SEMI, 12, "New title (leave empty to keep it)", LM, 160, MUTED, "lm");
    char t[130]; snprintf(t, sizeof t, "%s", ed_title[0] ? ed_title : "click to type"); if (btn(LM, 172, CWD, 36, t, I_FILE, false)) kb_open(K_EDTITLE, "New title", "Title people will see", ed_title, 90, false, false, S_EDIT);
    text(F_SEMI, 12, "New description (leave empty to keep it)", LM, 228, MUTED, "lm");
    char d[130]; fit(d, sizeof d, F_SEMI, 14, ed_desc[0] ? ed_desc : "click to type", CWD - 40); if (btn(LM, 240, CWD, 36, d, I_FILE, false)) kb_open(K_EDDESC, "New description", "Describe the item", ed_desc, 280, false, true, S_EDIT);
    bool ready = id_ok(ed_id) && (ed_title[0] || ed_desc[0]); float w = btn_w("Review and save", true);
    if (btn(LM, 294, w, 38, "Review and save", I_OK, ready) && ready) confirm(C_EDIT, "Change this item?", "The new text becomes public on Internet Archive. You can only change items that you own.", "Save", "", S_EDIT);
    hint("A Select   B Back");
}
static void s_upform(void)
{
    bool bk = false; topbar("Upload details", I_UPLOAD, NULL, &bk);
    if (bk || (pressed & WPAD_BUTTON_B)) { scr = S_UPPICK; sfx_note(SFX_BACK); return; }
    const char *base = strrchr(up_path, '/'); base = base ? base + 1 : up_path; char fb[100]; fit(fb, sizeof fb, F_BOLD, 14, base, CWD); text(F_BOLD, 14, fb, LM, 92, WHITE, "lm");
    text(F_SEMI, 12, "Name on Internet Archive (letters, numbers, - _ .). It must not be taken already.", LM, 122, MUTED, "lm");
    char a[130]; snprintf(a, sizeof a, "%s", up_id); if (btn(LM, 134, CWD, 36, a, I_KEY, false)) kb_open(K_UPID, "Name on Internet Archive", "Letters, numbers, - _ .   Example: my-wii-recording", up_id, 80, false, false, S_UPFORM);
    text(F_SEMI, 12, "Title", LM, 192, MUTED, "lm");
    char tt[130]; snprintf(tt, sizeof tt, "%s", up_title); if (btn(LM, 204, CWD, 36, tt, I_FILE, false)) kb_open(K_UPTITLE, "Title", "Title people will see", up_title, 90, false, false, S_UPFORM);
    bool ready = id_ok(up_id) && up_title[0]; float w = btn_w("Review and upload", true);
    if (!id_ok(up_id)) text(F_SEMI, 12, "The name needs 3 or more letters, numbers, - _ .", LM, 262, MUTED, "lm");
    if (btn(LM, 284, w, 38, "Review and upload", I_UPLOAD, ready) && ready) confirm(C_UPLOAD, "Upload this publicly?", "Everyone on the internet will be able to see and download it. Only upload things you made or are allowed to share.", "Upload", "", S_UPFORM);
    hint("A Select   B Back");
}
static void s_confirm(void)
{
    rrect_o(CX - 230, 130, 460, 220, 14, 2, LINEC, PANEL);
    text(F_BLACK, 22, conf_head, CX, 170, WHITE, "mm");
    char lines[5][80]; int n = wrap_lines(lines, 5, F_SEMI, 14, conf_msg, 400); for (int i = 0; i < n; i++) text(F_SEMI, 14, lines[i], CX, 204 + i * 20, MUTED, "mm");
    float w1 = btn_w(conf_yes, false), w2 = btn_w("Cancel", false), bx = CX - (w1 + w2 + 12) / 2;
    if (btn(bx, 296, w1, 38, conf_yes, -1, false)) {
        switch (conf_act) {
        case C_DELFILE: remove(conf_arg); dl_dirty = true; scr = S_DOWNLOADS; say("Deleted"); break;
        case C_CLEARHIST: hist.n = 0; elist_save(&hist); scr = conf_back; say("History cleared"); break;
        case C_CLEARCACHE: clear_cache(); scr = conf_back; break;
        case C_SIGNOUT: keys_forget(); afav_loaded = false; afavs.n = 0; scr = S_ACCOUNT; say("Signed out"); break;
        case C_POSTREV: go_load(J_REVPOST, S_RWRITE); break;
        case C_UPLOAD: go_load(J_UPLOAD, S_UPFORM); break;
        case C_EDIT: go_load(J_EDIT, S_EDIT); break;
        }
    }
    if (btn(bx + w1 + 12, 296, w2, 38, "Cancel", -1, true) || (pressed & WPAD_BUTTON_B)) { scr = conf_back; sfx_note(SFX_BACK); }
}
static void s_done(void)
{
    icon_c(I_OK, CX, 100, 46, WHITE); text(F_BLACK, 24, done_head, CX, 156, WHITE, "mm");
    char lines[4][80]; int n = wrap_lines(lines, 4, F_SEMI, 14, done_msg, 440); for (int i = 0; i < n; i++) text(F_SEMI, 14, lines[i], CX, 190 + i * 20, MUTED, "mm");
    if (done_url[0]) { qr_draw(done_url, CX, 300, 4); }
    float w = btn_w("OK", false); if (btn(CX - w / 2, 398, w, 38, "OK", -1, true) || (pressed & WPAD_BUTTON_B)) { scr = done_next; sfx_note(SFX_BACK); }
}

/* HOME menu */
static bool exit_confirm = false;
/* ------------------------------------------------------------------ background music (Cipher by Kevin MacLeod) */
static u8 *bg_data; static size_t bg_len; static bool bg_tried, bg_on;
static void bg_music(void)
{
    if (bg_on && audio_cur_tag() != 1) bg_on = false;                    /* something else took the sound channel */
    bool fetching_play = scr == S_LOADING && job_kind == J_FETCH && fx_mode != F_SAVE;
    if (scr == S_PLAYER || scr == S_VIDEO || fetching_play || !set_music || !log_on) { if (bg_on) { audio_music_stop(); bg_on = false; } return; }
    if (!bg_tried) {
        bg_tried = true; FILE *f = fopen(ROOT "/cipher.ogg", "rb");
        if (f) { fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); if (n > 0 && n < 12 * 1024 * 1024) { bg_data = malloc(n); if (bg_data && fread(bg_data, 1, n, f) == (size_t)n) bg_len = n; else { free(bg_data); bg_data = NULL; } } fclose(f); }
        LOG("background music: %s", bg_len ? "loaded" : "cipher.ogg not found");
    }
    if (!bg_len) return;
    if (bg_on && !audio_done()) { audio_music_volume(set_volume); return; }
    if (bg_on) audio_music_stop();                                       /* track ended: start it again */
    AudioSrc s; memset(&s, 0, sizeof s);
    if (src_ogg_mem_open(bg_data, bg_len, &s) && (audio_tag_next(1), audio_music_start(&s))) { audio_music_volume(set_volume); bg_on = true; } else bg_on = false;
}
static void overlay(void)
{
    screen_fill(RGBA(0, 0, 0, 150));
    if (exit_confirm) {
        rrect_o(CX - 190, 150, 380, 180, 14, 2, LINEC, PANEL);
        text(F_BLACK, 24, "Exit to the Wii Menu?", CX, 190, WHITE, "mm");
        if (btn(CX - 150, 250, 140, 42, "Yes", -1, true)) running = false;
        if (btn(CX + 10, 250, 140, 42, "No", -1, false)) exit_confirm = false;
        return;
    }
    rrect_o(CX - 190, 130, 380, 220, 14, 2, LINEC, PANEL);
    text(F_BLACK, 24, "HOME Menu", CX, 166, WHITE, "mm");
    if (btn(CX - 150, 210, 300, 42, "Back to Archiive", -1, true)) menu_open = false;
    if (btn(CX - 150, 266, 300, 42, "Exit to Wii Menu", -1, false)) exit_confirm = true;
    if (kbd_seen) text(F_SEMI, 12, "Keyboard: Home opens or closes this menu, Esc goes back", CX, 332, MUTED, "mm");
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    GRRLIB_Init(); GRRLIB_SetBlend(GRRLIB_BLEND_ALPHA);
    bool sd = store_init();
    if (sd) { mkdirs(ROOT "/cache"); clear_cache(); FILE *lf = fopen(ROOT "/log.txt", "w"); if (lf) { fputs("archiive log\n", lf); fclose(lf); log_on = true; } }
    sfx_init(); sfx_enable(set_clicks);           /* audio is up before the Wii Remote */
    bg_music();                                    /* Cipher starts right away, before the rest of the app loads */
    kbd_on = KEYBOARD_Init(NULL) == 0;
    WPAD_Init(); SYS_SetPowerCallback(on_power); SYS_SetResetCallback(on_reset); WPAD_SetPowerButtonCallback(on_wpad_power);
    WPAD_SetDataFormat(WPAD_CHAN_ALL, WPAD_FMT_BTNS_ACC_IR); WPAD_SetVRes(WPAD_CHAN_ALL, 640, 480);
    pads_init();
    if (CONF_GetAspectRatio() == CONF_ASPECT_16_9) { W = 854; LM = 43; RM = 811; CX = 427; }
    fit_apply(pad_x(), pad_y()); apply_view();
    FT_Init_FreeType(&ft);
    FT_New_Memory_Face(ft, LibreCaslon_Bold_ttf, LibreCaslon_Bold_ttf_size, 0, &faces[F_BLACK]);
    FT_New_Memory_Face(ft, Archivo_Bold_ttf, Archivo_Bold_ttf_size, 0, &faces[F_BOLD]);
    FT_New_Memory_Face(ft, Archivo_SemiBold_ttf, Archivo_SemiBold_ttf_size, 0, &faces[F_SEMI]);
    T_logo300 = ld(logo_300_png); T_logo118 = ld(logo_118_png); T_cursor = ld(cursor_png);
    IC[I_MUSIC] = ld(ph_music_notes_png); IC[I_FILM] = ld(ph_film_strip_png); IC[I_IMAGE] = ld(ph_image_png); IC[I_BOOK] = ld(ph_book_open_png);
    IC[I_STAR] = ld(ph_star_png); IC[I_HIST] = ld(ph_clock_counter_clockwise_png); IC[I_GEAR] = ld(ph_gear_png); IC[I_USER] = ld(ph_user_circle_png);
    IC[I_DOWN] = ld(ph_download_simple_png); IC[I_SEARCH] = ld(ph_magnifying_glass_png); IC[I_BACK] = ld(ph_arrow_left_png); IC[I_WARN] = ld(ph_warning_circle_png);
    IC[I_WIFI] = ld(ph_wifi_slash_png); IC[I_CLOUD] = ld(ph_cloud_slash_png); IC[I_HOUR] = ld(ph_hourglass_png); IC[I_SHIELD] = ld(ph_shield_warning_png);
    IC[I_LOCK] = ld(ph_lock_png); IC[I_NO] = ld(ph_prohibit_png); IC[I_KEY] = ld(ph_key_png); IC[I_PLAY] = ld(ph_play_png); IC[I_PAUSE] = ld(ph_pause_png);
    IC[I_PREV] = ld(ph_skip_back_png); IC[I_NEXT] = ld(ph_skip_forward_png); IC[I_SPK] = ld(ph_speaker_high_png); IC[I_BKSP] = ld(ph_backspace_png);
    IC[I_SHIFT] = ld(ph_arrow_fat_up_png); IC[I_X] = ld(ph_x_circle_png); IC[I_OK] = ld(ph_check_circle_png); IC[I_SPIN] = ld(ph_arrow_clockwise_png); IC[I_HOUSE] = ld(ph_house_png);
    IC[I_TRASH] = ld(ph_trash_png); IC[I_UPLOAD] = ld(ph_upload_simple_png); IC[I_CHAT] = ld(ph_chat_text_png); IC[I_FILE] = ld(ph_file_png); IC[I_INFO] = ld(ph_info_png); IC[I_FOLDER] = ld(ph_folder_open_png);
    WG[G_A] = ld(wii_a_png); WG[G_B] = ld(wii_b_png); WG[G_PLUS] = ld(wii_plus_png); WG[G_MINUS] = ld(wii_minus_png); WG[G_HOME] = ld(wii_home_png); WG[G_DPAD] = ld(wii_dpad_png);
    WG[G_UP] = ld(wii_up_png); WG[G_DOWN] = ld(wii_down_png); WG[G_LEFT] = ld(wii_left_png); WG[G_RIGHT] = ld(wii_right_png);
    WGL[G_A] = ld(wii_a_l_png); WGL[G_B] = ld(wii_b_l_png); WGL[G_PLUS] = ld(wii_plus_l_png); WGL[G_MINUS] = ld(wii_minus_l_png); WGL[G_HOME] = ld(wii_home_l_png); WGL[G_DPAD] = ld(wii_dpad_l_png);
    WGL[G_UP] = ld(wii_up_l_png); WGL[G_DOWN] = ld(wii_down_l_png); WGL[G_LEFT] = ld(wii_left_l_png); WGL[G_RIGHT] = ld(wii_right_l_png);
    IC[I_FLOPPY] = ld(ph_floppy_disk_png); IC[I_GUITAR] = ld(ph_guitar_png); IC[I_DB] = ld(ph_database_png); IC[I_FOLDERS] = ld(ph_folders_png); IC[I_BROWSER] = ld(ph_browser_png); IC[I_MORE] = ld(ph_dots_three_circle_png); IC[I_DESKTOP] = ld(ph_desktop_png); IC[I_DISC] = ld(ph_disc_png); IC[I_JOY] = ld(ph_joystick_png);
    IC[I_WAVE] = ld(ph_waveform_png); IC[I_TVS] = ld(ph_television_simple_png); IC[I_CAMERA] = ld(ph_camera_png); IC[I_BOOKS] = ld(ph_books_png); IC[I_RADIO] = ld(ph_radio_png); IC[I_VINYL] = ld(ph_vinyl_record_png); IC[I_CASSETTE] = ld(ph_cassette_tape_png); IC[I_MICST] = ld(ph_microphone_stage_png); IC[I_HEAD] = ld(ph_headphones_png); IC[I_FEATHER] = ld(ph_feather_png); IC[I_NEWS] = ld(ph_newspaper_png); IC[I_CHALK] = ld(ph_chalkboard_teacher_png); IC[I_TRANS] = ld(ph_translate_png); IC[I_CHURCH] = ld(ph_church_png); IC[I_FIRE] = ld(ph_fire_png); IC[I_ALL] = ld(ph_squares_four_png); IC[I_SLATE] = ld(ph_film_slate_png); IC[I_REEL] = ld(ph_film_reel_png); IC[I_SMILEY] = ld(ph_smiley_png); IC[I_GRAD] = ld(ph_graduation_cap_png); IC[I_BALL] = ld(ph_basketball_png); IC[I_PALETTE] = ld(ph_palette_png); IC[I_GAME] = ld(ph_game_controller_png); IC[I_ROCKET] = ld(ph_rocket_png); IC[I_APERT] = ld(ph_aperture_png); IC[I_FLAG] = ld(ph_flag_png); IC[I_BKMARK] = ld(ph_book_bookmark_png); IC[I_BANK] = ld(ph_bank_png); IC[I_NEWSCL] = ld(ph_newspaper_clipping_png); IC[I_WRENCH] = ld(ph_wrench_png); IC[I_GLOBE] = ld(ph_globe_hemisphere_west_png); IC[I_LEAF] = ld(ph_leaf_png); IC[I_ARTICLE] = ld(ph_article_png); IC[I_SUN] = ld(ph_sun_png); IC[I_MOON] = ld(ph_moon_png);
    LOG("start sd=%d", sd);
    job_start(J_NET);
    while (running) {
        read_input(); kbd_apply();
        if (ntc > MAXT - 40) tcache_purge();
        if (job_kind == J_SELF && job_state == 1) pressed &= ~WPAD_BUTTON_HOME;
        if (pressed & WPAD_BUTTON_HOME) { if (menu_open && !exit_confirm) menu_open = false; else { menu_open = true; exit_confirm = false; } }
        apply_theme();
        screen_fill(BGC);
        bool modal = menu_open; bool saveA = clickA; u32 saveP = pressed;
        if (modal) { clickA = false; pressed = 0; }
        bg_music();
        switch (scr) {
        case S_CHECK: s_check(); break; case S_TITLE: s_title(); break; case S_HOME: s_home(); break; case S_KEYB: s_keyb(); break; case S_RESULTS: s_results(); break;
        case S_ITEM: s_item(); break; case S_FILES: s_files(); break; case S_LOADING: s_loading(); break; case S_PLAYER: s_player(); break;
        case S_VIDEO: s_video(); break; case S_IMAGE: s_image(); break; case S_BORROW: s_borrow(); break; case S_REVIEWS: s_reviews(); break;
        case S_RWRITE: s_rwrite(); break; case S_DOWNLOADS: s_downloads(); break; case S_SETTINGS: s_settings(); break; case S_ACCOUNT: s_account(); break;
        case S_EDIT: s_edit(); break; case S_UPDATE: s_update(); break; case S_CATS: s_cats(); break; case S_MORE: s_more(); break; case S_WAYBACK: s_wayback(); break; case S_FOLDER: s_folder(); break; case S_FIT: s_fit(); break; case S_UPPICK: s_uppick(); break; case S_UPFORM: s_upform(); break; case S_CONFIRM: s_confirm(); break; case S_DONE: s_done(); break; case S_ERROR: s_error(); break;
        }
        if (modal) { reg_base[reg_cur] = reg_n[reg_cur]; clickA = saveA; pressed = saveP & ~WPAD_BUTTON_HOME; overlay(); if ((pressed & WPAD_BUTTON_B)) { if (exit_confirm) exit_confirm = false; else menu_open = false; } }
        if (sfx_kind >= 0 && set_clicks) sfx_play(sfx_kind);
        sfx_kind = -1; sfx_explicit = false;
        if (toast_t > 0) { toast_t--; float w = tw(F_SEMI, 15, toast) + 36; rrect(CX - w / 2, 392, w, 32, 16, WHITE); text(F_SEMI, 15, toast, CX, 408, BGC, "mm"); }
        if (app_t < 30) screen_fill(RGBA(0, 0, 0, 255 - app_t * 255 / 30));
        app_t++;
        if (T_cursor && !kbd_nav_on) {   /* hand (hidden while the keyboard picks what is highlighted): the fingertip (15,4 in the picture) is the hot spot and the hand turns around it, like the Wii Menu pointer */
            float th = pang * 3.14159265f / 180.0f, cs = cosf(th), sn = sinf(th);
            float tx = floorf(X(px)), ty = floorf(py);
            float cx = tx + 9 * cs - 26 * sn, cy = ty + 9 * sn + 26 * cs;     /* picture center (24,30) is (9,26) from the tip */
            GRRLIB_DrawImg(cx - 24, cy - 30, T_cursor, pang, 1, 1, PURE);
        }
        GRRLIB_Render();
    }
    net_cancel = 1; audio_music_stop(); if (vid) video_close(vid);
    if (job_kind == J_SELF && jthr_live) { LWP_JoinThread(jthr, NULL); jthr_live = false; }     /* power or reset: let the update stop cleanly */
    /* KEYBOARD_Deinit is not called: it waits for the keyboard thread, which sits in a blocking USB read until a key is pressed. */
    GRRLIB_Exit();
    SYS_ResetSystem(exit_kind ? SYS_POWEROFF : SYS_RETURNTOMENU, 0, 0);
    return 0;
}
