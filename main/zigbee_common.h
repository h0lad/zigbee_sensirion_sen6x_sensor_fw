#pragma once

#include "esp_check.h"
#include "esp_zigbee.h"

#define SENSOR_ENDPOINT 1
#define SENSOR_STATUS_CLUSTER 0xfc00

#define SENSOR_MODEL_ATTRIBUTE 0
#define SENSOR_STATE_ATTRIBUTE 1
#define SENSOR_DEVICE_STATUS_ATTRIBUTE 2
#define SENSOR_CLEAN_ATTRIBUTE 3
#define SENSOR_CLEAN_INTERVAL_ATTRIBUTE 4
#define SENSOR_IDENTITY_ATTRIBUTE 5
#define SENSOR_PARTICLE_STATUS_ATTRIBUTE 6
#define SENSOR_REPORT_INTERVAL_ATTRIBUTE 7

#define ROUTER_STATISTICS_ATTRIBUTE 0x0010

static inline void check_zigbee(ezb_err_t error) {
  ESP_ERROR_CHECK(esp_zigbee_err_to_esp(error));
}
