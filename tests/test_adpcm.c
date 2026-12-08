/* Kiki's records: the board's IMA ADPCM decoder against a file scripts/music_lib.py wrote
 * (tests/data/adpcm_sine440.wav: 0.25 s of a 440 Hz sine at 20000, 22,050 Hz), and against
 * hostile input. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dash_adpcm.h"

static uint8_t *read_all(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    *len = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *data = malloc(*len);
    assert(data && fread(data, 1, *len, f) == *len);
    fclose(f);
    return data;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    size_t len;
    uint8_t *wav = read_all(argv[1], &len);
    dash_adpcm_info_t info;
    assert(dash_adpcm_parse_wav(wav, len, (uint32_t)len, &info));
    assert(info.rate == 22050 && info.block_align == 256 && info.block_samples == 505);
    assert(info.samples == 5513 && dash_adpcm_duration_ms(&info) == 250);
    assert(info.data_offset + info.data_bytes <= len);

    /* Decode block by block, as the extension does, and compare with the sine. */
    int16_t pcm[DASH_ADPCM_MAX_SAMPLES];
    double signal = 0, noise = 0;
    uint32_t at = 0;
    for (uint32_t off = 0; off < info.data_bytes && at < info.samples; off += info.block_align) {
        uint32_t n = info.data_bytes - off < info.block_align ? info.data_bytes - off : info.block_align;
        size_t got = dash_adpcm_decode_block(wav + info.data_offset + off, n, pcm);
        assert(got == 1 + (n - 4) * 2);
        for (size_t i = 0; i < got && at < info.samples; ++i, ++at) {
            double want = round(20000 * sin(2 * M_PI * 440 * at / 22050.0));
            signal += want * want;
            noise += (pcm[i] - want) * (pcm[i] - want);
        }
    }
    assert(at == info.samples);
    double snr = 10 * log10(signal / noise);
    printf("adpcm sine snr=%.1f dB\n", snr);
    assert(snr > 20.0);

    /* The header may arrive in pieces: too little of it is "not yet", never a guess. */
    assert(!dash_adpcm_parse_wav(wav, 20, (uint32_t)len, &info));
    assert(!dash_adpcm_parse_wav(wav, info.data_offset - 1, (uint32_t)len, &info));
    dash_adpcm_info_t start;
    assert(dash_adpcm_parse_wav(wav, 60 < len ? 60 : len, (uint32_t)len, &start));

    /* Not ours: PCM, stereo, absurd block sizes, a size smaller than the header claims. */
    uint8_t *bad = malloc(len);
    memcpy(bad, wav, len);
    bad[20] = 1; /* format tag: PCM */
    assert(!dash_adpcm_parse_wav(bad, len, (uint32_t)len, &info));
    memcpy(bad, wav, len);
    bad[22] = 2; /* two channels */
    assert(!dash_adpcm_parse_wav(bad, len, (uint32_t)len, &info));
    memcpy(bad, wav, len);
    bad[32] = 0x00, bad[33] = 0x40; /* block align 16384 */
    assert(!dash_adpcm_parse_wav(bad, len, (uint32_t)len, &info));
    memcpy(bad, "RIFX", 4);
    assert(!dash_adpcm_parse_wav(bad, len, (uint32_t)len, &info));
    free(bad);
    assert(!dash_adpcm_parse_wav(wav, len, (uint32_t)len - 100, &info));

    /* Any bytes decode without leaving the buffer; a block shorter than its header is empty. */
    uint8_t noisy[DASH_ADPCM_MAX_BLOCK + 64];
    srand(7);
    for (int round = 0; round < 200; ++round) {
        for (size_t i = 0; i < sizeof(noisy); ++i) noisy[i] = (uint8_t)rand();
        size_t n = (size_t)(rand() % (int)sizeof(noisy));
        size_t got = dash_adpcm_decode_block(noisy, n, pcm);
        size_t cap = n > DASH_ADPCM_MAX_BLOCK ? DASH_ADPCM_MAX_BLOCK : n;
        assert(got == (cap < 4 ? 0 : 1 + (cap - 4) * 2) && got <= DASH_ADPCM_MAX_SAMPLES);
    }
    assert(dash_adpcm_decode_block(noisy, 3, pcm) == 0);
    free(wav);
    puts("adpcm ok");
    return 0;
}
