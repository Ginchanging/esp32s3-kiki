#include "dash_sfx.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#define FRAMES_PER_MS (DASH_SFX_SAMPLE_HZ / 1000)
#define TAU 6.28318530718f
#define TICK_MS 16
#define C5 523.251f
#define E5 659.255f
#define G5 783.991f
#define C6 1046.502f
#define E6 1318.510f
#define G6 1567.982f

typedef struct {
    unsigned start_ms, duration_ms;
    float hz, glide_hz;
    bool bell;
} note_t;

static const note_t catch_notes[] = {{0, 26, G5, 0, false}, {26, 44, C6, 0, false}};
static const note_t bonus_notes[] = {
    {0, 28, G5, 0, false}, {28, 35, C6, 0, false}, {63, 77, E6, 0, true},
};
static const note_t miss_notes[] = {{0, 45, E5, 0, false}, {45, 60, C5, 0, false}};
static const note_t win_notes[] = {
    {0, 42, C6, 0, false}, {42, 42, E6, 0, false}, {84, 52, G6, 0, false}, {136, 94, C6, 0, true},
};
static const note_t pet_notes[] = {{0, 50, E5, 0, false}, {50, 110, G5, -28, false}};
static const note_t pomo_notes[] = {
    {0, 95, C6, 0, true}, {120, 103, G5, 0, true}, {260, 210, C6, 0, true},
};

typedef struct {
    const note_t *notes;
    unsigned count;
    float peak;
} sound_t;

#define SOUND(notes, peak) {notes, sizeof(notes) / sizeof((notes)[0]), peak}
static const sound_t sounds[DASH_SFX_COUNT] = {
    [DASH_SFX_CATCH] = SOUND(catch_notes, 1650.0f),
    [DASH_SFX_BONUS] = SOUND(bonus_notes, 2200.0f),
    [DASH_SFX_MISS] = SOUND(miss_notes, 1300.0f),
    [DASH_SFX_WIN] = SOUND(win_notes, 1900.0f),
    [DASH_SFX_PET] = SOUND(pet_notes, 1100.0f),
    [DASH_SFX_POMO_DONE] = SOUND(pomo_notes, 2100.0f),
};
#undef SOUND

unsigned dash_sfx_frames(dash_sfx_t sfx)
{
    if (sfx == DASH_SFX_TICK) return TICK_MS * FRAMES_PER_MS;
    if ((unsigned)sfx >= DASH_SFX_COUNT || !sounds[sfx].count) return 0;
    const sound_t *sound = &sounds[sfx];
    const note_t *last = &sound->notes[sound->count - 1];
    return (last->start_ms + last->duration_ms) * FRAMES_PER_MS;
}

/* A damped wooden resonance with a little noise at the strike. */
static int16_t tick_sample(unsigned frame)
{
    const float t = (float)frame / DASH_SFX_SAMPLE_HZ;
    uint32_t noise = (frame + 1) * UINT32_C(0x9e3779b9);
    noise ^= noise >> 16;
    noise *= UINT32_C(0x85ebca6b);
    const float white = (float)(noise >> 16) / 32768.0f - 1.0f;
    const float ring = 0.8f * sinf(TAU * 1400.0f * t) + 0.2f * sinf(TAU * 770.0f * t);
    const float edge = fminf(1.0f, frame / 8.0f) * fminf(1.0f, (TICK_MS * FRAMES_PER_MS - 1 - frame) / 16.0f);
    return (int16_t)(850.0f * edge * (ring * expf(-t / 0.0031f) + 0.14f * white * expf(-t / 0.0011f)));
}

/* The bell's inharmonic partial and longer decay distinguish it from the wooden notes. */
static void render_note(const note_t *note, float peak, unsigned first, unsigned end, int16_t *out)
{
    const unsigned length = note->duration_ms * FRAMES_PER_MS;
    const float attack = 3 * FRAMES_PER_MS, release = (note->bell ? 18 : 9) * FRAMES_PER_MS;
    const float decay = note->bell ? 2.8f : 4.0f;
    const float partial = note->bell ? 2.71f : 2.0f;
    const float weight = note->bell ? 0.21f : 0.14f;
    for (unsigned at = first; at < end; ++at) {
        const float progress = (float)at / length;
        const float phase = TAU * (note->hz + 0.5f * note->glide_hz * progress) * at / DASH_SFX_SAMPLE_HZ;
        const float edge = fminf(1.0f, at / attack) * fminf(1.0f, (length - 1 - at) / release);
        const float voice = (sinf(phase) + weight * sinf(partial * phase)) / (1.0f + weight);
        *out++ = (int16_t)(peak * edge * expf(-decay * progress) * voice);
    }
}

unsigned dash_sfx_render(dash_sfx_t sfx, unsigned first_frame, int16_t *samples, unsigned capacity)
{
    const unsigned total = dash_sfx_frames(sfx);
    if (first_frame >= total || capacity == 0) return 0;
    const unsigned count = capacity < total - first_frame ? capacity : total - first_frame;
    if (sfx == DASH_SFX_TICK) {
        for (unsigned i = 0; i < count; ++i) samples[i] = tick_sample(first_frame + i);
        return count;
    }

    memset(samples, 0, count * sizeof(*samples));
    const sound_t *sound = &sounds[sfx];
    const unsigned end_frame = first_frame + count;
    for (unsigned i = 0; i < sound->count; ++i) {
        const note_t *note = &sound->notes[i];
        const unsigned start = note->start_ms * FRAMES_PER_MS;
        const unsigned end = start + note->duration_ms * FRAMES_PER_MS;
        const unsigned from = first_frame > start ? first_frame : start;
        const unsigned to = end_frame < end ? end_frame : end;
        if (from < to) render_note(note, sound->peak, from - start, to - start, samples + (from - first_frame));
    }
    return count;
}
