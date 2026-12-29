#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "reporting.h"

enum { HOUR = 3600, DAY = 24 * HOUR, MODES = 3 };

typedef struct {
  const char *name;
  float baseline;
  float step;
  float response_s;
  float noise;
  float resolution;
} signal_t;

static const signal_t signals[SEN6X_VALUE_COUNT] = {
    [SEN6X_HUMIDITY] = {"humidity", 45, 10, 15, 0.3f, 0.01f},
    [SEN6X_TEMPERATURE] = {"temperature", 21, 2, 50, 0.045f, 0.005f},
    [SEN6X_VOC_INDEX] = {"voc_index", 100, 100, 12, 2, 0.1f},
    [SEN6X_NOX_INDEX] = {"nox_index", 2, 35, 18, 0.7f, 0.1f},
    [SEN6X_CO2] = {"co2", 510, 480, 70, 8, 1},
    [SEN6X_FORMALDEHYDE] = {"formaldehyde", 6, 25, 2, 0.6f, 0.1f},

    [SEN6X_PARTICLES_03_05] = {"particles_03_05", 35, 120, 4, 3, 0.1f},
    [SEN6X_PARTICLES_05_1] = {"particles_05_1", 4, 15, 4, 0.45f, 0.1f},
    [SEN6X_PARTICLES_1_25] = {"particles_1_25", 0.4f, 4, 4, 0.08f, 0.1f},
    [SEN6X_PARTICLES_25_4] = {"particles_25_4", 0.03f, 1, 4, 0.04f, 0.1f},
    [SEN6X_PARTICLES_4_10] = {"particles_4_10", 0, 0.5f, 4, 0.02f, 0.1f},
};

static const report_config_t modes[MODES] = {
    {false, 30, 3600},
    {true, 30, 1800},
    {true, 30, 1800},
};

static const char *names[MODES] = {"cyclic", "adaptive",
                                   "adaptive_without_warmup"};

typedef struct {
  report_channel_t channel;
  unsigned sent;
  unsigned trained;
  unsigned quiet;
  unsigned rise;
  unsigned fall;
  unsigned longest;
} run_t;

static uint32_t seed;
static float random_noise(void) {
  float sum = 0;
  for (int i = 0; i < 6; i++) {
    seed = seed * 1664525u + 1013904223u;
    sum += (seed >> 8) / 16777216.0f;
  }
  return (sum - 3) * sqrtf(2);
}

static const unsigned start = DAY + 4 * HOUR + 3;
static const unsigned end = DAY + 5 * HOUR + 3;

static float sample(sen6x_value_t field, unsigned t, float *level,
                    float *noise) {
  const signal_t *s = &signals[field];
  t %= DAY;
  float activity = t >= 4 * HOUR + 3 && t < 5 * HOUR + 3 ? 1 : 0;
  bool particles = field >= SEN6X_PARTICLES_03_05;
  if (t >= 8 * HOUR && t < 10 * HOUR) {
    activity = (t - 8 * HOUR) / (2.0f * HOUR);
  }
  if (t >= 10 * HOUR && t < 12 * HOUR) {
    activity = (12 * HOUR - t) / (2.0f * HOUR);
  }
  if (t >= 16 * HOUR && t < 19 * HOUR && field != SEN6X_TEMPERATURE) {
    activity = expf(-(t - 16.0f * HOUR) / 1800);
  }

  float target = s->baseline + s->step * activity;
  if (field == SEN6X_HUMIDITY && t >= 8 * HOUR && t < 12 * HOUR) {
    target = s->baseline * expf(-0.06f * 2 * activity);
  }
  *level += (target - *level) * (1 - expf(-1 / s->response_s));
  *noise = 0.8f * *noise + 0.6f * random_noise();
  float scale = s->noise;
  if (particles) {
    scale *= sqrtf((*level + 1) / (s->baseline + 1));
    if (t >= 13 * HOUR && t < 15 * HOUR) {
      scale *= 2;
    }
  }

  float value = fmaxf(0, *level + scale * *noise);
  if (field == SEN6X_VOC_INDEX || field == SEN6X_NOX_INDEX) {
    value = fmaxf(value, 1);
  }
  if (particles && t % 3701 == 500) {
    value += s->step;
  }
  return roundf(value / s->resolution) * s->resolution;
}

static void simulate(sen6x_value_t field, FILE *trace) {
  const signal_t *s = &signals[field];
  run_t runs[MODES] = {0};
  float level = s->baseline, noise = 0;

  for (unsigned t = 0; t <= 2 * DAY; t++) {
    float value = sample(field, t, &level, &noise);
    for (unsigned k = 0; k < MODES; k++) {
      run_t *run = &runs[k];
      report_channel_t *c = &run->channel;
      bool send;
      float result =
          reporting_update(c, field, &modes[k],
                           reporting_mode(&modes[k], k == 2 ? UINT32_MAX : t),
                           t, value, false, &send);
      assert(isfinite(result) && isfinite(c->stats.threshold));
      unsigned age = t - c->stats.sent_s;
      assert(age <= modes[k].maximum_s);
      if (send) {
        if (age > run->longest) {
          run->longest = age;
        }
        run->sent++;
        run->trained += t >= DAY;
        run->quiet += t < 4 * HOUR;
        if (t >= start && t < end && !run->rise &&
            result >= s->baseline + 0.2f * s->step) {
          run->rise = t;
        }
        if (t >= end && t < DAY + 6 * HOUR && !run->fall &&
            result <= s->baseline + 0.8f * s->step) {
          run->fall = t;
        }
        reporting_sent(c, t, result);
      }

      if (trace && (t % 10 == 0 || send)) {
        fprintf(trace, "%s,%s,%u,%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%d\n", s->name,
                names[k], t, level, value, c->stats.current, c->stats.noise,
                c->stats.threshold, c->stats.last, send);
      }
    }
  }

  for (unsigned k = 0; k < MODES; k++) {
    run_t *r = &runs[k];
    printf("%s,%s,%u,%u,%u,%u,%u\n", s->name, names[k], r->sent, r->quiet,
           r->rise - start, r->fall - end, r->longest);
    assert(r->rise >= start && r->rise - start <= 180);
    assert(r->fall >= end && r->fall - end <= 180);
  }

  if (field == SEN6X_PARTICLES_03_05) {
    assert(runs[1].trained < runs[0].trained / 2);
  }
}

int main(int argc, char **argv) {
  assert(argc <= 3);
  seed = argc >= 2 ? strtoul(argv[1], NULL, 10) : 42;
  FILE *trace = NULL;
  if (argc == 3) {
    trace = fopen(argv[2], "w");
    assert(trace);
    fprintf(
        trace,
        "channel,mode,seconds,level,raw,filtered,noise,threshold,last,sent\n");
  }

  puts("channel,mode,reports,first_four_hours,rise_s,fall_s,max_gap_s");
  for (unsigned field = REPORT_FIRST; field < SEN6X_VALUE_COUNT; field++) {
    simulate(field, trace);
  }
  if (trace) {
    assert(fclose(trace) == 0);
  }
}
