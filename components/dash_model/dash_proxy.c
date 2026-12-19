#include "dash_proxy.h"
#include "cJSON.h"
#include <math.h>
#include <string.h>

#define EPOCH_LIMIT 4102444800LL
#define JSON_ID_MAX 9007199254740991LL

static bool integer(const cJSON *v, int64_t lo, int64_t hi)
{
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble)) return false;
    double d = v->valuedouble;
    return d >= lo && d <= hi && d == (int64_t)d;
}

static int64_t num(const cJSON *o, const char *key, int64_t lo, int64_t hi, int64_t fallback)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return integer(v, lo, hi) ? (int64_t)v->valuedouble : fallback;
}

static float percent(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble)) return 0;
    return (float)fmin(100, fmax(0, v->valuedouble));
}

static bool flag(const cJSON *o, const char *key)
{
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, key));
}

static const char *str(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static void copy_text(const cJSON *o, const char *key, char *out, size_t n)
{
    const char *s = str(o, key);
    size_t len = strlen(s);
    if (len >= n) {
        len = n - 1;
        while (len && ((unsigned char)s[len] & 0xc0) == 0x80) --len;
    }
    memcpy(out, s, len);
    out[len] = '\0';
}

static uint8_t health_value(const char *text)
{
    if (!strcmp(text, "ok")) return DASH_PROXY_HEALTH_OK;
    if (!strcmp(text, "warn")) return DASH_PROXY_HEALTH_WARN;
    if (!strcmp(text, "fail")) return DASH_PROXY_HEALTH_FAIL;
    return DASH_PROXY_HEALTH_NONE;
}

static bool parse_target(const cJSON *o, dash_proxy_target_t *t)
{
    const char *group = str(o, "group"), *status = str(o, "st");
    if (!cJSON_IsObject(o) || (strcmp(group, "ai") && strcmp(group, "stream"))) return false;
    if (!strcmp(status, "ok")) t->state = DASH_PTGT_OK;
    else if (!strcmp(status, "warn")) t->state = DASH_PTGT_WARN;
    else if (!strcmp(status, "fail")) t->state = DASH_PTGT_FAIL;
    else return false;
    copy_text(o, "name", t->name, sizeof(t->name));
    t->is_stream = !strcmp(group, "stream");
    t->code = (int16_t)num(o, "code", 100, 599, 0);
    t->rtt_ms = (uint16_t)num(o, "ms", 0, 60000, 0);
    return t->name[0] != '\0';
}

static bool parse_transit(const cJSON *o, dash_proxy_transit_t *t)
{
    if (!cJSON_IsObject(o) || !cJSON_IsBool(cJSON_GetObjectItemCaseSensitive(o, "ok"))) return false;
    copy_text(o, "name", t->name, sizeof(t->name));
    copy_text(o, "reg", t->region, sizeof(t->region));
    t->ok = flag(o, "ok");
    t->rtt_ms = t->ok ? (uint16_t)num(o, "ms", 0, 60000, 0) : 0;
    t->ok_pct = (uint8_t)num(o, "ok_pct", 0, 100, 0);
    return t->name[0] != '\0' && t->region[0] != '\0';
}

static bool parse_event(const cJSON *o, dash_proxy_event_t *e)
{
    static const char *const kinds[] = {
        [DASH_PEVK_AWS_DOWN] = "aws_down", [DASH_PEVK_AWS_UP] = "aws_up",
        [DASH_PEVK_XRAY_DOWN] = "xray_down", [DASH_PEVK_XRAY_UP] = "xray_up",
        [DASH_PEVK_IP_DRIFT] = "ip_drift", [DASH_PEVK_IP_OK] = "ip_ok",
        [DASH_PEVK_LINK_DOWN] = "link_down", [DASH_PEVK_LINK_UP] = "link_up",
        [DASH_PEVK_AI_DOWN] = "ai_down", [DASH_PEVK_AI_UP] = "ai_up",
        [DASH_PEVK_TRANSIT_DOWN] = "transit_down", [DASH_PEVK_TRANSIT_UP] = "transit_up",
    };
    if (!cJSON_IsObject(o)) return false;
    e->id = num(o, "id", 1, JSON_ID_MAX, 0);
    e->at = num(o, "at", 1, EPOCH_LIMIT, 0);
    const char *level = str(o, "lvl"), *kind = str(o, "kind");
    if (!e->id || !e->at || !*kind) return false;
    if (!strcmp(level, "err")) e->level = 2;
    else if (!strcmp(level, "warn")) e->level = 1;
    else if (!strcmp(level, "ok") || !strcmp(level, "info")) e->level = 0;
    else return false;
    e->kind = DASH_PEVK_OTHER;
    for (size_t i = 1; i < sizeof(kinds)/sizeof(kinds[0]); ++i) {
        if (strcmp(kind, kinds[i]) == 0) {
            e->kind = (uint8_t)i;
            break;
        }
    }
    copy_text(o, "detail", e->detail, sizeof(e->detail));
    return true;
}

void dash_proxy_init(dash_proxy_t *st)
{
    memset(st, 0, sizeof(*st));
    st->xray_err = -1;
}

static bool parse_snapshot(dash_proxy_t *next, const cJSON *o)
{
    const cJSON *probe = cJSON_GetObjectItemCaseSensitive(o, "hub_probe");
    const cJSON *aws = cJSON_GetObjectItemCaseSensitive(o, "aws");
    next->generated_at = num(o, "generated_at", 1, EPOCH_LIMIT, 0);
    next->health = health_value(str(o, "health"));
    if (!next->generated_at || next->health == DASH_PROXY_HEALTH_NONE ||
        !cJSON_IsObject(probe) || !cJSON_IsObject(aws)) return false;

    next->probe_at = num(probe, "at", 0, EPOCH_LIMIT, 0);
    next->tcp_ok = flag(probe, "tcp_ok");
    next->tls_ok = flag(probe, "tls_ok");
    next->tcp_ms = (uint16_t)num(probe, "tcp_ms", 0, 60000, 0);
    next->tls_ms = (uint16_t)num(probe, "tls_ms", 0, 60000, 0);
    next->tls_code = (int16_t)num(probe, "tls_code", 100, 599, 0);
    const cJSON *v;
    const cJSON *history = cJSON_GetObjectItemCaseSensitive(probe, "rtt_hist");
    if (cJSON_IsArray(history)) cJSON_ArrayForEach(v, history) {
        if (next->rtt_hist_len == DASH_PROXY_HIST) break;
        next->rtt_hist[next->rtt_hist_len++] = integer(v, 0, 60000) ? (uint16_t)v->valuedouble : 0;
    }

    copy_text(aws, "name", next->aws_name, sizeof(next->aws_name));
    copy_text(aws, "expected_ip", next->expected_ip, sizeof(next->expected_ip));
    copy_text(aws, "exit_ip", next->exit_ip, sizeof(next->exit_ip));
    next->aws_reported_at = num(aws, "reported_at", 0, EPOCH_LIMIT, 0);
    next->aws_ever_reported = flag(aws, "ever_reported");
    next->aws_online = flag(aws, "online");
    next->ip_match = flag(aws, "ip_match");
    next->xray_ok = flag(aws, "xray_ok");
    next->listen_443 = flag(aws, "listen_443");
    next->xray_err = (int16_t)num(aws, "xray_err", -1, 9999, -1);
    next->conns = (uint16_t)num(aws, "conns", 0, UINT16_MAX, 0);
    next->peers = (uint16_t)num(aws, "peers", 0, UINT16_MAX, 0);
    next->rx_bps = (uint32_t)num(aws, "rx_bps", 0, UINT32_MAX, 0);
    next->tx_bps = (uint32_t)num(aws, "tx_bps", 0, UINT32_MAX, 0);
    next->month_mb = (uint32_t)num(aws, "month_mb", 0, UINT32_MAX, 0);
    next->quota_gb = (uint32_t)num(aws, "quota_gb", 1, 1048576, 0);
    next->cpu_pct = percent(aws, "cpu_pct");
    next->mem_pct = percent(aws, "mem_pct");
    next->disk_pct = percent(aws, "disk_pct");
    next->uptime_s = num(aws, "uptime_s", 0, EPOCH_LIMIT, 0);

    const cJSON *targets = cJSON_GetObjectItemCaseSensitive(o, "targets");
    const cJSON *transits = cJSON_GetObjectItemCaseSensitive(o, "transits");
    const cJSON *events = cJSON_GetObjectItemCaseSensitive(o, "events");
    if (cJSON_IsArray(targets)) cJSON_ArrayForEach(v, targets) {
        if (next->target_count == DASH_PROXY_MAX_TARGETS) break;
        if (parse_target(v, &next->targets[next->target_count])) ++next->target_count;
    }
    if (cJSON_IsArray(transits)) cJSON_ArrayForEach(v, transits) {
        if (next->transit_count == DASH_PROXY_MAX_TRANSITS) break;
        if (parse_transit(v, &next->transits[next->transit_count])) ++next->transit_count;
    }
    if (cJSON_IsArray(events)) cJSON_ArrayForEach(v, events) {
        if (next->event_count == DASH_PROXY_MAX_EVENTS) break;
        if (parse_event(v, &next->events[next->event_count])) ++next->event_count;
    }
    return true;
}

bool dash_proxy_parse(dash_proxy_t *st, const char *json, size_t len)
{
    if (!json || !len) return false;
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(json, len, &end, false);
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(root, "proxy");
    if (!o) o = root;
    const cJSON *configured = cJSON_GetObjectItemCaseSensitive(o, "configured");
    if (root) {
        while (end < json+len && (*end == ' ' || *end == '\r' || *end == '\n' || *end == '\t')) ++end;
    }
    bool complete = root && (end == json+len || (end == json+len-1 && *end == '\0'));
    if (!complete || !cJSON_IsObject(o) || num(o, "schema", 1, 1, 0) != 1 || !cJSON_IsBool(configured)) {
        cJSON_Delete(root);
        return false;
    }
    /* The cJSON allocator keeps this off the firmware fetch task's stack. */
    dash_proxy_t *next = cJSON_malloc(sizeof(*next));
    bool ok = false;
    if (next) {
        dash_proxy_init(next);
        next->have = true;
        next->configured = cJSON_IsTrue(configured);
        ok = !next->configured || parse_snapshot(next, o);
        if (ok) *st = *next; /* a successful response resets fetch_failures */
        cJSON_free(next);
    }
    cJSON_Delete(root);
    return ok;
}

dash_proxy_status_t dash_proxy_status(const dash_proxy_t *st, int64_t now)
{
    if (st->fetch_failures) return DASH_PROXY_ERROR;
    if (!st->have) return DASH_PROXY_WAIT;
    if (!st->configured) return DASH_PROXY_DISABLED;
    if (now - st->generated_at > DASH_PROXY_STALE_S || now - st->generated_at < -5) return DASH_PROXY_STALE;
    if (!st->probe_at && !st->aws_ever_reported) return DASH_PROXY_WAIT;
    return DASH_PROXY_LIVE;
}

dash_proxy_health_t dash_proxy_health(const dash_proxy_t *st, int64_t now)
{
    return dash_proxy_status(st, now) == DASH_PROXY_LIVE ? st->health : DASH_PROXY_HEALTH_NONE;
}

int dash_proxy_take_new(dash_proxy_cursor_t *c, const dash_proxy_t *st, int64_t now,
                        dash_proxy_event_t *out, int cap)
{
    if (dash_proxy_status(st, now) != DASH_PROXY_LIVE) return 0;
    int64_t max_id = c->last_id;
    for (int i = 0; i < st->event_count; ++i)
        if (st->events[i].id > max_id) max_id = st->events[i].id;
    if (!c->baseline) {
        c->baseline = true;
        c->last_id = max_id;
        return 0;
    }
    if (!out || cap <= 0) return 0;
    int n = 0;
    while (n < cap) {
        const dash_proxy_event_t *best = NULL;
        for (int i = 0; i < st->event_count; ++i) {
            const dash_proxy_event_t *e = &st->events[i];
            if (e->id > c->last_id && now - e->at >= -5 && now - e->at <= 300 &&
                (!best || e->id < best->id)) best = e;
        }
        if (!best) {
            c->last_id = max_id;
            break;
        }
        out[n++] = *best;
        c->last_id = best->id;
    }
    return n;
}
