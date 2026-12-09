/* Kiki's records: the hub library, skipping, and what Now Playing shows for the speaker. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "dash_player.h"

#define ID(n) "00000000000000" #n
#define SHA(n) ID(n) "000000000000000000000000000000000000000000000000"

static const char *LIBRARY =
    "{\"v\":1,\"tracks\":["
    "{\"id\":\"" ID(01) "\",\"h\":\"" SHA(01) "\",\"t\":\"晨光\",\"a\":\"Kiki Band\",\"d\":214,\"n\":2800000,"
    "\"c\":\"0123456789abcdef\"},"
    "{\"id\":\"BAD\",\"h\":\"" SHA(02) "\",\"t\":\"skipped\",\"n\":1000},"           /* id is not 16 hex */
    "{\"id\":\"" ID(03) "\",\"h\":\"" SHA(04) "\",\"t\":\"skipped\",\"n\":1000},"   /* id is not the hash */
    "{\"id\":\"" ID(05) "\",\"h\":\"" SHA(05) "\",\"t\":\"too big\",\"n\":7000000},"
    "{\"id\":\"" ID(06) "\",\"h\":\"" SHA(06) "\",\"t\":\"\",\"a\":\"x\",\"d\":99,\"n\":1000,\"c\":\"NOPE\"},"
    "{\"id\":\"" ID(07) "\",\"h\":\"" SHA(07) "\",\"t\":\"Night Ferry\",\"d\":251,\"n\":3000000}"
    "]}";

static int64_t now = 1000;

static dash_music_t view(const dash_player_t *p, const dash_music_t *mac)
{
    dash_music_t out;
    dash_player_now_playing(p, mac, now, &out);
    return out;
}

int main(void)
{
    dash_player_t p;
    dash_track_file_t files[DASH_PLAYER_TRACKS];
    dash_player_init(&p);
    assert(p.current == -1 && p.requested == -1 && !p.lib_ok && dash_player_shown(&p) == -1);
    assert(!dash_player_parse_library(&p, files, "{\"v\":1}", 7) && !p.lib_ok);
    assert(!dash_player_parse_library(&p, files, "not json", 8));

    assert(dash_player_parse_library(&p, files, LIBRARY, strlen(LIBRARY)));
    assert(p.lib_ok && p.count == 3);
    assert(!strcmp(p.tracks[0].id, ID(01)) && !strcmp(p.tracks[0].title, "晨光") && p.tracks[0].duration_s == 214);
    assert(!strcmp(p.tracks[0].cover, "0123456789abcdef") && files[0].bytes == 2800000 && files[0].sha256[7] == 0x01);
    assert(!strcmp(p.tracks[1].title, ID(06)) && !p.tracks[1].cover[0]); /* no title: its id; bad cover dropped */
    assert(!strcmp(p.tracks[2].title, "Night Ferry") && !p.tracks[2].artist[0]);
    assert(dash_player_find(&p, ID(07)) == 2 && dash_player_find(&p, "") == -1 && dash_player_find(&p, ID(05)) == -1);

    /* Skipping wraps around the list. */
    assert(dash_player_step(&p, 0, 1) == 1 && dash_player_step(&p, 2, 1) == 0 && dash_player_step(&p, 0, -1) == 2);
    assert(dash_player_step(&p, -1, 1) == 0 && dash_player_step(&p, -1, -1) == 2 && dash_player_step(&p, 1, 5) == 0);

    /* Not engaged: the Mac's song is Now Playing. */
    dash_music_t mac = {.playing = true, .src = DASH_MUSIC_SRC_MAC, .title = "Mac song", .duration_s = 200,
                        .elapsed_s = 10, .updated_at = 1000};
    dash_music_t m = view(&p, &mac);
    assert(m.src == DASH_MUSIC_SRC_MAC && !strcmp(m.title, "Mac song"));

    /* A song on its way: it shows at once, loading, from the start, with the library's length. */
    p.link = DASH_PLAYER_READY;
    p.requested = 2;
    assert(dash_player_engaged(&p) && dash_player_shown(&p) == 2 && dash_player_shown_state(&p) == DASH_PLAY_LOADING);
    m = view(&p, &mac);
    assert(m.src == DASH_MUSIC_SRC_KIKI && m.playing && !strcmp(m.title, "Night Ferry") && m.duration_s == 251 &&
           m.elapsed_s == 0);

    /* The extension holds it and plays: its own position and length count. */
    strcpy(p.speaker_id, ID(07));
    p.current = 2;
    p.requested = -1;
    p.state = DASH_PLAY_PLAYING;
    p.pos_ms = 63400;
    p.dur_ms = 250900;
    p.updated_at = 2000;
    m = view(&p, &mac);
    assert(m.playing && m.elapsed_s == 63 && m.duration_s == 251 && m.updated_at == 2000);
    uint16_t at;
    assert(dash_music_active(&m, 2005, &at) && at == 63);

    /* Paused while the Mac plays: the Mac's song. */
    p.state = DASH_PLAY_PAUSED;
    p.changed_at = 2000;
    now = 1100;
    assert(dash_player_engaged(&p) && !dash_player_in_front(&p, &mac, now) && view(&p, &mac).src == DASH_MUSIC_SRC_MAC);

    /* Both paused: the later one. The record paused after the Mac's last push stays in front. */
    mac.playing = false;
    now = 2100;
    m = view(&p, &mac);
    assert(m.src == DASH_MUSIC_SRC_KIKI && !m.playing && dash_music_showable(&m, 2100));
    /* A Mac push after the pause (the board rebooted beside a paused speaker, say) wins. */
    mac.updated_at = 2050;
    assert(!dash_player_in_front(&p, &mac, now) && view(&p, &mac).src == DASH_MUSIC_SRC_MAC);
    /* ...unless it is too old to show. */
    now = 2050 + DASH_MUSIC_PAUSED_S;
    assert(dash_player_in_front(&p, &mac, now) && view(&p, &mac).src == DASH_MUSIC_SRC_KIKI);
    /* A Mac song that stopped heartbeating no longer hides it either. */
    mac.playing = true;
    mac.updated_at = 2050;
    now = 2050 + 200 + DASH_MUSIC_STALE_S;
    assert(dash_player_in_front(&p, &mac, now));
    /* Nothing from the Mac at all: the paused record. */
    dash_music_t none = {0};
    assert(dash_player_in_front(&p, &none, now));
    /* Played again: the speaker wins over a playing Mac. */
    p.state = DASH_PLAY_PLAYING;
    mac.updated_at = now;
    assert(dash_player_in_front(&p, &mac, now) && view(&p, &mac).src == DASH_MUSIC_SRC_KIKI);
    mac.updated_at = 1000;
    now = 1000;

    /* Ended, stopped or out of reach: back to the Mac. */
    p.state = DASH_PLAY_ENDED;
    assert(!dash_player_engaged(&p) && view(&p, &mac).src == DASH_MUSIC_SRC_MAC);
    p.state = DASH_PLAY_PLAYING;
    p.link = DASH_PLAYER_NO_SPEAKER;
    assert(!dash_player_engaged(&p) && view(&p, &mac).src == DASH_MUSIC_SRC_MAC);
    p.link = DASH_PLAYER_READY;

    /* A newer library keeps the speaker's song by id, even when it moved. */
    const char *moved = "{\"tracks\":[{\"id\":\"" ID(07) "\",\"h\":\"" SHA(07) "\",\"t\":\"Night Ferry\",\"n\":3000000}]}";
    p.requested = 2;
    assert(dash_player_parse_library(&p, files, moved, strlen(moved)) && p.count == 1 && p.current == 0 && p.requested == 0);
    const char *gone = "{\"tracks\":[]}";
    assert(dash_player_parse_library(&p, NULL, gone, strlen(gone)) && p.count == 0 && p.current == -1 && p.requested == -1);
    assert(!dash_player_engaged(&p) && dash_player_step(&p, 0, 1) == -1);

    /* At most DASH_PLAYER_TRACKS songs. */
    char big[4096];
    int n = snprintf(big, sizeof(big), "{\"tracks\":[");
    for (int i = 0; i < DASH_PLAYER_TRACKS + 3; ++i) {
        n += snprintf(big + n, sizeof(big) - (size_t)n, "%s{\"id\":\"%016x\",\"h\":\"%016x%048d\",\"n\":1000}",
                      i ? "," : "", i + 1, i + 1, 0);
    }
    snprintf(big + n, sizeof(big) - (size_t)n, "]}");
    assert(dash_player_parse_library(&p, files, big, strlen(big)) && p.count == DASH_PLAYER_TRACKS);
    puts("player ok");
    return 0;
}
