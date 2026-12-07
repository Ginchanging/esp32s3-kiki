#include "dash_sfx.h"

#include <stdio.h>

#define GAP_FRAMES (DASH_SFX_SAMPLE_HZ * 700 / 1000)
#define PREVIEW_GAIN 8 /* one gain for all sounds, for comfortable desktop playback */

static void write_le(FILE *out, uint32_t value, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; ++i) {
        fputc(value & 0xff, out);
        value >>= 8;
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s output.wav\n", argv[0]);
        return 1;
    }
    FILE *out = fopen(argv[1], "wb");
    if (!out) {
        perror(argv[1]);
        return 1;
    }

    unsigned frames = (DASH_SFX_COUNT - 2) * GAP_FRAMES;
    for (dash_sfx_t id = DASH_SFX_TICK; id < DASH_SFX_COUNT; ++id) frames += dash_sfx_frames(id);
    const uint32_t bytes = frames * sizeof(int16_t);
    fputs("RIFF", out);
    write_le(out, 36 + bytes, 4);
    fputs("WAVEfmt ", out);
    write_le(out, 16, 4); /* PCM format chunk length */
    write_le(out, 1, 2);  /* PCM */
    write_le(out, 1, 2);  /* mono */
    write_le(out, DASH_SFX_SAMPLE_HZ, 4);
    write_le(out, DASH_SFX_SAMPLE_HZ * sizeof(int16_t), 4);
    write_le(out, sizeof(int16_t), 2);
    write_le(out, 16, 2);
    fputs("data", out);
    write_le(out, bytes, 4);

    for (dash_sfx_t id = DASH_SFX_TICK; id < DASH_SFX_COUNT; ++id) {
        if (id != DASH_SFX_TICK) {
            for (unsigned i = 0; i < GAP_FRAMES; ++i) write_le(out, 0, 2);
        }
        int16_t samples[160];
        const unsigned length = dash_sfx_frames(id);
        for (unsigned offset = 0; offset < length; offset += 160) {
            const unsigned count = dash_sfx_render(id, offset, samples, 160);
            for (unsigned i = 0; i < count; ++i) write_le(out, (uint16_t)(samples[i] * PREVIEW_GAIN), 2);
        }
    }
    int failed = ferror(out);
    if (fclose(out) != 0 || failed) {
        fprintf(stderr, "Could not write %s\n", argv[1]);
        return 1;
    }
    return 0;
}
