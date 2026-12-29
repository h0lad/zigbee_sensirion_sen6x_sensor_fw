#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "router_health.h"
#include "sen6x_monitor.h"
#include "zigbee_sensor.h"

#define SEN6X_FIRST_ZIGBEE_VALUE (SEN6X_PM1 + SEN6X_PM_MASS_COUNT)
#define SEN6X_ZIGBEE_VALUE_COUNT (SEN6X_VALUE_COUNT - SEN6X_FIRST_ZIGBEE_VALUE)

typedef enum {
  ROUTER_DIAGNOSTICS,
  ROUTER_SETTINGS,
  ROUTER_SET_REPORT,
  ROUTER_SET_CLEANING,

  ROUTER_CLEAN,
  ROUTER_PUBLISH,
  ROUTER_PAIR,
} router_command_t;

typedef struct {
  router_statistics_t statistics;
  const char *ota_phase;
  uint16_t report_seconds;
  uint8_t clean_days;
} router_reply_t;

esp_err_t zigbee_router_command(router_command_t command, uint16_t value,
                                router_reply_t *reply);

esp_err_t zigbee_router_start(const zigbee_sensor_profile_t *profile);
bool zigbee_router_poll_settings(uint8_t *interval_days);

void zigbee_router_pair(void);
void zigbee_router_reset(void);

void zigbee_router_publish(const sen6x_reading_t *reading);
