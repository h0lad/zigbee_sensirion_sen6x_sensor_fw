#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "firmware_version.h"
#include "pairing_button.h"
#include "sen6x_monitor.h"
#include "serial_console.h"
#include "zigbee_ota.h"
#include "zigbee_router.h"

static const char *TAG = "sen6x_router";

static zigbee_measurement_t s_measurements[SEN6X_VALUE_COUNT] = {
    [SEN6X_TEMPERATURE] = {ZIGBEE_TEMPERATURE},
    [SEN6X_HUMIDITY] = {ZIGBEE_HUMIDITY},
    [SEN6X_CO2] = {ZIGBEE_CO2},
    [SEN6X_VOC_INDEX] = {ZIGBEE_ANALOG, 5, "VOC index"},
    [SEN6X_NOX_INDEX] = {ZIGBEE_ANALOG, 6, "NOx index"},
    [SEN6X_FORMALDEHYDE] = {ZIGBEE_ANALOG, 7, "Formaldehyde ppb"},

    [SEN6X_PARTICLES_03_05] = {ZIGBEE_ANALOG, 8, "0.3-0.5 um particles/cm3"},
    [SEN6X_PARTICLES_05_1] = {ZIGBEE_ANALOG, 9, "0.5-1 um particles/cm3"},
    [SEN6X_PARTICLES_1_25] = {ZIGBEE_ANALOG, 10, "1-2.5 um particles/cm3"},
    [SEN6X_PARTICLES_25_4] = {ZIGBEE_ANALOG, 11, "2.5-4 um particles/cm3"},
    [SEN6X_PARTICLES_4_10] = {ZIGBEE_ANALOG, 12, "4-10 um particles/cm3"},
};

static const zigbee_sensor_profile_t s_profile = {
    .manufacturer = "DIY-SEN6",
    .model = "SEN6x-Router",
    .measurements = &s_measurements[SEN6X_FIRST_ZIGBEE_VALUE],
    .count = REPORT_COUNT,
    .interval_s = CONFIG_SEN6X_REPORT_INTERVAL,
};

static esp_err_t board_init(void) {
  const int pins[] = {
      CONFIG_SEN6X_SDA_GPIO,
      CONFIG_SEN6X_SCL_GPIO,
      CONFIG_PAIRING_BUTTON_GPIO,
      CONFIG_PAIRING_BUTTON_GROUND_GPIO,
  };

  for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
    if (pins[i] < 0) {
      continue;
    }

    ESP_RETURN_ON_FALSE(GPIO_IS_VALID_OUTPUT_GPIO(pins[i]), ESP_ERR_INVALID_ARG,
                        TAG, "Invalid GPIO%d", pins[i]);
    ESP_RETURN_ON_FALSE(pins[i] != 12 && pins[i] != 13, ESP_ERR_INVALID_ARG,
                        TAG, "GPIO%d reserved for USB", pins[i]);
    for (unsigned j = 0; j < i; j++) {
      ESP_RETURN_ON_FALSE(pins[i] != pins[j], ESP_ERR_INVALID_ARG, TAG,
                          "GPIO%d assigned twice", pins[i]);
    }
#if CONFIG_BOARD_XIAO_RF_SWITCH
    ESP_RETURN_ON_FALSE(pins[i] != 3 && pins[i] != 14, ESP_ERR_INVALID_ARG, TAG,
                        "GPIO%d reserved for RF", pins[i]);
#endif
  }

#if CONFIG_BOARD_XIAO_RF_SWITCH
  unsigned antenna_level = 0;
#if CONFIG_BOARD_EXTERNAL_ANTENNA
  antenna_level = 1;
#endif
  ESP_RETURN_ON_ERROR(gpio_set_level(GPIO_NUM_3, 0), TAG,
                      "RF enable level failed");
  ESP_RETURN_ON_ERROR(gpio_set_level(GPIO_NUM_14, antenna_level), TAG,
                      "Antenna level failed");

  gpio_config_t radio = {
      .pin_bit_mask = (1ULL << GPIO_NUM_3) | (1ULL << GPIO_NUM_14),
      .mode = GPIO_MODE_OUTPUT,
      .intr_type = GPIO_INTR_DISABLE,
  };

  ESP_RETURN_ON_ERROR(gpio_config(&radio), TAG,
                      "RF switch initialization failed");
#endif
  return ESP_OK;
}

static void sensor_task(void *arg) {
  const sen6x_config_t config = {
      .sda_gpio = CONFIG_SEN6X_SDA_GPIO,
      .scl_gpio = CONFIG_SEN6X_SCL_GPIO,
  };

  sen6x_handle_t sensor = NULL;
  sen6x_monitor_t monitor;
  sen6x_monitor_init(&monitor);
  sen6x_state_t last_state = SEN6X_STATE_COUNT;
  const sen6x_reading_t *reading = &monitor.reading;

  TickType_t wake = xTaskGetTickCount();
  while (true) {
    TickType_t period = pdMS_TO_TICKS(zigbee_router_adaptive() ? 1000 : 2000);
    if (xTaskDelayUntil(&wake, period) == pdFALSE) {
      wake = xTaskGetTickCount();
    }
    int64_t now = esp_timer_get_time();

    esp_err_t err = sensor ? ESP_OK : sen6x_create(&config, &sensor);
    if (err == ESP_OK) {
      if (zigbee_router_poll_settings(&monitor.clean_interval_days) &&
          reading->state == SEN6X_STATE_READY) {
        monitor.clean_requested = true;
      }

      err = sen6x_monitor_poll(&monitor, sensor, now);
    } else {
      monitor.reading.state = SEN6X_STATE_ERROR;
    }

    const sen6x_model_info_t *info = sen6x_model_info(reading->model);
    if (reading->state != last_state) {
      ESP_LOGI(TAG, "Sensor %s, state %u, result %s",
               info ? info->name : "unknown", reading->state,
               esp_err_to_name(err));
      last_state = reading->state;
    }

    serial_console_update(&monitor, err);
    zigbee_router_publish(reading, err == ESP_OK);
  }
}

void app_main(void) {
  ESP_LOGI(TAG, "Firmware %s", FIRMWARE_VERSION);
  ESP_ERROR_CHECK(zigbee_ota_init());
  ESP_ERROR_CHECK(board_init());
  ESP_ERROR_CHECK(nvs_flash_init());

  ESP_ERROR_CHECK(zigbee_router_start(&s_profile));
  ESP_ERROR_CHECK(pairing_button_start());
  ESP_ERROR_CHECK(serial_console_start());
  ESP_ERROR_CHECK(
      xTaskCreate(sensor_task, "sen6x_sensor", 4096, NULL, 4, NULL) == pdPASS
          ? ESP_OK
          : ESP_ERR_NO_MEM);
}
