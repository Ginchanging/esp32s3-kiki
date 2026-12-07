/*
 * Boot history, so that a board which dies or keeps rebooting can be
 * diagnosed afterwards. Each boot adds its reset reason to the counters in
 * NVS dash/boot_stats as soon as storage is ready, before any network. The
 * fetch task sends this boot's reason and the counters with every status poll
 * (X-Dash-Boot), and the hub writes the timeline to
 * /var/lib/esp-dash/device_log.jsonl (./esp.sh devlog).
 * A "brownout" boot means the 3V3 rail sagged below the detector level.
 */
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "campus_net.h"
#include "esp_system.h"

typedef struct {
    uint32_t boots, power_on, brownout, panic, wdt;
} boot_stats_t;

static boot_stats_t stats;
static atomic_int stage; /* 0 = not counted yet, 1 = counting, 2 = counted */

const char *app_boot_reason(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power_on";
    case ESP_RST_EXT: return "ext";
    case ESP_RST_SW: return "sw";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_DEEPSLEEP: return "deepsleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_EFUSE: return "efuse";
    case ESP_RST_PWR_GLITCH: return "pwr_glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
    default: return "unknown";
    }
}

bool app_boot_count(void)
{
    if (atomic_load(&stage) == 2) return true;
    int expected = 0;
    if (!campus_net_storage_ready() || !atomic_compare_exchange_strong(&stage, &expected, 1)) return false;
    boot_stats_t s;
    size_t n = sizeof(s);
    if (app_nvs_get_blob("dash", "boot_stats", &s, &n) != ESP_OK || n != sizeof(s)) memset(&s, 0, sizeof(s));
    s.boots++;
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: s.power_on++; break;
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH: s.brownout++; break;
    case ESP_RST_PANIC:
    case ESP_RST_CPU_LOCKUP: s.panic++; break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: s.wdt++; break;
    default: break;
    }
    if (app_nvs_set_blob("dash", "boot_stats", &s, sizeof(s)) != ESP_OK) {
        printf("dash: boot_stats not saved\n");
    }
    stats = s;
    atomic_store(&stage, 2);
    printf("dash: boot reason=%s boots=%" PRIu32 " brownout=%" PRIu32 "\n", app_boot_reason(), s.boots, s.brownout);
    return true;
}

void app_boot_header(char *out, size_t n)
{
    if (app_boot_count()) {
        snprintf(out, n, "reason=%s;boots=%" PRIu32 ";power_on=%" PRIu32 ";brownout=%" PRIu32
                         ";panic=%" PRIu32 ";wdt=%" PRIu32,
                 app_boot_reason(), stats.boots, stats.power_on, stats.brownout, stats.panic, stats.wdt);
    } else {
        snprintf(out, n, "reason=%s", app_boot_reason());
    }
}

void app_boot_print_status(const char *prefix)
{
    if (app_boot_count()) {
        printf("%sboot reason=%s boots=%" PRIu32 " power_on=%" PRIu32 " brownout=%" PRIu32 " panic=%" PRIu32
               " wdt=%" PRIu32 "\n",
               prefix, app_boot_reason(), stats.boots, stats.power_on, stats.brownout, stats.panic, stats.wdt);
    } else {
        printf("%sboot reason=%s\n", prefix, app_boot_reason());
    }
}
