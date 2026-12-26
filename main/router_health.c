#include <string.h>

#include "router_health.h"

void router_retry_init(router_retry_t *retry)
{
    *retry = (router_retry_t) {
        .delay_ms = 1000
    };
}

bool router_retry_schedule(router_retry_t *retry, int64_t now_us, uint32_t jitter_ms)
{
    if (retry->waiting) {
        return false;
    }
    uint32_t jitter = jitter_ms > 1000 ? 1000 : jitter_ms;
    retry->due_us = now_us + ((int64_t)retry->delay_ms + jitter) * 1000;
    retry->waiting = true;
    retry->delay_ms = retry->delay_ms < 30000 ? retry->delay_ms * 2 : 60000;
    return true;
}

bool router_retry_take(router_retry_t *retry, int64_t now_us)
{
    if (!retry->waiting || now_us < retry->due_us) {
        return false;
    }
    retry->waiting = false;
    return true;
}

uint32_t router_counter_update(router_counter_t *counter, uint16_t value)
{
    counter->total += (uint16_t)(value - counter->previous);
    counter->previous = value;
    return counter->total;
}

void router_statistics_encode(const router_statistics_t *statistics, uint8_t data[ROUTER_STATISTICS_SIZE + 1])
{
    data[0] = ROUTER_STATISTICS_SIZE;
    data[1] = ROUTER_STATISTICS_VERSION;
    memcpy(data + 2, statistics, sizeof(*statistics));
}
