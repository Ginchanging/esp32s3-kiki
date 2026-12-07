#include <assert.h>
#include <math.h>

#include "dash_spectrum.h"

static int bin(int ch)
{
    return DASH_SPEC_CH1_BIN + (ch - 1) * DASH_SPEC_CH_STEP;
}

static void attenuation(const dash_spec_acc_t *acc, int centre, int offset, float db)
{
    float ratio = acc->mw[centre + offset] / acc->mw[centre];
    assert(fabsf(10.f * log10f(ratio) - db) < 0.02f);
}

static void templates(void)
{
    dash_spec_acc_t acc;
    dash_spectrum_t frame;
    const int centre = bin(7);
    dash_spectrum_acc_reset(&acc);
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){7, 0, -50});
    attenuation(&acc, centre, 9, 0);
    attenuation(&acc, centre, -10, -10);
    attenuation(&acc, centre, 11, -20);
    attenuation(&acc, centre, -16, -20.f - 5.f * 8.f / 9.f);
    attenuation(&acc, centre, -20, -28);
    attenuation(&acc, centre, -25, -34);
    attenuation(&acc, centre, 30, -40);
    assert(acc.mw[centre + 31] == 0);
    dash_spectrum_acc_finish(&acc, &frame);
    assert(frame.level[centre] == 182 && frame.ap_count[7] == 1 && frame.peak_rssi[7] == -50);
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){7, 0, -50});
    dash_spectrum_acc_finish(&acc, &frame);
    assert(frame.level[centre] == 193 && frame.ap_count[7] == 2 && frame.peak_rssi[7] == -50);

    for (int second = -1; second <= 1; second += 2) {
        dash_spectrum_acc_reset(&acc);
        dash_spectrum_acc_add(&acc, (dash_spec_ap_t){7, second, -50});
        int shifted = centre + 10 * second;
        attenuation(&acc, shifted, 19 * second, 0);
        attenuation(&acc, shifted, 21 * second, -20);
        attenuation(&acc, shifted, -20 * second, -10);
        assert(acc.ap_count[7] == 1 && acc.ap_count[7 + 4 * second] == 0);
    }
}

static void rankings_and_clipping(void)
{
    dash_spec_acc_t acc;
    dash_spectrum_t frame;
    dash_spectrum_acc_reset(&acc);
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){1, 0, -62});
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){1, 0, -65});
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){6, 0, -54});
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){6, 0, -65});
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){11, 0, -76});
    dash_spectrum_acc_finish(&acc, &frame);
    assert(frame.busiest == 6 && frame.quietest == 11);
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){13, -1, -21});
    dash_spectrum_acc_finish(&acc, &frame);
    assert(frame.busiest == 6 && frame.quietest == 1); /* HT40 overlaps CH11. */
    assert(frame.level[bin(11)] == 255);

    dash_spectrum_acc_reset(&acc);
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){13, 0, -110});
    dash_spectrum_acc_finish(&acc, &frame);
    assert(frame.level[bin(13)] == 0 && frame.peak_rssi[13] == -110 && frame.busiest == 13);
}

static void empty_and_mapping(void)
{
    dash_spec_acc_t acc;
    dash_spectrum_t frame;
    dash_spectrum_acc_reset(&acc);
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){0, 0, -37});
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){14, 0, -37});
    dash_spectrum_acc_add(&acc, (dash_spec_ap_t){255, -1, -37});
    dash_spectrum_acc_finish(&acc, &frame);
    assert(frame.valid && frame.busiest == 0 && frame.quietest == 0);
    for (int i = 0; i < DASH_SPEC_BINS; ++i) assert(frame.level[i] == 0);
    for (int ch = 0; ch <= DASH_SPEC_CHANNELS; ++ch) {
        assert(frame.ap_count[ch] == 0 && frame.peak_rssi[ch] == INT8_MIN);
    }

    const int width = 212;
    assert(dash_spectrum_bin_x(0, width) == 0 && dash_spectrum_bin_x(82, width) == 211);
    assert(dash_spectrum_bin_x(-20, width) == 0 && dash_spectrum_bin_x(120, width) == 211);
    assert(dash_spectrum_channel_at_x(-2, width) == 1 && dash_spectrum_channel_at_x(212, width) == 13);
    for (int ch = 1; ch <= DASH_SPEC_CHANNELS; ++ch) {
        assert(dash_spectrum_channel_at_x(dash_spectrum_bin_x(bin(ch), width), width) == ch);
        assert(dash_spectrum_channel_at_x(dash_spectrum_bin_x(bin(ch) + 2, width), width) == ch);
    }
    assert(dash_spectrum_channel_at_x(dash_spectrum_bin_x(bin(5) + 3, width), width) == 6);
}

int main(void)
{
    templates();
    rankings_and_clipping();
    empty_and_mapping();
}
