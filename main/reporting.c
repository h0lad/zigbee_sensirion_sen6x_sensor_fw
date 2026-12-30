#include "reporting.h"

#include <math.h>
#include <stdlib.h>

typedef struct {
  float minimum;
  float relative;
  float fixed;
} sensitivity_t;

static const sensitivity_t sensitivity[SEN6X_VALUE_COUNT] = {
    [SEN6X_HUMIDITY] = {2, 0, 2},
    [SEN6X_TEMPERATURE] = {0.3f, 0, 0.3f},
    [SEN6X_VOC_INDEX] = {5, 0.05f, 1},
    [SEN6X_NOX_INDEX] = {5, 0.05f, 1},
    [SEN6X_CO2] = {30, 0.03f, 50},
    [SEN6X_FORMALDEHYDE] = {1, 0.05f, 1},
    [SEN6X_PARTICLES_03_05] = {0.5f, 0.1f, 0.1f},
    [SEN6X_PARTICLES_05_1] = {0.2f, 0.1f, 0.1f},
    [SEN6X_PARTICLES_1_25] = {0.1f, 0.1f, 0.1f},
    [SEN6X_PARTICLES_25_4] = {0.1f, 0.1f, 0.1f},
    [SEN6X_PARTICLES_4_10] = {0.1f, 0.1f, 0.1f},
};

static int compare(const void *a, const void *b) {
  float x = *(const float *)a;
  float y = *(const float *)b;
  return (x > y) - (x < y);
}

static float median(float *values, unsigned count) {
  qsort(values, count, sizeof(float), compare);
  return (values[(count - 1) / 2] + values[count / 2]) * 0.5f;
}

// Each scale learns from completed blocks only. Invalid blocks age out in
// wall time, so an outage never contributes a zero peak.
static void finish_blocks(report_detector_t *d, uint32_t block) {
  unsigned elapsed = block - d->block;
  if (elapsed >= REPORT_BLOCKS) {
    d->filled = 0;
    d->next = 0;
  } else {
    for (unsigned j = 0; j < elapsed; j++) {
      for (unsigned i = 0; i < REPORT_SCALES; i++) {
        report_scale_t *s = &d->scale[i];
        s->history[d->next] = !j && s->valid >= 225 ? s->peak : NAN;
      }
      d->next = (d->next + 1) % REPORT_BLOCKS;
      if (d->filled < REPORT_BLOCKS)
        d->filled++;
    }
  }
  d->block = block;
  for (unsigned i = 0; i < REPORT_SCALES; i++) {
    report_scale_t *s = &d->scale[i];
    float daily[REPORT_BLOCKS], local[7];
    unsigned n = 0, m = 0;
    for (unsigned j = 0; j < d->filled; j++) {
      unsigned index = (d->next + REPORT_BLOCKS - 1 - j) % REPORT_BLOCKS;
      float v = s->history[index];
      if (isfinite(v)) {
        daily[n++] = v;
        if (j < 7)
          local[m++] = v;
      }
    }
    s->typical = n ? median(daily, n) : NAN;
    if (m >= 4) {
      float recent = median(local, m);
      s->typical = fminf(recent * 1.15f, fmaxf(recent / 1.15f, s->typical));
    }
    s->peak = 0;
    s->valid = 0;
  }
}

static void interrupt_detector(report_detector_t *d) {
  d->used = d->quiet = 0;
  d->active = false;
}

// Recompute short bounded sums to avoid accumulated round-off over months.
// Only fresh samples enter the ring, regardless of radio delivery.
static void detect(report_channel_t *c, sen6x_value_t field, uint32_t now,
                   bool adaptive) {
  static const unsigned widths[REPORT_SCALES] = {3, 30, 180};
  report_detector_t *d = &c->detector;
  uint32_t block = now / 300;
  if (block != d->block)
    finish_blocks(d, block);
  if (c->recent_count < 3)
    return;
  d->ring[d->head] = c->stats.current;
  d->head = (d->head + 1) % REPORT_RING;
  if (d->used < REPORT_RING)
    d->used++;
  float score = 0;
  for (unsigned i = 0; i < REPORT_SCALES; i++) {
    unsigned w = widths[i];
    if (d->used < 2 * w)
      continue;
    report_scale_t *s = &d->scale[i];
    float diff = 0;
    for (unsigned j = 0; j < w; j++) {
      unsigned k = d->head + REPORT_RING - 1 - j;
      diff += d->ring[k % REPORT_RING] - d->ring[(k - w) % REPORT_RING];
    }
    float contrast = fabsf(diff) / w;
    s->peak = fmaxf(s->peak, contrast);
    s->valid++;
    if (!adaptive)
      continue;
    // Before a usable block exists, require a meaningful absolute change.
    float limit = sensitivity[field].minimum;
    if (d->filled && isfinite(s->typical)) {
      float resolution = field == SEN6X_TEMPERATURE ? 0.005f
                         : field == SEN6X_HUMIDITY  ? 0.01f
                         : field == SEN6X_CO2       ? 1.f
                                                    : 0.1f;
      limit = 2.7f * fmaxf(resolution, s->typical);
    }
    score = fmaxf(score, contrast / limit);
  }
  if (!adaptive)
    return;
  if (score >= 1)
    d->active = true;
  if (score >= 0.6f)
    d->quiet = 0;
  else if (d->active && ++d->quiet >= 15)
    d->active = false;
}

static float mad(float *values, unsigned count) {
  float center = median(values, count);
  for (unsigned i = 0; i < count; i++) {
    values[i] = fabsf(values[i] - center);
  }
  return 1.4826f * median(values, count);
}

static float noise_scale(sen6x_value_t field, float level) {
  const sensitivity_t *limit = &sensitivity[field];
  // Fractional variation for concentration channels. Temperature uses an
  // absolute scale because ratios of degrees Celsius depend on the zero point.
  return limit->relative > 0
             ? fmaxf(fabsf(level), limit->minimum / limit->relative)
             : 1;
}

static void update_noise(report_channel_t *c) {
  float scratch[REPORT_HISTORY_BUCKETS + 1];
  unsigned count = 0;
  for (unsigned i = 0; i < REPORT_HISTORY_BUCKETS; i++) {
    if (isfinite(c->noise_history[i])) {
      scratch[count++] = c->noise_history[i];
    }
  }
  // Use provisional minute estimates until half-hour buckets are available.
  if (c->minutes) {
    float minutes[30];
    for (unsigned i = 0; i < c->minutes; i++) {
      minutes[i] = c->minute_noise[i];
    }
    scratch[count++] = median(minutes, c->minutes);
  }
  c->noise_ratio = count ? median(scratch, count) : NAN;
  if (c->local_minutes >= 3) {
    unsigned n = c->local_minutes < 5 ? c->local_minutes : 5;
    float local[5];
    for (unsigned i = 0; i < n; i++) {
      local[i] = c->local_noise[i];
    }
    float current = median(local, n);
    // A changed environment must not inherit yesterday's noise floor for a
    // whole day. Three or more full minutes provide a robust local fallback.
    if (!isfinite(c->noise_ratio) || current > 2 * c->noise_ratio ||
        2 * current < c->noise_ratio) {
      c->noise_ratio = current;
    }
  }
}

static void observe(report_channel_t *c, sen6x_value_t field, uint32_t now,
                    float value) {
  uint32_t minute = now / 60;
  uint32_t bucket = now / 1800;
  if (!c->observed) {
    for (unsigned i = 0; i < REPORT_HISTORY_BUCKETS; i++) {
      c->noise_history[i] = NAN;
    }
    c->stats.noise = NAN;
    c->minute = minute;
    c->bucket = bucket;
    c->smoothed = value;
  } else if (now == c->sample_s) {
    return; // A cached or duplicate value is not a new observation.
  }

  bool gap = c->observed && now - c->sample_s > 2;
  if (minute != c->minute) {
    // Sparse/incomplete minutes must not be interpreted as quiet periods.
    if (!gap && c->count >= 45 && c->minutes < 30) {
      float level = median(c->samples, c->count);
      float ratio = mad(c->samples, c->count) / noise_scale(field, level);
      c->minute_noise[c->minutes++] = ratio;
      c->local_noise[c->local_next] = ratio;
      c->local_next = (c->local_next + 1) % 5;
      if (c->local_minutes < 5) {
        c->local_minutes++;
      }
    }
    c->count = 0;
    c->minute = minute;
  }
  if (bucket != c->bucket) {
    unsigned elapsed = bucket - c->bucket;
    if (elapsed >= REPORT_HISTORY_BUCKETS) {
      for (unsigned i = 0; i < REPORT_HISTORY_BUCKETS; i++) {
        c->noise_history[i] = NAN;
      }
    } else {
      for (unsigned i = 1; i < elapsed; i++) {
        c->noise_history[(c->bucket + i) % REPORT_HISTORY_BUCKETS] = NAN;
      }
    }
    c->noise_history[c->bucket % REPORT_HISTORY_BUCKETS] =
        elapsed == 1 && c->minutes >= 15 ? median(c->minute_noise, c->minutes)
                                         : NAN;
    c->noise_history[bucket % REPORT_HISTORY_BUCKETS] = NAN;
    c->minutes = 0;
    c->bucket = bucket;
  }
  if (gap) {
    interrupt_detector(&c->detector);
    c->count = 0;
    c->recent_count = 0;
    c->smoothed = value;
    c->local_minutes = 0;
    c->local_next = 0;
  }
  // One minute's raw levels estimate local variation without the sqrt(2)
  // independence assumption of first-difference noise estimators.
  if (c->count < 60) {
    c->samples[c->count++] = value;
  }
  if (!c->observed || minute != c->sample_s / 60) {
    update_noise(c);
  }
  if (!c->recent_count) {
    c->smoothed = value;
  }
  if (c->recent_count < 3) {
    c->recent[c->recent_count++] = value;
  } else {
    // Keep an explicit three-sample FIFO after initial fill.
    c->recent[0] = c->recent[1];
    c->recent[1] = c->recent[2];
    c->recent[2] = value;
  }
  if (c->recent_count == 3) {
    float recent[3] = {c->recent[0], c->recent[1], c->recent[2]};
    c->stats.current = median(recent, 3);
    c->smoothed += 0.2f * (c->stats.current - c->smoothed);
  } else {
    c->stats.current = value;
  }
  c->sample_s = now;
  c->observed = true;
}

void reporting_learn(report_learning_t *learning, uint32_t now_s) {
  uint32_t delta = now_s - learning->last_s;
  if (learning->started && delta <= 2 &&
      learning->elapsed_s < REPORT_LEARNING_SECONDS) {
    learning->elapsed_s += delta;
    if (learning->elapsed_s > REPORT_LEARNING_SECONDS) {
      learning->elapsed_s = REPORT_LEARNING_SECONDS;
    }
  }
  learning->last_s = now_s;
  learning->started = true;
}

static bool valid_value(sen6x_value_t field, float value) {
  if (!isfinite(value)) {
    return false;
  }
  switch (field) {
  case SEN6X_TEMPERATURE:
    return value >= -40 && value <= 80;
  case SEN6X_HUMIDITY:
    return value >= 0 && value <= 100;
  case SEN6X_CO2:
    return value >= 0 && value <= 40000;
  case SEN6X_FORMALDEHYDE:
    return value >= 0 && value <= 2000;
  case SEN6X_VOC_INDEX:
  case SEN6X_NOX_INDEX:
    return value >= 1 && value <= 500;
  default:
    return value >= 0 && value <= 6553.4f;
  }
}

report_mode_t reporting_mode(const report_config_t *config,
                             uint32_t elapsed_s) {
  if (!config->adaptive) {
    return REPORT_CYCLIC;
  }
  return elapsed_s < REPORT_LEARNING_SECONDS ? REPORT_ADAPTIVE_LEARNING
                                             : REPORT_ADAPTIVE;
}

float reporting_update(report_channel_t *c, sen6x_value_t field,
                       const report_config_t *config, report_mode_t mode,
                       uint32_t now_s, float value, bool force, bool *send) {
  *send = false;
  if (field < REPORT_FIRST || field >= SEN6X_VALUE_COUNT ||
      config->interval_s < 5 || config->interval_s > 3600 ||
      config->maximum_s < 300 || config->maximum_s > 3600) {
    return NAN;
  }

  report_stats_t *s = &c->stats;
  bool available = valid_value(field, value);
  bool retry = force || now_s - c->failed_s >= c->retry_s;
  bool transition = !s->sent || available != isfinite(s->last);
  c->pending |= force || transition;
  *send = c->pending && retry;

  if (!available) {
    interrupt_detector(&c->detector);
    c->count = 0;
    c->recent_count = 0;
    s->current = s->threshold = NAN;
    if (!c->observed) {
      s->noise = NAN;
    }
    return NAN;
  }

  if (config->adaptive) {
    bool fresh = !c->observed || now_s != c->sample_s;
    bool active = c->detector.active;
    observe(c, field, now_s, value);
    if (fresh)
      detect(c, field, now_s, mode == REPORT_ADAPTIVE);
    if (active != c->detector.active) {
      c->pending = true;
      *send = retry;
    }
  } else {
    s->current = value;
    s->noise = NAN;
  }
  const sensitivity_t *limit = &sensitivity[field];
  float reference = transition ? value : s->last;
  if (config->adaptive) {
    s->noise = c->noise_ratio * noise_scale(field, reference);
  }
  s->threshold =
      config->adaptive
          ? fmaxf(limit->minimum,
                  fmaxf(limit->relative * fabsf(reference), 4.5f * s->noise))
          : limit->fixed;

  if (c->pending) {
    return mode == REPORT_ADAPTIVE && !force && !transition &&
                   c->recent_count == 3
               ? s->current
               : value;
  }

  uint32_t age = now_s - s->sent_s;
  if (mode != REPORT_ADAPTIVE) {
    *send = retry && age >= config->interval_s;
    return value;
  }
  // No adaptive minimum interval: anomalies bypass the periodic deadline.
  bool ready = c->recent_count == 3;
  float delta = fabsf(s->current - reference);
  bool urgent = ready && delta >= 3 * s->threshold;
  bool sustained = ready && delta >= s->threshold &&
                   fabsf(c->smoothed - reference) >= s->threshold;
  *send = retry && (age >= config->maximum_s ||
                    (c->detector.active && (urgent || sustained)));
  return ready ? s->current : value;
}

void reporting_snapshot(report_channel_t *channels, uint32_t now_s,
                        const float *values, bool *send) {
  for (unsigned i = 0; i < REPORT_COUNT; i++) {
    if (isfinite(values[i])) {
      report_channel_t *c = &channels[i];
      c->pending = true;
      send[i] |= now_s - c->failed_s >= c->retry_s;
    }
  }
}

void reporting_failed(report_channel_t *c, uint32_t now_s) {
  c->failed_s = now_s;
  c->retry_s = c->retry_s ? c->retry_s * 2 : 1;
  if (c->retry_s > 30) {
    c->retry_s = 30;
  }
}

void reporting_sent(report_channel_t *c, uint32_t now_s, float value) {
  c->stats.sent = true;
  c->stats.last = value;
  c->stats.sent_s = now_s;
  c->pending = false;
  c->retry_s = 0;
  c->smoothed = value;
}
