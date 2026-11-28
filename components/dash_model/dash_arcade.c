#include "dash_arcade.h"

#include <string.h>

static uint32_t next_rand(uint32_t *s)
{
    uint32_t x = *s ? *s : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

/* Sounds in rising priority: one step reports the most notable. */
static dash_sfx_t louder(dash_sfx_t a, dash_sfx_t b)
{
    static const uint8_t rank[DASH_SFX_COUNT] = {
        [DASH_SFX_NONE] = 0, [DASH_SFX_TICK] = 1, [DASH_SFX_CATCH] = 2,
        [DASH_SFX_BONUS] = 3, [DASH_SFX_MISS] = 4, [DASH_SFX_WIN] = 5,
    };
    return rank[b] > rank[a] ? b : a;
}

/* ------------------------------------------------------------ dried fish */

#define CAT_HALF (DASH_FISH_CAT_W / 2)
#define MAX_DT_MS 100 /* a stalled frame must not let items tunnel past the paws */

void dash_fish_init(dash_fish_t *g, uint32_t seed, uint32_t best)
{
    memset(g, 0, sizeof(*g));
    g->rng = seed ? seed : 1;
    g->best = best;
    g->cat_x = DASH_FISH_FIELD_W / 2;
    g->lives = DASH_FISH_LIVES;
}

void dash_fish_start(dash_fish_t *g)
{
    uint32_t rng = g->rng, best = g->best;
    int16_t cat_x = g->cat_x;
    dash_fish_init(g, rng, best);
    g->cat_x = cat_x;
    g->running = true;
    g->next_spawn_ms = 600;
}

void dash_fish_move(dash_fish_t *g, int dx)
{
    int x = g->cat_x + dx;
    if (x < CAT_HALF) x = CAT_HALF;
    if (x > DASH_FISH_FIELD_W - CAT_HALF) x = DASH_FISH_FIELD_W - CAT_HALF;
    g->cat_x = (int16_t)x;
}

static void spawn(dash_fish_t *g)
{
    dash_fish_item_t *slot = NULL;
    for (int i = 0; i < DASH_FISH_MAX && !slot; ++i) {
        if (!g->items[i].live) slot = &g->items[i];
    }
    if (!slot) return;
    uint32_t score = g->score > 60 ? 60 : g->score;
    unsigned roll = next_rand(&g->rng) % 100;
    unsigned bone_pct = 12 + score / 5;
    slot->kind = roll < 8 ? DASH_FISH_GOLD : roll < 8 + bone_pct ? DASH_FISH_BONE : DASH_FISH_NORMAL;
    slot->x = (int16_t)(2 + next_rand(&g->rng) % (DASH_FISH_FIELD_W - DASH_FISH_ITEM - 4));
    slot->y_q8 = -DASH_FISH_ITEM * 256;
    int speed = 55 + (int)(g->score > 45 ? 45 : g->score) * 3;      /* px/s */
    speed = speed * (85 + (int)(next_rand(&g->rng) % 31)) / 100;     /* +-15 % */
    if (slot->kind == DASH_FISH_GOLD) speed = speed * 6 / 5;
    slot->vy_q8 = speed * 256;
    slot->live = true;
}

static dash_sfx_t lose_life(dash_fish_t *g)
{
    g->combo = 0;
    if (g->lives) --g->lives;
    if (g->lives) return DASH_SFX_MISS;
    g->running = false;
    g->over = true;
    return g->new_best ? DASH_SFX_WIN : DASH_SFX_MISS;
}

dash_sfx_t dash_fish_step(dash_fish_t *g, uint32_t dt_ms)
{
    if (!g->running) return DASH_SFX_NONE;
    if (dt_ms > MAX_DT_MS) dt_ms = MAX_DT_MS;
    dash_sfx_t sfx = DASH_SFX_NONE;
    g->elapsed_ms += dt_ms;
    if (g->elapsed_ms >= g->next_spawn_ms) {
        spawn(g);
        int gap = 1000 - (int)(g->score > 50 ? 50 : g->score) * 12;
        g->next_spawn_ms = g->elapsed_ms + (uint32_t)(gap < 380 ? 380 : gap);
    }
    for (int i = 0; i < DASH_FISH_MAX && g->running; ++i) {
        dash_fish_item_t *it = &g->items[i];
        if (!it->live) continue;
        int32_t before = it->y_q8 / 256 + DASH_FISH_ITEM;
        it->y_q8 += (int32_t)((int64_t)it->vy_q8 * dt_ms / 1000);
        int32_t bottom = it->y_q8 / 256 + DASH_FISH_ITEM;
        int centre = it->x + DASH_FISH_ITEM / 2;
        int off = centre > g->cat_x ? centre - g->cat_x : g->cat_x - centre;
        if (before < DASH_FISH_CATCH_Y && bottom >= DASH_FISH_CATCH_Y && off <= CAT_HALF + 2) {
            it->live = false;
            if (it->kind == DASH_FISH_BONE) {
                sfx = louder(sfx, lose_life(g));
                continue;
            }
            ++g->combo;
            g->score += (it->kind == DASH_FISH_GOLD ? 5u : 1u) + g->combo / 5u;
            if (g->score > g->best) {
                g->best = g->score;
                g->new_best = true;
            }
            sfx = louder(sfx, it->kind == DASH_FISH_GOLD ? DASH_SFX_BONUS : DASH_SFX_CATCH);
        } else if (it->y_q8 / 256 >= DASH_FISH_FIELD_H) {
            it->live = false;
            if (it->kind == DASH_FISH_NORMAL) sfx = louder(sfx, lose_life(g));
        }
    }
    return sfx;
}

/* ------------------------------------------------------------ decision wheel */

#define WHEEL_PUSH 110.0f   /* deg/s per knob detent */
#define WHEEL_TOP 1500.0f   /* fastest spin */
#define WHEEL_STOP 18.0f    /* slower than this: the wheel settles */

int dash_wheel_sector_at(float angle, int count)
{
    if (count < 1) return 0;
    float under = 360.0f - angle; /* wheel angle that sits under the top pointer */
    while (under >= 360.0f) under -= 360.0f;
    while (under < 0.0f) under += 360.0f;
    int sector = (int)(under * (float)count / 360.0f);
    return sector >= count ? count - 1 : sector;
}

void dash_wheel_init(dash_wheel_t *w, int count, uint32_t seed)
{
    memset(w, 0, sizeof(*w));
    w->count = (uint8_t)(count < DASH_WHEEL_MIN ? DASH_WHEEL_MIN : count > DASH_WHEEL_MAX ? DASH_WHEEL_MAX : count);
    w->result = -1;
    w->rng = seed ? seed : 1;
    /* Start with the pointer in the middle of sector 0, not on a peg. */
    w->angle = 360.0f - 180.0f / (float)w->count;
    w->sector = (int8_t)dash_wheel_sector_at(w->angle, w->count);
}

static void push(dash_wheel_t *w, float dv)
{
    w->vel += dv;
    if (w->vel > WHEEL_TOP) w->vel = WHEEL_TOP;
    if (w->vel < -WHEEL_TOP) w->vel = -WHEEL_TOP;
    w->spinning = w->vel > WHEEL_STOP || w->vel < -WHEEL_STOP;
    if (!w->spinning) w->vel = 0.0f;
}

void dash_wheel_impulse(dash_wheel_t *w, int steps)
{
    push(w, (float)steps * WHEEL_PUSH);
}

void dash_wheel_kick(dash_wheel_t *w)
{
    push(w, 900.0f + (float)(next_rand(&w->rng) % 700u) - (w->vel > 0 ? w->vel : 0));
}

dash_sfx_t dash_wheel_step(dash_wheel_t *w, uint32_t dt_ms)
{
    if (!w->spinning) return DASH_SFX_NONE;
    if (dt_ms > MAX_DT_MS) dt_ms = MAX_DT_MS;
    float dt = (float)dt_ms / 1000.0f;
    float speed = w->vel > 0 ? w->vel : -w->vel;
    speed -= (90.0f + 0.55f * speed) * dt; /* bearing friction + air drag */
    if (speed <= WHEEL_STOP) {
        w->vel = 0.0f;
        w->spinning = false;
        w->result = w->sector;
        return DASH_SFX_WIN;
    }
    w->vel = w->vel > 0 ? speed : -speed;
    w->angle += w->vel * dt;
    while (w->angle >= 360.0f) w->angle -= 360.0f;
    while (w->angle < 0.0f) w->angle += 360.0f;
    int sector = dash_wheel_sector_at(w->angle, w->count);
    if (sector == w->sector) return DASH_SFX_NONE;
    w->sector = (int8_t)sector;
    return DASH_SFX_TICK;
}
