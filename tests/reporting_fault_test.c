#include <assert.h>
#include <float.h>
#include <math.h>
#include <string.h>

#include "reporting.h"

static const report_config_t adaptive = {true, 30, 3600};

static void test_boundaries(void) {
  const float limits[REPORT_COUNT][2] = {
      {0, 100},     {-40, 80},    {1, 500},     {1, 500},
      {0, 40000},   {0, 2000},    {0, 6553.4f}, {0, 6553.4f},
      {0, 6553.4f}, {0, 6553.4f}, {0, 6553.4f},
  };
  for (unsigned i = 0; i < REPORT_COUNT; i++) {
    sen6x_value_t field = REPORT_FIRST + i;
    report_channel_t c = {0};
    bool send;
    float low = limits[i][0], high = limits[i][1];
    float invalid[] = {NAN,
                       INFINITY,
                       -INFINITY,
                       FLT_MAX,
                       -FLT_MAX,
                       nextafterf(low, -INFINITY),
                       nextafterf(high, INFINITY)};
    for (unsigned j = 0; j < sizeof(invalid) / sizeof(invalid[0]); j++) {
      unsigned t = j * 4;
      float valid = j % 2 ? high : low;
      assert(reporting_update(&c, field, &adaptive, REPORT_ADAPTIVE, t, valid,
                              false, &send) == valid &&
             send);
      reporting_sent(&c, t, valid);
      assert(isnan(reporting_update(&c, field, &adaptive, REPORT_ADAPTIVE,
                                    t + 1, invalid[j], false, &send)) &&
             send);
      reporting_sent(&c, t + 1, NAN);
      assert(isnan(reporting_update(&c, field, &adaptive, REPORT_ADAPTIVE,
                                    t + 2, invalid[j], false, &send)) &&
             !send);
      assert(!c.count && !c.recent_count);
    }
  }
}

static void test_corrupt_settings(void) {
  report_channel_t c = {0};
  report_config_t broken[] = {{true, 0, 3600},
                              {true, 5, 0},
                              {true, 5, 3601},
                              {true, 3601, 1800},
                              {true, 30, 299}};
  bool send;
  for (unsigned i = 0; i < sizeof(broken) / sizeof(broken[0]); i++) {
    assert(isnan(reporting_update(&c, SEN6X_CO2, &broken[i], REPORT_ADAPTIVE,
                                  100, 500, false, &send)) &&
           !send);
  }
  assert(isnan(reporting_update(&c, SEN6X_VALUE_COUNT, &adaptive,
                                REPORT_ADAPTIVE, 10, 20, false, &send)) &&
         !send);
  assert(isnan(reporting_update(&c, SEN6X_PM1, &adaptive, REPORT_ADAPTIVE, 10,
                                20, false, &send)) &&
         !send);
  assert(!c.count && !c.stats.sent);
}

static void test_unreachable(void) {
  report_channel_t c = {0};
  bool send;
  reporting_sent(&c, 0, 22);
  unsigned failures = 0;
  for (unsigned t = 3600; t < 3900; t++) {
    reporting_update(&c, SEN6X_TEMPERATURE, &adaptive, REPORT_ADAPTIVE, t, 23,
                     false, &send);
    if (send) {
      reporting_failed(&c, t);
      failures++;
    }
    assert(c.stats.sent_s == 0 && c.stats.last == 22);
  }
  assert(failures == 14 && c.retry_s == 30);
  float result = reporting_update(&c, SEN6X_TEMPERATURE, &adaptive,
                                  REPORT_ADAPTIVE, 3900, 24, true, &send);
  assert(send && result == 24);
  reporting_sent(&c, 3900, result);
  assert(!c.retry_s && !c.pending);

  assert(isnan(reporting_update(&c, SEN6X_TEMPERATURE, &adaptive,
                                REPORT_ADAPTIVE, 3901, NAN, false, &send)) &&
         send);
  reporting_failed(&c, 3901);
  assert(reporting_update(&c, SEN6X_TEMPERATURE, &adaptive, REPORT_ADAPTIVE,
                          3902, 24, false, &send) == 24 &&
         send);
}

static void test_time_and_loss(void) {
  report_channel_t c = {0};
  bool send;
  uint32_t first = UINT32_MAX - 400;
  reporting_sent(&c, first, 400);
  for (unsigned t = 0; t <= 3600; t++) {
    if (t % 10 < 6 && t != 3600) {
      continue;
    }
    float value = t == 3600 ? 400 : 450;
    reporting_update(&c, SEN6X_CO2, &adaptive, REPORT_ADAPTIVE, first + t,
                     value, false, &send);
    if (send) {
      reporting_sent(&c, first + t, value);
    }
  }
  assert(isnan(c.stats.noise));

  memset(&c, 0, sizeof(c));
  for (unsigned t = 0; t <= 100; t++) {
    float value = t % 10 == 3 ? 40000 : 400;
    float filtered = reporting_update(&c, SEN6X_CO2, &adaptive, REPORT_ADAPTIVE,
                                      t, value, false, &send);
    if (t == 0) {
      assert(send);
      reporting_sent(&c, t, filtered);
    } else {
      assert(!send);
    }
  }
  assert(c.stats.current == 400);
}

static void test_fault_stream(void) {
  uint32_t state = 42;
  for (unsigned field = REPORT_FIRST; field < SEN6X_VALUE_COUNT; field++) {
    report_channel_t c = {0};
    report_config_t config = adaptive;
    uint32_t t = 0;
    for (unsigned i = 0; i < 30000; i++) {
      state = 1664525u * state + 1013904223u;
      t += state % 113 == 0 ? 5000 : 1;
      if (i % 5000 == 0) {
        memset(&c, 0, sizeof(c));
        config.adaptive = i % 15000 != 0;
      }

      float value = 1 + (state % 700) / 10.f;
      if (state % 17 == 0) {
        value = NAN;
      }
      bool send;
      float result =
          reporting_update(&c, field, &config, reporting_mode(&config, t), t,
                           value, state % 157 == 0, &send);
      if (send && state % 7) {
        reporting_sent(&c, t, result);
      } else if (send) {
        reporting_failed(&c, t);
      }

      assert(c.count <= 60 && c.minutes <= 30 && c.recent_count <= 3 &&
             c.retry_s <= 30);
      assert(isnan(c.stats.noise) ||
             (isfinite(c.stats.noise) && c.stats.noise >= 0));
      if (isfinite(value)) {
        assert(isfinite(c.stats.threshold) && c.stats.threshold > 0);
      } else {
        assert(isnan(result));
      }
    }
  }
}

int main(void) {
  test_boundaries();
  test_corrupt_settings();
  test_unreachable();
  test_time_and_loss();
  test_fault_stream();
}
