#pragma once

#include "sen6x_monitor.h"

esp_err_t serial_console_start(void);
void serial_console_update(const sen6x_monitor_t *monitor, esp_err_t result);
