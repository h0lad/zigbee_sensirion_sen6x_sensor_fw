#include <assert.h>
#include <math.h>

#include "reporting.h"

static const report_config_t adaptive = {true, 30, 1800};

static bool poll(report_channel_t *c, sen6x_value_t field, uint32_t t,
                 float value, report_mode_t mode) {
  bool send;
  float result =
      reporting_update(c, field, &adaptive, mode, t, value, false, &send);
  if (send) {
    reporting_sent(c, t, result);
  }
  return send;
}

static void test_learning_clock(void) {
  report_learning_t learning = {0};
  reporting_learn(&learning, 0);
  reporting_learn(&learning, 0);
  assert(learning.started && learning.elapsed_s == 0);
  for (uint32_t t = 1; t < REPORT_LEARNING_SECONDS; t++) {
    reporting_learn(&learning, t);
    assert(reporting_mode(&adaptive, learning.elapsed_s) ==
           REPORT_ADAPTIVE_LEARNING);
  }
  reporting_learn(&learning, REPORT_LEARNING_SECONDS);
  assert(reporting_mode(&adaptive, learning.elapsed_s) == REPORT_ADAPTIVE);
  reporting_learn(&learning, REPORT_LEARNING_SECONDS + 1);
  assert(learning.elapsed_s == REPORT_LEARNING_SECONDS);

  learning = (report_learning_t){0};
  reporting_learn(&learning, UINT32_MAX);
  reporting_learn(&learning, 0);
  assert(learning.elapsed_s == 1);
  reporting_learn(&learning, 86400);
  assert(learning.elapsed_s == 1); // Outage is not observation time.
  reporting_learn(&learning, 86401);
  assert(learning.elapsed_s == 2);
}

static void test_learning_is_cyclic_even_during_events(void) {
  report_channel_t c = {0};
  for (unsigned t = 0; t <= REPORT_LEARNING_SECONDS; t++) {
    float value = (t / 117) % 2 ? 80 : 40;
    assert(poll(&c, SEN6X_HUMIDITY, t, value, REPORT_ADAPTIVE_LEARNING) ==
           (t % adaptive.interval_s == 0));
  }
}

static void test_half_hour_and_spikes(void) {
  report_channel_t c = {0};
  for (unsigned t = 0; t <= 7200; t++) {
    float value = t % 60 == 2 ? 40 : 20 + (int)(t % 3) * 0.05f;
    assert(poll(&c, SEN6X_TEMPERATURE, t, value, REPORT_ADAPTIVE) ==
           (t % 1800 == 0));
  }
  assert(c.stats.threshold >= 0.3f && c.stats.threshold < 0.34f);
}

static void test_fast_events_and_recovery(void) {
  report_channel_t c = {0};
  for (unsigned t = 0; t < 10; t++) {
    assert(poll(&c, SEN6X_CO2, t, 500, REPORT_ADAPTIVE) == (t == 0));
  }
  assert(!poll(&c, SEN6X_CO2, 10, 900, REPORT_ADAPTIVE));
  assert(poll(&c, SEN6X_CO2, 11, 900, REPORT_ADAPTIVE));
  assert(c.stats.last == 900);
  assert(!poll(&c, SEN6X_CO2, 12, 500, REPORT_ADAPTIVE));
  assert(poll(&c, SEN6X_CO2, 13, 500, REPORT_ADAPTIVE));
  assert(c.stats.last == 500);
}

static void test_sustained_small_change(void) {
  report_channel_t c = {0};
  for (unsigned t = 0; t < 10; t++) {
    poll(&c, SEN6X_HUMIDITY, t, 50, REPORT_ADAPTIVE);
  }
  unsigned detected = 0;
  for (unsigned t = 10; t < 30; t++) {
    if (poll(&c, SEN6X_HUMIDITY, t, 53, REPORT_ADAPTIVE) && !detected) {
      detected = t;
    }
  }
  assert(detected >= 11 && detected <= 20);
}

// A full day includes cooking, showering and vacuuming. Their levels and
// temporary noise must not become the ordinary background noise threshold.
static void test_contaminated_day(void) {
  report_channel_t clean = {0}, events = {0};
  for (unsigned t = 0; t <= REPORT_LEARNING_SECONDS; t++) {
    float quiet = 45 + (int)(t % 3) * 0.1f;
    bool shower = t >= 7 * 3600 && t < 8 * 3600;
    bool cooking = t >= 12 * 3600 && t < 13 * 3600;
    bool vacuum = t >= 18 * 3600 && t < 18 * 3600 + 1800;
    float value =
        shower || cooking || vacuum ? 65 + (int)(t % 3) * 4.0f : quiet;
    poll(&clean, SEN6X_HUMIDITY, t, quiet, REPORT_ADAPTIVE_LEARNING);
    poll(&events, SEN6X_HUMIDITY, t, value, REPORT_ADAPTIVE_LEARNING);
  }
  assert(isfinite(events.stats.noise));
  assert(fabsf(events.stats.noise - clean.stats.noise) < 0.001f);
  unsigned detected = 0;
  for (unsigned t = REPORT_LEARNING_SECONDS + 1;
       t <= REPORT_LEARNING_SECONDS + 10; t++) {
    if (poll(&events, SEN6X_HUMIDITY, t, 75, REPORT_ADAPTIVE)) {
      detected = t;
    }
  }
  assert(detected == REPORT_LEARNING_SECONDS + 2);
}

static void test_noise_and_gaps(void) {
  report_channel_t c = {0};
  for (unsigned t = 0; t <= 3600; t++) {
    poll(&c, SEN6X_CO2, t, 500 + ((int)(t % 3) - 1) * 10,
         REPORT_ADAPTIVE_LEARNING);
  }
  assert(fabsf(c.stats.noise - 14.826f) < 0.001f);
  float learned = c.stats.noise;
  assert(poll(&c, SEN6X_CO2, 3601, NAN, REPORT_ADAPTIVE));
  assert(!poll(&c, SEN6X_CO2, 3602, NAN, REPORT_ADAPTIVE));
  assert(poll(&c, SEN6X_CO2, 3603, 500, REPORT_ADAPTIVE));
  assert(c.stats.noise == learned);
  poll(&c, SEN6X_CO2, 3604, 500, REPORT_ADAPTIVE);
  poll(&c, SEN6X_CO2, 3605, 500, REPORT_ADAPTIVE);
  assert(isfinite(c.smoothed));
  poll(&c, SEN6X_CO2, 100000, 500, REPORT_ADAPTIVE);
  assert(isnan(c.stats.noise));
  assert(c.recent_count == 1);
}

static void test_relocation(void) {
  report_channel_t c = {0};
  for (unsigned t = 0; t <= REPORT_LEARNING_SECONDS; t++) {
    poll(&c, SEN6X_TEMPERATURE, t, 21 + ((int)(t % 3) - 1),
         REPORT_ADAPTIVE_LEARNING);
  }
  assert(c.stats.threshold > 6);
  // Move from a noisy location to a quiet one with a different temperature.
  for (unsigned t = REPORT_LEARNING_SECONDS + 1;
       t <= REPORT_LEARNING_SECONDS + 300; t++) {
    poll(&c, SEN6X_TEMPERATURE, t, 30 + ((int)(t % 3) - 1) * 0.01f,
         REPORT_ADAPTIVE);
  }
  assert(c.stats.threshold == 0.3f);
  unsigned alarm = 0;
  for (unsigned t = REPORT_LEARNING_SECONDS + 301;
       t <= REPORT_LEARNING_SECONDS + 310; t++) {
    if (poll(&c, SEN6X_TEMPERATURE, t, 32, REPORT_ADAPTIVE)) {
      alarm = t;
    }
  }
  assert(alarm == REPORT_LEARNING_SECONDS + 302);

  // A noisier location must also adapt without a new learning state.
  for (unsigned t = REPORT_LEARNING_SECONDS + 311;
       t <= REPORT_LEARNING_SECONDS + 700; t++) {
    poll(&c, SEN6X_TEMPERATURE, t, 32 + ((int)(t % 3) - 1), REPORT_ADAPTIVE);
  }
  assert(c.stats.threshold > 6);
}

static void test_relative_noise(void) {
  report_channel_t a = {0}, b = {0};
  for (unsigned t = 0; t <= 3600; t++) {
    float value = 100 + ((int)(t % 3) - 1) * 5;
    poll(&a, SEN6X_VOC_INDEX, t, value, REPORT_ADAPTIVE_LEARNING);
    poll(&b, SEN6X_VOC_INDEX, t, 3 * value, REPORT_ADAPTIVE_LEARNING);
  }
  reporting_sent(&a, 3600, 100);
  reporting_sent(&b, 3600, 300);
  poll(&a, SEN6X_VOC_INDEX, 3601, 100, REPORT_ADAPTIVE);
  poll(&b, SEN6X_VOC_INDEX, 3601, 300, REPORT_ADAPTIVE);
  assert(a.stats.threshold > 30);
  assert(fabsf(b.stats.threshold / a.stats.threshold - 3) < 0.001f);
}

static void test_multiscale(void) {
  report_channel_t c = {0};
  for (unsigned t = 0; t < 3600; t++) {
    poll(&c, SEN6X_CO2, t, 500, REPORT_ADAPTIVE_LEARNING);
    assert(!c.detector.active);
  }
  // An 8 ppm drift over four minutes is below the 30 ppm update floor.
  // Refreshes must not mask the rising contrast on the long window.
  unsigned first = 0;
  for (unsigned t = 3600; t < 3840; t++) {
    float value = 500 + (t - 3600) / 30;
    reporting_sent(&c, t, value);
    if (poll(&c, SEN6X_CO2, t, value, REPORT_ADAPTIVE) && !first) {
      first = t;
      assert(c.detector.active);
      assert(c.detector.scale[0].peak < 2.7f);
      assert(c.detector.scale[1].peak < 2.7f);
    }
  }
  assert(first > 3600 && first < 3840);
  unsigned end = 0;
  for (unsigned t = 3840; t < 4300; t++) {
    if (poll(&c, SEN6X_CO2, t, 508, REPORT_ADAPTIVE))
      end = t;
  }
  assert(end && !c.detector.active);
  unsigned head = c.detector.head;
  assert(!poll(&c, SEN6X_CO2, 4299, 5000, REPORT_ADAPTIVE));
  assert(head == c.detector.head);
  poll(&c, SEN6X_CO2, 4310, 900, REPORT_ADAPTIVE);
  assert(!c.detector.used && !c.detector.active);
}

static void test_block_adaptation(void) {
  report_channel_t c = {0};
  for (unsigned t = 0; t <= 9000; t++) {
    float amplitude = t >= 3600 && t < 6300 ? 10 : 1;
    float value = 100 + (t / 5 % 2) * amplitude;
    poll(&c, SEN6X_VOC_INDEX, t, value, REPORT_ADAPTIVE_LEARNING);
    if (t == 3600 || t == 9000)
      assert(c.detector.scale[0].typical < 2);
    if (t == 6300)
      assert(c.detector.scale[0].typical > 8);
  }
}

static void test_snapshot(void) {
  report_channel_t channels[REPORT_COUNT] = {0};
  float values[REPORT_COUNT] = {NAN, 21, 100};
  bool send[REPORT_COUNT] = {0};
  reporting_failed(&channels[1], 10);
  reporting_snapshot(channels, 10, values, send);
  assert(!send[0] && !channels[0].pending);
  assert(!send[1] && channels[1].pending);
  assert(send[2] && channels[2].pending);
  reporting_snapshot(channels, 11, values, send);
  assert(send[1]);
}

int main(void) {
  test_multiscale();
  test_block_adaptation();
  test_snapshot();
  test_learning_clock();
  test_learning_is_cyclic_even_during_events();
  test_half_hour_and_spikes();
  test_fast_events_and_recovery();
  test_sustained_small_change();
  test_contaminated_day();
  test_noise_and_gaps();
  test_relocation();
  test_relative_noise();
}
