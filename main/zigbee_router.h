#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "router_health.h"
#include "sen6x_monitor.h"
#include "zigbee_sensor.h"

#define SEN6X_FIRST_ZIGBEE_VALUE REPORT_FIRST

typedef enum {
  ROUTER_DIAGNOSTICS,
  ROUTER_SETTINGS,
  ROUTER_SET_REPORT,
  ROUTER_SET_CLEANING,
  ROUTER_SET_ADAPTIVE,
  ROUTER_SET_MAXIMUM,
  ROUTER_SET_LEARNING,

  ROUTER_CLEAN,
  ROUTER_PUBLISH,
  ROUTER_PAIR,
} router_command_t;

typedef struct {
  router_statistics_t statistics;
  const char *ota_phase;
  uint32_t ota_received;
  uint32_t ota_total;
  report_mode_t reporting_status;
  report_config_t reporting;
  uint8_t clean_days;
} router_reply_t;

esp_err_t zigbee_router_command(router_command_t command, uint16_t value,
                                router_reply_t *reply);

esp_err_t zigbee_router_start(const zigbee_sensor_profile_t *profile);
bool zigbee_router_poll_settings(uint8_t *interval_days);

void zigbee_router_pair(void);
void zigbee_router_reset(void);

void zigbee_router_reporting(report_stats_t stats[REPORT_COUNT]);
void zigbee_router_publish(const sen6x_reading_t *reading, bool fresh);
