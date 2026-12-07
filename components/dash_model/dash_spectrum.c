#include "dash_spectrum.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* OFDM template at integer offsets from the centre. Linear gains correspond to
 * 0 dB at 9 MHz, -20 at 11, -28 at 20 and -40 at 30, interpolated in dB. */
static const float skirt[] = {
    1.0f, 0.1f, 0.01f,                                    /* 9..11 MHz */
    0.008149f, 0.006641f, 0.005412f, 0.004410f, 0.003594f, /* 12..16 */
    0.002929f, 0.002387f, 0.001945f, 0.001585f,            /* 17..20 */
    0.001202f, 0.000912f, 0.000692f, 0.000525f, 0.000398f, /* 21..25 */
    0.000302f, 0.000229f, 0.000174f, 0.000132f, 0.000100f, /* 26..30 */
};

static int centre_bin(int channel)
{
    return DASH_SPEC_CH1_BIN + (channel - 1) * DASH_SPEC_CH_STEP;
}

void dash_spectrum_acc_reset(dash_spec_acc_t *acc)
{
    *acc = (dash_spec_acc_t){0};
    for (int ch = 0; ch <= DASH_SPEC_CHANNELS; ++ch) acc->peak_rssi[ch] = INT8_MIN;
}

void dash_spectrum_acc_add(dash_spec_acc_t *acc, dash_spec_ap_t ap)
{
    if (ap.primary < 1 || ap.primary > DASH_SPEC_CHANNELS) return;
    int centre = centre_bin(ap.primary);
    int extra = 0;
    if (ap.second == -1 || ap.second == 1) {
        centre += 10 * ap.second;
        extra = 10; /* the HT40 plateau and its skirts are 10 MHz wider on each side */
    }
    const float mw = powf(10.f, ap.rssi / 10.f);
    for (int bin = 0; bin < DASH_SPEC_BINS; ++bin) {
        int offset = abs(bin - centre) - extra;
        if (offset > 30) continue;
        acc->mw[bin] += mw * skirt[offset > 9 ? offset - 9 : 0];
    }
    if (acc->ap_count[ap.primary] < UINT8_MAX) ++acc->ap_count[ap.primary];
    if (ap.rssi > acc->peak_rssi[ap.primary]) acc->peak_rssi[ap.primary] = ap.rssi;
}

static uint8_t signal_level(float mw)
{
    if (mw <= 1e-10f) return 0; /* -100 dBm */
    if (mw >= 1e-3f) return 255; /* -30 dBm */
    return (uint8_t)((10.f * log10f(mw) + 100.f) * (255.f / 70.f) + 0.5f);
}

void dash_spectrum_acc_finish(const dash_spec_acc_t *acc, dash_spectrum_t *out)
{
    *out = (dash_spectrum_t){.valid = true};
    memcpy(out->ap_count, acc->ap_count, sizeof(out->ap_count));
    memcpy(out->peak_rssi, acc->peak_rssi, sizeof(out->peak_rssi));
    for (int bin = 0; bin < DASH_SPEC_BINS; ++bin) out->level[bin] = signal_level(acc->mw[bin]);

    for (int ch = 1; ch <= DASH_SPEC_CHANNELS; ++ch) {
        if (!acc->ap_count[ch]) continue;
        int best = out->busiest;
        if (acc->ap_count[ch] > acc->ap_count[best] ||
            (acc->ap_count[ch] == acc->ap_count[best] && acc->peak_rssi[ch] > acc->peak_rssi[best])) {
            out->busiest = ch;
        }
    }
    if (!out->busiest) return;

    /* Include spillover from nearby channels when comparing 20 MHz bands. */
    float least_mw = INFINITY;
    for (int ch = 1; ch <= 11; ch += 5) {
        int centre = centre_bin(ch);
        float mw = 0.5f * (acc->mw[centre - 10] + acc->mw[centre + 10]);
        for (int bin = centre - 9; bin <= centre + 9; ++bin) mw += acc->mw[bin];
        if (mw < least_mw) {
            least_mw = mw;
            out->quietest = ch;
        }
    }
}

int dash_spectrum_bin_x(int bin, int width)
{
    if (width <= 1 || bin <= 0) return 0;
    if (bin >= DASH_SPEC_BINS - 1) return width - 1;
    return (int)(((int64_t)bin * (width - 1) + (DASH_SPEC_BINS - 1) / 2) / (DASH_SPEC_BINS - 1));
}

int dash_spectrum_channel_at_x(int x, int width)
{
    if (x <= 0 || width <= 1) return 1;
    if (x >= width - 1) return DASH_SPEC_CHANNELS;
    int64_t offset = (int64_t)x * (DASH_SPEC_BINS - 1) - (int64_t)DASH_SPEC_CH1_BIN * (width - 1);
    int64_t step = (int64_t)DASH_SPEC_CH_STEP * (width - 1);
    int channel = 1 + (int)((offset + step / 2) / step);
    if (channel < 1) return 1;
    if (channel > DASH_SPEC_CHANNELS) return DASH_SPEC_CHANNELS;
    return channel;
}
