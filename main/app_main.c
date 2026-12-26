#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "pairing_button.h"
#include "sen6x_monitor.h"
#include "zigbee_router.h"
#include "zigbee_ota.h"

static const char *TAG = "sen6x_router";

static esp_err_t board_init(void)
{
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
        ESP_RETURN_ON_FALSE(GPIO_IS_VALID_OUTPUT_GPIO(pins[i]), ESP_ERR_INVALID_ARG, TAG, "Invalid GPIO%d", pins[i]);
        ESP_RETURN_ON_FALSE(pins[i] != 12 && pins[i] != 13, ESP_ERR_INVALID_ARG, TAG, "GPIO%d reserved for USB", pins[i]);
        for (unsigned j = 0; j < i; j++) {
            ESP_RETURN_ON_FALSE(pins[i] != pins[j], ESP_ERR_INVALID_ARG, TAG, "GPIO%d assigned twice", pins[i]);
        }
#if CONFIG_BOARD_XIAO_RF_SWITCH
        ESP_RETURN_ON_FALSE(pins[i] != 3 && pins[i] != 14, ESP_ERR_INVALID_ARG, TAG, "GPIO%d reserved for RF", pins[i]);
#endif
    }

#if CONFIG_BOARD_XIAO_RF_SWITCH
    unsigned antenna_level = 0;
#if CONFIG_BOARD_EXTERNAL_ANTENNA
    antenna_level = 1;
#endif
    ESP_RETURN_ON_ERROR(gpio_set_level(GPIO_NUM_3, 0), TAG, "RF enable level failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(GPIO_NUM_14, antenna_level), TAG, "Antenna level failed");
    gpio_config_t radio = {
        .pin_bit_mask = (1ULL << GPIO_NUM_3) | (1ULL << GPIO_NUM_14),
        .mode = GPIO_MODE_OUTPUT,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&radio), TAG, "RF switch initialization failed");
#endif
    return ESP_OK;
}

static void sensor_task(void *arg)
{
    const sen6x_config_t config = {
        .sda_gpio = CONFIG_SEN6X_SDA_GPIO,
        .scl_gpio = CONFIG_SEN6X_SCL_GPIO,
    };
    sen6x_handle_t sensor = NULL;
    sen6x_monitor_t monitor;
    sen6x_monitor_init(&monitor);
    sen6x_state_t published_state = SEN6X_STATE_COUNT;
    sen6x_model_t published_model = SEN6X_MODEL_UNKNOWN;
    int64_t published_at = 0;

    vTaskDelay(pdMS_TO_TICKS(2000));
    while (true) {
        if (zigbee_router_is_ready()) {
            zigbee_ota_confirm_running();
        }
        esp_err_t err = ESP_OK;
        if (sensor == NULL) {
            err = sen6x_create(&config, &sensor);
        }
        int64_t now = esp_timer_get_time();
        if (err == ESP_OK) {
            err = sen6x_monitor_poll(&monitor, sensor, now);
        } else {
            monitor.reading.state = SEN6X_STATE_ERROR;
        }
        bool changed = published_state != monitor.reading.state || published_model != monitor.reading.model;
        bool due = now - published_at >= (int64_t)CONFIG_SEN6X_REPORT_INTERVAL * 1000000;
        bool refresh = zigbee_router_needs_refresh();
        if ((changed || refresh || due) && zigbee_router_publish(&monitor.reading, changed || refresh)) {
            if (changed) {
                const sen6x_model_info_t *info = sen6x_model_info(monitor.reading.model);
                ESP_LOGI(TAG, "Sensor %s, state %u, result %s", info != NULL ? info->name : "unknown",
                         monitor.reading.state, esp_err_to_name(err));
            }
            published_state = monitor.reading.state;
            published_model = monitor.reading.model;
            published_at = now;
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(zigbee_ota_init());
    ESP_ERROR_CHECK(board_init());
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(zigbee_router_start());
    ESP_ERROR_CHECK(pairing_button_start());
    ESP_ERROR_CHECK(xTaskCreate(sensor_task, "sen6x_sensor", 4096, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
