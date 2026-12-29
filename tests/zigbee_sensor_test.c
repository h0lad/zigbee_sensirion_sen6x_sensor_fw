#include <assert.h>
#include <math.h>

#include "zigbee_common.h"
#include "zigbee_sensor.h"

static float s_analog;
static uint8_t s_fault;
static int16_t s_temperature;
static unsigned s_reports;
static uint8_t s_clean;
static uint8_t s_interval;
static uint16_t s_seconds;
static uint8_t s_adaptive;
static uint16_t s_maximum, s_learning;
static bool s_fail;
static bool s_read_error;
static int s_missing = -1;
static int s_reject = -1;
static uint16_t s_humidity;
static float s_co2;
static float s_reported;

ezb_zcl_attr_desc_t ezb_zcl_get_attr_desc(uint8_t endpoint, uint16_t cluster,
                                          uint8_t role, uint16_t attribute,
                                          uint16_t manufacturer) {
  assert(endpoint == 1 && cluster == 0xfc00 && role == EZB_ZCL_CLUSTER_SERVER);
  assert(manufacturer == EZB_ZCL_STD_MANUF_CODE);
  if (attribute == s_missing) {
    return NULL;
  }
  switch (attribute) {
  case 3:
    return &s_clean;
  case 4:
    return &s_interval;
  case 7:
    return &s_seconds;
  case 8:
    return &s_adaptive;
  case 9:
    return &s_maximum;
  case 10:
    return &s_learning;
  default:
    return NULL;
  }
}

ezb_err_t ezb_zcl_attr_desc_get_value(ezb_zcl_attr_desc_t attr, void *value) {
  if (s_read_error) {
    return 1;
  }
  if (attr == &s_seconds || attr == &s_maximum || attr == &s_learning) {
    *(uint16_t *)value = *(uint16_t *)attr;
    return EZB_ERR_NONE;
  }

  *(uint8_t *)value = *(uint8_t *)attr;
  return EZB_ERR_NONE;
}

ezb_zcl_status_t ezb_zcl_set_attr_value(uint8_t endpoint, uint16_t cluster,
                                        uint8_t role, uint16_t attribute,
                                        uint16_t manufacturer, void *value,
                                        bool check_access) {
  assert(role == EZB_ZCL_CLUSTER_SERVER &&
         manufacturer == EZB_ZCL_STD_MANUF_CODE);
  if (attribute == s_reject) {
    return 1;
  }
  if (check_access) {
    assert(endpoint == 1 && cluster == 0xfc00);
    if (attribute == 7 || attribute == 9 || attribute == 10) {
      *(uint16_t *)ezb_zcl_get_attr_desc(endpoint, cluster, role, attribute,
                                         manufacturer) = *(uint16_t *)value;
    } else {
      assert(attribute == 3 || attribute == 4 || attribute == 8);
      *(uint8_t *)ezb_zcl_get_attr_desc(endpoint, cluster, role, attribute,
                                        manufacturer) = *(uint8_t *)value;
    }

    return EZB_ZCL_STATUS_SUCCESS;
  }

  if (cluster == 0x000c) {
    assert(endpoint == 9);
    if (attribute == 0x0055) {
      s_analog = *(float *)value;
    } else {
      assert(attribute == 0x006f);
      s_fault = *(uint8_t *)value;
    }
  } else if (cluster == 0xfc00 && attribute == 11) {
    assert(*(uint8_t *)value == REPORT_ADAPTIVE);
  } else if (cluster == 0xfc00 && attribute == 6) {
    assert(*(uint8_t *)value == 3);
  } else if (cluster == 0xfc00 && attribute == 5) {
    const uint8_t *data = value;
    assert(data[0] == 34 && data[1] == 2 && data[2] == 17);
    assert(data[3] == 'A' && data[4] == '9' && data[5] == 0 && data[34] == 0);
  } else if (cluster == 0x0405) {
    s_humidity = *(uint16_t *)value;
  } else if (cluster == 0x040d) {
    s_co2 = *(float *)value;
  } else if (cluster == 0x0402) {
    assert(endpoint == 1 && attribute == 0);
    s_temperature = *(int16_t *)value;
  } else {
    assert(cluster == 0xfc00 && endpoint == 1 && attribute <= 2);
    if (attribute == SENSOR_DEVICE_STATUS_ATTRIBUTE) {
      assert(*(uint32_t *)value == 0x00200810);
    }
  }

  return EZB_ZCL_STATUS_SUCCESS;
}

ezb_err_t
ezb_zcl_report_attr_cmd_req(const ezb_zcl_report_attr_cmd_t *command) {
  assert(command->cmd_ctrl.src_ep == 1 || command->cmd_ctrl.src_ep == 9);
  s_reported = s_analog;
  s_reports++;
  return s_fail ? 1 : EZB_ERR_NONE;
}

static void test_configuration_failures(void) {
  report_config_t current = {true, 30, 3600, 60};
  for (int id = 7; id <= 10; id++) {
    s_missing = id;
    assert(!zigbee_sensor_reporting(&current));
    assert(current.minimum_s == 30 && current.maximum_s == 3600 &&
           current.learning_minutes == 60 && current.adaptive);
  }
  s_missing = -1;
  s_read_error = true;
  assert(!zigbee_sensor_reporting(&current));
  s_read_error = false;

  s_reject = 9;
  assert(!zigbee_sensor_set_reporting(9, 3600));
  s_reject = -1;
  assert(zigbee_sensor_reporting(&current) && current.maximum_s == 1800);

  s_seconds = 3600;
  assert(!zigbee_sensor_reporting(&current));
  s_seconds = 120;
  s_adaptive = 255;
  assert(!zigbee_sensor_reporting(&current));
  s_adaptive = 1;
}

static void test_delivery_failures(void) {
  const zigbee_measurement_t pm = {.type = ZIGBEE_ANALOG, .endpoint = 9};
  report_channel_t c = {0};
  unsigned initial = s_reports;
  zigbee_sensor_deliver(&pm, &c, 0, 13, 12, false);
  assert(!c.stats.sent && s_reports == initial && s_analog == 13);

  zigbee_sensor_deliver(&pm, &c, 1, 13, 12, true);
  assert(c.stats.sent && c.stats.last == 12 && s_reported == 12 &&
         s_analog == 13);

  s_reject = 0x006f;
  zigbee_sensor_deliver(&pm, &c, 2, 35, 34, true);
  s_reject = 0x0055;
  zigbee_sensor_deliver(&pm, &c, 3, 36, 35, true);
  assert(s_reports == initial + 1 && c.stats.last == 12 && c.stats.sent_s == 1);

  s_reject = -1;
  s_fail = true;
  zigbee_sensor_deliver(&pm, &c, 5, 38, 37, true);
  assert(c.stats.last == 12 && c.retry_s == 4 && s_analog == 38);

  s_fail = false;
  zigbee_sensor_deliver(&pm, &c, 9, 40, 39, true);
  assert(c.stats.last == 39 && !c.retry_s && s_analog == 40 &&
         s_reported == 39);
  zigbee_sensor_deliver(&pm, &c, 10, -10, NAN, true);
  assert(isnan(s_analog) && isnan(s_reported) && s_fault);
}

static void test_wire_units(void) {
  const zigbee_measurement_t humidity = {.type = ZIGBEE_HUMIDITY};
  const zigbee_measurement_t co2 = {.type = ZIGBEE_CO2};
  assert(zigbee_sensor_measurement(&humidity, 100, true) &&
         s_humidity == 10000);
  assert(zigbee_sensor_measurement(&humidity, NAN, true) &&
         s_humidity == UINT16_MAX);
  assert(zigbee_sensor_measurement(&co2, 40000, true) &&
         fabsf(s_co2 - 0.04f) < 1e-6f);
  assert(zigbee_sensor_measurement(&co2, NAN, true) && isnan(s_co2));
}

int main(void) {
  const char serial[32] = "A9";
  zigbee_sensor_identity(serial, 0x0211, false);

  s_seconds = 4;
  assert(zigbee_sensor_report_interval(30) == 30);
  s_seconds = 5;
  assert(zigbee_sensor_report_interval(30) == 5);
  s_seconds = 3600;
  assert(zigbee_sensor_report_interval(30) == 3600);
  s_seconds = 3601;
  assert(zigbee_sensor_report_interval(30) == 30);

  uint8_t days = 0;
  uint16_t seconds;
  assert(!zigbee_sensor_settings(&seconds, &days));
  assert(!zigbee_sensor_set_interval(false, 4));
  assert(!zigbee_sensor_set_interval(true, 255));
  assert(zigbee_sensor_set_interval(false, 120));
  assert(zigbee_sensor_set_interval(true, 3));
  assert(zigbee_sensor_settings(&seconds, &days) && seconds == 120 &&
         days == 3);
  s_interval = 7;
  assert(!zigbee_sensor_poll_cleaning(&days) && days == 7);
  s_interval = UINT8_MAX;
  assert(!zigbee_sensor_poll_cleaning(&days) && days == 7);

  assert(zigbee_sensor_request_clean());
  s_read_error = true;
  assert(!zigbee_sensor_poll_cleaning(&days) && s_clean == 1);
  s_read_error = false;
  s_reject = SENSOR_CLEAN_ATTRIBUTE;
  assert(!zigbee_sensor_poll_cleaning(&days) && s_clean == 1);
  s_reject = -1;
  assert(zigbee_sensor_poll_cleaning(&days));
  assert(!zigbee_sensor_poll_cleaning(&days));

  zigbee_measurement_t fields[] = {
      {.type = ZIGBEE_ANALOG, .endpoint = 9, .description = "Voltage"},
      {.type = ZIGBEE_TEMPERATURE},
  };

  report_config_t config;
  assert(!zigbee_sensor_reporting(&config));
  assert(!zigbee_sensor_set_reporting(8, 2));
  assert(!zigbee_sensor_set_reporting(9, 299));
  assert(!zigbee_sensor_set_reporting(10, 121));
  assert(zigbee_sensor_set_reporting(8, 1));
  assert(zigbee_sensor_set_reporting(9, 1800));
  assert(zigbee_sensor_set_reporting(10, 60));
  assert(zigbee_sensor_reporting(&config));
  assert(config.adaptive && config.maximum_s == 1800 &&
         config.learning_minutes == 60 && config.minimum_s == 120);

  zigbee_sensor_status(1, 2, 0x00200810, 3, false);
  assert(zigbee_sensor_measurement(&fields[0], NAN, false));
  assert(zigbee_sensor_measurement(&fields[1], -5.25f, false));
  assert(s_temperature == -525 && isnan(s_analog) && s_fault && !s_reports);
  zigbee_sensor_status(1, 2, 0x00200810, 3, true);
  assert(zigbee_sensor_measurement(&fields[0], 3.25f, true));
  assert(s_analog == 3.25f && !s_fault && s_reports == 5);
  assert(zigbee_sensor_measurement(&fields[0], 4, false));
  assert(s_analog == 4 && s_reports == 5);
  s_fail = true;
  assert(!zigbee_sensor_measurement(&fields[1], 20, true));
  s_fail = false;

  unsigned before = s_reports;
  assert(zigbee_sensor_reporting_status(REPORT_ADAPTIVE, true));
  assert(s_reports == before + 1);
  s_reject = 11;
  assert(!zigbee_sensor_reporting_status(REPORT_ADAPTIVE, true));
  s_reject = -1;
  test_configuration_failures();
  test_delivery_failures();
  test_wire_units();
  return 0;
}
