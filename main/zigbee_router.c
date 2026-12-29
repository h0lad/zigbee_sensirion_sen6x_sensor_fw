#include <math.h>
#include <string.h>

#include "esp_random.h"
#include "esp_timer.h"
#include "zigbee_common.h"

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "router_diagnostics.h"
#include "router_health.h"
#include "zigbee_ota.h"
#include "zigbee_router.h"

#define ROUTER_READY BIT0
#define ROUTER_FRAMEWORK_READY BIT1
#define ROUTER_REFRESH BIT2
#define ROUTER_HEALTH_STOPPED BIT3

#define ZIGBEE_ALL_CHANNELS 0x07fff800UL
#define ZIGBEE_TX_POWER_DBM 20

static const char *TAG = "zigbee_router";

static const zigbee_sensor_profile_t *s_profile;
static report_config_t s_config;
static report_channel_t s_channels[REPORT_COUNT];

static EventGroupHandle_t s_events;
static router_retry_t s_retry;
static bool s_commissioning_active;
static bool s_network_lost;

static int64_t s_attempt_started;
static uint32_t s_commissioning_attempts;
static uint8_t s_last_network_status = UINT8_MAX;

static bool initialized(void) {
  return (xEventGroupGetBits(s_events) & ROUTER_READY) != 0;
}

static void schedule_commissioning(void) {
  if (!s_commissioning_active) {
    router_retry_schedule(&s_retry, esp_timer_get_time(), esp_random() % 1001);
  }
}

static void start_commissioning(ezb_bdb_comm_mode_mask_t mode) {
  ezb_nwk_set_tx_power(ZIGBEE_TX_POWER_DBM);
  if (mode == EZB_BDB_MODE_INITIALIZATION) {
    ezb_bdb_set_router_rejoin_required(true);
  }

  s_commissioning_active = true;
  s_attempt_started = esp_timer_get_time();
  s_commissioning_attempts++;

  ezb_err_t err = ezb_bdb_start_top_level_commissioning(mode);
  if (err != EZB_ERR_NONE) {
    s_commissioning_active = false;
    ESP_LOGW(TAG, "Commissioning request failed: 0x%x", err);
    schedule_commissioning();
  }
}

static void network_restored(void) {
  ezb_nwk_set_tx_power(ZIGBEE_TX_POWER_DBM);
  int8_t power;
  ezb_nwk_get_tx_power(&power);
  ESP_LOGI(TAG, "Zigbee transmit power: %d dBm", power);

  s_network_lost = false;
  s_commissioning_active = false;
  router_retry_init(&s_retry);
  xEventGroupSetBits(s_events, ROUTER_REFRESH);
}

static router_network_state_t network_state(void) {
  if (ezb_bdb_is_factory_new()) {
    return ROUTER_NETWORK_JOINING;
  }

  if (!initialized() || s_network_lost || s_commissioning_active ||
      !ezb_bdb_dev_joined()) {
    return ROUTER_NETWORK_RECOVERING;
  }

  return ROUTER_NETWORK_ONLINE;
}

static void network_maintenance_task(void *arg) {
  xEventGroupWaitBits(s_events, ROUTER_FRAMEWORK_READY, pdFALSE, pdTRUE,
                      portMAX_DELAY);

  int64_t diagnostics_updated_at = -30000000;
  router_network_state_t previous_state = ROUTER_NETWORK_JOINING;

  while (true) {
    if ((xEventGroupGetBits(s_events) & ROUTER_FRAMEWORK_READY) == 0) {
      xEventGroupSetBits(s_events, ROUTER_HEALTH_STOPPED);
      vTaskDelete(NULL);
    }

    if (esp_zigbee_lock_acquire(pdMS_TO_TICKS(100))) {
      int64_t now = esp_timer_get_time();

      if (s_commissioning_active && now - s_attempt_started >= 180000000 &&
          ezb_bdb_get_commissioning_status() != EZB_BDB_STATUS_IN_PROGRESS) {
        s_commissioning_active = false;
        schedule_commissioning();
      }

      if (initialized() && !ezb_bdb_dev_joined()) {
        schedule_commissioning();
      }

      if (!s_commissioning_active &&
          ezb_bdb_get_commissioning_status() != EZB_BDB_STATUS_IN_PROGRESS &&
          router_retry_take(&s_retry, now)) {
        ezb_bdb_comm_mode_mask_t mode =
            initialized() && ezb_bdb_is_factory_new()
                ? EZB_BDB_MODE_NETWORK_STEERING
                : EZB_BDB_MODE_INITIALIZATION;
        start_commissioning(mode);
      }

      router_network_state_t state = network_state();
      zigbee_ota_poll(state == ROUTER_NETWORK_ONLINE, now);

      if (now - diagnostics_updated_at >= 30000000 || state != previous_state) {
        router_diagnostics_update(state, s_commissioning_attempts,
                                  s_last_network_status);
        diagnostics_updated_at = now;
        previous_state = state;
      }

      esp_zigbee_lock_release();
    }

    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

static bool signal_handler(const ezb_app_signal_t *signal) {
  ezb_app_signal_type_t type = ezb_app_signal_get_type(signal);

  switch (type) {
  case EZB_ZDO_SIGNAL_SKIP_STARTUP:
    xEventGroupSetBits(s_events, ROUTER_FRAMEWORK_READY);
    start_commissioning(EZB_BDB_MODE_INITIALIZATION);
    break;
  case EZB_BDB_SIGNAL_DEVICE_FIRST_START:
  case EZB_BDB_SIGNAL_DEVICE_REBOOT:
  case EZB_BDB_SIGNAL_STEERING: {
    s_commissioning_active = false;
    ezb_bdb_comm_status_t status =
        *(ezb_bdb_comm_status_t *)ezb_app_signal_get_params(signal);
    if (status != EZB_BDB_STATUS_SUCCESS) {
      ESP_LOGW(TAG, "%s failed: 0x%x; retrying", ezb_app_signal_to_string(type),
               status);
      schedule_commissioning();
      break;
    }

    xEventGroupSetBits(s_events, ROUTER_READY);
    if (type == EZB_BDB_SIGNAL_STEERING ||
        (!ezb_bdb_is_factory_new() && ezb_bdb_dev_joined())) {
      network_restored();
      ESP_LOGI(TAG, "Router online on PAN 0x%04x, channel %u, address 0x%04x",
               ezb_nwk_get_panid(), ezb_nwk_get_current_channel(),
               ezb_nwk_get_short_address());
    } else {
      s_network_lost = !ezb_bdb_is_factory_new();
      if (!s_network_lost) {
        ESP_LOGI(TAG, "Open permit join in Zigbee2MQTT to pair");
      }

      schedule_commissioning();
    }
    break;
  }
  case EZB_NWK_SIGNAL_NO_ACTIVE_LINKS_LEFT:
    if (initialized() && !ezb_bdb_is_factory_new()) {
      s_network_lost = true;
      ESP_LOGW(TAG, "No active router links; scheduling network recovery");
      schedule_commissioning();
    }
    break;
  case EZB_NWK_SIGNAL_NETWORK_STATUS: {
    const ezb_nwk_signal_network_status_params_t *params =
        ezb_app_signal_get_params(signal);
    s_last_network_status = params->status;
    ESP_LOGW(TAG, "Network status 0x%02x for address 0x%04x", params->status,
             params->network_addr);
    break;
  }
  case EZB_ZDO_SIGNAL_LEAVE: {
    const ezb_zdo_signal_leave_params_t *params =
        ezb_app_signal_get_params(signal);
    ESP_LOGI(TAG, "Network leave type 0x%x", params->leave_type);
    if (params->leave_type == EZB_ZDO_LEAVE_TYPE_RESET) {
      esp_zigbee_factory_reset();
    } else {
      s_network_lost = true;
      schedule_commissioning();
    }
    break;
  }
  default:
    ESP_LOGD(TAG, "%s", ezb_app_signal_to_string(type));
    break;
  }

  return true;
}

static void zigbee_task(void *arg) {
  const esp_zigbee_config_t config = {
      .device_config =
          {
              .device_type = EZB_NWK_DEVICE_TYPE_ROUTER,
              .install_code_policy = false,
              .zczr_config.max_children = CONFIG_ZIGBEE_MAX_CHILDREN,
          },
      .platform_config =
          {
              .storage_partition_name = "nvs",
              .radio_config.radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE,
          },
  };

  ESP_ERROR_CHECK(esp_zigbee_init(&config));

  const ezb_mem_config_t memory = {
      .aps_bind_table_src_size = 16,
      .aps_bind_table_dst_size = 16,
  };

  check_zigbee(ezb_config_memory(&memory));

  check_zigbee(ezb_bdb_set_primary_channel_set(ZIGBEE_ALL_CHANNELS));
  check_zigbee(ezb_bdb_set_secondary_channel_set(0));
  ezb_aps_secur_enable_distributed_security(false);

  check_zigbee(ezb_app_signal_add_handler(signal_handler));
  zigbee_sensor_register(s_profile);

  const ezb_af_node_power_desc_t power = {
      .current_power_mode = EZB_AF_NODE_POWER_MODE_SYNC_ON_WHEN_IDLE,
      .available_power_sources = EZB_AF_NODE_POWER_SOURCE_CONSTANT_POWER,
      .current_power_source = EZB_AF_NODE_POWER_SOURCE_CONSTANT_POWER,
      .current_power_source_level = EZB_AF_NODE_POWER_SOURCE_LEVEL_100_PERCENT,
  };

  check_zigbee(ezb_af_set_node_power_desc(&power));

  ESP_ERROR_CHECK(esp_zigbee_start(false));
  ESP_ERROR_CHECK(esp_zigbee_launch_mainloop());

  xEventGroupClearBits(s_events,
                       ROUTER_READY | ROUTER_FRAMEWORK_READY | ROUTER_REFRESH);
  xEventGroupWaitBits(s_events, ROUTER_HEALTH_STOPPED, pdFALSE, pdTRUE,
                      portMAX_DELAY);
  router_retry_init(&s_retry);
  ESP_ERROR_CHECK(esp_zigbee_deinit());
  vTaskDelete(NULL);
}

esp_err_t zigbee_router_start(const zigbee_sensor_profile_t *profile) {
  ESP_RETURN_ON_FALSE(s_events == NULL, ESP_ERR_INVALID_STATE, TAG,
                      "Router already started");
  ESP_RETURN_ON_FALSE(profile && profile->measurements && profile->count &&
                          profile->manufacturer && profile->model,
                      ESP_ERR_INVALID_ARG, TAG, "Incomplete sensor profile");

  s_profile = profile;
  s_config = (report_config_t){true, profile->interval_s, 3600, 60};

  s_events = xEventGroupCreate();
  ESP_RETURN_ON_FALSE(s_events != NULL, ESP_ERR_NO_MEM, TAG,
                      "Event group creation failed");
  router_retry_init(&s_retry);

  ESP_RETURN_ON_FALSE(xTaskCreate(network_maintenance_task, "router_health",
                                  4096, NULL, 3, NULL) == pdPASS,
                      ESP_ERR_NO_MEM, TAG,
                      "Network maintenance task creation failed");
  ESP_RETURN_ON_FALSE(
      xTaskCreate(zigbee_task, "zigbee_router", 6144, NULL, 5, NULL) == pdPASS,
      ESP_ERR_NO_MEM, TAG, "Zigbee task creation failed");
  return ESP_OK;
}

static bool controls_ready(void) {
  return s_events != NULL &&
         (xEventGroupGetBits(s_events) & ROUTER_FRAMEWORK_READY) != 0;
}

bool zigbee_router_poll_settings(uint8_t *interval_days) {
  if (!controls_ready() || !esp_zigbee_lock_acquire(pdMS_TO_TICKS(100))) {
    return false;
  }

  report_config_t next;
  if (zigbee_sensor_reporting(&next)) {
    if (next.adaptive != s_config.adaptive ||
        next.learning_minutes != s_config.learning_minutes) {
      memset(s_channels, 0, sizeof(s_channels));
    }
    s_config = next;
  }

  bool requested = zigbee_sensor_poll_cleaning(interval_days);

  esp_zigbee_lock_release();
  return requested;
}

static esp_err_t configure_reporting(router_command_t command, uint16_t value,
                                     router_reply_t *reply) {
  report_config_t *config = &reply->reporting;
  if (!zigbee_sensor_reporting(config)) {
    return ESP_FAIL;
  }

  bool ok;
  switch (command) {
  case ROUTER_SETTINGS:
    ok = true;
    break;
  case ROUTER_SET_REPORT:
    ok = value <= config->maximum_s && zigbee_sensor_set_interval(false, value);
    break;
  case ROUTER_SET_CLEANING:
    ok = zigbee_sensor_set_interval(true, value);
    break;
  case ROUTER_SET_ADAPTIVE:
    ok = zigbee_sensor_set_reporting(SENSOR_ADAPTIVE_ATTRIBUTE, value);
    break;
  case ROUTER_SET_MAXIMUM:
    ok = value >= config->minimum_s &&
         zigbee_sensor_set_reporting(SENSOR_MAX_INTERVAL_ATTRIBUTE, value);
    break;
  case ROUTER_SET_LEARNING:
    ok = zigbee_sensor_set_reporting(SENSOR_LEARNING_ATTRIBUTE, value);
    break;
  default:
    return ESP_ERR_INVALID_ARG;
  }

  if (!ok || !zigbee_sensor_reporting(config) ||
      !zigbee_sensor_settings(&config->minimum_s, &reply->clean_days)) {
    return ESP_FAIL;
  }
  return ESP_OK;
}

static esp_err_t execute_router_command_locked(router_command_t command,
                                               uint16_t value,
                                               router_reply_t *reply) {
  esp_err_t err = ESP_OK;

  switch (command) {
  case ROUTER_DIAGNOSTICS:
    reply->statistics = router_diagnostics_collect(
        network_state(), s_commissioning_attempts, s_last_network_status);
    reply->ota_phase = zigbee_ota_phase();
    break;
  case ROUTER_SETTINGS:
  case ROUTER_SET_REPORT:
  case ROUTER_SET_CLEANING:
  case ROUTER_SET_ADAPTIVE:
  case ROUTER_SET_MAXIMUM:
  case ROUTER_SET_LEARNING:
    return configure_reporting(command, value, reply);
  case ROUTER_CLEAN:
    if (!zigbee_sensor_request_clean()) {
      err = ESP_FAIL;
    }
    break;
  case ROUTER_PUBLISH:
    if (network_state() == ROUTER_NETWORK_ONLINE) {
      xEventGroupSetBits(s_events, ROUTER_REFRESH);
    } else {
      err = ESP_ERR_INVALID_STATE;
    }
    break;
  case ROUTER_PAIR:
    if (network_state() == ROUTER_NETWORK_ONLINE || s_commissioning_active) {
      err = ESP_ERR_INVALID_STATE;
    } else {
      router_retry_init(&s_retry);
      schedule_commissioning();
    }
    break;
  default:
    err = ESP_ERR_INVALID_ARG;
  }

  return err;
}

esp_err_t zigbee_router_command(router_command_t command, uint16_t value,
                                router_reply_t *reply) {
  if (!controls_ready() || !esp_zigbee_lock_acquire(pdMS_TO_TICKS(250))) {
    return ESP_ERR_INVALID_STATE;
  }

  esp_err_t result = execute_router_command_locked(command, value, reply);

  esp_zigbee_lock_release();
  return result;
}

void zigbee_router_pair(void) {
  if (!controls_ready() || !esp_zigbee_lock_acquire(portMAX_DELAY)) {
    return;
  }

  if (network_state() != ROUTER_NETWORK_ONLINE) {
    if (!s_commissioning_active) {
      router_retry_init(&s_retry);
    }

    schedule_commissioning();
  } else {
    ESP_LOGI(
        TAG,
        "Already paired; hold button for 5 seconds to reset and pair again");
  }

  esp_zigbee_lock_release();
}

void zigbee_router_reset(void) {
  if (!controls_ready() || !esp_zigbee_lock_acquire(portMAX_DELAY)) {
    return;
  }

  ESP_LOGW(TAG, "Factory reset requested");
  router_retry_init(&s_retry);
  esp_zigbee_factory_reset();
}

bool zigbee_router_adaptive(void) { return s_config.adaptive; }

void zigbee_router_reporting(report_stats_t stats[REPORT_COUNT]) {
  for (unsigned i = 0; i < REPORT_COUNT; i++) {
    stats[i] = s_channels[i].stats;
    if (!stats[i].sent && !s_channels[i].pending) {
      stats[i].current = stats[i].noise = stats[i].threshold = NAN;
    }
  }
}

void zigbee_router_publish(const sen6x_reading_t *reading, bool fresh) {
  static uint8_t last_model = UINT8_MAX;
  static uint8_t last_state = UINT8_MAX;
  static uint8_t last_particle_status = UINT8_MAX;
  static uint32_t last_status = UINT32_MAX;
  static sen6x_identity_t last_identity;

  if (!s_events || !initialized() || !reading ||
      s_profile->count != REPORT_COUNT) {
    return;
  }

  uint8_t model = sen6x_model_info(reading->model) ? reading->model : UINT8_MAX;
  uint8_t particles = sen6x_particle_status(reading);
  bool replaced = model != last_model ||
                  strcmp(reading->identity.serial, last_identity.serial) != 0;
  bool identity_changed =
      replaced || reading->identity.firmware != last_identity.firmware;
  bool state_changed = reading->state != last_state;
  bool status_changed = state_changed ||
                        reading->device_status != last_status ||
                        particles != last_particle_status;
  if (replaced) {
    memset(s_channels, 0, sizeof(s_channels));
  }

  bool refresh = xEventGroupGetBits(s_events) & ROUTER_REFRESH;
  bool update =
      fresh || reading->state != SEN6X_STATE_READY || refresh || replaced;
  if (!update && !status_changed && !identity_changed) {
    return;
  }

  uint32_t now = esp_timer_get_time() / 1000000;
  const float *values = &reading->sample.values[REPORT_FIRST];
  bool send[REPORT_COUNT];
  float output[REPORT_COUNT];
  if (update) {
    for (unsigned i = 0; i < REPORT_COUNT; i++) {
      if (!fresh && reading->state == SEN6X_STATE_READY) {
        send[i] = true;
        output[i] = values[i];
      } else {
        output[i] = reporting_update(
            &s_channels[i], REPORT_FIRST + i, &s_config, now, values[i],
            refresh || replaced || state_changed, &send[i]);
      }
    }
  }

  if (!esp_zigbee_lock_acquire(pdMS_TO_TICKS(250))) {
    return;
  }

  bool online = network_state() == ROUTER_NETWORK_ONLINE;
  if (online && refresh) {
    xEventGroupClearBits(s_events, ROUTER_REFRESH);
  }
  if (identity_changed || refresh) {
    zigbee_sensor_identity(reading->identity.serial, reading->identity.firmware,
                           online);
  }
  if (status_changed || replaced || refresh) {
    zigbee_sensor_status(model, reading->state, reading->device_status,
                         particles, online);
  }

  if (update) {
    for (unsigned i = 0; i < REPORT_COUNT; i++) {
      const zigbee_measurement_t *field = &s_profile->measurements[i];
      bool report = online && send[i];
      bool success = zigbee_sensor_measurement(field, output[i], report);
      if (report) {
        if (success) {
          reporting_sent(&s_channels[i], now, output[i]);
        } else {
          reporting_failed(&s_channels[i], now);
        }
      }
      if (isfinite(output[i]) && output[i] != values[i]) {
        zigbee_sensor_measurement(field, values[i], false);
      }
    }
  }

  last_identity = reading->identity;
  last_particle_status = particles;
  last_status = reading->device_status;
  last_model = model;
  last_state = reading->state;

  esp_zigbee_lock_release();
}
