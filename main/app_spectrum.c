#include <inttypes.h>
#include <stdio.h>

#include "app.h"
#include "esp_timer.h"

/* The campus task builds a sweep privately. Only complete sweeps replace the
 * last row, so a driver error cannot masquerade as a quiet channel. */
static dash_spec_acc_t acc;
static dash_spectrum_t published;
static int64_t sweep_start_ms;
static bool sweep_ok;

/* The state mutex also serializes the UI heartbeat and the USB override. */
static struct {
    int64_t forced_until_ms, next_renew_ms;
    bool open, stopped;
} request;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

bool app_spectrum_scan_allowed(void)
{
    return app_wifi_switch_allowed() && !app_ext_ota_active();
}

void app_spectrum_on_survey(const campus_survey_t *s)
{
    if (!s->channel || s->in_progress) {
        if (s->channel == 1) {
            dash_spectrum_acc_reset(&acc);
            sweep_start_ms = now_ms();
            sweep_ok = true;
        }
        app_lock();
        published.sweep_ch = s->channel;
        if (s->in_progress) published.home_ch = s->home <= DASH_SPEC_CHANNELS ? s->home : 0;
        app_unlock(false);
        return;
    }
    sweep_ok = sweep_ok && s->ok;
    if (!sweep_ok) return;
    for (unsigned i = 0; i < s->count; ++i) {
        const campus_survey_ap_t *ap = &s->ap[i];
        dash_spectrum_acc_add(&acc, (dash_spec_ap_t){ap->primary, ap->second, ap->rssi});
    }
    if (s->channel == DASH_SPEC_CHANNELS) {
        static dash_spectrum_t next; /* only accessed by the campus task */
        dash_spectrum_acc_finish(&acc, &next);
        next.sweep_ms = (uint32_t)(now_ms() - sweep_start_ms);
        app_lock();
        next.seq = published.seq + 1;
        next.sweep_ch = published.sweep_ch;
        next.home_ch = published.home_ch;
        published = next;
        app_unlock(false);
    }
}

void app_spectrum_view(bool open, bool awake)
{
    const bool allowed = open && awake && app_spectrum_scan_allowed();
    const int64_t now = now_ms();
    app_lock();
    request.open = open;
    if (!open) request.stopped = false;
    if (now >= request.forced_until_ms) {
        if (allowed && !request.stopped) {
            if (now >= request.next_renew_ms) {
                campus_net_survey_keepalive(3000);
                request.next_renew_ms = now + 1000;
            }
        } else if (request.next_renew_ms) {
            campus_net_survey_keepalive(0);
            request.next_renew_ms = 0;
        }
    }
    app_unlock(false);
}

void app_spectrum_force(bool enabled)
{
    app_lock();
    request.forced_until_ms = enabled ? now_ms() + 60000 : 0;
    request.next_renew_ms = 0;
    request.stopped = !enabled && request.open; /* reopening the pane can start scanning again */
    campus_net_survey_keepalive(enabled ? 60000 : 0);
    app_unlock(false);
}

void app_spectrum_get(dash_spectrum_t *out)
{
    app_lock();
    *out = published;
    app_unlock(false);
}

void app_spectrum_print_status(const char *prefix)
{
    dash_spectrum_t s;
    app_spectrum_get(&s);
    char channels[16 * DASH_SPEC_CHANNELS + 1];
    char *end = channels;
    for (unsigned ch = 1; ch <= DASH_SPEC_CHANNELS; ++ch) {
        char peak[6] = "-";
        if (s.ap_count[ch]) snprintf(peak, sizeof(peak), "%d", s.peak_rssi[ch]);
        end += snprintf(end, sizeof(channels) - (end - channels), " ch%u=%u/%s", ch,
                        (unsigned)s.ap_count[ch], peak);
    }
    printf("%sspectrum on=%d seq=%" PRIu32 " home=%u sweep_ms=%" PRIu32 " scan=%u%s\n",
           prefix, campus_net_survey_requested(), s.seq, (unsigned)s.home_ch, s.sweep_ms,
           (unsigned)s.sweep_ch, channels);
}
