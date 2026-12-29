#include <math.h>

#include "esp_timer.h"
#include "sen6x_monitor.h"

#define SEN6X_SAMPLE_TIMEOUT_US 10000000
#define SEN6X_CO2_CONDITIONING_US 24000000
#define SEN6X_FAN_CLEANING_US 10000000
#define MICROSECONDS_PER_DAY 86400000000LL
#define SEN6X_IDENTITY_REFRESH_US 60000000

#define SEN6X_FAN_SPEED_WARNING (1u << 21)
#define SEN6X_LATCHED_PM_FAULT (1u << 11)
#define SEN6X_LATCHED_FAN_FAULT (1u << 4)

sen6x_particle_status_t sen6x_particle_status(const sen6x_reading_t *reading) {
  if (reading->state != SEN6X_STATE_READY) {
    return SEN6X_PARTICLES_UNAVAILABLE;
  }

  unsigned available = 0;

  for (unsigned i = SEN6X_PARTICLES_03_05; i <= SEN6X_PARTICLES_4_10; i++) {
    if (isfinite(reading->sample.values[i])) {
      available++;
    }
  }

  if (!available) {
    return SEN6X_PARTICLES_UNAVAILABLE;
  }

  if (available < SEN6X_PARTICLE_BAND_COUNT) {
    return SEN6X_PARTICLES_PARTIAL;
  }

  if (reading->device_status == SEN6X_STATUS_UNAVAILABLE) {
    return SEN6X_PARTICLES_STATUS_UNKNOWN;
  }

  if (reading->device_status & SEN6X_FAN_SPEED_WARNING) {
    return SEN6X_PARTICLES_FAN_WARNING;
  }

  if (reading->device_status &
      (SEN6X_LATCHED_PM_FAULT | SEN6X_LATCHED_FAN_FAULT)) {
    return SEN6X_PARTICLES_FAULT_LATCHED;
  }

  return SEN6X_PARTICLES_COMPLETE;
}

void sen6x_monitor_init(sen6x_monitor_t *monitor) {
  *monitor = (sen6x_monitor_t){
      .reading.model = SEN6X_MODEL_UNKNOWN,
      .reading.state = SEN6X_STATE_ABSENT,
      .reading.device_status = SEN6X_STATUS_UNAVAILABLE,
      .reading.identity.firmware = SEN6X_FIRMWARE_UNKNOWN,
  };
  sen6x_sample_clear(&monitor->reading.sample);
}

static esp_err_t sensor_failed(sen6x_monitor_t *monitor, esp_err_t error) {
  monitor->measuring = false;
  monitor->clean_requested = false;
  sen6x_sample_clear(&monitor->reading.sample);

  switch (error) {
  case ESP_ERR_NOT_FOUND:
    monitor->reading.state = SEN6X_STATE_ABSENT;
    monitor->reading.model = SEN6X_MODEL_UNKNOWN;
    break;
  case ESP_ERR_NOT_SUPPORTED:
    monitor->reading.state = SEN6X_STATE_UNSUPPORTED;
    monitor->reading.model = SEN6X_MODEL_UNKNOWN;
    break;
  default:
    monitor->reading.state = SEN6X_STATE_ERROR;
    break;
  }

  return error;
}

esp_err_t sen6x_monitor_poll(sen6x_monitor_t *monitor, sen6x_handle_t sensor,
                             int64_t now_us) {
  if (monitor == NULL || sensor == NULL) {
    return ESP_ERR_INVALID_ARG;
  }

  if (monitor->reading.state == SEN6X_STATE_CLEANING &&
      now_us < monitor->restart_after_us) {
    monitor->clean_requested = false;
    return ESP_ERR_NOT_FINISHED;
  }

  monitor->reading.device_status = SEN6X_STATUS_UNAVAILABLE;
  sen6x_model_t model;
  esp_err_t err = sen6x_detect(sensor, &model);
  if (err != ESP_OK) {
    monitor->reading.model = SEN6X_MODEL_UNKNOWN;
    monitor->reading.identity =
        (sen6x_identity_t){.firmware = SEN6X_FIRMWARE_UNKNOWN};
    return sensor_failed(monitor, err);
  }

  if (monitor->reading.model != model ||
      now_us >= monitor->identity_refresh_us) {
    sen6x_read_identity(sensor, &monitor->reading.identity);
    monitor->identity_refresh_us = now_us + SEN6X_IDENTITY_REFRESH_US;
  }

  if (!monitor->measuring || monitor->reading.model != model) {
    monitor->clean_requested = false;
    monitor->reading.model = model;
    monitor->reading.state = SEN6X_STATE_STARTING;
    sen6x_sample_clear(&monitor->reading.sample);

    bool needs_co2_conditioning =
        model == SEN6X_MODEL_63C || model == SEN6X_MODEL_69C;
    if (needs_co2_conditioning && now_us < monitor->restart_after_us) {
      monitor->measuring = false;
      return ESP_ERR_NOT_FINISHED;
    }

    err = sen6x_start(sensor);
    if (err != ESP_OK) {
      return sensor_failed(monitor, err);
    }

    monitor->measurement_started_us = esp_timer_get_time();
    if (needs_co2_conditioning) {
      monitor->restart_after_us =
          monitor->measurement_started_us + SEN6X_CO2_CONDITIONING_US;
    }

    monitor->measuring = true;
    monitor->last_sample_us = now_us;
  }

  bool scheduled = monitor->clean_interval_days &&
                   monitor->reading.state == SEN6X_STATE_READY &&
                   now_us - monitor->measurement_started_us >=
                       monitor->clean_interval_days * MICROSECONDS_PER_DAY;
  if ((monitor->clean_requested || scheduled) &&
      now_us >= monitor->restart_after_us) {
    monitor->clean_requested = false;
    monitor->measuring = false;

    err = sen6x_start_fan_cleaning(sensor);
    if (err != ESP_OK) {
      return sensor_failed(monitor, err);
    }

    monitor->restart_after_us = esp_timer_get_time() + SEN6X_FAN_CLEANING_US;
    monitor->reading.state = SEN6X_STATE_CLEANING;
    sen6x_sample_clear(&monitor->reading.sample);
    return ESP_ERR_NOT_FINISHED;
  }

  sen6x_read_status(sensor, &monitor->reading.device_status);
  err = sen6x_read(sensor, &monitor->reading.sample);
  if ((err == ESP_ERR_NOT_FINISHED || err == ESP_ERR_INVALID_CRC) &&
      now_us - monitor->last_sample_us < SEN6X_SAMPLE_TIMEOUT_US) {
    return err;
  }

  if (err != ESP_OK) {
    return sensor_failed(monitor,
                         err == ESP_ERR_NOT_FINISHED ? ESP_ERR_TIMEOUT : err);
  }

  monitor->last_sample_us = now_us;
  monitor->reading.state = SEN6X_STATE_READY;
  return ESP_OK;
}
