#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "pairing_button.h"
#include "zigbee_router.h"

#define BUTTON_POLL_MS 20
#define BUTTON_DEBOUNCE_US 40000
#define BUTTON_RESET_US 5000000

static const char *TAG = "pairing_button";

static void pairing_button_task(void *arg)
{
    bool previous = false;
    bool pressed = false;
    bool reset_sent = false;
    bool armed = gpio_get_level(CONFIG_PAIRING_BUTTON_GPIO) != 0;
    int64_t changed_at = esp_timer_get_time();
    int64_t pressed_at = 0;

    while (true) {
        bool current = gpio_get_level(CONFIG_PAIRING_BUTTON_GPIO) == 0;
        int64_t now = esp_timer_get_time();

        if (current != previous) {
            previous = current;
            changed_at = now;
        }
        if (now - changed_at >= BUTTON_DEBOUNCE_US && current != pressed) {
            pressed = current;
            if (pressed) {
                pressed_at = now;
                reset_sent = false;
            } else {
                if (armed && !reset_sent && zigbee_router_is_ready()) {
                    zigbee_router_pair();
                }
                armed = true;
            }
        }
        if (armed && pressed && !reset_sent && now - pressed_at >= BUTTON_RESET_US && zigbee_router_is_ready()) {
            reset_sent = true;
            zigbee_router_reset();
        }
        vTaskDelay(pdMS_TO_TICKS(BUTTON_POLL_MS));
    }
}

esp_err_t pairing_button_start(void)
{
    gpio_config_t input = {
        .pin_bit_mask = 1ULL << CONFIG_PAIRING_BUTTON_GPIO,
                             .mode = GPIO_MODE_INPUT,
                             .pull_up_en = GPIO_PULLUP_ENABLE,
                             .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&input), TAG, "Button input initialization failed");

#if CONFIG_PAIRING_BUTTON_GROUND_GPIO >= 0
    ESP_RETURN_ON_ERROR(gpio_set_level(CONFIG_PAIRING_BUTTON_GROUND_GPIO, 0), TAG, "Button ground level failed");
    gpio_config_t ground = {
        .pin_bit_mask = 1ULL << CONFIG_PAIRING_BUTTON_GROUND_GPIO,
                             .mode = GPIO_MODE_OUTPUT_OD,
                             .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&ground), TAG, "Button ground initialization failed");
#endif

    ESP_RETURN_ON_FALSE(xTaskCreate(pairing_button_task, "pairing_button", 3072, NULL, 3, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "Button task creation failed");
    return ESP_OK;
}
