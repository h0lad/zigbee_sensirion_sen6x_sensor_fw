#pragma once

#include "sen6x_monitor.h"

typedef struct {
  sen6x_reading_t reading;
  int64_t sample_us;
  uint32_t poll;
  esp_err_t result;
} serial_snapshot_t;

typedef struct {
  char line[96];
  size_t used;
  bool invalid;
  char response[1280];
} serial_protocol_t;

const char *serial_process_byte(serial_protocol_t *protocol, unsigned char byte,
                                const serial_snapshot_t *snapshot);
