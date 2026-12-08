/*
 * Diagnostic counters for the performance work: hub requests and the TLS
 * connections they open (fetch task), and how long the state mutex is held.
 * The UI task prints a one-minute window with its "dash: ui" line; DASH prints
 * the totals since boot.
 */
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef struct {
    uint32_t hub_req, hub_conn, hub_err, hub_retry;
    uint64_t hub_ms_sum;
    uint32_t hub_ms_max;
    uint32_t lock_max_us, fetch_lock_max_us;
    char lock_task[configMAX_TASK_NAME_LEN];
} perf_t;

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static perf_t window, total;

static void hub_add(perf_t *p, uint32_t ms, bool ok)
{
    ++p->hub_req;
    if (!ok) ++p->hub_err;
    p->hub_ms_sum += ms;
    if (ms > p->hub_ms_max) p->hub_ms_max = ms;
}

void app_perf_hub_connect(void)
{
    portENTER_CRITICAL(&mux);
    ++window.hub_conn;
    ++total.hub_conn;
    portEXIT_CRITICAL(&mux);
}

void app_perf_hub_retry(void)
{
    portENTER_CRITICAL(&mux);
    ++window.hub_retry;
    ++total.hub_retry;
    portEXIT_CRITICAL(&mux);
}

void app_perf_hub_done(uint32_t ms, bool ok)
{
    portENTER_CRITICAL(&mux);
    hub_add(&window, ms, ok);
    hub_add(&total, ms, ok);
    portEXIT_CRITICAL(&mux);
}

static void lock_add(perf_t *p, uint32_t us, const char *name, bool fetch)
{
    if (us > p->lock_max_us) {
        p->lock_max_us = us;
        memcpy(p->lock_task, name, sizeof(p->lock_task));
    }
    if (fetch && us > p->fetch_lock_max_us) p->fetch_lock_max_us = us;
}

void app_perf_lock_held(uint32_t us)
{
    if (us <= window.lock_max_us && us <= window.fetch_lock_max_us) return; /* cheap common case */
    char name[configMAX_TASK_NAME_LEN] = "";
    const char *task = pcTaskGetName(NULL);
    if (task) strncpy(name, task, sizeof(name) - 1);
    const bool fetch = !strcmp(name, "fetch");
    portENTER_CRITICAL(&mux);
    lock_add(&window, us, name, fetch);
    lock_add(&total, us, name, fetch);
    portEXIT_CRITICAL(&mux);
}

static void print(const char *head, const perf_t *p)
{
    printf("%shub_req=%u hub_conn=%u hub_err=%u hub_retry=%u hub_ms_avg=%u hub_ms_max=%u "
           "lock_max_us=%u lock_task=%s fetch_lock_max_us=%u\n",
           head, (unsigned)p->hub_req, (unsigned)p->hub_conn, (unsigned)p->hub_err, (unsigned)p->hub_retry,
           p->hub_req ? (unsigned)(p->hub_ms_sum / p->hub_req) : 0u, (unsigned)p->hub_ms_max,
           (unsigned)p->lock_max_us, p->lock_task[0] ? p->lock_task : "-", (unsigned)p->fetch_lock_max_us);
}

void app_perf_print_window(void)
{
    portENTER_CRITICAL(&mux);
    perf_t copy = window;
    memset(&window, 0, sizeof(window));
    portEXIT_CRITICAL(&mux);
    print("dash: perf ", &copy);
}

void app_perf_print_status(const char *prefix)
{
    portENTER_CRITICAL(&mux);
    perf_t copy = total;
    portEXIT_CRITICAL(&mux);
    char head[32];
    snprintf(head, sizeof(head), "%sperf ", prefix);
    print(head, &copy);
    printf("%sstack fetch_free=%u\n", prefix, app_fetch_stack_free());
}
