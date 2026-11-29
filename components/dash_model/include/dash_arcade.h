/* Knob arcade logic: "catch the dried fish" and a decision wheel.
 * Deterministic for a given seed and step sequence, so ctest can replay games. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Sound effects the extension's speaker can play (KEX1 command = 15 + value). */
typedef enum {
    DASH_SFX_NONE = 0,
    DASH_SFX_TICK,  /* the wheel's pointer passes a peg */
    DASH_SFX_CATCH, /* a dried fish caught */
    DASH_SFX_BONUS, /* a golden fish caught */
    DASH_SFX_MISS,  /* a fish dropped, or a bone caught */
    DASH_SFX_WIN,   /* the wheel stopped, or a new best score */
    DASH_SFX_COUNT,
} dash_sfx_t;

/* ---- catch the dried fish ---- */
#define DASH_FISH_FIELD_W 220
#define DASH_FISH_FIELD_H 184
#define DASH_FISH_MAX 6
#define DASH_FISH_ITEM 24     /* item sprite size (px): 8x8 art at 3x */
#define DASH_FISH_CAT_W 48    /* catcher width at the paws */
#define DASH_FISH_CATCH_Y 132 /* items whose bottom passes this line meet Kiki's paws */
#define DASH_FISH_LIVES 3
#define DASH_FISH_STEP_PX 10  /* one knob detent */

typedef enum { DASH_FISH_NORMAL = 0, DASH_FISH_GOLD, DASH_FISH_BONE } dash_fish_kind_t;

typedef struct {
    bool live;
    uint8_t kind;  /* dash_fish_kind_t */
    int16_t x;     /* left edge */
    int32_t y_q8;  /* top edge, 1/256 px */
    int32_t vy_q8; /* px/s * 256 */
} dash_fish_item_t;

typedef struct {
    uint32_t rng;
    int16_t cat_x; /* centre of the catcher */
    dash_fish_item_t items[DASH_FISH_MAX];
    uint32_t score, best;
    uint16_t combo;
    uint8_t lives;
    bool running, over, new_best;
    uint32_t elapsed_ms, next_spawn_ms;
} dash_fish_t;

void dash_fish_init(dash_fish_t *g, uint32_t seed, uint32_t best);
void dash_fish_start(dash_fish_t *g);
void dash_fish_move(dash_fish_t *g, int dx);
/* Advances the game; returns the most notable sound of this step. */
dash_sfx_t dash_fish_step(dash_fish_t *g, uint32_t dt_ms);

/* ---- decision wheel ---- */
#define DASH_WHEEL_MAX 8
#define DASH_WHEEL_MIN 2

typedef struct {
    float angle;   /* clockwise rotation, degrees in [0, 360) */
    float vel;     /* degrees per second, clockwise positive */
    uint8_t count; /* sectors */
    int8_t result; /* sector under the pointer after the last stop, -1 = none yet */
    bool spinning;
    int8_t sector; /* sector under the pointer now */
    uint32_t rng;
} dash_wheel_t;

void dash_wheel_init(dash_wheel_t *w, int count, uint32_t seed);
/* Knob detents: each one pushes the wheel; turning against the spin brakes it. */
void dash_wheel_impulse(dash_wheel_t *w, int steps);
/* A touch spin with a random strength. */
void dash_wheel_kick(dash_wheel_t *w);
/* Returns TICK when the pointer enters another sector, WIN when the wheel stops. */
dash_sfx_t dash_wheel_step(dash_wheel_t *w, uint32_t dt_ms);
/* Sector under the pointer (at the top) for a rotation angle. */
int dash_wheel_sector_at(float angle, int count);
