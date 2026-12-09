/* Kiki's records: the hub's library (GET /api/device/music/library, server/music.py) and what
 * the extension's speaker reports (KEXM, kiki_ext_protocol.h), folded into Now Playing.
 *
 * Library JSON: {"v":1,"tracks":[{"id":"<16 hex>","h":"<64 hex sha256>","t":"title",
 *   "a":"artist","d":252,"n":2817172,"c":"<16 hex cover id or empty>"}, ...]}
 * The id is the first 16 hex digits of the song file's SHA-256; the extension reports the
 * first 8 bytes of the same hash, so the board knows which song it holds even after a reboot. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "dash_music.h"

/* Every copy of the state carries the library, and the UI's copy is in internal RAM: keep it small. */
#define DASH_PLAYER_TRACKS 8
#define DASH_TRACK_ID_LEN 16

typedef struct {
    char id[DASH_TRACK_ID_LEN + 1];
    char title[DASH_MUSIC_TITLE];
    char artist[DASH_MUSIC_ARTIST];
    char cover[DASH_COVER_ID_LEN + 1]; /* "" = none (the vinyl) */
    uint16_t duration_s;
} dash_track_t;

/* What only the firmware needs to load a song (kept out of the shared state). */
typedef struct {
    uint8_t sha256[32];
    uint32_t bytes;
} dash_track_file_t;

typedef enum { /* the extension's state; same numbers as KIKI_EXT_MUSIC_* */
    DASH_PLAY_IDLE = 0,
    DASH_PLAY_LOADING,
    DASH_PLAY_PLAYING,
    DASH_PLAY_PAUSED,
    DASH_PLAY_ENDED,
    DASH_PLAY_ERROR,
} dash_play_state_t;

typedef enum {
    DASH_PLAYER_NO_SPEAKER = 0, /* not on the extension's hotspot, or it is silent */
    DASH_PLAYER_OLD_SPEAKER,    /* it answers sensor polls but not KEXM: update the extension */
    DASH_PLAYER_READY,
} dash_player_link_t;

typedef enum { /* what the UI asks for (dash_ui_set_player_cb) */
    DASH_PLAYER_PLAY = 1, /* the given track, from the start (or resume it if it is paused) */
    DASH_PLAYER_TOGGLE,   /* pause / resume; play the selected or first track when nothing is loaded */
    DASH_PLAYER_NEXT,
    DASH_PLAYER_PREV,
    DASH_PLAYER_PAUSE,
    DASH_PLAYER_STOP,
    DASH_PLAYER_REFRESH, /* fetch the library again soon (the music tool opened) */
    DASH_PLAYER_RESUME,
} dash_player_action_t;

typedef struct {
    /* library, from the hub */
    uint8_t count;
    bool lib_ok;     /* fetched at least once */
    bool lib_failed; /* the last fetch failed */
    dash_track_t tracks[DASH_PLAYER_TRACKS];
    /* speaker, from the extension */
    uint8_t link;          /* dash_player_link_t */
    uint8_t state;         /* dash_play_state_t */
    char speaker_id[DASH_TRACK_ID_LEN + 1]; /* the song the extension holds, "" = none */
    int8_t current;        /* library index of the song the extension holds, -1 = none / unknown */
    int8_t requested;      /* a song this board is sending to the extension, -1 = none */
    bool load_failed;      /* the last load failed (hub or extension) */
    uint32_t pos_ms, dur_ms;
    uint8_t loaded_pct;    /* of the song in the extension's memory */
    int64_t updated_at;    /* UTC s of the last status, 0 = never */
    int64_t changed_at;    /* UTC s of the last request, or of a new state or song from the speaker */
} dash_player_t;

void dash_player_init(dash_player_t *p);
/* Replaces the library. files (optional) gets each track's hash and size. False if the JSON is
 * not a library; then nothing changes. */
bool dash_player_parse_library(dash_player_t *p, dash_track_file_t files[DASH_PLAYER_TRACKS],
                               const char *json, size_t len);
/* Library index of a track id ("" or unknown = -1). */
int dash_player_find(const dash_player_t *p, const char *id);
/* from + delta, wrapping around the library; from < 0 starts before the first track. -1 if empty. */
int dash_player_step(const dash_player_t *p, int from, int delta);
/* The track the UI shows: the one being sent, else the one the extension holds. -1 = none. */
int dash_player_shown(const dash_player_t *p);
/* The state the UI shows for it (LOADING while a newer song is on its way). */
dash_play_state_t dash_player_shown_state(const dash_player_t *p);
/* The speaker has a song in hand: loading, playing or paused. */
bool dash_player_engaged(const dash_player_t *p);
/* Whether the speaker's song is Now Playing rather than the Mac's push (mac): always while it
 * plays or loads. A paused one gives way while the Mac plays, and to any Mac push newer than
 * the record's last change; otherwise it stays (a paused record must not hide the Mac for good). */
bool dash_player_in_front(const dash_player_t *p, const dash_music_t *mac, int64_t now);
/* Now Playing at now: the speaker's song while it is in front, else the Mac's push. */
void dash_player_now_playing(const dash_player_t *p, const dash_music_t *mac, int64_t now, dash_music_t *out);
