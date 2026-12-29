#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "zigbee_sensor.h"

esp_err_t zigbee_router_start(const zigbee_sensor_profile_t *profile);

void zigbee_router_pair(void);
void zigbee_router_reset(void);

void zigbee_router_publish(uint8_t model, uint8_t state, const float *values,
                           size_t count);
