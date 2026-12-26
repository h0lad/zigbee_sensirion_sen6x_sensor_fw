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

static void append_u8(uint8_t **output, uint8_t value)
{
    **output = value;
    (*output)++;
}

static void append_u16(uint8_t **output, uint16_t value)
{
    append_u8(output, value);
    append_u8(output, value >> 8);
}

static void append_u32(uint8_t **output, uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8) {
        append_u8(output, value >> shift);
    }
}

void router_statistics_encode(const router_statistics_t *statistics, uint8_t data[ROUTER_STATISTICS_SIZE + 1])
{
    uint8_t *output = data;
    append_u8(&output, ROUTER_STATISTICS_SIZE);
    append_u8(&output, ROUTER_STATISTICS_VERSION);
    append_u8(&output, statistics->network_state);
    append_u8(&output, statistics->reset_reason);
    append_u8(&output, statistics->channel);
    append_u8(&output, statistics->tx_power);
    append_u8(&output, statistics->children);
    append_u16(&output, statistics->neighbors);
    append_u16(&output, statistics->routes);
    append_u32(&output, statistics->uptime);
    append_u32(&output, statistics->free_heap);
    append_u32(&output, statistics->minimum_free_heap);
    append_u32(&output, statistics->relayed_packets);
    append_u32(&output, statistics->tx_retries);
    append_u32(&output, statistics->tx_failures);
    append_u32(&output, statistics->route_discoveries);
    append_u32(&output, statistics->buffer_failures);
    append_u32(&output, statistics->commissioning_attempts);
    append_u8(&output, statistics->child_capacity);
    append_u8(&output, statistics->last_network_status);
}
