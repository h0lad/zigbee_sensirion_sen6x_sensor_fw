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

ezb_zcl_attr_desc_t ezb_zcl_get_attr_desc(uint8_t endpoint, uint16_t cluster,
                                          uint8_t role, uint16_t attribute,
                                          uint16_t manufacturer) {
  assert(endpoint == 1 && cluster == 0xfc00 && role == EZB_ZCL_CLUSTER_SERVER);
  if (attribute == 8)
    return &s_adaptive;
  if (attribute == 9)
    return &s_maximum;
  if (attribute == 10)
    return &s_learning;
  if (attribute == 7) {
    return &s_seconds;
  }

  assert((attribute == 3 || attribute == 4) &&
         manufacturer == EZB_ZCL_STD_MANUF_CODE);
  return attribute == 3 ? &s_clean : &s_interval;
}

ezb_err_t ezb_zcl_attr_desc_get_value(ezb_zcl_attr_desc_t attr, void *value) {
  if (attr == &s_seconds || attr == &s_maximum || attr == &s_learning) {
    *(uint16_t *)value = *(uint16_t *)attr;
    return EZB_ERR_NONE;
  }

  *(uint8_t *)value = *(uint8_t *)attr;
  return EZB_ERR_NONE;
}

ezb_err_t ezb_zcl_attr_desc_set_value(ezb_zcl_attr_desc_t attr,
                                      const void *value) {
  *(uint8_t *)attr = *(const uint8_t *)value;
  return EZB_ERR_NONE;
}

ezb_zcl_status_t ezb_zcl_set_attr_value(uint8_t endpoint, uint16_t cluster,
                                        uint8_t role, uint16_t attribute,
                                        uint16_t manufacturer, void *value,
                                        bool check_access) {
  assert(role == EZB_ZCL_CLUSTER_SERVER &&
         manufacturer == EZB_ZCL_STD_MANUF_CODE);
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
  } else if (cluster == 0xfc00 && attribute == 6) {
    assert(*(uint8_t *)value == 3);
  } else if (cluster == 0xfc00 && attribute == 5) {
    const uint8_t *data = value;
    assert(data[0] == 34 && data[1] == 2 && data[2] == 17);
    assert(data[3] == 'A' && data[4] == '9' && data[5] == 0 && data[34] == 0);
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
  s_reports++;
  return s_fail ? 1 : EZB_ERR_NONE;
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
  return 0;
}
