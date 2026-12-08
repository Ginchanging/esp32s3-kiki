/* Kiki's records: songs are standard WAV files holding mono IMA ADPCM (format tag 0x11),
 * written by scripts/music_lib.py from the user's own files. Every block starts with its own
 * predictor and step index, so a block decodes on its own. The decoder accepts any bytes:
 * a damaged block only sounds wrong, it never reads or writes out of bounds. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DASH_ADPCM_RATE 22050        /* what music_lib.py writes; the parser accepts 8..48 kHz */
#define DASH_ADPCM_BLOCK 256         /* music_lib.py block size in bytes (505 samples) */
#define DASH_ADPCM_MAX_BLOCK 2048    /* largest block the player accepts */
#define DASH_ADPCM_MAX_SAMPLES (1 + (DASH_ADPCM_MAX_BLOCK - 4) * 2)

typedef struct {
    uint32_t rate;          /* samples per second */
    uint32_t block_align;   /* bytes per block, 5..DASH_ADPCM_MAX_BLOCK */
    uint32_t block_samples; /* samples in a full block: 1 + (block_align - 4) * 2 */
    uint32_t data_offset;   /* first byte of the first block */
    uint32_t data_bytes;    /* bytes of block data (the last block may be short) */
    uint32_t samples;       /* total samples: the fact chunk, else what the blocks hold */
} dash_adpcm_info_t;

/* Reads the RIFF header of a file whose first len bytes are at wav (len may be the whole file
 * or only its start, at least through the data chunk header). size = the whole file's size.
 * False unless it is mono IMA ADPCM with a sane block size and the data fits in size. */
bool dash_adpcm_parse_wav(const uint8_t *wav, size_t len, uint32_t size, dash_adpcm_info_t *out);

/* Decodes one block of len bytes (4..block_align) into out, which holds DASH_ADPCM_MAX_SAMPLES
 * or 1 + (len - 4) * 2 samples. Returns the samples written; 0 for a block shorter than its
 * 4-byte header. */
size_t dash_adpcm_decode_block(const uint8_t *block, size_t len, int16_t *out);

/* Duration in milliseconds. */
uint32_t dash_adpcm_duration_ms(const dash_adpcm_info_t *info);
