#include <assert.h>
#include <math.h>

#include "reporting.h"

static report_config_t config = {true, 30, 3600, 60};

static bool poll(report_channel_t *c, sen6x_value_t field, unsigned t,
                 float value) {
  bool send;
  float result =
      reporting_update(c, field, &config, reporting_mode(&config, UINT32_MAX),
                       t, value, false, &send);
  if (send) {
    reporting_sent(c, t, result);
  }
  return send;
}

static void test_stable(void) {
  report_channel_t c = {0};
  assert(poll(&c, SEN6X_TEMPERATURE, 0, 20));
  for (unsigned i = 1; i < 3600; i++) {
    float value = i % 60 == 2 ? 40 : 20 + (int)(i % 3) * 0.1f;
    assert(!poll(&c, SEN6X_TEMPERATURE, i, value));
  }
  assert(c.stats.threshold == 0.3f);
  assert(poll(&c, SEN6X_TEMPERATURE, 3600, 20));
}

static void test_changes(void) {
  report_channel_t c = {0};
  assert(poll(&c, SEN6X_HUMIDITY, 0, 50));
  for (unsigned i = 1; i < 70; i++) {
    float value = i < 20 ? 50 : i < 40 ? 53 : 47;
    assert(!poll(&c, SEN6X_HUMIDITY, i, value));
  }
  assert(poll(&c, SEN6X_HUMIDITY, 70, 47));
  assert(c.stats.last == 47);

  for (unsigned i = 71; i < 120; i++) {
    assert(!poll(&c, SEN6X_HUMIDITY, i, i < 110 ? 47 : 60));
  }
  assert(poll(&c, SEN6X_HUMIDITY, 120, 60));
  assert(poll(&c, SEN6X_HUMIDITY, 121, NAN));
  assert(!poll(&c, SEN6X_HUMIDITY, 122, NAN));
  assert(poll(&c, SEN6X_HUMIDITY, 123, 55));
}

static void test_learning(void) {
  report_channel_t c = {0};
  config.learning_minutes = 5;
  float jitter[] = {20, 21, 19, 20, 19, 21};
  for (unsigned i = 0; i <= 300; i++) {
    assert(poll(&c, SEN6X_PARTICLES_03_05, i, jitter[(i / 10) % 6]) ==
           (i == 0));
  }
  assert(fabsf(c.stats.noise - 1.4826f / sqrtf(2)) < 0.001f);
  assert(fabsf(c.stats.threshold - 3.5f * c.stats.noise) < 0.001f);
  float noise = c.stats.noise;
  assert(poll(&c, SEN6X_PARTICLES_03_05, 301, NAN));
  assert(poll(&c, SEN6X_PARTICLES_03_05, 302, 20));
  assert(c.stats.noise == noise);
  for (unsigned i = 303; i <= 660; i++) {
    poll(&c, SEN6X_PARTICLES_03_05, i, 40);
  }
  assert(c.stats.noise == 0);
  assert(poll(&c, SEN6X_PARTICLES_03_05, 9000, 40));
  assert(isnan(c.stats.noise));
}

static void test_sparse_particles(void) {
  report_channel_t c = {0};
  assert(poll(&c, SEN6X_PARTICLES_25_4, 0, 0));
  for (unsigned t = 1; t < 180; t++) {
    float count = t < 50 || t >= 120 ? 0.1f : 0;
    assert(!poll(&c, SEN6X_PARTICLES_25_4, t, count));
  }
  assert(poll(&c, SEN6X_PARTICLES_25_4, 180, 0.1f));
}

static void test_urgent_change(void) {
  report_channel_t c = {0};
  assert(poll(&c, SEN6X_CO2, 0, 500));
  for (unsigned t = 1; t < 10; t++) {
    assert(!poll(&c, SEN6X_CO2, t, 900));
  }
  assert(poll(&c, SEN6X_CO2, 10, 900));
  assert(c.stats.last == 900);
}

static void test_retry_and_cyclic(void) {
  report_channel_t c = {0};
  bool send;
  reporting_update(&c, SEN6X_CO2, &config, REPORT_ADAPTIVE, 0, 500, false,
                   &send);
  assert(send && !c.stats.sent);
  assert(poll(&c, SEN6X_CO2, 1, 501));
  reporting_update(&c, SEN6X_CO2, &config, REPORT_ADAPTIVE, 2, 502, true,
                   &send);
  assert(send);
  assert(poll(&c, SEN6X_CO2, 3, 503));

  config.adaptive = false;
  assert(!poll(&c, SEN6X_CO2, 4, 600));
  assert(!poll(&c, SEN6X_CO2, 32, 503));
  assert(poll(&c, SEN6X_CO2, 33, 503));
  assert(!poll(&c, SEN6X_CO2, 34, 900));
}

static void test_reporting_modes(void) {
  report_channel_t c = {0};
  report_config_t cfg = {true, 5, 3600, 5};
  for (unsigned t = 0; t <= 330; t++) {
    report_mode_t mode = reporting_mode(&cfg, t);
    assert(mode == (t < 300 ? REPORT_ADAPTIVE_LEARNING : REPORT_ADAPTIVE));
    bool send;
    float result = reporting_update(&c, SEN6X_TEMPERATURE, &cfg, mode, t, 20,
                                    false, &send);
    assert(send == (t < 300 && t % 5 == 0));
    if (send) {
      reporting_sent(&c, t, result);
    }
  }
  assert(c.stats.noise == 0);
  cfg.adaptive = false;
  assert(reporting_mode(&cfg, 0) == REPORT_CYCLIC);
  assert(reporting_mode(&cfg, UINT32_MAX) == REPORT_CYCLIC);
}

int main(void) {
  test_reporting_modes();
  test_stable();
  test_changes();
  test_learning();
  test_sparse_particles();
  test_urgent_change();
  test_retry_and_cyclic();
}
