#include <assert.h>
#include <stdio.h>

#include "router_health.h"

int main(int argc, char **argv)
{
    router_retry_t retry;
    router_retry_init(&retry);
    assert(!router_retry_take(&retry, 0));
    assert(router_retry_schedule(&retry, 0, 250));
    assert(retry.due_us == 1250000);
    assert(!router_retry_schedule(&retry, 1000000, 0));
    assert(retry.due_us == 1250000);
    assert(!router_retry_take(&retry, 1249999));
    assert(router_retry_take(&retry, 1250000));
    assert(!router_retry_take(&retry, 1250000));
    assert(router_retry_schedule(&retry, 1250000, 0));
    assert(retry.due_us == 3250000);

    int64_t now = retry.due_us;
    for (unsigned i = 0; i < 20; i++) {
        assert(router_retry_take(&retry, now));
        assert(router_retry_schedule(&retry, now, 0));
        assert(retry.due_us - now <= 60000000);
        now = retry.due_us;
    }
    assert(retry.delay_ms == 60000);
    router_retry_init(&retry);
    assert(!retry.waiting && retry.delay_ms == 1000);
    assert(router_retry_schedule(&retry, now, UINT32_MAX));
    assert(retry.due_us == now + 2000000);

    router_counter_t counter = {0};
    assert(router_counter_update(&counter, 100) == 100);
    assert(router_counter_update(&counter, 100) == 100);
    assert(router_counter_update(&counter, 65530) == 65530);
    assert(router_counter_update(&counter, 4) == 65540);
    assert(router_counter_update(&counter, 10) == 65546);

    const router_statistics_t statistics = {
        .network_state = 1,
        .reset_reason = 9,
        .channel = 20,
        .tx_power = -3,
        .children = 4,
        .neighbors = 258,
        .routes = 513,
        .uptime = 0x12345678,
        .free_heap = 123456,
        .minimum_free_heap = 100000,
        .relayed_packets = 65540,
        .tx_retries = 42,
        .tx_failures = 3,
        .route_discoveries = 7,
        .buffer_failures = 2,
        .commissioning_attempts = 5,
        .child_capacity = 10,
        .last_network_status = 255,
    };
    uint8_t data[ROUTER_STATISTICS_SIZE + 1];
    router_statistics_encode(&statistics, data);
    assert(data[0] == 48 && data[1] == 1 && data[2] == 1 && data[3] == 9);
    assert(data[4] == 20 && data[5] == 253 && data[6] == 4);
    assert(data[7] == 2 && data[8] == 1 && data[9] == 1 && data[10] == 2);
    assert(data[11] == 0x78 && data[12] == 0x56 && data[13] == 0x34 && data[14] == 0x12);
    assert(data[23] == 4 && data[24] == 0 && data[25] == 1 && data[26] == 0);
    assert(data[47] == 10 && data[48] == 255);
    if (argc == 2) {
        FILE *fixture = fopen(argv[1], "wb");
        assert(fixture != NULL);
        assert(fwrite(data + 1, 1, ROUTER_STATISTICS_SIZE, fixture) == ROUTER_STATISTICS_SIZE);
        assert(fclose(fixture) == 0);
    }
    puts("Router retry and counter rollover tests passed");
    return 0;
}
