#ifndef SFX_H
#define SFX_H
#include <stdbool.h>
enum { SFX_SELECT, SFX_PAGE, SFX_BACK, SFX_TOGGLE, SFX_KEY };
void sfx_init(void);
void sfx_enable(bool on);
void sfx_play(int kind);
#endif
