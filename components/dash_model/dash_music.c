#include "dash_music.h"

#include <string.h>

#include "cJSON.h"

/* Copies at most n-1 bytes of src[0..len) without splitting a UTF-8 sequence. */
static void copy_utf8(char *dst, size_t n, const char *src, size_t len)
{
    if (len > n - 1) {
        len = n - 1;
        while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) --len; /* src[len] continues a char */
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static const char *trim(const char *s, size_t *len)
{
    while (*len && (unsigned char)*s <= ' ') ++s, --*len;
    while (*len && (unsigned char)s[*len - 1] <= ' ') --*len;
    return s;
}

static bool word(const char *s, size_t len, const char *w)
{
    size_t n = strlen(w);
    if (len != n) return false;
    for (size_t i = 0; i < n; ++i) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != w[i]) return false;
    }
    return true;
}

static uint16_t clamp_s(double v)
{
    if (!(v > 0)) return 0; /* cJSON returns NaN for an omitted number. */
    return v >= UINT16_MAX ? UINT16_MAX : (uint16_t)v;
}

static bool parse_json(const char *payload, size_t len, int64_t now, dash_music_t *out, int64_t *sent_ts)
{
    cJSON *root = cJSON_ParseWithLength(payload, len);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return false;
    }
    const cJSON *p = cJSON_GetObjectItemCaseSensitive(root, "p");
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(root, "t");
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(root, "a");
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(root, "s");
    const cJSON *ts = cJSON_GetObjectItemCaseSensitive(root, "ts");
    const cJSON *c = cJSON_GetObjectItemCaseSensitive(root, "c");
    bool ok = cJSON_IsNumber(p) || cJSON_IsBool(p);
    if (ok) {
        memset(out, 0, sizeof(*out));
        if (cJSON_IsString(t)) copy_utf8(out->title, sizeof(out->title), t->valuestring, strlen(t->valuestring));
        if (cJSON_IsString(a)) copy_utf8(out->artist, sizeof(out->artist), a->valuestring, strlen(a->valuestring));
        if (cJSON_IsString(c) && dash_cover_id_valid(c->valuestring, strlen(c->valuestring))) {
            memcpy(out->cover, c->valuestring, DASH_COVER_ID_LEN + 1);
        }
        out->playing = (cJSON_IsBool(p) ? cJSON_IsTrue(p) : p->valuedouble != 0) && out->title[0];
        const char *src = cJSON_IsString(s) ? s->valuestring : "";
        out->src = !strcmp(src, "mac") ? DASH_MUSIC_SRC_MAC
                   : !strcmp(src, "iphone") || !strcmp(src, "ios") ? DASH_MUSIC_SRC_IPHONE
                                                                    : DASH_MUSIC_SRC_OTHER;
        out->duration_s = clamp_s(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(root, "d")));
        out->elapsed_s = clamp_s(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(root, "e")));
        if (out->duration_s && out->elapsed_s > out->duration_s) out->elapsed_s = out->duration_s;
        *sent_ts = cJSON_IsNumber(ts) && ts->valuedouble > 0 ? (int64_t)ts->valuedouble : 0;
        /* A sender's clock within a minute of ours dates the position better than arrival. */
        int64_t skew = *sent_ts - now;
        out->updated_at = *sent_ts && skew > -600 && skew < 60 ? *sent_ts : now;
    }
    cJSON_Delete(root);
    return ok;
}

/* The last " - " (or an en/em dash) splits "title - artist": titles carry dashes more often. */
static const char *find_split(const char *s, size_t len, size_t *sep_len)
{
    static const char *const seps[] = {" - ", " \xE2\x80\x94 ", " \xE2\x80\x93 "};
    const char *best = NULL;
    for (size_t i = 0; i < sizeof(seps) / sizeof(seps[0]); ++i) {
        size_t n = strlen(seps[i]);
        for (size_t at = 0; at + n <= len; ++at) {
            if (!memcmp(s + at, seps[i], n) && (!best || s + at > best)) {
                best = s + at;
                *sep_len = n;
            }
        }
    }
    return best;
}

bool dash_music_parse(const char *payload, size_t len, int64_t now, dash_music_t *out, int64_t *sent_ts)
{
    *sent_ts = 0;
    const char *s = trim(payload, &len);
    if (len && s[0] == '{') return parse_json(s, len, now, out, sent_ts);
    memset(out, 0, sizeof(*out));
    out->updated_at = now;
    out->src = DASH_MUSIC_SRC_IPHONE;
    if (!len || word(s, len, "stop") || word(s, len, "off") || word(s, len, "pause")) return true;
    for (size_t i = 0; i < len; ++i) {
        if ((unsigned char)s[i] < ' ') return false; /* one line only */
    }
    size_t sep_len = 0;
    const char *split = find_split(s, len, &sep_len);
    if (split && split > s && split + sep_len < s + len) {
        size_t tl = (size_t)(split - s), al = len - tl - sep_len;
        const char *title = trim(s, &tl), *artist = trim(split + sep_len, &al);
        copy_utf8(out->title, sizeof(out->title), title, tl);
        copy_utf8(out->artist, sizeof(out->artist), artist, al);
    } else {
        copy_utf8(out->title, sizeof(out->title), s, len);
    }
    out->playing = out->title[0] != '\0';
    return true;
}

bool dash_music_replay_ok(int64_t sent_ts, int64_t now)
{
    int64_t age = now - sent_ts;
    return sent_ts > 0 && age > -60 && age < DASH_MUSIC_REPLAY_S;
}

bool dash_music_parse_push(const char *payload, size_t len, int64_t now, bool replayed, dash_music_t *out)
{
    int64_t sent_ts;
    if (!dash_music_parse(payload, len, now, out, &sent_ts)) return false;
    /* updated_at falls back to arrival time for a skewed clock. Only the original
     * timestamp can tell us whether a retained title is still current. */
    return !replayed || !out->title[0] || dash_music_replay_ok(sent_ts, now);
}

bool dash_music_active(const dash_music_t *m, int64_t now, uint16_t *elapsed_s)
{
    if (!m->playing || !m->updated_at || now < m->updated_at - 60) return false;
    if (m->src == DASH_MUSIC_SRC_KIKI) {
        if (elapsed_s) *elapsed_s = m->elapsed_s; /* the speaker supplies its actual position */
        return true;
    }
    int64_t since = now > m->updated_at ? now - m->updated_at : 0;
    if (m->duration_s) {
        int64_t remaining = m->duration_s > m->elapsed_s ? m->duration_s - m->elapsed_s : 0;
        if (since > remaining + 30) return false;
        if (elapsed_s) {
            int64_t at = m->elapsed_s + since;
            *elapsed_s = (uint16_t)(at > m->duration_s ? m->duration_s : at);
        }
        return true;
    }
    if (since > DASH_MUSIC_STALE_S) return false;
    if (elapsed_s) *elapsed_s = m->elapsed_s;
    return true;
}

bool dash_music_showable(const dash_music_t *m, int64_t now)
{
    if (dash_music_active(m, now, NULL)) return true;
    return !m->playing && m->title[0] && m->updated_at && now >= m->updated_at - 60 &&
           now - m->updated_at < DASH_MUSIC_PAUSED_S;
}
