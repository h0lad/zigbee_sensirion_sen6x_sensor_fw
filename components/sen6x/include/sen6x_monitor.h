#pragma once

#include <stdint.h>

#include "sen6x.h"

#define SEN6X_STATUS_UNAVAILABLE UINT32_MAX

typedef enum {
  SEN6X_STATE_ABSENT,
  SEN6X_STATE_STARTING,
  SEN6X_STATE_READY,
  SEN6X_STATE_UNSUPPORTED,
  SEN6X_STATE_ERROR,
  SEN6X_STATE_CLEANING,
  SEN6X_STATE_COUNT,
} sen6x_state_t;

typedef enum {
  SEN6X_PARTICLES_UNAVAILABLE,
  SEN6X_PARTICLES_PARTIAL,
  SEN6X_PARTICLES_COMPLETE,
  SEN6X_PARTICLES_FAN_WARNING,
  SEN6X_PARTICLES_FAULT_LATCHED,
  SEN6X_PARTICLES_STATUS_UNKNOWN,
} sen6x_particle_status_t;

typedef struct {
  sen6x_model_t model;
  sen6x_state_t state;
  uint32_t device_status;
  sen6x_identity_t identity;
  sen6x_sample_t sample;
} sen6x_reading_t;

typedef struct {
  sen6x_reading_t reading;
  bool measuring;

  int64_t identity_refresh_us;
  int64_t last_sample_us;
  int64_t restart_after_us;

  bool clean_requested;
  uint8_t clean_interval_days;
  int64_t measurement_started_us;
} sen6x_monitor_t;

sen6x_particle_status_t sen6x_particle_status(const sen6x_reading_t *reading);
void sen6x_monitor_init(sen6x_monitor_t *monitor);
esp_err_t sen6x_monitor_poll(sen6x_monitor_t *monitor, sen6x_handle_t sensor,
                             int64_t now_us);
