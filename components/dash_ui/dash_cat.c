#include "dash_cat.h"

#include <math.h>
#include <string.h>

#include "dash_pix.h"
#include "sprites/dash_sprites.h"

#define SCALE 4
#define SIZE (DASH_SPR_W * SCALE) /* 128 */
#define TICK_MS 50

typedef struct {
    uint8_t look;
    uint16_t ms;
    int8_t dx, dy;
} frame_t;

typedef struct {
    const frame_t *f;
    uint8_t n;
    bool mood_ok; /* mood faces/props may be overlaid */
    bool loop;
} anim_t;

#define A(...) ((const frame_t[]){__VA_ARGS__})
#define N(...) (sizeof((const frame_t[]){__VA_ARGS__}) / sizeof(frame_t))
#define ANIM(mood, loop, ...) {A(__VA_ARGS__), (uint8_t)N(__VA_ARGS__), mood, loop}

/* --- routine (looping) --- */
static const anim_t act_anim[DASH_ACT_COUNT] = {
    [DASH_ACT_SLEEP] = ANIM(false, true, {DASH_LOOK_NAP_SLEEP, 1100}, {DASH_LOOK_SLEEP_2, 1100}),
    [DASH_ACT_EXERCISE] = ANIM(true, true, {DASH_LOOK_ROPE_1, 230, 0, -8}, {DASH_LOOK_ROPE_2, 230}),
    [DASH_ACT_BREAKFAST] = ANIM(true, true, {DASH_LOOK_MILK, 450}, {DASH_LOOK_MILK_2, 450}),
    [DASH_ACT_CLASS] = ANIM(true, true, {DASH_LOOK_READ, 2600}, {DASH_LOOK_READ_2, 350}, {DASH_LOOK_READ, 1800},
                            {DASH_LOOK_BLINK, 140}),
    [DASH_ACT_LUNCH] = ANIM(true, true, {DASH_LOOK_FISH, 380}, {DASH_LOOK_FISH_2, 380}),
    [DASH_ACT_NAP] = ANIM(false, true, {DASH_LOOK_NAP_SLEEP, 1100}, {DASH_LOOK_SLEEP_2, 1100}),
    [DASH_ACT_CODE] = ANIM(true, true, {DASH_LOOK_CODE, 320}, {DASH_LOOK_CODE_2, 320}),
    [DASH_ACT_DINNER] = ANIM(true, true, {DASH_LOOK_DINNER, 400}, {DASH_LOOK_MILK_2, 400}),
    [DASH_ACT_FREE] = ANIM(true, true, {DASH_LOOK_IDLE, 16000}, {DASH_LOOK_BLINK, 150},
                           {DASH_LOOK_IDLE, 4000}, {DASH_LOOK_TAIL, 850}, {DASH_LOOK_IDLE, 4000}),
    [DASH_ACT_WASH] = ANIM(true, true, {DASH_LOOK_WASH, 420}, {DASH_LOOK_WASH_2, 420}, {DASH_LOOK_WASH, 420},
                           {DASH_LOOK_YAWN, 1200}),
    [DASH_ACT_SUNBATHE] = ANIM(false, true, {DASH_LOOK_SUNBATHE, 1300}, {DASH_LOOK_SUN_2, 1300}),
};

/* Long holds with occasional blinks/tail flicks; brief gestures are scheduled
 * by dash_idle_at(), rather than looping a toy throughout the evening. */
static const anim_t idle_anim[DASH_IDLE_COUNT] = {
    [DASH_IDLE_SIT] = ANIM(true, true, {DASH_LOOK_IDLE, 16000}, {DASH_LOOK_BLINK, 150},
                           {DASH_LOOK_IDLE, 4000}, {DASH_LOOK_TAIL, 850}, {DASH_LOOK_IDLE, 4000}),
    [DASH_IDLE_WINDOW] = ANIM(true, true, {DASH_LOOK_WINDOW, 16000}, {DASH_LOOK_WINDOW_BLINK, 150},
                              {DASH_LOOK_WINDOW, 4500}, {DASH_LOOK_WINDOW_TAIL, 850},
                              {DASH_LOOK_WINDOW, 3500}),
    [DASH_IDLE_LIE] = ANIM(true, true, {DASH_LOOK_REST, 2100}, {DASH_LOOK_REST_2, 1100},
                           {DASH_LOOK_REST, 2100}, {DASH_LOOK_REST_2, 1100},
                           {DASH_LOOK_REST, 2100}, {DASH_LOOK_REST_2, 1100},
                           {DASH_LOOK_REST, 2100}, {DASH_LOOK_REST_2, 1100},
                           {DASH_LOOK_REST, 2100}, {DASH_LOOK_REST_2, 1100},
                           {DASH_LOOK_REST, 2100}, {DASH_LOOK_REST_BLINK, 150}),
    [DASH_IDLE_GROOM] = ANIM(true, true, {DASH_LOOK_WASH_2, 650}, {DASH_LOOK_WASH, 250},
                             {DASH_LOOK_WASH_2, 650}, {DASH_LOOK_WASH, 250}, {DASH_LOOK_WASH_2, 900}),
    [DASH_IDLE_YAWN] = ANIM(true, true, {DASH_LOOK_YAWN, 1400}, {DASH_LOOK_DROWSY, 1200}),
    [DASH_IDLE_YARN] = ANIM(true, true, {DASH_LOOK_YARN, 550}, {DASH_LOOK_YARN_2, 650},
                            {DASH_LOOK_YARN, 900}),
};

static const anim_t listen_anim = ANIM(true, true, {DASH_LOOK_LISTEN_LEFT, 420}, {DASH_LOOK_LISTEN_CENTER_RIGHT, 420},
                                      {DASH_LOOK_LISTEN_RIGHT, 420}, {DASH_LOOK_LISTEN_CENTER_LEFT, 420});
static const anim_t pomo_focus_anim = ANIM(true, true, {DASH_LOOK_FOCUS, 300}, {DASH_LOOK_FOCUS_2, 300});
static const anim_t pomo_break_anim =
    ANIM(true, true, {DASH_LOOK_YAWN, 1400}, {DASH_LOOK_TAIL, 900}, {DASH_LOOK_IDLE, 1600}, {DASH_LOOK_BLINK, 140});

/* --- reactions (play once). dy for jumps is computed as an arc, see tick() --- */
static const anim_t react_anim[DASH_CAT_REACT_COUNT] = {
    [DASH_CAT_REACT_CI_PASS] = ANIM(false, false, {DASH_LOOK_CI_PASS, 160}, {DASH_LOOK_CI_PASS_2, 160},
                                    {DASH_LOOK_CI_PASS, 160}, {DASH_LOOK_CI_PASS_2, 160}, {DASH_LOOK_CI_PASS, 160},
                                    {DASH_LOOK_CI_PASS_2, 160}, {DASH_LOOK_HAPPY, 1400}),
    [DASH_CAT_REACT_CI_FAIL] = ANIM(false, false, {DASH_LOOK_PUFFED, 120, -2}, {DASH_LOOK_PUFFED_2, 120, 2},
                                    {DASH_LOOK_PUFFED, 120, -2}, {DASH_LOOK_PUFFED_2, 120, 2},
                                    {DASH_LOOK_PUFFED, 400}, {DASH_LOOK_WORRIED, 1600}),
    [DASH_CAT_REACT_CI_START] = ANIM(false, false, {DASH_LOOK_ALERT, 700}, {DASH_LOOK_TAIL, 500},
                                     {DASH_LOOK_ALERT, 600}),
    [DASH_CAT_REACT_SERVER_DOWN] = ANIM(false, false, {DASH_LOOK_PUFFED, 100, -3}, {DASH_LOOK_PUFFED_2, 100, 3},
                                        {DASH_LOOK_PUFFED, 100, -3}, {DASH_LOOK_PUFFED_2, 100, 3},
                                        {DASH_LOOK_PUFFED, 100, -3}, {DASH_LOOK_PUFFED_2, 100, 3},
                                        {DASH_LOOK_ALERT, 900}, {DASH_LOOK_WORRIED, 1200}),
    [DASH_CAT_REACT_SERVER_UP] = ANIM(false, false, {DASH_LOOK_MEOW, 1600}, {DASH_LOOK_HAPPY, 1000}),
    [DASH_CAT_REACT_MUSE] = ANIM(false, false, {DASH_LOOK_MUSE, 3500}, {DASH_LOOK_MUSE, 3500, 0, -2}),
    [DASH_CAT_REACT_TOUCH] = ANIM(false, false, {DASH_LOOK_MEOW, 1300}),
    [DASH_CAT_REACT_MORNING] = ANIM(false, false, {DASH_LOOK_YAWN, 1300}, {DASH_LOOK_HAPPY, 1200}),
    [DASH_CAT_REACT_POMO_DONE] = ANIM(false, false, {DASH_LOOK_CI_PASS, 160}, {DASH_LOOK_CI_PASS_2, 160},
                                      {DASH_LOOK_CI_PASS, 160}, {DASH_LOOK_CI_PASS_2, 160},
                                      {DASH_LOOK_HAPPY, 1500}),
    /* Seated head-tilt smile; the heart floats between two heights. */
    [DASH_CAT_REACT_PET] = ANIM(false, false, {DASH_LOOK_PET_TILT, 300}, {DASH_LOOK_PET_NUZZLE, 500},
                                 {DASH_LOOK_PET_TILT_2, 300}, {DASH_LOOK_PET_NUZZLE, 500},
                                 {DASH_LOOK_PET_PURR, 850}, {DASH_LOOK_PET_PURR_2, 850},
                                 {DASH_LOOK_PET_TILT_2, 700}),
    [DASH_CAT_REACT_SIT] = ANIM(false, false, {DASH_LOOK_BREAK_STRETCH_CROUCH, 350},
                                 {DASH_LOOK_BREAK_STRETCH_REACH, 450}, {DASH_LOOK_BREAK_STRETCH_HOLD, 1000},
                                 {DASH_LOOK_BREAK_STRETCH_RECOVER, 400}, {DASH_LOOK_BREAK_STRETCH_STAND, 400}),
};

static struct {
    dash_pix_t pix;
    lv_obj_t *shadow;
    lv_timer_t *timer;
    int x, y;
    dash_cat_ctx_t ctx;
    const anim_t *anim; /* currently playing */
    int frame;
    uint32_t frame_ms; /* time spent in the current frame */
    dash_cat_react_t react;
    uint32_t react_ms;
    uint32_t pet_ready_at;
    uint32_t react_started_at;
    uint32_t listen_started_at;
    bool pet_cooling;
    uint32_t idle_phase_tick;
    bool idle_synced;
    int drawn_look, drawn_mood;
    int forced; /* -1 = auto */
} cat = {.drawn_look = -1, .forced = -1};

static bool is_face(int id)
{
    return id >= DASH_SPR_FACE_BLINK && id <= DASH_SPR_FACE_YAWN;
}

static void compose(int look, dash_cat_mood_t mood)
{
    const dash_look_t *L = &dash_looks[look];
    dash_pix_clear(&cat.pix, 0);
    int mood_face = -1, mood_prop = -1;
    if (mood == DASH_CAT_MOOD_WORRIED) {
        mood_face = DASH_SPR_FACE_WORRIED, mood_prop = DASH_SPR_PROP_SWEAT;
    } else if (mood == DASH_CAT_MOOD_NERVOUS) {
        mood_face = DASH_SPR_FACE_SHOCKED, mood_prop = DASH_SPR_PROP_BANG;
    } else if (mood == DASH_CAT_MOOD_CONFUSED) {
        mood_face = DASH_SPR_FACE_CONFUSED, mood_prop = DASH_SPR_PROP_QUESTION;
    }
    int face_dx = 0, face_dy = 0, prop_dx = 0, prop_dy = 0;
    /* Mood expressions use the normal seated face as their source. Align
     * them to each pose's head before replacing its own face layer. */
    for (int i = 0; i < L->n; ++i) {
        int id = L->layer[i];
        if (id == DASH_SPR_BODY_WASH) face_dy = 2*SCALE;
        if (id == DASH_SPR_BODY_WINDOW || id == DASH_SPR_BODY_WINDOW_B) face_dx = -2*SCALE;
        if (id == DASH_SPR_BODY_REST || id == DASH_SPR_BODY_REST_B) { /* loaf head = seated + (-4, +5) */
            face_dx = -4*SCALE;
            face_dy = 5*SCALE;
        }
        if (id == DASH_SPR_SIDE_BODY || id == DASH_SPR_SIDE_BODY_B) prop_dx = -3*SCALE;
    }
    /* Alerts keep the same place relative to a moved head as when seated. */
    if (face_dx || face_dy) {
        prop_dx = face_dx;
        prop_dy = face_dy;
    }
    for (int i = 0; i < L->n; ++i) {
        int id = L->layer[i];
        int dx = 0, dy = 0;
        if (mood_face >= 0 && is_face(id)) {
            id = mood_face;
            dx = face_dx;
            dy = face_dy;
        }
        dash_pix_sprite(&cat.pix, dash_sprites[id], DASH_SPR_W, DASH_SPR_H, dx, dy, SCALE);
    }
    if (mood_prop >= 0) {
        dash_pix_sprite(&cat.pix, dash_sprites[mood_prop], DASH_SPR_W, DASH_SPR_H, prop_dx, prop_dy, SCALE);
    }
    dash_pix_commit(&cat.pix);
}

static const anim_t *routine_anim(void)
{
    if (cat.ctx.pomo == DASH_POMO_FOCUS) {
        return &pomo_focus_anim;
    }
    if (cat.ctx.pomo == DASH_POMO_BREAK) {
        return &pomo_break_anim;
    }
    if (cat.ctx.listening) {
        return &listen_anim;
    }
    if (cat.ctx.activity == DASH_ACT_FREE) {
        int kind = cat.ctx.idle.kind;
        return &idle_anim[kind >= 0 && kind < DASH_IDLE_COUNT ? kind : DASH_IDLE_SIT];
    }
    return &act_anim[cat.ctx.activity < DASH_ACT_COUNT ? cat.ctx.activity : DASH_ACT_FREE];
}

static bool free_time(void)
{
    return !cat.react && cat.ctx.activity == DASH_ACT_FREE && cat.ctx.pomo == DASH_POMO_IDLE &&
           !cat.ctx.listening;
}

static uint32_t anim_duration(const anim_t *a)
{
    uint32_t duration = 0;
    for (int i = 0; i < a->n; ++i) duration += a->f[i].ms;
    return duration;
}

static int frame_at(const anim_t *a, uint32_t *phase_ms)
{
    int i = 0;
    for (; i + 1 < a->n && *phase_ms >= a->f[i].ms; ++i) *phase_ms -= a->f[i].ms;
    return i;
}

static void select_phase(uint32_t phase_ms)
{
    phase_ms %= anim_duration(cat.anim);
    cat.frame = frame_at(cat.anim, &phase_ms);
    cat.frame_ms = phase_ms;
}

static void start_anim(const anim_t *a)
{
    if (cat.anim != a) {
        cat.anim = a;
        cat.frame = 0;
        cat.frame_ms = 0;
        if (a == &listen_anim) {
            cat.listen_started_at = lv_tick_get();
            if (cat.timer) lv_timer_ready(cat.timer);
        } else if (cat.timer) {
            lv_timer_set_period(cat.timer, TICK_MS);
        }
    }
}

static void place(int dx, int dy)
{
    lv_obj_set_pos(cat.pix.img, cat.x + dx, cat.y + dy);
}

static void finish_reaction(void)
{
    if (cat.react == DASH_CAT_REACT_PET) {
        cat.pet_ready_at = lv_tick_get() + 2000;
        cat.pet_cooling = true;
    }
    cat.react = DASH_CAT_REACT_NONE;
    cat.anim = NULL;
    start_anim(routine_anim());
    if (free_time()) select_phase(lv_tick_get() - cat.idle_phase_tick);
}

static void tick(lv_timer_t *t)
{
    if (cat.pet_cooling && (int32_t)(lv_tick_get() - cat.pet_ready_at) >= 0) cat.pet_cooling = false;
    if (!cat.anim) {
        start_anim(cat.react ? &react_anim[cat.react] : routine_anim());
        if (cat.react) select_phase(cat.react_ms);
    }
    if (cat.anim == &listen_anim) {
        select_phase(lv_tick_elaps(cat.listen_started_at));
    } else if (cat.react == DASH_CAT_REACT_PET || cat.react == DASH_CAT_REACT_SIT) {
        /* Keep these reactions on wall-independent time even if the panel delays callbacks. */
        cat.react_ms = lv_tick_get() - cat.react_started_at;
        if (cat.react_ms >= anim_duration(cat.anim)) finish_reaction();
        else select_phase(cat.react_ms);
    } else {
        if (free_time()) select_phase(lv_tick_get()-cat.idle_phase_tick);
        else cat.frame_ms += TICK_MS;
        if (cat.react) cat.react_ms += TICK_MS;
        const frame_t *f = &cat.anim->f[cat.frame];
        if (cat.frame_ms >= f->ms) {
            cat.frame_ms = 0;
            if (++cat.frame >= cat.anim->n) {
                if (cat.anim->loop) cat.frame = 0;
                else finish_reaction();
            }
        }
    }
    const frame_t *f = &cat.anim->f[cat.frame];
    if (cat.anim == &listen_anim && t) {
        /* Schedule the next beat on the animation clock even after a late redraw. */
        lv_timer_set_period(t, f->ms - cat.frame_ms);
        lv_timer_reset(t);
    }
    int look = cat.forced >= 0 ? cat.forced : f->look;
    int mood = cat.react || !cat.anim->mood_ok || cat.forced >= 0 ? DASH_CAT_MOOD_HAPPY : cat.ctx.mood;
    if (look != cat.drawn_look || mood != cat.drawn_mood) {
        compose(look, (dash_cat_mood_t)mood);
        cat.drawn_look = look;
        cat.drawn_mood = mood;
    }
    int dx = f->dx, dy = f->dy;
    if (cat.react == DASH_CAT_REACT_CI_PASS || cat.react == DASH_CAT_REACT_POMO_DONE) {
        uint32_t jump_ms = 320, jumps = cat.react == DASH_CAT_REACT_CI_PASS ? 3 : 2;
        if (cat.react_ms < jump_ms * jumps) { /* three hops: |sin| arc, 22 px high */
            dy = -(int)(16.0f * fabsf(sinf(3.14159265f * (float)(cat.react_ms % jump_ms) / jump_ms)));
        }
    }
    place(dx, dy);
}

lv_obj_t *dash_cat_create(lv_obj_t *parent, int x, int y)
{
    cat.x = x;
    cat.y = y;
    cat.drawn_look = -1;
    cat.anim = NULL;
    cat.idle_synced = false;
    cat.shadow = lv_obj_create(parent);
    lv_obj_remove_style_all(cat.shadow);
    lv_obj_set_size(cat.shadow, 84, 12);
    lv_obj_set_pos(cat.shadow, x + (SIZE - 84) / 2, y + SIZE - 10);
    lv_obj_set_style_radius(cat.shadow, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(cat.shadow, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(cat.shadow, LV_OPA_30, 0);
    if (!dash_pix_create(&cat.pix, parent, SIZE, SIZE)) {
        return NULL;
    }
    lv_obj_set_pos(cat.pix.img, x, y);
    lv_obj_set_clickable(cat.pix.img, true);
    cat.timer = lv_timer_create(tick, TICK_MS, NULL);
    tick(cat.timer);
    return cat.pix.img;
}

void dash_cat_destroy(void)
{
    if (cat.timer) {
        lv_timer_delete(cat.timer);
        cat.timer = NULL;
    }
    dash_pix_destroy(&cat.pix); /* the image object itself is deleted with its screen */
    cat.anim = NULL;
}

void dash_cat_set_ctx(const dash_cat_ctx_t *ctx)
{
    /* Anchor to the actual position in the clock-driven state. Recreating the
     * page, changing language or finishing a reaction must not replay yarn. */
    uint32_t now = lv_tick_get(), elapsed = (uint32_t)ctx->idle.elapsed_s*1000;
    uint32_t phase = now-cat.idle_phase_tick;
    uint32_t drift = phase > elapsed ? phase-elapsed : elapsed-phase;
    if (!cat.idle_synced || ctx->idle.kind != cat.ctx.idle.kind ||
        ctx->idle.started_at != cat.ctx.idle.started_at ||
        (ctx->idle.started_at && drift >= 1500)) {
        cat.idle_phase_tick = now-elapsed;
        cat.idle_synced = true;
    }
    cat.ctx = *ctx;
    if (!cat.react) {
        start_anim(routine_anim());
    }
}

void dash_cat_react(dash_cat_react_t r)
{
    if (r <= DASH_CAT_REACT_NONE || r >= DASH_CAT_REACT_COUNT) {
        return;
    }
    if (r == DASH_CAT_REACT_PET && (cat.react || cat.forced >= 0 ||
        (cat.pet_cooling && (int32_t)(lv_tick_get() - cat.pet_ready_at) < 0))) return;
    if (cat.react == DASH_CAT_REACT_PET) {
        cat.pet_ready_at = lv_tick_get() + 2000;
        cat.pet_cooling = true;
    }
    cat.react = r;
    cat.react_started_at = lv_tick_get();
    cat.react_ms = 0;
    cat.anim = NULL;
    start_anim(&react_anim[r]);
}

void dash_cat_stop_react(dash_cat_react_t r)
{
    if (r != DASH_CAT_REACT_NONE && cat.react == r) finish_reaction();
}

bool dash_cat_pet(void)
{
    if (cat.react) return false;
    dash_cat_react(DASH_CAT_REACT_PET);
    return cat.react == DASH_CAT_REACT_PET;
}

dash_cat_react_t dash_cat_reacting(void)
{
    return cat.react;
}

bool dash_cat_force_look(const char *name)
{
    if (!name || !strcmp(name, "auto")) {
        cat.forced = -1;
        return true;
    }
    for (int i = 0; i < DASH_LOOK_COUNT; ++i) {
        if (!strcmp(dash_look_names[i], name)) {
            cat.forced = i;
            return true;
        }
    }
    return false;
}

void dash_cat_draw_look_into(void *pix, int look, int x, int y, int scale)
{
    const dash_look_t *L = &dash_looks[look];
    for (int i = 0; i < L->n; ++i) {
        dash_pix_sprite((dash_pix_t *)pix, dash_sprites[L->layer[i]], DASH_SPR_W, DASH_SPR_H, x, y, scale);
    }
}

int dash_cat_sit_look(uint32_t elapsed_ms)
{
    const anim_t *a = &react_anim[DASH_CAT_REACT_SIT];
    return a->f[frame_at(a, &elapsed_ms)].look;
}
