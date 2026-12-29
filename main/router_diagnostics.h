#pragma once

#include "esp_zigbee.h"
#include "router_health.h"

typedef enum {
  ROUTER_NETWORK_JOINING,
  ROUTER_NETWORK_ONLINE,
  ROUTER_NETWORK_RECOVERING,
} router_network_state_t;

void router_diagnostics_add_attributes(ezb_zcl_cluster_desc_t cluster);
router_statistics_t router_diagnostics_collect(router_network_state_t state,
                                               uint32_t attempts,
                                               uint8_t last_status);
void router_diagnostics_update(router_network_state_t state, uint32_t attempts,
                               uint8_t last_status);
