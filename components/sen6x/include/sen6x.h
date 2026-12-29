#pragma once

#include "esp_err.h"
#include "sen6x_protocol.h"

typedef struct sen6x_device *sen6x_handle_t;

typedef struct {
  int sda_gpio;
  int scl_gpio;
} sen6x_config_t;

esp_err_t sen6x_create(const sen6x_config_t *config, sen6x_handle_t *handle);
esp_err_t sen6x_detect(sen6x_handle_t handle, sen6x_model_t *model);
esp_err_t sen6x_start(sen6x_handle_t handle);

esp_err_t sen6x_start_fan_cleaning(sen6x_handle_t handle);
esp_err_t sen6x_read_status(sen6x_handle_t handle, uint32_t *status);
esp_err_t sen6x_read(sen6x_handle_t handle, sen6x_sample_t *sample);
void sen6x_delete(sen6x_handle_t handle);
