#include <math.h>
#include <string.h>

#include "zigbee_common.h"

#include "ezbee/zcl/cluster/analog_input_desc.h"
#include "ezbee/zcl/cluster/basic_desc.h"
#include "ezbee/zcl/cluster/custom.h"
#include "ezbee/zcl/cluster/identify_desc.h"
#include "ezbee/zcl/cluster/simple_measurement.h"

#include "firmware_version.h"
#include "ota_image.h"
#include "zigbee_ota.h"
#include "zigbee_sensor.h"

#define SENSOR_IDENTITY_SIZE 34
#define SENSOR_DEVICE_ID 0x000c

static const char *TAG = "zigbee_sensor";

static void add_cluster(ezb_af_ep_desc_t endpoint,
                        ezb_zcl_cluster_desc_t cluster) {
  ESP_ERROR_CHECK(cluster != NULL ? ESP_OK : ESP_ERR_NO_MEM);
  check_zigbee(ezb_af_endpoint_add_cluster_desc(endpoint, cluster));
}

static ezb_af_ep_desc_t create_endpoint(uint8_t id) {
  const ezb_af_ep_config_t config = {
      .ep_id = id,
      .app_profile_id = EZB_AF_HA_PROFILE_ID,
      .app_device_id = SENSOR_DEVICE_ID,
  };

  ezb_af_ep_desc_t endpoint = ezb_af_create_endpoint_desc(&config);
  ESP_ERROR_CHECK(endpoint != NULL ? ESP_OK : ESP_ERR_NO_MEM);
  return endpoint;
}

static void add_basic_string(ezb_zcl_cluster_desc_t cluster, uint16_t attribute,
                             const char *text) {
  uint8_t data[33];
  size_t length = strlen(text);
  ESP_ERROR_CHECK(length < sizeof(data) ? ESP_OK : ESP_ERR_INVALID_SIZE);

  data[0] = length;
  memcpy(data + 1, text, length);
  check_zigbee(ezb_zcl_basic_cluster_desc_add_attr(cluster, attribute, data));
}

static void create_basic_cluster(ezb_af_ep_desc_t endpoint,
                                 const zigbee_sensor_profile_t *profile) {
  const ezb_zcl_basic_cluster_server_config_t config = {
      .zcl_version = EZB_ZCL_BASIC_ZCL_VERSION_DEFAULT_VALUE,
      .power_source = EZB_ZCL_BASIC_POWER_SOURCE_DC_SOURCE,
  };

  ezb_zcl_cluster_desc_t cluster =
      ezb_zcl_basic_create_cluster_desc(&config, EZB_ZCL_CLUSTER_SERVER);
  ESP_ERROR_CHECK(cluster != NULL ? ESP_OK : ESP_ERR_NO_MEM);

  add_basic_string(cluster, EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID,
                   profile->manufacturer);
  add_basic_string(cluster, EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID,
                   profile->model);
  add_basic_string(cluster, EZB_ZCL_ATTR_BASIC_SW_BUILD_ID_ID, ZIGBEE_BUILD_ID);

  const uint8_t hardware_version = OTA_HARDWARE_VERSION;
  check_zigbee(ezb_zcl_basic_cluster_desc_add_attr(
      cluster, EZB_ZCL_ATTR_BASIC_HW_VERSION_ID, &hardware_version));
  add_cluster(endpoint, cluster);
}

static ezb_zcl_cluster_desc_t
measurement_cluster(zigbee_measurement_type_t type) {
  const ezb_zcl_temperature_measurement_cluster_server_config_t temperature = {
      .measured_value = INT16_MIN,
      .min_measured_value = -4000,
      .max_measured_value = 8500,
  };
  const ezb_zcl_rel_humidity_measurement_cluster_server_config_t humidity = {
      .measured_value = UINT16_MAX,
      .max_measured_value = 10000,
  };
  const ezb_zcl_carbon_dioxide_measurement_cluster_server_config_t co2 = {
      .measured_value = NAN,
      .max_measured_value = 0.065534f,
  };

  switch (type) {
  case ZIGBEE_TEMPERATURE:
    return ezb_zcl_temperature_measurement_create_cluster_desc(
        &temperature, EZB_ZCL_CLUSTER_SERVER);
  case ZIGBEE_HUMIDITY:
    return ezb_zcl_rel_humidity_measurement_create_cluster_desc(
        &humidity, EZB_ZCL_CLUSTER_SERVER);
  case ZIGBEE_CO2:
    return ezb_zcl_carbon_dioxide_measurement_create_cluster_desc(
        &co2, EZB_ZCL_CLUSTER_SERVER);
  default:
    return NULL;
  }
}

static void add_status_cluster(ezb_af_ep_desc_t endpoint, uint16_t interval_s) {
  const ezb_zcl_custom_cluster_config_t status_config = {
      .cluster_id = SENSOR_STATUS_CLUSTER};
  ezb_zcl_cluster_desc_t status = ezb_zcl_custom_create_cluster_desc(
      &status_config, EZB_ZCL_CLUSTER_SERVER);
  ESP_ERROR_CHECK(status != NULL ? ESP_OK : ESP_ERR_NO_MEM);

  uint8_t sensor_model = UINT8_MAX;
  uint8_t sensor_state = 0;
  uint32_t device_status = UINT32_MAX;
  uint8_t identity[SENSOR_IDENTITY_SIZE + 1] = {SENSOR_IDENTITY_SIZE, 0xff,
                                                0xff};
  uint8_t particle_status = 0;

  uint8_t clean = 0;
  uint8_t interval_days = 0;
  uint16_t revision = 1;
  uint8_t access = EZB_ZCL_ATTR_ACCESS_READ | EZB_ZCL_ATTR_ACCESS_REPORTING;

  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_MODEL_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_ENUM8, access,
      &sensor_model));
  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_STATE_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_ENUM8, access,
      &sensor_state));
  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_DEVICE_STATUS_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_MAP32, access,
      &device_status));

  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_CLEAN_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_BOOL,
      EZB_ZCL_ATTR_ACCESS_WRITE_ONLY, &clean));
  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_CLEAN_INTERVAL_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_UINT8,
      EZB_ZCL_ATTR_ACCESS_READ_WRITE | EZB_ZCL_ATTR_ACCESS_PERSISTENT,
      &interval_days));

  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_IDENTITY_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_OCTSTR, access,
      identity));
  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_PARTICLE_STATUS_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_ENUM8, access,
      &particle_status));

  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_REPORT_INTERVAL_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_UINT16,
      EZB_ZCL_ATTR_ACCESS_READ_WRITE | EZB_ZCL_ATTR_ACCESS_PERSISTENT,
      &interval_s));

  uint8_t mode = REPORT_ADAPTIVE_LEARNING;
  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_REPORTING_STATUS_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_ENUM8,
      access, &mode));

  uint8_t adaptive = 1;
  uint16_t maximum_s = 3600;
  uint16_t learning_minutes = 60;
  uint8_t persistent =
      EZB_ZCL_ATTR_ACCESS_READ_WRITE | EZB_ZCL_ATTR_ACCESS_PERSISTENT;
  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_ADAPTIVE_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_BOOL, persistent,
      &adaptive));
  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_MAX_INTERVAL_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_UINT16,
      persistent, &maximum_s));
  check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
      status, SENSOR_LEARNING_ATTRIBUTE, EZB_ZCL_ATTR_TYPE_UINT16, persistent,
      &learning_minutes));

  if (ezb_zcl_cluster_get_attr_desc(status,
                                    EZB_ZCL_ATTR_GLOBAL_CLUSTER_REVISION_ID,
                                    EZB_ZCL_STD_MANUF_CODE) == NULL) {
    check_zigbee(ezb_zcl_custom_cluster_desc_add_attr(
        status, EZB_ZCL_ATTR_GLOBAL_CLUSTER_REVISION_ID,
        EZB_ZCL_ATTR_TYPE_UINT16, EZB_ZCL_ATTR_ACCESS_READ, &revision));
  }

  add_cluster(endpoint, status);
}

static ezb_zcl_attr_desc_t sensor_attribute(uint16_t id) {
  return ezb_zcl_get_attr_desc(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER,
                               EZB_ZCL_CLUSTER_SERVER, id,
                               EZB_ZCL_STD_MANUF_CODE);
}

static bool write_setting(uint16_t id, void *value) {
  return ezb_zcl_set_attr_value(
             SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER, EZB_ZCL_CLUSTER_SERVER, id,
             EZB_ZCL_STD_MANUF_CODE, value, true) == EZB_ZCL_STATUS_SUCCESS;
}

static bool read_setting(uint16_t id, void *value) {
  ezb_zcl_attr_desc_t attr = sensor_attribute(id);
  return attr && ezb_zcl_attr_desc_get_value(attr, value) == EZB_ERR_NONE;
}

bool zigbee_sensor_reporting(report_config_t *config) {
  uint8_t enabled;
  uint16_t maximum, minutes;
  uint16_t minimum = zigbee_sensor_report_interval(0);
  if (!minimum || !read_setting(SENSOR_ADAPTIVE_ATTRIBUTE, &enabled) ||
      enabled > 1 || !read_setting(SENSOR_MAX_INTERVAL_ATTRIBUTE, &maximum) ||
      maximum < 300 || maximum > 3600 || minimum > maximum ||
      !read_setting(SENSOR_LEARNING_ATTRIBUTE, &minutes) || minutes < 5 ||
      minutes > REPORT_MAX_MINUTES) {
    return false;
  }

  *config = (report_config_t){enabled, minimum, maximum, minutes};
  return true;
}

bool zigbee_sensor_set_reporting(uint16_t attribute, uint16_t value) {
  switch (attribute) {
  case SENSOR_ADAPTIVE_ATTRIBUTE: {
    uint8_t enabled = value;
    return value <= 1 && write_setting(attribute, &enabled);
  }
  case SENSOR_MAX_INTERVAL_ATTRIBUTE:
    return value >= 300 && value <= 3600 && write_setting(attribute, &value);
  case SENSOR_LEARNING_ATTRIBUTE:
    return value >= 5 && value <= REPORT_MAX_MINUTES &&
           write_setting(attribute, &value);
  default:
    return false;
  }
}

bool zigbee_sensor_request_clean(void) {
  uint8_t request = 1;
  return write_setting(SENSOR_CLEAN_ATTRIBUTE, &request);
}

bool zigbee_sensor_set_interval(bool cleaning, uint16_t value) {
  if (cleaning) {
    uint8_t days = value;
    return value < UINT8_MAX &&
           write_setting(SENSOR_CLEAN_INTERVAL_ATTRIBUTE, &days);
  }

  return value >= 5 && value <= 3600 &&
         write_setting(SENSOR_REPORT_INTERVAL_ATTRIBUTE, &value);
}

bool zigbee_sensor_settings(uint16_t *seconds, uint8_t *days) {
  *seconds = zigbee_sensor_report_interval(0);
  ezb_zcl_attr_desc_t attr = sensor_attribute(SENSOR_CLEAN_INTERVAL_ATTRIBUTE);
  return *seconds && attr &&
         ezb_zcl_attr_desc_get_value(attr, days) == EZB_ERR_NONE &&
         *days != UINT8_MAX;
}

uint16_t zigbee_sensor_report_interval(uint16_t fallback) {
  ezb_zcl_attr_desc_t attr = sensor_attribute(SENSOR_REPORT_INTERVAL_ATTRIBUTE);
  uint16_t seconds;
  if (!attr || ezb_zcl_attr_desc_get_value(attr, &seconds) != EZB_ERR_NONE ||
      seconds < 5 || seconds > 3600) {
    return fallback;
  }

  return seconds;
}

bool zigbee_sensor_poll_cleaning(uint8_t *interval_days) {
  ezb_zcl_attr_desc_t interval =
      sensor_attribute(SENSOR_CLEAN_INTERVAL_ATTRIBUTE);
  uint8_t days;
  if (interval &&
      ezb_zcl_attr_desc_get_value(interval, &days) == EZB_ERR_NONE &&
      days != UINT8_MAX) {
    *interval_days = days;
  }

  ezb_zcl_attr_desc_t attr = sensor_attribute(SENSOR_CLEAN_ATTRIBUTE);
  uint8_t requested = 0;
  if (!attr || ezb_zcl_attr_desc_get_value(attr, &requested) != EZB_ERR_NONE ||
      requested != 1) {
    return false;
  }

  uint8_t clear = 0;
  return ezb_zcl_attr_desc_set_value(attr, &clear) == EZB_ERR_NONE;
}

static void create_analog_endpoint(ezb_af_device_desc_t device,
                                   const zigbee_measurement_t *sensor) {
  ezb_af_ep_desc_t endpoint = create_endpoint(sensor->endpoint);
  const ezb_zcl_analog_input_cluster_server_config_t config = {
      .present_value = NAN,
      .status_flags = EZB_ZCL_ANALOG_INPUT_STATUS_FLAGS_FAULT,
  };

  ezb_zcl_cluster_desc_t cluster =
      ezb_zcl_analog_input_create_cluster_desc(&config, EZB_ZCL_CLUSTER_SERVER);
  ESP_ERROR_CHECK(cluster != NULL ? ESP_OK : ESP_ERR_NO_MEM);

  uint8_t description[33] = {0};
  ESP_ERROR_CHECK(strlen(sensor->description) < sizeof(description)
                      ? ESP_OK
                      : ESP_ERR_INVALID_SIZE);
  description[0] = strlen(sensor->description);
  memcpy(description + 1, sensor->description, description[0]);
  check_zigbee(ezb_zcl_analog_input_cluster_desc_add_attr(
      cluster, EZB_ZCL_ATTR_ANALOG_INPUT_DESCRIPTION_ID, description));
  add_cluster(endpoint, cluster);
  check_zigbee(ezb_af_device_add_endpoint_desc(device, endpoint));
}

void zigbee_sensor_register(const zigbee_sensor_profile_t *profile) {
  ezb_af_device_desc_t device = ezb_af_create_device_desc();
  ESP_ERROR_CHECK(device != NULL ? ESP_OK : ESP_ERR_NO_MEM);

  ezb_af_ep_desc_t endpoint = create_endpoint(SENSOR_ENDPOINT);
  create_basic_cluster(endpoint, profile);
  zigbee_ota_add_cluster(endpoint);
  add_cluster(endpoint, ezb_zcl_identify_create_cluster_desc(
                            NULL, EZB_ZCL_CLUSTER_SERVER));

  for (size_t i = 0; i < profile->count; i++) {
    const zigbee_measurement_t *field = &profile->measurements[i];
    if (field->type != ZIGBEE_ANALOG) {
      add_cluster(endpoint, measurement_cluster(field->type));
    }
  }

  add_status_cluster(endpoint, profile->interval_s);
  check_zigbee(ezb_af_device_add_endpoint_desc(device, endpoint));

  for (size_t i = 0; i < profile->count; i++) {
    const zigbee_measurement_t *field = &profile->measurements[i];
    if (field->type == ZIGBEE_ANALOG) {
      create_analog_endpoint(device, field);
    }
  }

  check_zigbee(ezb_af_device_desc_register(device));
  zigbee_ota_start(SENSOR_ENDPOINT);
}

static bool publish(uint8_t endpoint, uint16_t cluster, uint16_t attribute,
                    const void *value, bool report) {
  ezb_zcl_status_t status = ezb_zcl_set_attr_value(
      endpoint, cluster, EZB_ZCL_CLUSTER_SERVER, attribute,
      EZB_ZCL_STD_MANUF_CODE, (void *)value, false);
  if (status != EZB_ZCL_STATUS_SUCCESS) {
    ESP_LOGW(TAG,
             "Attribute update failed on endpoint %u, cluster 0x%04x: 0x%x",
             endpoint, cluster, status);
    return false;
  }

  if (!report) {
    return true;
  }

  const ezb_zcl_report_attr_cmd_t command = {
      .cmd_ctrl =
          {
              .dst_addr.addr_mode = EZB_ADDR_MODE_NONE,
              .src_ep = endpoint,
              .cluster_id = cluster,
              .fc.direction = EZB_ZCL_CMD_DIRECTION_TO_CLI,
              .fc.dis_default_rsp = true,
          },
      .payload.attr_id = attribute,
  };

  ezb_err_t err = ezb_zcl_report_attr_cmd_req(&command);
  if (err != EZB_ERR_NONE) {
    ESP_LOGD(TAG, "Report deferred for endpoint %u, cluster 0x%04x: 0x%x",
             endpoint, cluster, err);
  }
  return err == EZB_ERR_NONE;
}

bool zigbee_sensor_reporting_status(report_mode_t mode, bool report) {
  uint8_t value = mode;
  return publish(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER,
                 SENSOR_REPORTING_STATUS_ATTRIBUTE, &value, report);
}

void zigbee_sensor_identity(const char serial[32], uint16_t firmware,
                            bool report) {
  uint8_t data[SENSOR_IDENTITY_SIZE + 1] = {SENSOR_IDENTITY_SIZE, firmware >> 8,
                                            firmware & 0xff};
  memcpy(data + 3, serial, strnlen(serial, 32));
  publish(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER, SENSOR_IDENTITY_ATTRIBUTE,
          data, report);
}

void zigbee_sensor_status(uint8_t model, uint8_t state, uint32_t device_status,
                          uint8_t particle_status, bool report) {
  publish(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER,
          SENSOR_PARTICLE_STATUS_ATTRIBUTE, &particle_status, report);
  publish(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER,
          SENSOR_DEVICE_STATUS_ATTRIBUTE, &device_status, report);
  publish(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER, SENSOR_MODEL_ATTRIBUTE,
          &model, report);
  publish(SENSOR_ENDPOINT, SENSOR_STATUS_CLUSTER, SENSOR_STATE_ATTRIBUTE,
          &state, report);
}

bool zigbee_sensor_measurement(const zigbee_measurement_t *field, float value,
                               bool report) {
  switch (field->type) {
  case ZIGBEE_TEMPERATURE: {
    int16_t temperature =
        value >= -40 && value <= 85 ? lroundf(value * 100) : INT16_MIN;
    return publish(SENSOR_ENDPOINT, EZB_ZCL_CLUSTER_ID_TEMPERATURE_MEASUREMENT,
                   0, &temperature, report);
  }
  case ZIGBEE_HUMIDITY: {
    uint16_t humidity =
        value >= 0 && value <= 100 ? lroundf(value * 100) : UINT16_MAX;
    return publish(SENSOR_ENDPOINT, EZB_ZCL_CLUSTER_ID_REL_HUMIDITY_MEASUREMENT,
                   0, &humidity, report);
  }
  case ZIGBEE_CO2:
    value /= 1000000.0f;
    return publish(SENSOR_ENDPOINT,
                   EZB_ZCL_CLUSTER_ID_CARBON_DIOXIDE_MEASUREMENT, 0, &value,
                   report);
  case ZIGBEE_ANALOG: {
    uint8_t status =
        isfinite(value) ? 0 : EZB_ZCL_ANALOG_INPUT_STATUS_FLAGS_FAULT;
    if (!publish(field->endpoint, EZB_ZCL_CLUSTER_ID_ANALOG_INPUT,
                 EZB_ZCL_ATTR_ANALOG_INPUT_STATUS_FLAGS_ID, &status, false)) {
      return false;
    }
    return publish(field->endpoint, EZB_ZCL_CLUSTER_ID_ANALOG_INPUT,
                   EZB_ZCL_ATTR_ANALOG_INPUT_PRESENT_VALUE_ID, &value, report);
  }
  }
  return false;
}

void zigbee_sensor_deliver(const zigbee_measurement_t *field,
                           report_channel_t *channel, uint32_t now_s, float raw,
                           float output, bool report) {
  float live = isfinite(output) ? raw : NAN;
  if (!report) {
    zigbee_sensor_measurement(field, live, false);
    return;
  }

  if (zigbee_sensor_measurement(field, output, true)) {
    reporting_sent(channel, now_s, output);
  } else {
    reporting_failed(channel, now_s);
  }

  if (isfinite(output) && output != live) {
    zigbee_sensor_measurement(field, live, false);
  }
}
