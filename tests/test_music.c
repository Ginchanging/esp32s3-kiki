/* Now Playing pushes: JSON and plain text, replay protection, staleness, progress. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "dash_music.h"

#define NOW 1764300000

static bool parse(const char *text, dash_music_t *m, int64_t *ts)
{
    return dash_music_parse(text, strlen(text), NOW, m, ts);
}

int main(void)
{
    dash_music_t m;
    int64_t ts;

    /* The Mac script's compact JSON. */
    assert(parse("{\"v\":1,\"p\":1,\"t\":\"晴天\",\"a\":\"周杰伦\",\"s\":\"mac\",\"d\":269,\"e\":42,\"ts\":1764299990}",
                 &m, &ts));
    assert(m.playing && m.src == DASH_MUSIC_SRC_MAC && !strcmp(m.title, "晴天") && !strcmp(m.artist, "周杰伦"));
    assert(m.duration_s == 269 && m.elapsed_s == 42 && ts == NOW - 10 && m.updated_at == NOW - 10);
    uint16_t at = 0;
    assert(dash_music_active(&m, NOW, &at) && at == 52);
    assert(dash_music_active(&m, NOW - 10 + 227 + 30, &at) && at == 269); /* runs out, then 30 s grace */
    assert(!dash_music_active(&m, NOW - 10 + 227 + 31, NULL));
    assert(!dash_music_showable(&m, NOW + 400));

    assert(!m.cover[0]); /* no "c": the vinyl */
    /* A cover id is exactly 16 lowercase hex digits; anything else is ignored. */
    assert(parse("{\"p\":1,\"t\":\"A\",\"c\":\"0123456789abcdef\"}", &m, &ts) && !strcmp(m.cover, "0123456789abcdef"));
    assert(parse("{\"p\":1,\"t\":\"A\",\"c\":\"0123456789ABCDEF\"}", &m, &ts) && m.playing && !m.cover[0]);
    assert(parse("{\"p\":1,\"t\":\"A\",\"c\":\"0123456789abcde\"}", &m, &ts) && !m.cover[0]);
    assert(parse("{\"p\":1,\"t\":\"A\",\"c\":\"0123456789abcdef0\"}", &m, &ts) && !m.cover[0]);
    assert(parse("{\"p\":1,\"t\":\"A\",\"c\":12}", &m, &ts) && !m.cover[0]);
    assert(parse("A - B", &m, &ts) && !m.cover[0]);

    /* A sender clock far off is ignored for timing; arrival time is used. */
    assert(parse("{\"p\":1,\"t\":\"A\",\"ts\":1700000000}", &m, &ts) && m.updated_at == NOW && ts == 1700000000);
    assert(m.duration_s == 0 && m.elapsed_s == 0);
    /* Pause keeps the title for the music page, but Kiki stops listening. */
    assert(parse("{\"v\":1,\"p\":0,\"t\":\"晴天\",\"a\":\"周杰伦\",\"s\":\"mac\",\"ts\":1764300000}", &m, &ts));
    assert(!m.playing && !dash_music_active(&m, NOW, NULL) && dash_music_showable(&m, NOW + 60));
    assert(!dash_music_showable(&m, NOW + DASH_MUSIC_PAUSED_S));
    /* The script's exit message clears everything. */
    assert(parse("{\"v\":1,\"p\":0}", &m, &ts) && !m.playing && !m.title[0] && !dash_music_showable(&m, NOW));
    /* Playing without a title is not playing; malformed JSON is rejected. */
    assert(parse("{\"p\":1}", &m, &ts) && !m.playing);
    assert(!parse("{\"t\":\"x\"}", &m, &ts));
    assert(!parse("{oops", &m, &ts));

    /* iPhone Shortcut plain text: the last separator splits title and artist. */
    assert(parse("  夜曲 - 周杰伦 \n", &m, &ts) && m.playing && ts == 0);
    assert(m.src == DASH_MUSIC_SRC_IPHONE && !strcmp(m.title, "夜曲") && !strcmp(m.artist, "周杰伦"));
    assert(parse("Song - Remastered 2011 - Band", &m, &ts));
    assert(!strcmp(m.title, "Song - Remastered 2011") && !strcmp(m.artist, "Band"));
    assert(parse("Lemon \xE2\x80\x94 米津玄師", &m, &ts) && !strcmp(m.title, "Lemon") && !strcmp(m.artist, "米津玄師"));
    assert(parse("Only a title", &m, &ts) && m.playing && !strcmp(m.title, "Only a title") && !m.artist[0]);
    assert(parse("STOP", &m, &ts) && !m.playing && !m.title[0]);
    assert(parse("off", &m, &ts) && !m.playing);
    assert(parse("", &m, &ts) && !m.playing);
    assert(!parse("two\nlines", &m, &ts));
    /* Without a duration a song goes stale after DASH_MUSIC_STALE_S. */
    assert(parse("夜曲 - 周杰伦", &m, &ts));
    assert(dash_music_active(&m, NOW + DASH_MUSIC_STALE_S, NULL) && !dash_music_active(&m, NOW + DASH_MUSIC_STALE_S + 1, NULL));

    /* Long titles are cut on a UTF-8 boundary. */
    char longer[200] = "";
    for (int i = 0; i < 30; ++i) strcat(longer, "长");
    assert(parse(longer, &m, &ts));
    assert(strlen(m.title) == 63 && !strncmp(m.title, longer, 63));
    char json[300];
    snprintf(json, sizeof(json), "{\"p\":1,\"t\":\"x\",\"a\":\"%s\"}", longer);
    assert(parse(json, &m, &ts) && strlen(m.artist) == 45);

    /* Bemfa's replay right after subscribing: only fresh JSON may show. */
    assert(dash_music_replay_ok(NOW - 30, NOW));
    assert(!dash_music_replay_ok(NOW - DASH_MUSIC_REPLAY_S, NOW));
    assert(!dash_music_replay_ok(0, NOW)); /* plain text carries no ts */
    assert(!dash_music_replay_ok(NOW + 120, NOW));
    /* A replayed pause can also hide the newer record on the speaker. */
    const char *pause = "{\"p\":0,\"t\":\"Yesterday\",\"s\":\"mac\",\"ts\":1764213600}";
    assert(!dash_music_parse_push(pause, strlen(pause), NOW, true, &m));
    assert(dash_music_parse_push(pause, strlen(pause), NOW, false, &m));
    assert(dash_music_parse_push(pause, strlen(pause), NOW - 86400 + 30, true, &m));
    assert(!m.playing && !strcmp(m.title, "Yesterday"));
    assert(!dash_music_parse_push("Song", 4, NOW, true, &m));
    assert(dash_music_parse_push("stop", 4, NOW, true, &m) && !m.title[0]);
    puts("music ok");
    return 0;
}
