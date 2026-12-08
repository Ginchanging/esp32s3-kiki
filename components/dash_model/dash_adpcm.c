#include "dash_adpcm.h"

#include <string.h>

static const int16_t STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
    4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
    22385, 24623, 27086, 29794, 32767,
};
static const int8_t INDEX[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

bool dash_adpcm_parse_wav(const uint8_t *wav, size_t len, uint32_t size, dash_adpcm_info_t *out)
{
    if (len > size) len = size;
    if (len < 12 || memcmp(wav, "RIFF", 4) || memcmp(wav + 8, "WAVE", 4)) return false;
    dash_adpcm_info_t info = {0};
    bool have_fmt = false, have_fact = false;
    uint32_t fact = 0;
    size_t at = 12;
    while (at + 8 <= len) {
        const uint8_t *chunk = wav + at;
        const uint32_t bytes = le32(chunk + 4);
        if (!memcmp(chunk, "data", 4)) {
            if (!have_fmt) return false;
            info.data_offset = (uint32_t)(at + 8);
            if (bytes > size - info.data_offset) return false;
            info.data_bytes = bytes;
            break;
        }
        if (bytes > len - at - 8) return false; /* need more of the header */
        if (!memcmp(chunk, "fmt ", 4)) {
            if (bytes < 16 || le16(chunk + 8) != 0x11 || le16(chunk + 10) != 1 || le16(chunk + 22) != 4) return false;
            info.rate = le32(chunk + 12);
            info.block_align = le16(chunk + 20);
            if (info.rate < 8000 || info.rate > 48000 || info.block_align < 5 ||
                info.block_align > DASH_ADPCM_MAX_BLOCK) return false;
            info.block_samples = 1 + (info.block_align - 4) * 2;
            if (bytes >= 20 && le16(chunk + 24) >= 2 && le16(chunk + 26) != info.block_samples) return false;
            have_fmt = true;
        } else if (!memcmp(chunk, "fact", 4) && bytes >= 4) {
            fact = le32(chunk + 8);
            have_fact = true;
        }
        at += 8 + (size_t)bytes + (bytes & 1);
    }
    if (!info.data_offset || !info.data_bytes) return false;
    const uint32_t full = info.data_bytes / info.block_align, rest = info.data_bytes % info.block_align;
    uint32_t samples = full * info.block_samples + (rest >= 4 ? 1 + (rest - 4) * 2 : 0);
    if (have_fact && fact < samples) samples = fact;
    if (!samples) return false;
    info.samples = samples;
    *out = info;
    return true;
}

size_t dash_adpcm_decode_block(const uint8_t *block, size_t len, int16_t *out)
{
    if (len < 4) return 0;
    if (len > DASH_ADPCM_MAX_BLOCK) len = DASH_ADPCM_MAX_BLOCK;
    int predictor = (int16_t)le16(block);
    int index = block[2] > 88 ? 88 : block[2];
    size_t n = 0;
    out[n++] = (int16_t)predictor;
    for (size_t i = 4; i < len; ++i) {
        for (int half = 0; half < 2; ++half) {
            const int nibble = half ? block[i] >> 4 : block[i] & 0x0f;
            const int step = STEP[index];
            int diff = step >> 3;
            if (nibble & 4) diff += step;
            if (nibble & 2) diff += step >> 1;
            if (nibble & 1) diff += step >> 2;
            predictor += nibble & 8 ? -diff : diff;
            predictor = predictor > 32767 ? 32767 : predictor < -32768 ? -32768 : predictor;
            index += INDEX[nibble & 7];
            index = index < 0 ? 0 : index > 88 ? 88 : index;
            out[n++] = (int16_t)predictor;
        }
    }
    return n;
}

uint32_t dash_adpcm_duration_ms(const dash_adpcm_info_t *info)
{
    return info->rate ? (uint32_t)((uint64_t)info->samples * 1000 / info->rate) : 0;
}
