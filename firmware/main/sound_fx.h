#pragma once

#include <stdbool.h>

typedef enum {
    SFX_NONE = 0,
    SFX_BOOT,
    SFX_TICK,
    SFX_UNLOCK,
    SFX_DENIED,
    SFX_ARM,
    SFX_LOCK,
    SFX_PAIR,
    SFX_WARN,
} sfx_id_t;

bool sound_fx_init(void);
void sound_fx_set_enabled(bool on);
bool sound_fx_enabled(void);
void sound_fx_play(sfx_id_t id);
