#pragma once

#include "sen6x_protocol.h"

#define REPORT_FIRST SEN6X_HUMIDITY
#define REPORT_COUNT (SEN6X_VALUE_COUNT - REPORT_FIRST)
#define REPORT_LEARNING_MINUTES 1440
#define REPORT_LEARNING_SECONDS (REPORT_LEARNING_MINUTES * 60u)
#define REPORT_DEFAULT_MAXIMUM_S 1800
#define REPORT_HISTORY_BUCKETS 48

typedef enum {
  REPORT_CYCLIC,
  REPORT_ADAPTIVE_LEARNING,
  REPORT_ADAPTIVE,
} report_mode_t;

typedef struct {
  bool adaptive;
  uint16_t interval_s;
  uint16_t maximum_s;
} report_config_t;

typedef struct {
  float current;
  float noise;
  float threshold;
  float last;
  uint32_t sent_s;
  bool sent;
} report_stats_t;

#define REPORT_SCALES 3
#define REPORT_RING 360
#define REPORT_BLOCKS 288

typedef struct {
  float history[REPORT_BLOCKS];
  float peak, typical;
  unsigned valid;
} report_scale_t;

typedef struct {
  report_scale_t scale[REPORT_SCALES];
  float ring[REPORT_RING];
  uint32_t block;
  unsigned head, used, next, filled, quiet;
  bool active;
} report_detector_t;

typedef struct {
  report_detector_t detector;
  report_stats_t stats;
  // Hierarchical robust noise profile: seconds -> minutes -> half hours.
  float samples[60];
  float minute_noise[30];
  float noise_history[REPORT_HISTORY_BUCKETS];
  float recent[3];
  float local_noise[5];
  float noise_ratio;
  float smoothed;
  uint32_t sample_s;
  uint32_t minute;
  uint32_t bucket;
  unsigned count;
  unsigned minutes;
  unsigned recent_count;
  unsigned local_minutes;
  unsigned local_next;
  bool observed;
  bool pending;
  uint32_t failed_s;
  unsigned retry_s;
} report_channel_t;

report_mode_t reporting_mode(const report_config_t *config, uint32_t elapsed_s);
float reporting_update(report_channel_t *channel, sen6x_value_t field,
                       const report_config_t *config, report_mode_t mode,
                       uint32_t now_s, float value, bool force, bool *send);
void reporting_snapshot(report_channel_t *channels, uint32_t now_s,
                        const float *values, bool *send);
void reporting_failed(report_channel_t *channel, uint32_t now_s);
void reporting_sent(report_channel_t *channel, uint32_t now_s, float value);

// Advance only on fresh sensor samples; outages do not finish training.
typedef struct {
  uint32_t last_s;
  uint32_t elapsed_s;
  bool started;
} report_learning_t;
void reporting_learn(report_learning_t *learning, uint32_t now_s);
