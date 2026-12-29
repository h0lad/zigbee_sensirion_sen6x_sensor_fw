#include <math.h>
#include <stdlib.h>

#include "driver/i2c_master.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "sen6x.h"

#define SEN6X_I2C_ADDRESS 0x6b
#define SEN6X_I2C_TIMEOUT_MS 100
#define SEN6X_COMMAND_DELAY_MS 20
#define SEN6X_MAX_WORDS 16

typedef enum {
  SEN6X_COMMAND_START = 0x0021,
  SEN6X_COMMAND_STOP = 0x0104,
  SEN6X_COMMAND_DATA_READY = 0x0202,
  SEN6X_COMMAND_NUMBER_CONCENTRATION = 0x0316,
  SEN6X_COMMAND_FAN_CLEANING = 0x5607,
  SEN6X_COMMAND_READ_STATUS_WITHOUT_CLEAR = 0xd206,

  SEN6X_COMMAND_SERIAL = 0xd033,
  SEN6X_COMMAND_VERSION = 0xd100,
  SEN6X_COMMAND_PRODUCT_NAME = 0xd014,
} sen6x_command_t;

struct sen6x_device {
  i2c_master_bus_handle_t bus;
  i2c_master_dev_handle_t device;
  sen6x_model_t model;
};

static const char *TAG = "sen6x";

static esp_err_t send_command(sen6x_handle_t handle, uint16_t command,
                              unsigned delay_ms) {
  uint8_t data[] = {command >> 8, command & 0xff};

  ESP_RETURN_ON_ERROR(i2c_master_transmit(handle->device, data, sizeof(data),
                                          SEN6X_I2C_TIMEOUT_MS),
                      TAG, "Command 0x%04x failed", command);
  vTaskDelay(pdMS_TO_TICKS(delay_ms) + 1);
  return ESP_OK;
}

static esp_err_t read_words(sen6x_handle_t handle, uint16_t command,
                            uint16_t *words, size_t count) {
  uint8_t frame[SEN6X_MAX_WORDS * 3];

  ESP_RETURN_ON_FALSE(count <= SEN6X_MAX_WORDS, ESP_ERR_INVALID_SIZE, TAG,
                      "Response too large");

  ESP_RETURN_ON_ERROR(send_command(handle, command, SEN6X_COMMAND_DELAY_MS),
                      TAG, "Read command failed");
  ESP_RETURN_ON_ERROR(i2c_master_receive(handle->device, frame, count * 3,
                                         SEN6X_I2C_TIMEOUT_MS),
                      TAG, "Response failed");

  ESP_RETURN_ON_FALSE(sen6x_unpack_words(frame, count * 3, words, count),
                      ESP_ERR_INVALID_CRC, TAG, "Response CRC mismatch");
  return ESP_OK;
}

void sen6x_delete(sen6x_handle_t handle) {
  if (handle == NULL) {
    return;
  }

  if (handle->device != NULL) {
    i2c_master_bus_rm_device(handle->device);
  }

  if (handle->bus != NULL) {
    i2c_del_master_bus(handle->bus);
  }

  free(handle);
}

esp_err_t sen6x_create(const sen6x_config_t *config, sen6x_handle_t *handle) {
  ESP_RETURN_ON_FALSE(config != NULL && handle != NULL, ESP_ERR_INVALID_ARG,
                      TAG, "Missing configuration");
  *handle = NULL;
  ESP_RETURN_ON_FALSE(config->sda_gpio != config->scl_gpio, ESP_ERR_INVALID_ARG,
                      TAG, "Invalid configuration");

  esp_err_t ret;
  sen6x_handle_t sensor = calloc(1, sizeof(*sensor));
  ESP_RETURN_ON_FALSE(sensor != NULL, ESP_ERR_NO_MEM, TAG, "Allocation failed");
  sensor->model = SEN6X_MODEL_UNKNOWN;

  i2c_master_bus_config_t bus_config = {
      .i2c_port = -1,
      .sda_io_num = config->sda_gpio,
      .scl_io_num = config->scl_gpio,
      .clk_source = I2C_CLK_SRC_DEFAULT,
      .glitch_ignore_cnt = 7,
      .flags.enable_internal_pullup = true,
  };
  ESP_GOTO_ON_ERROR(i2c_new_master_bus(&bus_config, &sensor->bus), fail, TAG,
                    "Bus initialization failed");

  i2c_device_config_t device_config = {
      .dev_addr_length = I2C_ADDR_BIT_LEN_7,
      .device_address = SEN6X_I2C_ADDRESS,
      .scl_speed_hz = 100000,
  };
  ESP_GOTO_ON_ERROR(
      i2c_master_bus_add_device(sensor->bus, &device_config, &sensor->device),
      fail, TAG, "Device initialization failed");

  *handle = sensor;
  return ESP_OK;

fail:
  sen6x_delete(sensor);
  return ret;
}

esp_err_t sen6x_detect(sen6x_handle_t handle, sen6x_model_t *model) {
  ESP_RETURN_ON_FALSE(handle != NULL && model != NULL, ESP_ERR_INVALID_ARG, TAG,
                      "Missing sensor or model");

  sen6x_model_t previous = handle->model;
  handle->model = SEN6X_MODEL_UNKNOWN;
  *model = SEN6X_MODEL_UNKNOWN;

  esp_err_t err =
      i2c_master_probe(handle->bus, SEN6X_I2C_ADDRESS, SEN6X_I2C_TIMEOUT_MS);
  if (err == ESP_ERR_TIMEOUT) {
    ESP_RETURN_ON_ERROR(i2c_master_bus_reset(handle->bus), TAG,
                        "Bus recovery failed");
    err =
        i2c_master_probe(handle->bus, SEN6X_I2C_ADDRESS, SEN6X_I2C_TIMEOUT_MS);
  }

  if (err != ESP_OK) {
    return err;
  }

  uint16_t words[16];
  char name[32];
  err = read_words(handle, SEN6X_COMMAND_PRODUCT_NAME, words, 16);
  if (err == ESP_ERR_INVALID_RESPONSE || err == ESP_ERR_INVALID_CRC) {
    vTaskDelay(pdMS_TO_TICKS(50));
    err = read_words(handle, SEN6X_COMMAND_PRODUCT_NAME, words, 16);
  }

  ESP_RETURN_ON_ERROR(err, TAG, "Product identification failed");

  for (unsigned i = 0; i < 16; i++) {
    name[i * 2] = words[i] >> 8;
    name[i * 2 + 1] = words[i] & 0xff;
  }

  sen6x_model_t detected = sen6x_model_from_name(name, sizeof(name));
  ESP_RETURN_ON_FALSE(detected != SEN6X_MODEL_UNKNOWN, ESP_ERR_NOT_SUPPORTED,
                      TAG, "Unsupported sensor: %.*s", (int)sizeof(name), name);

  handle->model = detected;
  *model = detected;
  if (previous != detected) {
    ESP_LOGI(TAG, "Detected %s", sen6x_model_info(detected)->name);
  }

  return ESP_OK;
}

static esp_err_t stop_measurement(sen6x_handle_t handle) {
  ESP_RETURN_ON_FALSE(handle != NULL, ESP_ERR_INVALID_ARG, TAG,
                      "Missing sensor");
  ESP_RETURN_ON_FALSE(sen6x_model_info(handle->model) != NULL,
                      ESP_ERR_INVALID_STATE, TAG,
                      "Detect sensor before starting");
  return send_command(handle, SEN6X_COMMAND_STOP, 1400);
}

esp_err_t sen6x_start_fan_cleaning(sen6x_handle_t handle) {
  ESP_RETURN_ON_ERROR(stop_measurement(handle), TAG,
                      "Stop before fan cleaning failed");
  return send_command(handle, SEN6X_COMMAND_FAN_CLEANING,
                      SEN6X_COMMAND_DELAY_MS);
}

esp_err_t sen6x_start(sen6x_handle_t handle) {
  ESP_RETURN_ON_ERROR(stop_measurement(handle), TAG, "Stop failed");
  return send_command(handle, SEN6X_COMMAND_START, 50);
}

void sen6x_read_identity(sen6x_handle_t handle, sen6x_identity_t *identity) {
  if (!identity) {
    return;
  }

  *identity = (sen6x_identity_t){.firmware = SEN6X_FIRMWARE_UNKNOWN};
  if (!handle || !sen6x_model_info(handle->model)) {
    return;
  }

  uint16_t words[16];
  if (read_words(handle, SEN6X_COMMAND_SERIAL, words, 16) == ESP_OK) {
    for (size_t i = 0; i < sizeof(identity->serial); i++) {
      uint8_t ch = i % 2 ? words[i / 2] & 0xff : words[i / 2] >> 8;
      if (!ch) {
        break;
      }

      if (ch < 0x20 || ch > 0x7e || i == sizeof(identity->serial) - 1) {
        identity->serial[0] = 0;
        break;
      }

      identity->serial[i] = ch;
    }
  }

  uint16_t firmware_major_minor;
  if (read_words(handle, SEN6X_COMMAND_VERSION, &firmware_major_minor, 1) ==
      ESP_OK) {
    identity->firmware = firmware_major_minor;
  }
}

esp_err_t sen6x_read_status(sen6x_handle_t handle, uint32_t *status) {
  ESP_RETURN_ON_FALSE(handle && status, ESP_ERR_INVALID_ARG, TAG,
                      "Missing sensor or status");
  ESP_RETURN_ON_FALSE(sen6x_model_info(handle->model), ESP_ERR_INVALID_STATE,
                      TAG, "Sensor not identified");

  uint16_t words[2];
  ESP_RETURN_ON_ERROR(
      read_words(handle, SEN6X_COMMAND_READ_STATUS_WITHOUT_CLEAR, words, 2),
      TAG, "Status read failed");

  *status = ((uint32_t)words[0] << 16) | words[1];
  return ESP_OK;
}

static float particle_band_concentration(uint16_t lower_tenths,
                                         uint16_t upper_tenths) {
  if (lower_tenths == UINT16_MAX || upper_tenths == UINT16_MAX ||
      upper_tenths < lower_tenths) {
    return NAN;
  }

  return (upper_tenths - lower_tenths) / 10.0f;
}

static void add_particle_bands_if_available(sen6x_handle_t handle,
                                            sen6x_sample_t *sample) {
  uint16_t cumulative[SEN6X_PARTICLE_BAND_COUNT];
  if (read_words(handle, SEN6X_COMMAND_NUMBER_CONCENTRATION, cumulative,
                 SEN6X_PARTICLE_BAND_COUNT) != ESP_OK) {
    return;
  }

  for (unsigned i = 0; i < SEN6X_PARTICLE_BAND_COUNT; i++) {
    uint16_t previous = i == 0 ? 0 : cumulative[i - 1];
    sample->values[SEN6X_PARTICLES_03_05 + i] =
        particle_band_concentration(previous, cumulative[i]);
  }
}

esp_err_t sen6x_read(sen6x_handle_t handle, sen6x_sample_t *sample) {
  ESP_RETURN_ON_FALSE(handle != NULL && sample != NULL, ESP_ERR_INVALID_ARG,
                      TAG, "Missing sensor or sample");
  ESP_RETURN_ON_FALSE(sen6x_model_info(handle->model) != NULL,
                      ESP_ERR_INVALID_STATE, TAG, "Sensor not identified");

  uint16_t words[SEN6X_MAX_WORDS];
  ESP_RETURN_ON_ERROR(read_words(handle, SEN6X_COMMAND_DATA_READY, words, 1),
                      TAG, "Data readiness failed");
  if (words[0] > 1) {
    return ESP_ERR_INVALID_RESPONSE;
  }

  if (words[0] == 0) {
    return ESP_ERR_NOT_FINISHED;
  }

  const sen6x_model_info_t *info = sen6x_model_info(handle->model);
  ESP_RETURN_ON_ERROR(
      read_words(handle, info->read_command, words, info->word_count), TAG,
      "Measurement failed");

  sen6x_sample_t next;
  if (!sen6x_decode_sample(handle->model, words, info->word_count, &next)) {
    return ESP_ERR_INVALID_RESPONSE;
  }

  for (unsigned i = 0; i < SEN6X_VALUE_COUNT; i++) {
    if (isfinite(next.values[i])) {
      add_particle_bands_if_available(handle, &next);
      *sample = next;
      return ESP_OK;
    }
  }

  return ESP_ERR_NOT_FINISHED;
}
