/* Now Playing pushed over the Bemfa topic "kikimusic" (never the mailbox).
 * Payloads are compact JSON from scripts/now_playing.py:
 *   {"v":1,"p":1,"t":"title","a":"artist","s":"mac","d":269,"e":42,"ts":1764300000,"c":"0123456789abcdef"}
 * where the optional "c" names a cover the script uploaded to the hub (see dash_cover.h)
 * or plain text from an iPhone Shortcut: "title - artist", or "stop"/"off"/"" to stop. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "dash_cover.h"

#define DASH_MUSIC_TITLE 64
#define DASH_MUSIC_ARTIST 48
/* Without a known duration a song counts as stale this long after its last push. */
#define DASH_MUSIC_STALE_S 360
/* A paused song stays on the music page for this long. */
#define DASH_MUSIC_PAUSED_S 1800
/* Bemfa replays the last message after (re)subscribing: only a JSON push dated within
 * this window may still be shown then. */
#define DASH_MUSIC_REPLAY_S 600

typedef enum {
    DASH_MUSIC_SRC_NONE = 0,
    DASH_MUSIC_SRC_MAC,
    DASH_MUSIC_SRC_IPHONE,
    DASH_MUSIC_SRC_OTHER,
    DASH_MUSIC_SRC_KIKI, /* Kiki's records on the extension's speaker (dash_player.h) */
} dash_music_src_t;

typedef struct {
    bool playing;
    uint8_t src;                    /* dash_music_src_t */
    char title[DASH_MUSIC_TITLE];   /* UTF-8, cut on a character boundary */
    char artist[DASH_MUSIC_ARTIST];
    uint16_t duration_s;            /* 0 = unknown */
    uint16_t elapsed_s;             /* playback position at updated_at */
    int64_t updated_at;             /* UTC s; 0 = never */
    char cover[DASH_COVER_ID_LEN + 1]; /* hub cover id, "" = none (the vinyl is shown) */
} dash_music_t;

/* Parses one push received at now. *sent_ts gets the payload's "ts" (0 if none).
 * False for payloads that are neither the JSON above nor sensible text. */
bool dash_music_parse(const char *payload, size_t len, int64_t now, dash_music_t *out, int64_t *sent_ts);
/* Whether a push that arrived right after (re)subscribing is fresh enough to show:
 * only JSON carries "ts", so replayed plain text is always dropped. */
bool dash_music_replay_ok(int64_t sent_ts, int64_t now);
/* Apply the replay window to both playing and paused titles. An empty title clears the display. */
bool dash_music_parse_push(const char *payload, size_t len, int64_t now, bool replayed, dash_music_t *out);
/* Playing and not stale. *elapsed_s (optional) = estimated position now. */
bool dash_music_active(const dash_music_t *m, int64_t now, uint16_t *elapsed_s);
/* Something to show on the music page: active, or paused recently. */
bool dash_music_showable(const dash_music_t *m, int64_t now);
