#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "reporting.h"

typedef enum {
  ZIGBEE_TEMPERATURE = 1,
  ZIGBEE_HUMIDITY,
  ZIGBEE_CO2,
  ZIGBEE_ANALOG,
} zigbee_measurement_type_t;

typedef struct {
  zigbee_measurement_type_t type;
  uint8_t endpoint;
  const char *description;
} zigbee_measurement_t;

typedef struct {
  const char *manufacturer;
  const char *model;
  zigbee_measurement_t *measurements;
  size_t count;
  uint16_t interval_s;
} zigbee_sensor_profile_t;

bool zigbee_sensor_settings(uint16_t *seconds, uint8_t *days);
bool zigbee_sensor_set_interval(bool cleaning, uint16_t value);
bool zigbee_sensor_request_clean(void);
uint16_t zigbee_sensor_report_interval(uint16_t fallback);
bool zigbee_sensor_poll_cleaning(uint8_t *interval_days);

void zigbee_sensor_register(const zigbee_sensor_profile_t *profile);

bool zigbee_sensor_reporting_status(report_mode_t mode, bool report);
void zigbee_sensor_identity(const char serial[32], uint16_t firmware,
                            bool report);
void zigbee_sensor_status(uint8_t model, uint8_t state, uint32_t device_status,
                          uint8_t particle_status, bool report);
void zigbee_sensor_deliver(const zigbee_measurement_t *field,
                           report_channel_t *channel, uint32_t now_s, float raw,
                           float output, bool report);
bool zigbee_sensor_measurement(const zigbee_measurement_t *field, float value,
                               bool report);

bool zigbee_sensor_reporting(report_config_t *config);
bool zigbee_sensor_set_reporting(uint16_t attribute, uint16_t value);
