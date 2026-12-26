#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "sen6x_monitor.h"

esp_err_t zigbee_router_start(void);
bool zigbee_router_is_ready(void);
bool zigbee_router_needs_refresh(void);
void zigbee_router_pair(void);
void zigbee_router_reset(void);
bool zigbee_router_publish(const sen6x_reading_t *reading, bool report_now);
