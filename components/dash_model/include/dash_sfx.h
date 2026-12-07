#pragma once

#include <stdint.h>

/* Stable speaker IDs. KEX1 sends 15 + the ID. */
typedef enum {
    DASH_SFX_NONE = 0,
    DASH_SFX_TICK = 1,
    DASH_SFX_CATCH,
    DASH_SFX_BONUS,
    DASH_SFX_MISS,
    DASH_SFX_WIN,
    DASH_SFX_PET,
    DASH_SFX_POMO_DONE,
    DASH_SFX_COUNT,
} dash_sfx_t;

#define DASH_SFX_SAMPLE_HZ 16000

unsigned dash_sfx_frames(dash_sfx_t sfx);
/* Render up to capacity mono PCM frames starting at first_frame. Returns the number written. */
unsigned dash_sfx_render(dash_sfx_t sfx, unsigned first_frame, int16_t *samples, unsigned capacity);
