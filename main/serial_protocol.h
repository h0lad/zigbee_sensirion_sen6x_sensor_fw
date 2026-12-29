#pragma once

#include "reporting.h"
#include "sen6x_monitor.h"

typedef struct {
  sen6x_reading_t reading;
  report_stats_t reporting[REPORT_COUNT];
  int64_t sample_us;
  uint32_t poll;
  esp_err_t result;
} serial_snapshot_t;

typedef struct {
  char line[96];
  size_t used;
  bool invalid;
  char response[2048];
} serial_protocol_t;

const char *serial_process_byte(serial_protocol_t *protocol, unsigned char byte,
                                const serial_snapshot_t *snapshot);
