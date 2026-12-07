#include "dash_focus.h"

#include <string.h>

#include "dash_model.h"

#define DAY_S 86400

void dash_focus_init(dash_focus_state_t *f)
{
    memset(f, 0, sizeof(*f));
    f->version = DASH_FOCUS_VERSION;
    f->from_min = DASH_FOCUS_FROM_DEFAULT;
    f->to_min = DASH_FOCUS_TO_DEFAULT;
}

bool dash_focus_valid(const dash_focus_state_t *f)
{
    return f->version == DASH_FOCUS_VERSION && f->manual < DASH_FOCUS_COUNT && f->from_min < 1440 &&
           f->to_min < 1440 && f->manual_until >= 0 && f->skip_until >= 0;
}

bool dash_focus_has_window(const dash_focus_state_t *f)
{
    return f->from_min != f->to_min;
}

static int local_minute(int64_t utc)
{
    int64_t s = (utc + DASH_TZ_OFFSET_S) % DAY_S;
    if (s < 0) s += DAY_S;
    return (int)(s / 60);
}

bool dash_focus_in_window(const dash_focus_state_t *f, int64_t utc)
{
    if (!dash_focus_has_window(f)) return false;
    int m = local_minute(utc);
    return f->from_min < f->to_min ? m >= f->from_min && m < f->to_min /* same day */
                                   : m >= f->from_min || m < f->to_min; /* across midnight */
}

int64_t dash_focus_next_local(int64_t utc, int min)
{
    int64_t local = utc + DASH_TZ_OFFSET_S;
    int64_t day = local / DAY_S;
    if (local % DAY_S < 0) --day;
    int64_t at = day * DAY_S + (int64_t)min * 60 - DASH_TZ_OFFSET_S;
    while (at <= utc) at += DAY_S;
    return at;
}

dash_focus_t dash_focus_effective(const dash_focus_state_t *f, int64_t utc, bool clock_valid)
{
    if (f->manual == DASH_FOCUS_SLEEP && (!clock_valid || !f->manual_until || utc < f->manual_until)) {
        return DASH_FOCUS_SLEEP;
    }
    if (clock_valid && dash_focus_in_window(f, utc) && utc >= f->skip_until) return DASH_FOCUS_SLEEP;
    return f->manual == DASH_FOCUS_QUIET ? DASH_FOCUS_QUIET : DASH_FOCUS_OFF;
}

bool dash_focus_choose(dash_focus_state_t *f, dash_focus_t mode, int64_t utc, bool clock_valid)
{
    dash_focus_state_t before = *f;
    bool in_window = clock_valid && dash_focus_in_window(f, utc);
    f->manual = (uint8_t)(mode < DASH_FOCUS_COUNT ? mode : DASH_FOCUS_OFF);
    f->manual_until = 0;
    if (f->manual == DASH_FOCUS_SLEEP) {
        if (clock_valid && dash_focus_has_window(f)) f->manual_until = dash_focus_next_local(utc, f->to_min);
        f->skip_until = 0;
    } else if (in_window) {
        f->skip_until = dash_focus_next_local(utc, f->to_min); /* not tonight any more */
    }
    return memcmp(&before, f, sizeof(before)) != 0;
}

bool dash_focus_expire(dash_focus_state_t *f, int64_t utc)
{
    dash_focus_state_t before = *f;
    if (f->manual == DASH_FOCUS_SLEEP && f->manual_until && utc >= f->manual_until) {
        f->manual = DASH_FOCUS_OFF;
        f->manual_until = 0;
    }
    if (f->skip_until && utc >= f->skip_until) f->skip_until = 0;
    return memcmp(&before, f, sizeof(before)) != 0;
}

bool dash_focus_set_window(dash_focus_state_t *f, int from_min, int to_min)
{
    if (from_min < 0 || from_min >= 1440 || to_min < 0 || to_min >= 1440) return false;
    f->from_min = (uint16_t)from_min;
    f->to_min = (uint16_t)to_min;
    f->skip_until = 0; /* a new schedule starts clean */
    return true;
}

bool dash_focus_breaks_through(int src, int kind)
{
    return (src == DASH_SRC_CLAUDE || src == DASH_SRC_CODEX) && (kind == DASH_MSG_ATTENTION || kind == DASH_MSG_ERROR);
}
