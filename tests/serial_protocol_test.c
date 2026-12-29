#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "serial_protocol.h"
#include "zigbee_router.h"

static report_config_t s_config = {true, 30, 3600, 60};
static uint8_t s_clean_days;
static unsigned s_actions;

int64_t esp_timer_get_time(void) { return 12500000; }

esp_err_t zigbee_router_command(router_command_t cmd, uint16_t value,
                                router_reply_t *reply) {
  s_actions++;
  if (cmd == ROUTER_SET_REPORT) {
    s_config.minimum_s = value;
  } else if (cmd == ROUTER_SET_MAXIMUM) {
    s_config.maximum_s = value;
  } else if (cmd == ROUTER_SET_ADAPTIVE) {
    s_config.adaptive = value;
  } else if (cmd == ROUTER_SET_LEARNING) {
    s_config.learning_minutes = value;
  } else if (cmd == ROUTER_SET_CLEANING) {
    s_clean_days = value;
  } else if (cmd == ROUTER_PAIR) {
    return ESP_ERR_INVALID_STATE;
  }

  reply->reporting = s_config;
  reply->clean_days = s_clean_days;
  reply->ota_phase = "downloading";
  reply->ota_received = 96;
  reply->ota_total = 1024;
  reply->reporting_status = REPORT_ADAPTIVE_LEARNING;
  reply->statistics.network_state = 1;
  reply->statistics.channel = 20;
  reply->statistics.last_network_status = UINT8_MAX;
  return ESP_OK;
}

static serial_protocol_t parser;
static serial_snapshot_t sample;

static const char *request(const char *text,
                           const serial_snapshot_t *snapshot) {
  while (*text) {
    assert(!serial_process_byte(&parser, *text++, snapshot));
  }

  return serial_process_byte(&parser, '\n', snapshot);
}

int main(int argc, char **argv) {
  sample.reading.model = SEN6X_MODEL_66;
  sample.reading.identity.firmware = 0x020a;
  strcpy(sample.reading.identity.serial, "A\"9\\Z");
  sample.reading.state = SEN6X_STATE_READY;
  sample.sample_us = 12000000;
  sample.poll = 7;
  sample.reporting[SEN6X_TEMPERATURE - REPORT_FIRST] =
      (report_stats_t){20.1f, 0.02f, 0.3f, 20, 5, true};
  sen6x_sample_clear(&sample.reading.sample);
  sample.reading.sample.values[SEN6X_TEMPERATURE] = -3.25f;
  sample.reading.sample.values[SEN6X_PARTICLES_03_05] = 0;
  sample.reading.sample.values[SEN6X_PM2_5] = 13.5f;

  if (argc == 2 && !strcmp(argv[1], "--stdio")) {
    sample.reading.sample.values[SEN6X_HUMIDITY] = 45.5f;
    for (unsigned i = SEN6X_PARTICLES_03_05; i <= SEN6X_PARTICLES_4_10; i++) {
      sample.reading.sample.values[i] = i - SEN6X_PARTICLES_03_05;
    }

    int ch;
    while ((ch = getchar()) != EOF) {
      const char *line = serial_process_byte(&parser, ch, &sample);
      if (line) {
        sample.poll++;
        printf("I (123) test log\nSEN6X stale {}\n%s\n", line);
        fflush(stdout);
      }
    }

    return 0;
  }

  assert(strstr(request("@abc ping", NULL), "SEN6X abc {\"ok\":true"));
  assert(strstr(request("read", NULL), "no_poll_yet"));
  assert(strstr(request("clean", NULL), "sensor_not_ready"));

  assert(strstr(request("set report_interval 4", NULL), "invalid_setting"));
  assert(strstr(request("set report_interval 3601", NULL), "invalid_setting"));
  assert(
      strstr(request("set auto_clean_interval 255", NULL), "invalid_setting"));
  assert(strstr(request("set report_interval +42", NULL), "expected_integer"));
  assert(strstr(request("set report_interval 12x", NULL), "expected_integer"));
  assert(strstr(request("@xyz clean", &sample), "invalid_line"));
  assert(strstr(request("clean extra", &sample), "unknown_command"));

  for (unsigned i = 0; i < 200; i++) {
    assert(!serial_process_byte(&parser, 'a', &sample));
  }

  assert(strstr(request("clean", &sample), "invalid_line"));
  assert(!serial_process_byte(&parser, 0, &sample));
  assert(strstr(request("clean", &sample), "invalid_line"));
  assert(!serial_process_byte(&parser, '\r', &sample));
  assert(strstr(request("set adaptive_reporting 2", NULL), "invalid_setting"));
  assert(
      strstr(request("set report_learning_period 4", NULL), "invalid_setting"));
  assert(
      strstr(request("set report_max_interval 3601", NULL), "invalid_setting"));
  assert(s_actions == 0);

  assert(strstr(request("set report_interval 60", NULL),
                "\"report_interval\":60"));
  assert(strstr(request("clean", &sample), "\"queued\":true"));
  assert(strstr(request("pair", &sample), "\"ok\":false"));
  assert(strstr(request("router", NULL),
                "\"reporting_status\":\"ADAPTIVE_LEARNING\""));
  assert(strstr(request("router", NULL), "\"ota_received\":96,\"ota_total\":1024"));
  assert(strstr(request("router", NULL), "\"last_network_status\":null"));
  assert(strstr(request("read", &sample), "\"temperature\":-3.25"));
  assert(strstr(request("mass", &sample), "\"pm25\":13.5"));

  sample.reading.state = SEN6X_STATE_CLEANING;
  sample.reading.device_status = SEN6X_STATUS_UNAVAILABLE;
  assert(strstr(request("read", &sample), "\"temperature\":null"));
  assert(strstr(request("read", &sample), "\"device_status\":null"));
  return 0;
}
