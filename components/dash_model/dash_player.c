#include "dash_player.h"

#include <string.h>

#include "cJSON.h"

static void copy_utf8(char *dst, size_t n, const char *src)
{
    size_t len = strlen(src);
    if (len > n - 1) {
        len = n - 1;
        while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) --len;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static bool hex_digits(const char *s, size_t n)
{
    if (!s || strlen(s) != n) return false;
    for (size_t i = 0; i < n; ++i) {
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    }
    return true;
}

static uint8_t nibble(char c)
{
    return (uint8_t)(c <= '9' ? c - '0' : c - 'a' + 10);
}

void dash_player_init(dash_player_t *p)
{
    memset(p, 0, sizeof(*p));
    p->current = p->requested = -1;
}

bool dash_player_parse_library(dash_player_t *p, dash_track_file_t files[DASH_PLAYER_TRACKS],
                               const char *json, size_t len)
{
    cJSON *root = cJSON_ParseWithLength(json, len);
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(root, "tracks");
    if (!cJSON_IsArray(list)) {
        cJSON_Delete(root);
        return false;
    }
    uint8_t count = 0;
    dash_track_t tracks[DASH_PLAYER_TRACKS];
    dash_track_file_t found[DASH_PLAYER_TRACKS];
    const cJSON *item;
    cJSON_ArrayForEach(item, list) {
        if (count == DASH_PLAYER_TRACKS) break;
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(item, "id");
        const cJSON *h = cJSON_GetObjectItemCaseSensitive(item, "h");
        const cJSON *t = cJSON_GetObjectItemCaseSensitive(item, "t");
        const cJSON *a = cJSON_GetObjectItemCaseSensitive(item, "a");
        const cJSON *d = cJSON_GetObjectItemCaseSensitive(item, "d");
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(item, "n");
        const cJSON *c = cJSON_GetObjectItemCaseSensitive(item, "c");
        if (!cJSON_IsString(id) || !hex_digits(id->valuestring, DASH_TRACK_ID_LEN) || !cJSON_IsString(h) ||
            !hex_digits(h->valuestring, 64) || strncmp(id->valuestring, h->valuestring, DASH_TRACK_ID_LEN) ||
            !cJSON_IsNumber(n) || n->valuedouble < 64 || n->valuedouble > 6 * 1024 * 1024) {
            continue; /* skip what this board could not play */
        }
        dash_track_t *tr = &tracks[count];
        memset(tr, 0, sizeof(*tr));
        copy_utf8(tr->id, sizeof(tr->id), id->valuestring);
        copy_utf8(tr->title, sizeof(tr->title), cJSON_IsString(t) && t->valuestring[0] ? t->valuestring : tr->id);
        if (cJSON_IsString(a)) copy_utf8(tr->artist, sizeof(tr->artist), a->valuestring);
        if (cJSON_IsString(c) && dash_cover_id_valid(c->valuestring, strlen(c->valuestring))) {
            copy_utf8(tr->cover, sizeof(tr->cover), c->valuestring);
        }
        if (cJSON_IsNumber(d) && d->valuedouble > 0) tr->duration_s = d->valuedouble > 65535 ? 65535 : (uint16_t)d->valuedouble;
        for (int i = 0; i < 32; ++i) {
            found[count].sha256[i] = (uint8_t)(nibble(h->valuestring[2 * i]) << 4 | nibble(h->valuestring[2 * i + 1]));
        }
        found[count].bytes = (uint32_t)n->valuedouble;
        ++count;
    }
    cJSON_Delete(root);
    char requested[DASH_TRACK_ID_LEN + 1] = "";
    if (p->requested >= 0 && p->requested < p->count) {
        memcpy(requested, p->tracks[p->requested].id, sizeof(requested));
    }
    p->count = count;
    memcpy(p->tracks, tracks, sizeof(tracks[0]) * count);
    if (files) memcpy(files, found, sizeof(found[0]) * count);
    p->lib_ok = true;
    p->lib_failed = false;
    p->current = (int8_t)dash_player_find(p, p->speaker_id);
    p->requested = (int8_t)dash_player_find(p, requested);
    return true;
}

int dash_player_find(const dash_player_t *p, const char *id)
{
    if (!id || !id[0]) return -1;
    for (int i = 0; i < p->count; ++i) {
        if (!strcmp(p->tracks[i].id, id)) return i;
    }
    return -1;
}

int dash_player_step(const dash_player_t *p, int from, int delta)
{
    if (!p->count) return -1;
    if (from < 0 || from >= p->count) from = delta >= 0 ? -1 : 0;
    int n = p->count;
    return ((from + delta) % n + n) % n;
}

int dash_player_shown(const dash_player_t *p)
{
    if (p->requested >= 0 && p->requested < p->count) return p->requested;
    return p->current >= 0 && p->current < p->count ? p->current : -1;
}

dash_play_state_t dash_player_shown_state(const dash_player_t *p)
{
    if (p->requested >= 0 && p->requested != p->current) return DASH_PLAY_LOADING;
    if (p->requested >= 0 && (p->state == DASH_PLAY_IDLE || p->state == DASH_PLAY_ENDED)) return DASH_PLAY_LOADING;
    return (dash_play_state_t)p->state;
}

bool dash_player_engaged(const dash_player_t *p)
{
    if (p->link != DASH_PLAYER_READY || dash_player_shown(p) < 0) return false;
    if (p->requested >= 0) return true;
    return p->state == DASH_PLAY_LOADING || p->state == DASH_PLAY_PLAYING || p->state == DASH_PLAY_PAUSED;
}

bool dash_player_in_front(const dash_player_t *p, const dash_music_t *mac, int64_t now)
{
    if (!dash_player_engaged(p)) return false;
    if (dash_player_shown_state(p) != DASH_PLAY_PAUSED) return true; /* playing or loading */
    if (dash_music_active(mac, now, NULL)) return false;               /* the Mac plays */
    return !(dash_music_showable(mac, now) && mac->updated_at > p->changed_at); /* both paused: the latest */
}

void dash_player_now_playing(const dash_player_t *p, const dash_music_t *mac, int64_t now, dash_music_t *out)
{
    if (!dash_player_in_front(p, mac, now)) {
        if (out != mac) *out = *mac;
        return;
    }
    const dash_track_t *t = &p->tracks[dash_player_shown(p)];
    const dash_play_state_t state = dash_player_shown_state(p);
    const bool fresh = p->requested >= 0 && p->requested != p->current; /* the old song's numbers */
    dash_music_t m;
    memset(&m, 0, sizeof(m));
    m.src = DASH_MUSIC_SRC_KIKI;
    m.playing = state == DASH_PLAY_PLAYING || state == DASH_PLAY_LOADING;
    memcpy(m.title, t->title, sizeof(m.title));
    memcpy(m.artist, t->artist, sizeof(m.artist));
    memcpy(m.cover, t->cover, sizeof(m.cover));
    uint32_t dur = !fresh && p->dur_ms ? (p->dur_ms + 500) / 1000 : t->duration_s;
    uint32_t at = fresh ? 0 : p->pos_ms / 1000;
    m.duration_s = (uint16_t)(dur > 65535 ? 65535 : dur);
    m.elapsed_s = (uint16_t)(at > m.duration_s && m.duration_s ? m.duration_s : at);
    m.updated_at = p->updated_at;
    *out = m;
}
