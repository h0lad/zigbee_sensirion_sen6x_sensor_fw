#pragma once

#include "sen6x_protocol.h"

#define REPORT_FIRST SEN6X_HUMIDITY
#define REPORT_COUNT (SEN6X_VALUE_COUNT - REPORT_FIRST)
#define REPORT_MAX_MINUTES 120
#define REPORT_WINDOWS_PER_MINUTE 6

typedef enum {
  REPORT_CYCLIC,
  REPORT_ADAPTIVE_LEARNING,
  REPORT_ADAPTIVE,
} report_mode_t;

typedef struct {
  bool adaptive;
  uint16_t minimum_s;
  uint16_t maximum_s;
  uint16_t learning_minutes;
} report_config_t;

typedef struct {
  float current;
  float noise;
  float threshold;
  float last;
  uint32_t sent_s;
  bool sent;
} report_stats_t;

typedef struct {
  report_stats_t stats;
  float differences[REPORT_MAX_MINUTES * REPORT_WINDOWS_PER_MINUTE];
  float samples[10];
  float previous;
  uint32_t window;
  unsigned history;
  unsigned count;
  int confirmations;
  bool pending;
  uint32_t failed_s;
  unsigned retry_s;
} report_channel_t;

report_mode_t reporting_mode(const report_config_t *config, uint32_t elapsed_s);
float reporting_update(report_channel_t *channel, sen6x_value_t field,
                       const report_config_t *config, report_mode_t mode,
                       uint32_t now_s, float value, bool force, bool *send);
void reporting_failed(report_channel_t *channel, uint32_t now_s);
void reporting_sent(report_channel_t *channel, uint32_t now_s, float value);
