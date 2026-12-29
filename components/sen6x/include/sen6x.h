#pragma once

#include "esp_err.h"
#include "sen6x_protocol.h"

#define SEN6X_FIRMWARE_UNKNOWN UINT16_MAX

typedef struct {
  char serial[32];
  uint16_t firmware;
} sen6x_identity_t;

static inline uint8_t sen6x_firmware_major(uint16_t version) {
  return version >> 8;
}

static inline uint8_t sen6x_firmware_minor(uint16_t version) {
  return version & 0xff;
}

typedef struct sen6x_device *sen6x_handle_t;

typedef struct {
  int sda_gpio;
  int scl_gpio;
} sen6x_config_t;

esp_err_t sen6x_create(const sen6x_config_t *config, sen6x_handle_t *handle);
esp_err_t sen6x_detect(sen6x_handle_t handle, sen6x_model_t *model);
esp_err_t sen6x_start(sen6x_handle_t handle);

esp_err_t sen6x_start_fan_cleaning(sen6x_handle_t handle);

void sen6x_read_identity(sen6x_handle_t handle, sen6x_identity_t *identity);
esp_err_t sen6x_read_status(sen6x_handle_t handle, uint32_t *status);
esp_err_t sen6x_read(sen6x_handle_t handle, sen6x_sample_t *sample);
void sen6x_delete(sen6x_handle_t handle);
