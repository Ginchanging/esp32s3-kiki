/* Knob arcade: deterministic fish game and decision wheel physics. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "dash_arcade.h"

static void play_until(dash_fish_t *g, int ms, int *catches, int *misses)
{
    for (int t = 0; t < ms && g->running; t += 33) {
        /* An ideal player: stand under the lowest falling fish, dodge bones. */
        int target = g->cat_x, lowest = -1000;
        for (int i = 0; i < DASH_FISH_MAX; ++i) {
            const dash_fish_item_t *it = &g->items[i];
            if (it->live && it->kind != DASH_FISH_BONE && it->y_q8 / 256 > lowest &&
                it->y_q8 / 256 + DASH_FISH_ITEM < DASH_FISH_CATCH_Y) {
                lowest = it->y_q8 / 256;
                target = it->x + DASH_FISH_ITEM / 2;
            }
        }
        if (catches) {
            int dx = target - g->cat_x;
            dash_fish_move(g, dx > 12 ? 12 : dx < -12 ? -12 : dx);
        }
        dash_sfx_t s = dash_fish_step(g, 33);
        if (s == DASH_SFX_CATCH || s == DASH_SFX_BONUS) ++*(catches ? catches : misses);
        if (s == DASH_SFX_MISS) ++*misses;
    }
}

int main(void)
{
    dash_fish_t g;
    dash_fish_init(&g, 42, 7);
    assert(!g.running && g.lives == DASH_FISH_LIVES && g.best == 7);
    assert(dash_fish_step(&g, 33) == DASH_SFX_NONE); /* nothing happens before start */

    /* The catcher stays inside the field. */
    dash_fish_move(&g, -1000);
    assert(g.cat_x == DASH_FISH_CAT_W / 2);
    dash_fish_move(&g, 1000);
    assert(g.cat_x == DASH_FISH_FIELD_W - DASH_FISH_CAT_W / 2);

    /* Standing still loses the game: dropped fish cost lives. */
    dash_fish_start(&g);
    int misses = 0;
    play_until(&g, 120000, NULL, &misses);
    assert(g.over && !g.running && g.lives == 0 && misses >= 1);
    assert(g.best == 7 || g.new_best);

    /* Chasing the fish scores, and the same seed replays the same game. */
    dash_fish_t a, b;
    dash_fish_init(&a, 1234, 0);
    dash_fish_init(&b, 1234, 0);
    dash_fish_start(&a);
    dash_fish_start(&b);
    int ca = 0, ma = 0, cb = 0, mb = 0;
    play_until(&a, 30000, &ca, &ma);
    play_until(&b, 30000, &cb, &mb);
    assert(ca == cb && ma == mb && a.score == b.score && a.lives == b.lives);
    assert(ca > 10 && a.score >= (unsigned)ca && a.new_best && a.best == a.score);

    /* A bone caught costs a life and the combo; a golden fish scores 5. */
    dash_fish_init(&g, 9, 100);
    dash_fish_start(&g);
    g.next_spawn_ms = 1u << 30;
    g.combo = 7;
    g.items[0] = (dash_fish_item_t){.live = true, .kind = DASH_FISH_BONE, .x = (int16_t)(g.cat_x - 8),
                                    .y_q8 = (DASH_FISH_CATCH_Y - DASH_FISH_ITEM - 1) * 256, .vy_q8 = 100 * 256};
    assert(dash_fish_step(&g, 33) == DASH_SFX_MISS && g.lives == 2 && g.combo == 0 && g.score == 0);
    g.items[1] = (dash_fish_item_t){.live = true, .kind = DASH_FISH_GOLD, .x = (int16_t)(g.cat_x - 8),
                                    .y_q8 = (DASH_FISH_CATCH_Y - DASH_FISH_ITEM - 1) * 256, .vy_q8 = 100 * 256};
    assert(dash_fish_step(&g, 33) == DASH_SFX_BONUS && g.score == 5 && g.combo == 1);
    /* A fish beside Kiki falls past and is lost; a bone falling past is harmless. */
    g.items[2] = (dash_fish_item_t){.live = true, .kind = DASH_FISH_BONE, .x = 0,
                                    .y_q8 = (DASH_FISH_FIELD_H - 1) * 256, .vy_q8 = 100 * 256};
    dash_fish_move(&g, 1000);
    assert(dash_fish_step(&g, 33) == DASH_SFX_NONE && g.lives == 2);
    /* A huge frame gap is capped, so nothing tunnels through the paws. */
    g.items[3] = (dash_fish_item_t){.live = true, .kind = DASH_FISH_NORMAL, .x = (int16_t)(g.cat_x - 8),
                                    .y_q8 = (DASH_FISH_CATCH_Y - DASH_FISH_ITEM - 2) * 256, .vy_q8 = 150 * 256};
    assert(dash_fish_step(&g, 5000) == DASH_SFX_CATCH && g.score == 6);

    /* Wheel: the pointer starts inside sector 0 and the sectors run clockwise. */
    dash_wheel_t w;
    dash_wheel_init(&w, 6, 7);
    assert(w.count == 6 && w.sector == 0 && w.result == -1 && !w.spinning);
    assert(dash_wheel_sector_at(0.0f, 6) == 0 && dash_wheel_sector_at(-1.0f, 6) == 0);
    assert(dash_wheel_sector_at(359.0f, 6) == 0 && dash_wheel_sector_at(300.0f, 6) == 1);
    assert(dash_wheel_sector_at(1.0f, 6) == 5);
    dash_wheel_init(&w, 1, 7);
    assert(w.count == DASH_WHEEL_MIN);
    dash_wheel_init(&w, 99, 7);
    assert(w.count == DASH_WHEEL_MAX);

    /* A knob flick spins it; ticks match sector changes; it settles with WIN. */
    dash_wheel_init(&w, 6, 7);
    dash_wheel_impulse(&w, 8);
    assert(w.spinning && w.vel > 800.0f);
    int ticks = 0, ms = 0;
    dash_sfx_t s;
    while ((s = dash_wheel_step(&w, 20)) != DASH_SFX_WIN) {
        if (s == DASH_SFX_TICK) ++ticks;
        ms += 20;
        assert(ms < 20000);
    }
    assert(!w.spinning && w.vel == 0.0f && w.result == w.sector && w.result >= 0 && w.result < 6);
    assert(ticks >= 6 && ms > 1500 && ms < 6000);
    assert(dash_wheel_step(&w, 20) == DASH_SFX_NONE);

    /* Turning against the spin brakes it; tiny pushes do not start it. */
    dash_wheel_impulse(&w, 10);
    dash_wheel_impulse(&w, -10);
    assert(!w.spinning);
    w.vel = 0.0f;
    dash_wheel_impulse(&w, -3);
    assert(w.spinning && w.vel < 0.0f);
    float before = w.angle;
    dash_wheel_step(&w, 20);
    assert(w.angle < before || before < 10.0f); /* counter-clockwise */

    /* Kicks from the same seed land on the same sector. */
    dash_wheel_t x, y;
    dash_wheel_init(&x, 8, 99);
    dash_wheel_init(&y, 8, 99);
    dash_wheel_kick(&x);
    dash_wheel_kick(&y);
    while (dash_wheel_step(&x, 16) != DASH_SFX_WIN) {}
    while (dash_wheel_step(&y, 16) != DASH_SFX_WIN) {}
    assert(x.result == y.result);
    puts("arcade ok");
    return 0;
}
