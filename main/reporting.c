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

static float learned_noise(const report_channel_t *c, unsigned capacity) {
  static float scratch[REPORT_MAX_MINUTES * REPORT_WINDOWS_PER_MINUTE];
  unsigned n = 0;
  for (unsigned i = 0; i < c->history && i < capacity; i++) {
    float difference = c->differences[i];
    if (isfinite(difference)) {
      scratch[n++] = difference;
    }
  }

  if (n < 12) {
    return NAN;
  }

  float center = median(scratch, n);
  for (unsigned i = 0; i < n; i++) {
    scratch[i] = fabsf(scratch[i] - center);
  }

  return 1.4826f * median(scratch, n) / sqrtf(2);
}

static bool observe(report_channel_t *c, unsigned capacity, uint32_t window,
                    float value) {
  if (!c->count && !c->history) {
    c->window = window;
    c->previous = NAN;
    c->stats.noise = NAN;
  }

  bool complete = false;
  if (window != c->window) {
    unsigned elapsed = window - c->window;
    if (elapsed >= capacity) {
      c->history = 0;
      c->stats.noise = NAN;
    } else {
      for (unsigned i = 1; i < elapsed; i++) {
        c->differences[c->history++ % capacity] = NAN;
      }
    }

    complete = elapsed == 1 && c->count >= 5;
    float current = complete ? median(c->samples, c->count) : NAN;
    c->differences[c->history++ % capacity] = current - c->previous;
    c->previous = current;
    if (complete) {
      c->stats.current = current;
    } else {
      c->stats.current = value;
      c->confirmations = 0;
    }

    if (window / REPORT_WINDOWS_PER_MINUTE !=
        c->window / REPORT_WINDOWS_PER_MINUTE) {
      c->stats.noise = learned_noise(c, capacity);
    }

    c->count = 0;
    c->window = window;
  }

  if (c->count < 10) {
    c->samples[c->count++] = value;
  }
  return complete;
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
  return elapsed_s < config->learning_minutes * 60u ? REPORT_ADAPTIVE_LEARNING
                                                    : REPORT_ADAPTIVE;
}

float reporting_update(report_channel_t *c, sen6x_value_t field,
                       const report_config_t *config, report_mode_t mode,
                       uint32_t now_s, float value, bool force, bool *send) {
  *send = false;
  if (field < REPORT_FIRST || field >= SEN6X_VALUE_COUNT ||
      config->learning_minutes < 5 ||
      config->learning_minutes > REPORT_MAX_MINUTES || config->minimum_s < 5 ||
      config->minimum_s > config->maximum_s || config->maximum_s < 300 ||
      config->maximum_s > 3600) {
    return NAN;
  }

  report_stats_t *s = &c->stats;
  bool available = valid_value(field, value);
  bool retry = force || now_s - c->failed_s >= c->retry_s;
  bool transition = !s->sent || available != isfinite(s->last);
  c->pending |= force || transition;
  *send = c->pending && retry;

  if (!available) {
    c->count = 0;
    c->previous = NAN;
    c->confirmations = 0;
    s->current = s->threshold = NAN;
    if (!c->history) {
      s->noise = NAN;
    }
    return NAN;
  }

  if (!c->count || !config->adaptive) {
    s->current = value;
    if (!config->adaptive) {
      s->noise = NAN;
    }
  }

  bool complete =
      config->adaptive &&
      observe(c, config->learning_minutes * REPORT_WINDOWS_PER_MINUTE,
              now_s / 10, value);
  const sensitivity_t *limit = &sensitivity[field];
  float reference = transition ? value : s->last;
  s->threshold =
      config->adaptive
          ? fmaxf(limit->minimum,
                  fmaxf(limit->relative * fabsf(reference), 3.5f * s->noise))
          : limit->fixed;

  if (c->pending) {
    return value;
  }

  uint32_t age = now_s - s->sent_s;
  if (mode != REPORT_ADAPTIVE) {
    *send = retry && age >= config->minimum_s;
    return value;
  }
  if (age >= config->maximum_s) {
    *send = retry;
    return isfinite(c->previous) ? c->previous : value;
  }

  float delta = s->current - reference;
  float magnitude = fabsf(delta);
  bool urgent = magnitude >= 3 * s->threshold;
  bool single_count = field >= SEN6X_PARTICLES_03_05 && magnitude <= 0.10001f;
  int required = single_count ? 6 : 3;

  if (complete) {
    int direction = delta > 0 ? 1 : -1;
    if (magnitude + 0.00001f < s->threshold) {
      c->confirmations = 0;
    } else if (urgent) {
      c->confirmations = required * direction;
    } else {
      c->confirmations =
          direction *
          (c->confirmations * direction > 0 ? abs(c->confirmations) + 1 : 1);
    }
  }

  *send = retry && abs(c->confirmations) >= required &&
          (urgent || age >= config->minimum_s);
  return *send ? s->current : value;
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
  c->confirmations = 0;
}
