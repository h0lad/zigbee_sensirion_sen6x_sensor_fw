#include <stdio.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "serial_console.h"
#include "serial_protocol.h"
#include "zigbee_router.h"

static QueueHandle_t s_latest;

void serial_console_update(const sen6x_monitor_t *monitor, esp_err_t result) {
  static uint32_t poll;
  serial_snapshot_t snapshot = {
      .reading = monitor->reading,
      .sample_us = monitor->last_sample_us,
      .poll = ++poll,
      .result = result,
  };
  zigbee_router_reporting(snapshot.reporting);
  xQueueOverwrite(s_latest, &snapshot);
}

static void write_response_line(const char *response) {
  printf("\n%s\n", response);
  fflush(stdout);
}

static void console_task(void *arg) {
  static serial_protocol_t protocol;
  unsigned char input[64];

  while (true) {
    ssize_t count = read(STDIN_FILENO, input, sizeof(input));
    if (count <= 0) {
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }

    serial_snapshot_t snapshot;
    bool received = xQueuePeek(s_latest, &snapshot, 0) == pdTRUE;

    for (ssize_t i = 0; i < count; i++) {
      const char *response =
          serial_process_byte(&protocol, input[i], received ? &snapshot : NULL);
      if (response) {
        write_response_line(response);
      }
    }

    vTaskDelay(1);
  }
}

esp_err_t serial_console_start(void) {
  s_latest = xQueueCreate(1, sizeof(serial_snapshot_t));
  if (!s_latest) {
    return ESP_ERR_NO_MEM;
  }

  return xTaskCreate(console_task, "usb_console", 6144, NULL, 3, NULL) == pdPASS
             ? ESP_OK
             : ESP_ERR_NO_MEM;
}
