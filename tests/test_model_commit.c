/* Parsing a copy and committing the hub fields gives exactly what parsing in
 * place gives, and keeps what other tasks changed in the meantime. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dash_model.h"

static char *read_all(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb"); assert(f);
    fseek(f, 0, SEEK_END); *len = (size_t)ftell(f); rewind(f);
    char *s = malloc(*len+1); assert(s);
    assert(fread(s, 1, *len, f) == *len); s[*len] = 0; fclose(f);
    return s;
}

/* Device-side fields another task might write while the fetch task parses. */
static void touch_device_fields(dash_state_t *st, int seed)
{
    st->muse_count = 1;
    st->muse_seq = (uint32_t)(7 + seed);
    snprintf(st->muse[0].text, sizeof(st->muse[0].text), "msg %d", seed);
    st->sensor_valid = true;
    st->temp_c = 20.5f + (float)seed;
    st->humidity = 41.0f;
    snprintf(st->music.title, sizeof(st->music.title), "song %d", seed);
    st->night = seed & 1;
    st->fetch_failures = seed;
    st->flights.fetch_failures = seed + 1;
    st->calendar.fetch_failures = seed + 2;
    st->proxy.fetch_failures = seed + 3;
}

int main(int argc, char **argv)
{
    /* Two rounds, so the second parse starts from a state that already has hub data. */
    static dash_state_t direct, live, copy;
    dash_state_init(&direct);
    touch_device_fields(&direct, 0);
    live = direct;
    for (int i = 1; i < argc; ++i) {
        size_t len;
        char *json = read_all(argv[i], &len);
        bool ok = dash_model_parse(&direct, json, len);

        copy = live;                        /* under the mutex */
        bool ok2 = dash_model_parse(&copy, json, len); /* outside it */
        assert(ok == ok2);
        if (ok2) dash_model_commit_hub(&live, &copy);  /* under the mutex again */
        if (memcmp(&direct, &live, sizeof(direct)) != 0) {
            fprintf(stderr, "commit differs from an in-place parse: %s\n", argv[i]);
            return 1;
        }

        /* Another task writes its own fields between the copy and the commit. */
        copy = live;
        assert(dash_model_parse(&copy, json, len) == ok);
        touch_device_fields(&live, i);
        touch_device_fields(&direct, i);
        if (ok) dash_model_commit_hub(&live, &copy);
        assert(live.temp_c == 20.5f + (float)i && live.muse_seq == (uint32_t)(7 + i));
        assert(!strcmp(live.music.title, direct.music.title) && live.flights.fetch_failures == i + 1);
        assert(live.proxy.fetch_failures == i + 3);
        if (memcmp(&direct, &live, sizeof(direct)) != 0) {
            fprintf(stderr, "device fields lost in commit: %s\n", argv[i]);
            return 1;
        }
        free(json);
    }
    printf("model commit: %d fixtures ok\n", argc - 1);
    return 0;
}
