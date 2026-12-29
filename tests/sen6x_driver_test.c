#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "driver/i2c_master.h"
#include "sen6x.h"
#include "sen6x_monitor.h"

static int64_t s_now;
static unsigned s_cleans;
static bool s_clean_error;

int64_t esp_timer_get_time(void) { return s_now; }

static const char *s_product;
static bool s_corrupt;
static bool s_absent;
static bool s_bus_stuck;
static bool s_bad_measurement;
static bool s_bad_counts;
static bool s_bad_status;
static bool s_bad_serial;
static unsigned s_product_nacks;
static const char *s_serial = "A12345";
static uint16_t s_counts[] = {301, 345, 353, 353, 354};

static unsigned s_resets;
static uint8_t s_ready = 1;
static bool s_empty_sample;
static bool s_start_error;
static bool s_read_error;
static unsigned s_starts;

static uint16_t s_command;
static uint16_t s_read_command;
static size_t s_measurement_words;
static unsigned s_transmissions;

static int s_bus;
static int s_device;

esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *config,
                             i2c_master_bus_handle_t *bus) {
  assert(config->sda_io_num == 18 && config->scl_io_num == 20);
  *bus = &s_bus;
  return ESP_OK;
}

esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus,
                                    const i2c_device_config_t *config,
                                    i2c_master_dev_handle_t *device) {
  assert(bus == &s_bus);
  assert(config->device_address == 0x6b && config->scl_speed_hz == 100000);
  *device = &s_device;
  return ESP_OK;
}

esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t device) {
  assert(device == &s_device);
  return ESP_OK;
}

esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t bus) {
  assert(bus == &s_bus);
  return ESP_OK;
}

esp_err_t i2c_master_bus_reset(i2c_master_bus_handle_t bus) {
  assert(bus == &s_bus);
  s_resets++;
  s_bus_stuck = false;
  return ESP_OK;
}

esp_err_t i2c_master_probe(i2c_master_bus_handle_t bus, uint16_t address,
                           int timeout) {
  assert(bus == &s_bus && address == 0x6b && timeout > 0);
  if (s_bus_stuck) {
    return ESP_ERR_TIMEOUT;
  }

  return s_absent ? ESP_ERR_NOT_FOUND : ESP_OK;
}

esp_err_t i2c_master_transmit(i2c_master_dev_handle_t device,
                              const uint8_t *data, size_t size, int timeout) {
  assert(device == &s_device && size == 2 && timeout > 0);
  s_transmissions++;
  uint16_t previous = s_command;
  s_command = ((uint16_t)data[0] << 8) | data[1];

  if (s_command == 0x5607) {
    assert(previous == 0x0104);
    s_cleans++;
    return s_clean_error ? ESP_FAIL : ESP_OK;
  }

  if (s_command == 0x0021) {
    s_starts++;
    if (s_start_error) {
      return ESP_FAIL;
    }
  }

  return s_absent ? ESP_FAIL : ESP_OK;
}

esp_err_t i2c_master_receive(i2c_master_dev_handle_t device, uint8_t *data,
                             size_t size, int timeout) {
  assert(device == &s_device && size % 3 == 0 && timeout > 0);
  uint8_t response[32] = {0};
  if (s_command == 0xd014) {
    assert(size == 48);
    if (s_product_nacks) {
      s_product_nacks--;
      return ESP_ERR_INVALID_RESPONSE;
    }

    memcpy(response, s_product, strlen(s_product));
  } else if (s_command == 0xd033) {
    assert(size == 48);

    memcpy(response, s_serial, strlen(s_serial));
  } else if (s_command == 0xd100) {
    assert(size == 3);
    response[0] = 2;
    response[1] = 17;
  } else if (s_command == 0x0202) {
    assert(size == 3);
    response[1] = s_ready;
  } else if (s_command == 0xd206) {
    assert(size == 6);
    response[1] = 0x20;
    response[2] = 0x08;
    response[3] = 0x10;
  } else if (s_command == 0x0316) {
    assert(size == 15);

    for (size_t i = 0; i < 5; i++) {
      response[2 * i] = s_counts[i] >> 8;
      response[2 * i + 1] = s_counts[i] & 0xff;
    }
  } else {
    assert(s_command == s_read_command);
    assert(size == s_measurement_words * 3);
    if (s_read_error) {
      return ESP_FAIL;
    }

    for (size_t i = 0; i < s_measurement_words; i++) {
      if (s_empty_sample) {
        response[i * 2] = i < 4 || i == 8 ? 0xff : 0x7f;
        response[i * 2 + 1] = 0xff;
      } else {
        response[i * 2 + 1] = 100;
      }
    }
  }

  for (size_t i = 0; i < size / 3; i++) {
    data[i * 3] = response[i * 2];
    data[i * 3 + 1] = response[i * 2 + 1];
    data[i * 3 + 2] = sen6x_crc(&response[i * 2], 2);
  }

  if (s_corrupt || (s_bad_serial && s_command == 0xd033) ||
      (s_bad_status && s_command == 0xd206) ||
      (s_bad_counts && s_command == 0x0316) ||
      (s_bad_measurement && s_command == s_read_command)) {
    data[size - 1] ^= 1;
  }

  return ESP_OK;
}

static void assert_unavailable(const sen6x_monitor_t *monitor,
                               sen6x_state_t state) {
  assert(monitor->reading.state == state);

  for (unsigned i = 0; i < SEN6X_VALUE_COUNT; i++) {
    assert(isnan(monitor->reading.sample.values[i]));
  }
}

static void test_sensor_changes(sen6x_handle_t sensor) {
  sen6x_monitor_t monitor;
  sen6x_monitor_init(&monitor);
  assert_unavailable(&monitor, SEN6X_STATE_ABSENT);

  s_absent = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 0) == ESP_ERR_NOT_FOUND);
  assert_unavailable(&monitor, SEN6X_STATE_ABSENT);

  s_absent = false;
  s_ready = false;
  s_product = "SEN66";
  s_read_command = 0x0300;
  s_measurement_words = 9;
  unsigned starts = s_starts;
  assert(sen6x_monitor_poll(&monitor, sensor, 2000000) == ESP_ERR_NOT_FINISHED);
  assert_unavailable(&monitor, SEN6X_STATE_STARTING);
  assert(monitor.reading.model == SEN6X_MODEL_66 && s_starts == starts + 1);

  s_ready = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 4000000) == ESP_OK);
  assert(monitor.reading.state == SEN6X_STATE_READY && s_starts == starts + 1);
  assert(monitor.reading.sample.values[SEN6X_CO2] == 100.0f);
  assert(monitor.reading.device_status == 0x00200810);
  assert(strcmp(monitor.reading.identity.serial, "A12345") == 0);
  assert(monitor.reading.identity.firmware == 0x0211);

  s_product_nacks = 1;
  assert(sen6x_monitor_poll(&monitor, sensor, 4500000) == ESP_OK);
  assert(!s_product_nacks && s_starts == starts + 1);
  assert(monitor.reading.state == SEN6X_STATE_READY);

  s_bad_status = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 5000000) == ESP_OK);
  assert(monitor.reading.device_status == SEN6X_STATUS_UNAVAILABLE);
  assert(monitor.reading.sample.values[SEN6X_CO2] == 100.0f);
  s_bad_status = false;

  s_absent = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 6000000) == ESP_ERR_NOT_FOUND);
  assert_unavailable(&monitor, SEN6X_STATE_ABSENT);
  assert(monitor.reading.model == SEN6X_MODEL_UNKNOWN);
  assert(monitor.reading.device_status == SEN6X_STATUS_UNAVAILABLE);
  assert(!monitor.reading.identity.serial[0] &&
         monitor.reading.identity.firmware == SEN6X_FIRMWARE_UNKNOWN);

  s_absent = false;
  s_ready = false;
  s_product = "SEN65";
  s_read_command = 0x0446;
  s_measurement_words = 8;
  assert(sen6x_monitor_poll(&monitor, sensor, 8000000) == ESP_ERR_NOT_FINISHED);
  assert_unavailable(&monitor, SEN6X_STATE_STARTING);
  s_ready = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 10000000) == ESP_OK);
  assert(monitor.reading.model == SEN6X_MODEL_65);
  assert(isnan(monitor.reading.sample.values[SEN6X_CO2]));
  assert(monitor.reading.sample.values[SEN6X_VOC_INDEX] == 10.0f);

  s_product = "SEN62";
  s_read_command = 0x04a3;
  s_measurement_words = 6;
  assert(sen6x_monitor_poll(&monitor, sensor, 12000000) == ESP_OK);
  assert(monitor.reading.model == SEN6X_MODEL_62 && s_starts == starts + 3);
  assert(isnan(monitor.reading.sample.values[SEN6X_VOC_INDEX]));
  assert(isnan(monitor.reading.sample.values[SEN6X_CO2]));

  s_ready = false;
  assert(sen6x_monitor_poll(&monitor, sensor, 14000000) ==
         ESP_ERR_NOT_FINISHED);
  assert(s_starts == starts + 3);
  assert(sen6x_monitor_poll(&monitor, sensor, 22000000) == ESP_ERR_TIMEOUT);
  assert_unavailable(&monitor, SEN6X_STATE_ERROR);
  assert(sen6x_monitor_poll(&monitor, sensor, 24000000) ==
         ESP_ERR_NOT_FINISHED);
  assert_unavailable(&monitor, SEN6X_STATE_STARTING);
  s_ready = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 26000000) == ESP_OK);

  s_corrupt = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 27000000) == ESP_ERR_INVALID_CRC);
  assert_unavailable(&monitor, SEN6X_STATE_ERROR);
  s_corrupt = false;
  assert(sen6x_monitor_poll(&monitor, sensor, 28000000) == ESP_OK);

  s_product = "SEN60";
  assert(sen6x_monitor_poll(&monitor, sensor, 29000000) ==
         ESP_ERR_NOT_SUPPORTED);
  assert_unavailable(&monitor, SEN6X_STATE_UNSUPPORTED);

  s_product = "SEN66";
  s_read_command = 0x0300;
  s_measurement_words = 9;

  s_start_error = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 30000000) == ESP_FAIL);
  assert_unavailable(&monitor, SEN6X_STATE_ERROR);
  s_start_error = false;
  assert(sen6x_monitor_poll(&monitor, sensor, 32000000) == ESP_OK);

  s_read_error = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 34000000) == ESP_FAIL);
  assert_unavailable(&monitor, SEN6X_STATE_ERROR);
  s_read_error = false;
  assert(sen6x_monitor_poll(&monitor, sensor, 36000000) == ESP_OK);
  assert(monitor.reading.state == SEN6X_STATE_READY);
  starts = s_starts;

  s_bad_measurement = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 38000000) == ESP_ERR_INVALID_CRC);
  assert(monitor.reading.state == SEN6X_STATE_READY);
  s_bad_measurement = false;
  assert(sen6x_monitor_poll(&monitor, sensor, 40000000) == ESP_OK);
  assert(s_starts == starts);

  s_bad_measurement = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 50000000) == ESP_ERR_INVALID_CRC);
  assert_unavailable(&monitor, SEN6X_STATE_ERROR);
  s_bad_measurement = false;
  assert(sen6x_monitor_poll(&monitor, sensor, 52000000) == ESP_OK);
  assert(s_starts == starts + 1);
  assert(s_resets == 0);

  s_bus_stuck = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 54000000) == ESP_OK);
  assert(s_resets == 1 && s_starts == starts + 1);

  s_empty_sample = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 56000000) ==
         ESP_ERR_NOT_FINISHED);
  assert(monitor.reading.sample.values[SEN6X_CO2] == 100.0f);
  assert(sen6x_monitor_poll(&monitor, sensor, 64000000) == ESP_ERR_TIMEOUT);
  assert_unavailable(&monitor, SEN6X_STATE_ERROR);
  s_empty_sample = false;

  s_product_nacks = 2;
  assert(sen6x_monitor_poll(&monitor, sensor, 65000000) ==
         ESP_ERR_INVALID_RESPONSE);
  assert_unavailable(&monitor, SEN6X_STATE_ERROR);
  assert(!s_product_nacks);

  s_ready = 2;
  assert(sen6x_monitor_poll(&monitor, sensor, 66000000) ==
         ESP_ERR_INVALID_RESPONSE);
  assert_unavailable(&monitor, SEN6X_STATE_ERROR);
}

static void test_co2_conditioning(sen6x_handle_t sensor) {
  sen6x_monitor_t monitor;
  sen6x_monitor_init(&monitor);
  s_now = 2000000;
  s_product = "SEN63C";
  s_read_command = 0x0471;
  s_measurement_words = 7;
  s_ready = 1;
  unsigned starts = s_starts;
  assert(sen6x_monitor_poll(&monitor, sensor, 0) == ESP_OK);

  s_read_error = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 2000000) == ESP_FAIL);
  s_read_error = false;
  assert(sen6x_monitor_poll(&monitor, sensor, 24000000) ==
         ESP_ERR_NOT_FINISHED);
  assert_unavailable(&monitor, SEN6X_STATE_STARTING);
  assert(s_starts == starts + 1);

  s_now = 28000000;
  assert(sen6x_monitor_poll(&monitor, sensor, 26000000) == ESP_OK);
  assert(s_starts == starts + 2);

  monitor.clean_requested = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 30000000) == ESP_OK);
  assert(s_cleans == 0);

  s_now = 53500000;
  assert(sen6x_monitor_poll(&monitor, sensor, 52000000) ==
         ESP_ERR_NOT_FINISHED);
  assert_unavailable(&monitor, SEN6X_STATE_CLEANING);
  assert(s_cleans == 1);
  unsigned transmissions = s_transmissions;
  assert(sen6x_monitor_poll(&monitor, sensor, 63499999) ==
         ESP_ERR_NOT_FINISHED);
  assert(s_transmissions == transmissions);

  s_now = 65000000;
  assert(sen6x_monitor_poll(&monitor, sensor, 63500000) == ESP_OK);
  assert(s_starts == starts + 3 && s_cleans == 1);

  monitor.clean_requested = true;
  s_clean_error = true;
  assert(sen6x_monitor_poll(&monitor, sensor, 90000000) == ESP_FAIL);
  assert_unavailable(&monitor, SEN6X_STATE_ERROR);
  assert(!monitor.clean_requested && s_cleans == 2);
}

static void test_scheduled_cleaning(sen6x_handle_t sensor) {
  const int64_t day = 86400000000LL;
  sen6x_monitor_t monitor;
  sen6x_monitor_init(&monitor);
  s_product = "SEN62";
  s_read_command = 0x04a3;
  s_measurement_words = 6;
  s_clean_error = false;
  s_now = 0;
  unsigned cleans = s_cleans;
  assert(sen6x_monitor_poll(&monitor, sensor, 0) == ESP_OK);
  assert(sen6x_monitor_poll(&monitor, sensor, day) == ESP_OK);

  monitor.clean_interval_days = 2;
  assert(sen6x_monitor_poll(&monitor, sensor, 2 * day - 1) == ESP_OK);
  assert(s_cleans == cleans);

  s_now = 2 * day;
  assert(sen6x_monitor_poll(&monitor, sensor, s_now) == ESP_ERR_NOT_FINISHED);
  assert_unavailable(&monitor, SEN6X_STATE_CLEANING);

  s_now += 10000000;
  assert(sen6x_monitor_poll(&monitor, sensor, s_now) == ESP_OK);
  assert(sen6x_monitor_poll(&monitor, sensor, s_now + day) == ESP_OK);
  assert(s_cleans == cleans + 1);
}

static void test_particle_status(void) {
  sen6x_reading_t reading = {.state = SEN6X_STATE_READY};
  assert(sen6x_particle_status(&reading) == SEN6X_PARTICLES_COMPLETE);

  reading.device_status = 1u << 7;
  assert(sen6x_particle_status(&reading) == SEN6X_PARTICLES_COMPLETE);

  reading.device_status = 1u << 11;
  assert(sen6x_particle_status(&reading) == SEN6X_PARTICLES_FAULT_LATCHED);
  reading.device_status |= 1u << 21;
  assert(sen6x_particle_status(&reading) == SEN6X_PARTICLES_FAN_WARNING);

  reading.device_status = SEN6X_STATUS_UNAVAILABLE;
  assert(sen6x_particle_status(&reading) == SEN6X_PARTICLES_STATUS_UNKNOWN);

  reading.sample.values[SEN6X_PARTICLES_05_1] = NAN;
  assert(sen6x_particle_status(&reading) == SEN6X_PARTICLES_PARTIAL);
  sen6x_sample_clear(&reading.sample);
  assert(sen6x_particle_status(&reading) == SEN6X_PARTICLES_UNAVAILABLE);
}

int main(void) {
  const sen6x_config_t config = {.sda_gpio = 18, .scl_gpio = 20};
  sen6x_handle_t sensor;
  sen6x_sample_t sample;
  sen6x_model_t model;

  assert(sen6x_create(&config, &sensor) == ESP_OK);
  assert(sen6x_start(sensor) == ESP_ERR_INVALID_STATE);
  assert(sen6x_read(sensor, &sample) == ESP_ERR_INVALID_STATE);
  assert(s_transmissions == 0);

  const char *names[] = {"SEN62", "SEN63C", "SEN65",
                         "SEN66", "SEN68",  "SEN69C"};
  const uint16_t commands[] = {0x04a3, 0x0471, 0x0446, 0x0300, 0x0467, 0x04b5};
  const size_t counts[] = {6, 7, 8, 9, 9, 10};
  for (unsigned i = 0; i < SEN6X_MODEL_COUNT; i++) {
    s_product = names[i];
    s_read_command = commands[i];
    s_measurement_words = counts[i];
    assert(sen6x_detect(sensor, &model) == ESP_OK);
    assert(model == (sen6x_model_t)i);
    assert(s_command == 0xd014);
    assert(sen6x_start(sensor) == ESP_OK);
    assert(s_command == 0x0021);
    assert(sen6x_read(sensor, &sample) == ESP_OK);
    assert(sample.values[SEN6X_PARTICLES_03_05] == 30.1f);
    assert(sample.values[SEN6X_PARTICLES_05_1] == 4.4f);
    assert(sample.values[SEN6X_PARTICLES_1_25] == 0.8f);
    assert(sample.values[SEN6X_PARTICLES_25_4] == 0.0f);
    assert(sample.values[SEN6X_PARTICLES_4_10] == 0.1f);
    assert(sample.values[SEN6X_PM2_5] == 10.0f);
    assert(sample.values[SEN6X_TEMPERATURE] == 0.5f);
  }

  sen6x_identity_t identity;
  s_bad_serial = true;
  sen6x_read_identity(sensor, &identity);
  assert(!identity.serial[0] && identity.firmware == 0x0211);
  s_bad_serial = false;
  s_serial = "01234567890123456789012345678901";
  sen6x_read_identity(sensor, &identity);
  assert(!identity.serial[0]);
  s_serial = "A12345";

  s_counts[1] = UINT16_MAX;
  s_counts[3] = 352;
  assert(sen6x_read(sensor, &sample) == ESP_OK);
  assert(sample.values[SEN6X_PARTICLES_03_05] == 30.1f);
  assert(isnan(sample.values[SEN6X_PARTICLES_05_1]));
  assert(isnan(sample.values[SEN6X_PARTICLES_1_25]));
  assert(isnan(sample.values[SEN6X_PARTICLES_25_4]));
  assert(sample.values[SEN6X_PARTICLES_4_10] == 0.2f);

  s_bad_counts = true;
  assert(sen6x_read(sensor, &sample) == ESP_OK);
  assert(sample.values[SEN6X_PM2_5] == 10.0f);

  for (unsigned i = SEN6X_PARTICLES_03_05; i < SEN6X_VALUE_COUNT; i++) {
    assert(isnan(sample.values[i]));
  }

  s_bad_counts = false;

  s_corrupt = true;
  assert(sen6x_detect(sensor, &model) == ESP_ERR_INVALID_CRC);
  assert(model == SEN6X_MODEL_UNKNOWN);
  assert(sen6x_read(sensor, &sample) == ESP_ERR_INVALID_STATE);
  s_corrupt = false;

  s_product = "SEN60";
  assert(sen6x_detect(sensor, &model) == ESP_ERR_NOT_SUPPORTED);
  assert(model == SEN6X_MODEL_UNKNOWN);
  assert(sen6x_start(sensor) == ESP_ERR_INVALID_STATE);

  s_absent = true;
  assert(sen6x_detect(sensor, &model) == ESP_ERR_NOT_FOUND);
  assert(model == SEN6X_MODEL_UNKNOWN);

  s_absent = false;
  s_product = "SEN66";
  assert(sen6x_detect(sensor, &model) == ESP_OK && model == SEN6X_MODEL_66);
  assert(sen6x_detect(NULL, &model) == ESP_ERR_INVALID_ARG);
  assert(sen6x_detect(sensor, NULL) == ESP_ERR_INVALID_ARG);

  test_particle_status();
  test_sensor_changes(sensor);
  test_co2_conditioning(sensor);
  test_scheduled_cleaning(sensor);

  sen6x_delete(sensor);
  puts("SEN6x driver detection tests passed");
  return 0;
}
