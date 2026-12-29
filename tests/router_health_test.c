#include <assert.h>
#include <stdio.h>

#include "router_health.h"

int main(void) {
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

  puts("Router retry and counter rollover tests passed");
  return 0;
}
