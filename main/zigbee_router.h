#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "sen6x_monitor.h"
#include "zigbee_sensor.h"

#define SEN6X_FIRST_ZIGBEE_VALUE (SEN6X_PM1 + SEN6X_PM_MASS_COUNT)
#define SEN6X_ZIGBEE_VALUE_COUNT (SEN6X_VALUE_COUNT - SEN6X_FIRST_ZIGBEE_VALUE)

esp_err_t zigbee_router_start(const zigbee_sensor_profile_t *profile);
bool zigbee_router_poll_cleaning(uint8_t *interval_days);

void zigbee_router_pair(void);
void zigbee_router_reset(void);

void zigbee_router_publish(uint8_t model, uint8_t state, uint32_t device_status,
                           const float *values, size_t count);
