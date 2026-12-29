#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  int64_t due_us;
  uint32_t delay_ms;
  bool waiting;
} router_retry_t;

typedef struct {
  uint16_t previous;
  uint32_t total;
} router_counter_t;

#define ROUTER_STATISTICS_SIZE 48
#define ROUTER_STATISTICS_VERSION 1

typedef struct __attribute__((packed)) {
  uint8_t network_state;
  uint8_t reset_reason;
  uint8_t channel;
  int8_t tx_power;
  uint8_t children;
  uint16_t neighbors;
  uint16_t routes;

  uint32_t uptime;
  uint32_t free_heap;
  uint32_t minimum_free_heap;

  uint32_t relayed_packets;
  uint32_t tx_retries;
  uint32_t tx_failures;
  uint32_t route_discoveries;
  uint32_t buffer_failures;

  uint32_t commissioning_attempts;
  uint8_t child_capacity;
  uint8_t last_network_status;
} router_statistics_t;

_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
               "Zigbee statistics require little-endian fields");
_Static_assert(sizeof(router_statistics_t) == ROUTER_STATISTICS_SIZE - 1,
               "Unexpected statistics layout");

void router_retry_init(router_retry_t *retry);
bool router_retry_schedule(router_retry_t *retry, int64_t now_us,
                           uint32_t jitter_ms);
bool router_retry_take(router_retry_t *retry, int64_t now_us);

uint32_t router_counter_update(router_counter_t *counter, uint16_t value);
void router_statistics_encode(const router_statistics_t *statistics,
                              uint8_t data[ROUTER_STATISTICS_SIZE + 1]);
