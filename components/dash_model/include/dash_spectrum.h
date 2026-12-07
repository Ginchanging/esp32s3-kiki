#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    DASH_SPEC_BINS = 83,    /* 2401 through 2483 MHz, inclusive */
    DASH_SPEC_CHANNELS = 13,
    DASH_SPEC_CH1_BIN = 11, /* CH1 is centred at 2412 MHz */
    DASH_SPEC_CH_STEP = 5,
};

typedef struct {
    uint8_t primary;
    int8_t second; /* +1 above, -1 below, 0 for 20 MHz */
    int8_t rssi;
} dash_spec_ap_t;

typedef struct {
    float mw[DASH_SPEC_BINS];
    uint8_t ap_count[DASH_SPEC_CHANNELS + 1];
    int8_t peak_rssi[DASH_SPEC_CHANNELS + 1];
} dash_spec_acc_t;

typedef struct {
    uint32_t seq;
    uint32_t sweep_ms;
    uint8_t sweep_ch; /* 0 while paused */
    uint8_t home_ch;  /* 0 without an associated AP */
    bool valid;       /* a complete sweep, even if no APs were found */
    uint8_t level[DASH_SPEC_BINS];
    uint8_t ap_count[DASH_SPEC_CHANNELS + 1];
    int8_t peak_rssi[DASH_SPEC_CHANNELS + 1]; /* INT8_MIN if the channel had no APs */
    uint8_t busiest, quietest; /* both 0 for an empty sweep */
} dash_spectrum_t;

void dash_spectrum_acc_reset(dash_spec_acc_t *acc);
void dash_spectrum_acc_add(dash_spec_acc_t *acc, dash_spec_ap_t ap);
/* Leaves the scan's sequence, timing and current/home channels to the caller. */
void dash_spectrum_acc_finish(const dash_spec_acc_t *acc, dash_spectrum_t *out);

/* Map the inclusive frequency axis onto pixel columns [0, width - 1]. */
int dash_spectrum_bin_x(int bin, int width);
int dash_spectrum_channel_at_x(int x, int width);
