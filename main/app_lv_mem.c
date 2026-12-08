/*
 * LVGL's allocator on the board (LV_STDLIB_CUSTOM; the simulator keeps the C
 * library). With the C library, every LVGL object, style and string of 4 KiB or
 * less went to the scarce internal heap (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL).
 * Here everything prefers PSRAM, with internal RAM as the fallback.
 * The LCD line buffers are not LVGL allocations: app_ui.c asks for internal DMA
 * memory itself. Only the UI task calls LVGL, so the counters need no lock.
 */
#include <stdio.h>

#include "app.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "lvgl.h"

#if LV_USE_STDLIB_MALLOC != LV_STDLIB_CUSTOM
#error "the firmware build expects LV_STDLIB_CUSTOM (third_party/lv_conf.h)"
#endif

#define PSRAM_FIRST (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define INTERNAL (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

static size_t live[2]; /* bytes held by LVGL: [0] internal, [1] PSRAM */

static void count(void *p, int sign)
{
    if (p) live[esp_ptr_external_ram(p)] += (size_t)sign * heap_caps_get_allocated_size(p);
}

void lv_mem_init(void) {}
void lv_mem_deinit(void) {}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    LV_UNUSED(mem);
    LV_UNUSED(bytes);
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool)
{
    LV_UNUSED(pool);
}

void *lv_malloc_core(size_t size)
{
    void *p = heap_caps_malloc_prefer(size, 2, PSRAM_FIRST, INTERNAL);
    count(p, 1);
    return p;
}

void *lv_realloc_core(void *p, size_t new_size)
{
    count(p, -1);
    void *q = heap_caps_realloc_prefer(p, new_size, 2, PSRAM_FIRST, INTERNAL);
    count(q ? q : p, 1); /* a failed realloc leaves p as it was */
    return q;
}

void lv_free_core(void *p)
{
    count(p, -1);
    heap_caps_free(p);
}

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p)
{
    LV_UNUSED(mon_p);
}

lv_result_t lv_mem_test_core(void)
{
    return LV_RESULT_OK;
}

void app_lv_mem_print_status(const char *prefix)
{
    printf("%slvgl_mem internal=%u psram=%u\n", prefix, (unsigned)live[0], (unsigned)live[1]);
}
