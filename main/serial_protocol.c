#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_timer.h"
#include "firmware_version.h"
#include "serial_protocol.h"
#include "zigbee_router.h"

static const char *const fields[SEN6X_VALUE_COUNT] = {
    [SEN6X_PM1] = "pm1",
    [SEN6X_PM2_5] = "pm25",
    [SEN6X_PM4] = "pm4",
    [SEN6X_PM10] = "pm10",

    [SEN6X_TEMPERATURE] = "temperature",
    [SEN6X_HUMIDITY] = "humidity",
    [SEN6X_CO2] = "co2",
    [SEN6X_VOC_INDEX] = "voc_index",
    [SEN6X_NOX_INDEX] = "nox_index",
    [SEN6X_FORMALDEHYDE] = "formaldehyde",

    [SEN6X_PARTICLES_03_05] = "particles_03_05",
    [SEN6X_PARTICLES_05_1] = "particles_05_1",
    [SEN6X_PARTICLES_1_25] = "particles_1_25",
    [SEN6X_PARTICLES_25_4] = "particles_25_4",
    [SEN6X_PARTICLES_4_10] = "particles_4_10",
};

static int sensor_json(char *out, size_t size,
                       const serial_snapshot_t *snapshot, bool mass) {
  static const char *const states[] = {"absent",      "starting", "ready",
                                       "unsupported", "error",    "cleaning"};
  static const char *const particles[] = {
      "unavailable", "partial",       "complete",
      "fan_warning", "fault_latched", "status_unknown",
  };

  const sen6x_reading_t *reading = &snapshot->reading;
  const sen6x_model_info_t *model = sen6x_model_info(reading->model);

  char serial[68] = "null", version[16] = "null", flags[16] = "null",
       age[24] = "null";
  if (reading->identity.serial[0]) {
    size_t n = 0;
    serial[n++] = '"';
    for (size_t i = 0;
         i < sizeof(reading->identity.serial) && reading->identity.serial[i];
         i++) {
      char ch = reading->identity.serial[i];
      if (ch == '"' || ch == '\\') {
        serial[n++] = '\\';
      }

      serial[n++] = ch;
    }

    serial[n++] = '"';
    serial[n] = 0;
  }

  uint16_t fw = reading->identity.firmware;
  if (fw != SEN6X_FIRMWARE_UNKNOWN) {
    snprintf(version, sizeof(version), "\"%u.%u\"", sen6x_firmware_major(fw),
             sen6x_firmware_minor(fw));
  }

  if (reading->device_status != SEN6X_STATUS_UNAVAILABLE) {
    snprintf(flags, sizeof(flags), "%" PRIu32, reading->device_status);
  }

  if (reading->state == SEN6X_STATE_READY) {
    snprintf(age, sizeof(age), "%" PRId64,
             (esp_timer_get_time() - snapshot->sample_us) / 1000);
  }

  int used = snprintf(
      out, size,
      "{\"ok\":true,\"poll\":%" PRIu32
      ",\"result\":%d,\"sample_age_ms\":%s,\"sensor_status\":\"%s\","
      "\"sensor_model\":%s%s%s,\"sensor_serial\":%s,\"sensor_firmware\":%s,"
      "\"device_status\":%s,"
      "\"particle_status\":\"%s\",\"%s\":{",
      snapshot->poll, snapshot->result, age, states[reading->state],
      model ? "\"" : "", model ? model->name : "null", model ? "\"" : "",
      serial, version, flags, particles[sen6x_particle_status(reading)],
      mass ? "mass_ug_m3" : "values");

  unsigned first = mass ? SEN6X_PM1 : SEN6X_FIRST_ZIGBEE_VALUE;
  unsigned end = mass ? SEN6X_PM1 + SEN6X_PM_MASS_COUNT : SEN6X_VALUE_COUNT;

  for (unsigned i = first; i < end; i++) {
    if (used < 0 || (size_t)used >= size) {
      return -1;
    }

    char value[24] = "null";
    if (reading->state == SEN6X_STATE_READY &&
        isfinite(reading->sample.values[i])) {
      snprintf(value, sizeof(value), "%.7g", reading->sample.values[i]);
    }

    int n = snprintf(out + used, size - used, "%s\"%s\":%s",
                     i == first ? "" : ",", fields[i], value);
    if (n < 0) {
      return -1;
    }

    used += n;
  }

  if ((size_t)used + 3 > size) {
    return -1;
  }

  memcpy(out + used, "}}", 3);
  return used + 2;
}

static int network_json(char *out, size_t size, const router_reply_t *reply) {
  static const char *const states[] = {"joining", "online", "recovering"};

  static const char *const modes[] = {
      [REPORT_CYCLIC] = "CYCLIC",
      [REPORT_ADAPTIVE_LEARNING] = "ADAPTIVE_LEARNING",
      [REPORT_ADAPTIVE] = "ADAPTIVE",
  };
  const router_statistics_t *s = &reply->statistics;
  char channel[5] = "null", status[5] = "null";
  if (s->channel >= 11 && s->channel <= 26) {
    snprintf(channel, sizeof(channel), "%u", s->channel);
  }

  if (s->last_network_status != UINT8_MAX) {
    snprintf(status, sizeof(status), "%u", s->last_network_status);
  }

  return snprintf(
      out, size,
      "{\"ok\":true,\"network_state\":\"%s\",\"ota_phase\":\"%s\","
      "\"ota_received\":%" PRIu32 ",\"ota_total\":%" PRIu32 ","
      "\"reporting_status\":\"%s\",\"zigbee_"
      "channel\":%s,\"tx_power\":%d,"
      "\"router_children\":%u,\"child_capacity\":%u,\"router_neighbors\":%u,"
      "\"router_routes\":%u,"
      "\"uptime\":%" PRIu32 ",\"reset_reason\":%u,\"heap_free\":%" PRIu32
      ",\"heap_minimum\":%" PRIu32 ",\"relayed_packets\":%" PRIu32
      ",\"tx_retries\":%" PRIu32 ",\"tx_failures\":%" PRIu32
      ",\"route_discoveries\":%" PRIu32 ",\"buffer_failures\":%" PRIu32
      ",\"commissioning_attempts\":%" PRIu32 ",\"last_network_status\":%s}",
      states[s->network_state], reply->ota_phase, reply->ota_received,
      reply->ota_total, modes[reply->reporting_status], channel, s->tx_power,
      s->children, s->child_capacity, s->neighbors, s->routes, s->uptime,
      s->reset_reason, s->free_heap, s->minimum_free_heap, s->relayed_packets,
      s->tx_retries, s->tx_failures, s->route_discoveries, s->buffer_failures,
      s->commissioning_attempts, status);
}

static int error_json(char *out, size_t size, const char *error) {
  return snprintf(out, size, "{\"ok\":false,\"error\":\"%s\"}", error);
}

static const char *json_number(char buffer[24], float value) {
  if (!isfinite(value)) {
    return "null";
  }
  snprintf(buffer, 24, "%.7g", value);
  return buffer;
}

static int reporting_json(char *out, size_t size,
                          const serial_snapshot_t *snapshot) {
  uint32_t now = esp_timer_get_time() / 1000000;
  int used = snprintf(out, size, "{\"ok\":true,\"reporting\":{");
  for (unsigned i = 0; i < REPORT_COUNT; i++) {
    const report_stats_t *s = &snapshot->reporting[i];
    char current[24], noise[24], threshold[24], last[24], age[16] = "null";
    if (s->sent) {
      snprintf(age, sizeof(age), "%" PRIu32, now - s->sent_s);
    }

    if (used < 0 || (size_t)used >= size) {
      return -1;
    }
    int n =
        snprintf(out + used, size - used,
                 "%s\"%s\":{\"value\":%s,\"noise\":%s,\"threshold\":%s,"
                 "\"last\":%s,\"age_s\":%s}",
                 i ? "," : "", fields[REPORT_FIRST + i],
                 json_number(current, s->current), json_number(noise, s->noise),
                 json_number(threshold, s->threshold),
                 json_number(last, s->sent ? s->last : NAN), age);
    if (n < 0) {
      return -1;
    }
    used += n;
  }
  if ((size_t)used + 3 > size) {
    return -1;
  }
  memcpy(out + used, "}}", 3);
  return used + 2;
}

static int execute(char *out, size_t size, char *cmd,
                   const serial_snapshot_t *snapshot) {
  if (!strcmp(cmd, "ping")) {
    return snprintf(out, size, "{\"ok\":true,\"protocol\":1,\"pong\":true}");
  }

  if (!strcmp(cmd, "help")) {
    return snprintf(out, size,
                    "{\"ok\":true,\"commands\":[\"ping\",\"help\",\"info\","
                    "\"read\",\"mass\","
                    "\"router\",\"reporting\",\"settings\","
                    "\"set adaptive_reporting 0..1\","
                    "\"set report_max_interval 300..3600\","
                    "\"set report_learning_period 5..120\","
                    "\"set report_interval "
                    "5..3600\",\"set auto_clean_interval 0..254\","
                    "\"clean\",\"publish\",\"pair\"]}");
  }

  if (!strcmp(cmd, "info")) {
    return snprintf(
        out, size,
        "{\"ok\":true,\"protocol\":1,\"firmware\":\"%s\",\"uptime_ms\":%" PRId64
        "}",
        FIRMWARE_VERSION, esp_timer_get_time() / 1000);
  }

  if (!strcmp(cmd, "read") || !strcmp(cmd, "mass")) {
    return snapshot ? sensor_json(out, size, snapshot, !strcmp(cmd, "mass"))
                    : error_json(out, size, "no_poll_yet");
  }

  if (!strcmp(cmd, "reporting")) {
    return snapshot ? reporting_json(out, size, snapshot)
                    : error_json(out, size, "no_poll_yet");
  }

  router_command_t action;
  uint16_t value = 0;
  if (!strcmp(cmd, "router")) {
    action = ROUTER_DIAGNOSTICS;
  } else if (!strcmp(cmd, "settings")) {
    action = ROUTER_SETTINGS;
  } else if (!strcmp(cmd, "pair")) {
    action = ROUTER_PAIR;
  } else if (!strcmp(cmd, "publish")) {
    action = ROUTER_PUBLISH;
  } else if (!strcmp(cmd, "clean")) {
    if (!snapshot || snapshot->reading.state != SEN6X_STATE_READY) {
      return error_json(out, size, "sensor_not_ready");
    }

    action = ROUTER_CLEAN;
  } else if (!strncmp(cmd, "set ", 4)) {
    char *number = strchr(cmd + 4, ' ');
    if (!number || !number[1] || strlen(number + 1) > 4 ||
        strspn(number + 1, "0123456789") != strlen(number + 1)) {
      return error_json(out, size, "expected_integer");
    }

    *number++ = 0;
    value = (uint16_t)strtoul(number, NULL, 10);

    if (!strcmp(cmd + 4, "report_interval") && value >= 5 && value <= 3600) {
      action = ROUTER_SET_REPORT;
    } else if (!strcmp(cmd + 4, "adaptive_reporting") && value <= 1) {
      action = ROUTER_SET_ADAPTIVE;
    } else if (!strcmp(cmd + 4, "report_max_interval") && value >= 300 &&
               value <= 3600) {
      action = ROUTER_SET_MAXIMUM;
    } else if (!strcmp(cmd + 4, "report_learning_period") && value >= 5 &&
               value <= REPORT_MAX_MINUTES) {
      action = ROUTER_SET_LEARNING;
    } else if (!strcmp(cmd + 4, "auto_clean_interval") && value <= 254) {
      action = ROUTER_SET_CLEANING;
    } else {
      return error_json(out, size, "invalid_setting_or_range");
    }
  } else {
    return error_json(out, size, "unknown_command");
  }

  router_reply_t reply = {0};
  esp_err_t err = zigbee_router_command(action, value, &reply);
  if (err != ESP_OK) {
    return error_json(out, size,
                      err == ESP_ERR_INVALID_STATE
                          ? "router_busy_or_wrong_state"
                          : "router_failure");
  }

  if (action == ROUTER_DIAGNOSTICS) {
    return network_json(out, size, &reply);
  }

  if (action == ROUTER_SETTINGS || !strncmp(cmd, "set ", 4)) {
    const report_config_t *config = &reply.reporting;
    if ((action == ROUTER_SET_REPORT && config->minimum_s != value) ||
        (action == ROUTER_SET_MAXIMUM && config->maximum_s != value) ||
        (action == ROUTER_SET_LEARNING && config->learning_minutes != value) ||
        (action == ROUTER_SET_ADAPTIVE && config->adaptive != value) ||
        (action == ROUTER_SET_CLEANING && reply.clean_days != value)) {
      return error_json(out, size, "readback_mismatch");
    }

    return snprintf(
        out, size,
        "{\"ok\":true,\"report_interval\":%u,\"auto_clean_interval\":%u,"
        "\"adaptive_reporting\":%s,\"report_max_interval\":%u,\"report_"
        "learning_period\":%u}",
        config->minimum_s, reply.clean_days,
        config->adaptive ? "true" : "false", config->maximum_s,
        config->learning_minutes);
  }

  return snprintf(out, size, "{\"ok\":true,\"queued\":true}");
}

const char *serial_process_byte(serial_protocol_t *p, unsigned char byte,
                                const serial_snapshot_t *snapshot) {
  if (byte != '\r' && byte != '\n') {
    if (byte < 32 || byte > 126 || p->used >= sizeof(p->line) - 1) {
      p->invalid = true;
    } else if (!p->invalid) {
      p->line[p->used++] = byte;
    }

    return NULL;
  }

  if (!p->used && !p->invalid) {
    return NULL;
  }

  p->line[p->used] = 0;
  char *cmd = p->line;
  const char *tag = "0";

  if (*cmd == '@') {
    size_t n = strspn(cmd + 1, "0123456789abcdef");
    if (n && n <= 8 && cmd[n + 1] == ' ') {
      tag = cmd + 1;
      cmd[n + 1] = 0;
      cmd += n + 2;
    } else {
      p->invalid = true;
    }
  }

  int prefix = snprintf(p->response, sizeof(p->response), "SEN6X %s ", tag);
  char *out = p->response + prefix;
  size_t size = sizeof(p->response) - prefix;
  int n = p->invalid ? error_json(out, size, "invalid_line")
                     : execute(out, size, cmd, snapshot);
  if (n < 0 || (size_t)n >= size) {
    error_json(out, size, "response_overflow");
  }

  p->used = 0;
  p->invalid = false;
  return p->response;
}
