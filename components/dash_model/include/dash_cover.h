/* Album covers for Now Playing. The Mac script (scripts/now_playing.py) converts a cover to
 * DASH_COVER_W x DASH_COVER_H RGB565 (little endian, LVGL's native order), uploads it to the hub,
 * and pushes only its id over kikimusic: the first 16 hex digits of the SHA-256 of those bytes.
 * The fetch task downloads /api/device/music/cover/<id> and checks that hash. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DASH_COVER_W 200
#define DASH_COVER_H 200
#define DASH_COVER_BYTES (DASH_COVER_W * DASH_COVER_H * 2)
#define DASH_COVER_ID_LEN 16

/* Exactly DASH_COVER_ID_LEN lowercase hex digits. */
bool dash_cover_id_valid(const char *s, size_t len);
/* The full-screen backdrop: average colours of the top and bottom thirds, darkened so that
 * white text stays readable (0xRRGGBB). */
void dash_cover_tint(const uint16_t *px, uint32_t *top_rgb, uint32_t *bottom_rgb);
/* Area-averaged size x size thumbnail as opaque ARGB8888. */
void dash_cover_scale(const uint16_t *px, uint32_t *argb, int size);
/* A procedural cover labelled DEMO, for the simulator, tests and the COVER demo command. */
void dash_cover_demo(uint16_t *px);
