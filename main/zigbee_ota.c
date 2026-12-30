#include <string.h>

#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "zigbee_common.h"

#include "ezbee/aps.h"
#include "ezbee/zcl/cluster/ota_upgrade.h"

#include "firmware_version.h"
#include "ota_image.h"
#include "zigbee_ota.h"

#define OTA_IDLE_TIMEOUT_US 180000000LL
#define OTA_QUERY_RETRY_US 60000000LL
#define OTA_QUERY_INTERVAL_US 86400000000LL

typedef enum {
  OTA_IDLE,
  OTA_OFFERED,
  OTA_DOWNLOADING,
  OTA_VERIFIED,
  OTA_APPROVED,
  OTA_RESTART_PENDING,
} ota_phase_t;

static const char *TAG = "zigbee_ota";

static ota_image_t s_image;
static esp_ota_handle_t s_handle;
static const esp_partition_t *s_partition;

static esp_timer_handle_t s_restart_timer;
static esp_timer_handle_t s_validation_timer;

static ota_phase_t s_phase;
static bool s_boot_confirmed;

static int64_t s_next_query = OTA_QUERY_RETRY_US;
static int64_t s_last_progress;
static uint8_t s_endpoint;

const char *zigbee_ota_progress(uint32_t *received, uint32_t *total) {
  static const char *const names[] = {
      "idle",     "offered",  "downloading",
      "verified", "approved", "restart_pending",
  };
  *received = s_image.received;
  *total = s_image.total_size;
  return s_boot_confirmed ? names[s_phase] : "validating";
}

static void discard_update(void) {
  if (s_handle != 0) {
    esp_ota_abort(s_handle);
    s_handle = 0;
  }

  if (s_phase == OTA_RESTART_PENDING) {
    esp_timer_stop(s_restart_timer);
    esp_err_t err = esp_ota_set_boot_partition(esp_ota_get_running_partition());
    if (err == ESP_OK) {
      err = esp_ota_mark_app_valid_cancel_rollback();
    }

    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to restore boot selection: %s",
               esp_err_to_name(err));
    }
  }

  s_partition = NULL;
  s_phase = OTA_IDLE;
  memset(&s_image, 0, sizeof(s_image));
}

static void restart_after_update(void *arg) { esp_restart(); }

static void reject_unconfirmed_firmware(void *arg) {
  esp_ota_img_states_t state;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) ==
          ESP_OK &&
      state == ESP_OTA_IMG_PENDING_VERIFY) {
    ESP_LOGE(TAG, "Startup validation timed out; rolling back");
    esp_ota_mark_app_invalid_rollback_and_reboot();
    esp_restart();
  }
}

esp_err_t zigbee_ota_init(void) {
  const esp_timer_create_args_t restart = {
      .callback = restart_after_update,
      .name = "ota_restart",
  };
  const esp_timer_create_args_t validation = {
      .callback = reject_unconfirmed_firmware,
      .name = "ota_validation",
  };

  ESP_RETURN_ON_ERROR(esp_timer_create(&restart, &s_restart_timer), TAG,
                      "Restart timer creation failed");
  ESP_RETURN_ON_ERROR(esp_timer_create(&validation, &s_validation_timer), TAG,
                      "Validation timer creation failed");

  esp_ota_img_states_t state;
  s_boot_confirmed = esp_ota_get_state_partition(
                         esp_ota_get_running_partition(), &state) != ESP_OK ||
                     state != ESP_OTA_IMG_PENDING_VERIFY;
  if (!s_boot_confirmed) {
    ESP_RETURN_ON_ERROR(esp_timer_start_once(s_validation_timer, 120000000),
                        TAG, "Validation timer start failed");
  }

  return ESP_OK;
}

static void confirm_running(int64_t now) {
  if (s_boot_confirmed || now < 60000000) {
    return;
  }

  esp_ota_img_states_t state;
  esp_err_t err = esp_ota_get_state_partition(
      esp_ota_get_running_partition(), &state);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Firmware validation state read failed: %s",
             esp_err_to_name(err));
    return;
  }

  if (state != ESP_OTA_IMG_VALID) {
    err = esp_ota_mark_app_valid_cancel_rollback();
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Firmware validation failed: %s", esp_err_to_name(err));
      return;
    }

    err = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Firmware validation readback failed: %s",
               esp_err_to_name(err));
      return;
    }
    if (state != ESP_OTA_IMG_VALID) {
      ESP_LOGE(TAG, "Firmware validation not persisted (state %d)", state);
      return;
    }
  }

  s_boot_confirmed = true;
  esp_timer_stop(s_validation_timer);
  ESP_LOGI(TAG, "Firmware startup validated");
}

static bool write_image(void *context, const uint8_t *data, size_t size) {
  if (s_handle == 0) {
    esp_err_t err =
        esp_ota_begin(s_partition, OTA_WITH_SEQUENTIAL_WRITES, &s_handle);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "OTA begin failed: %s", esp_err_to_name(err));
      return false;
    }
  }

  esp_err_t err = esp_ota_write(s_handle, data, size);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Flash write failed: %s", esp_err_to_name(err));
  } else if (s_image.received == OTA_PREFIX_SIZE) {
    ESP_LOGI(TAG, "First OTA payload written to flash");
  }
  return err == ESP_OK;
}

static bool identity_matches(uint16_t manufacturer, uint16_t type,
                             uint32_t version) {
  return manufacturer == OTA_MANUFACTURER_CODE && type == OTA_IMAGE_TYPE &&
         version == s_image.file_version;
}

static ezb_zcl_status_t
accept_offer(const ezb_zcl_ota_upgrade_new_image_t *image) {
  if (s_phase == OTA_OFFERED) {
    discard_update();
  }

  if (image->status != EZB_ZCL_OTA_UPGRADE_STATUS_CODE_SUCCESS) {
    return EZB_ZCL_STATUS_SUCCESS;
  }

  ezb_extaddr_t coordinator = {0};
  ezb_aps_get_trust_center_address(&coordinator);
  if (!s_boot_confirmed || s_phase != OTA_IDLE || coordinator.u64 == 0 ||
      coordinator.u64 == UINT64_MAX ||
      image->server_address.u64 != coordinator.u64 || image->ep_id != 1 ||
      image->manuf_code != OTA_MANUFACTURER_CODE ||
      image->image_type != OTA_IMAGE_TYPE ||
      image->file_version <= FIRMWARE_FILE_VERSION ||
      (image->file_version & 0xff) != 0) {
    return EZB_ZCL_STATUS_ABORT;
  }

  const esp_partition_t *partition = esp_ota_get_next_update_partition(NULL);
  if (!partition || !ota_image_begin(&s_image, image->size, image->file_version,
                                     partition->size, write_image, NULL)) {
    return EZB_ZCL_STATUS_ABORT;
  }

  s_partition = partition;
  s_phase = OTA_OFFERED;
  s_last_progress = esp_timer_get_time();
  return EZB_ZCL_STATUS_SUCCESS;
}

static esp_err_t check_update(void) {
  if (s_phase != OTA_DOWNLOADING || s_handle == 0 ||
      !ota_image_complete(&s_image)) {
    return ESP_ERR_INVALID_STATE;
  }

  ESP_LOGI(TAG, "Checking received image in partition %s",
           s_partition->label);
  esp_ota_handle_t handle = s_handle;
  s_handle = 0;
  ESP_RETURN_ON_ERROR(esp_ota_end(handle), TAG,
                      "Firmware image validation failed");

  esp_app_desc_t description;
  ESP_RETURN_ON_ERROR(
      esp_ota_get_partition_description(s_partition, &description), TAG,
      "Firmware descriptor missing");
  uint32_t version;
  if (strncmp(description.project_name, OTA_PROJECT_NAME,
              sizeof(description.project_name)) != 0 ||
      !ota_version_parse(description.version, sizeof(description.version),
                         &version) ||
      version != s_image.file_version) {
    return ESP_ERR_INVALID_RESPONSE;
  }

  s_phase = OTA_VERIFIED;
  ESP_LOGI(TAG, "Firmware %s verified; waiting for server approval",
           description.version);
  return ESP_OK;
}

static esp_err_t finish_update(uint32_t delay) {
  if (s_phase != OTA_APPROVED || delay == UINT32_MAX) {
    return ESP_ERR_INVALID_STATE;
  }

  ESP_RETURN_ON_ERROR(esp_ota_set_boot_partition(s_partition), TAG,
                      "Boot partition selection failed");
  s_phase = OTA_RESTART_PENDING;
  ESP_RETURN_ON_ERROR(
      esp_timer_start_once(s_restart_timer,
                           delay == 0 ? 1000000 : (uint64_t)delay * 1000000),
      TAG, "Restart scheduling failed");
  ESP_LOGI(TAG, "Update complete; boot partition %s, restarting in %lu "
                  "seconds",
           s_partition->label, delay);
  return ESP_OK;
}

static void
handle_progress(ezb_zcl_ota_upgrade_client_progress_message_t *message) {
  esp_err_t err = ESP_OK;
  if (s_phase == OTA_RESTART_PENDING &&
      message->in.progress != EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT) {
    message->out.result = EZB_ZCL_STATUS_ABORT;
    return;
  }

  uint32_t received = s_image.received;

  switch (message->in.progress) {
  case EZB_ZCL_OTA_UPGRADE_PROGRESS_START:
    if (s_phase != OTA_OFFERED ||
        message->in.start.image_size != s_image.total_size ||
        !identity_matches(message->in.start.manuf_code,
                          message->in.start.image_type,
                          message->in.start.file_version)) {
      err = ESP_ERR_INVALID_ARG;
    } else {
      s_phase = OTA_DOWNLOADING;
      ESP_LOGI(TAG, "Downloading firmware 0x%08lx, %lu bytes",
               s_image.file_version, s_image.total_size);
    }
    break;
  case EZB_ZCL_OTA_UPGRADE_PROGRESS_RECEIVING:
    if (s_phase != OTA_DOWNLOADING ||
        !ota_image_receive(&s_image, message->in.receiving.file_offset,
                           message->in.receiving.block,
                           message->in.receiving.block_size)) {
      err = ESP_ERR_INVALID_RESPONSE;
    } else if (s_image.received == s_image.total_size) {
      ESP_LOGI(TAG, "Firmware image fully received: %lu/%lu bytes",
               s_image.received, s_image.total_size);
    }
    break;
  case EZB_ZCL_OTA_UPGRADE_PROGRESS_CHECK:
    err = identity_matches(message->in.check.manuf_code,
                           message->in.check.image_type,
                           message->in.check.file_version)
              ? check_update()
              : ESP_ERR_INVALID_RESPONSE;
    break;
  case EZB_ZCL_OTA_UPGRADE_PROGRESS_APPLY:
    if (s_phase != OTA_VERIFIED ||
        !identity_matches(message->in.apply.manuf_code,
                          message->in.apply.image_type,
                          message->in.apply.file_version)) {
      err = ESP_ERR_INVALID_STATE;
    } else {
      s_phase = OTA_APPROVED;
      ESP_LOGI(TAG, "Server approved firmware 0x%08lx; waiting for finish",
               s_image.file_version);
    }
    break;
  case EZB_ZCL_OTA_UPGRADE_PROGRESS_FINISH:
    ESP_LOGI(TAG, "Server requested finish with %lu second delay",
             message->in.finish.count_down_delay);
    err = finish_update(message->in.finish.count_down_delay);
    break;
  case EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT:
    ESP_LOGW(TAG, "Update aborted; keeping running firmware");
    discard_update();
    break;
  default:
    err = ESP_ERR_NOT_SUPPORTED;
    break;
  }

  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Update rejected at stage %u: %s", message->in.progress,
             esp_err_to_name(err));
    discard_update();
  }

  if (message->in.progress != EZB_ZCL_OTA_UPGRADE_PROGRESS_RECEIVING ||
      s_image.received > received) {
    s_last_progress = esp_timer_get_time();
  }

  message->out.result =
      err == ESP_OK ? EZB_ZCL_STATUS_SUCCESS : EZB_ZCL_STATUS_ABORT;
}

static void action_handler(ezb_zcl_core_action_callback_id_t callback,
                           void *message) {
  if (callback == EZB_ZCL_CORE_OTA_UPGRADE_CLIENT_PROGRESS_CB_ID) {
    handle_progress(message);
  } else if (callback == EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID) {
    ezb_zcl_ota_upgrade_query_next_image_rsp_message_t *response = message;
    response->out.result = accept_offer(&response->in.image);
  }
}

void zigbee_ota_add_cluster(ezb_af_ep_desc_t endpoint) {
  const ezb_zcl_ota_upgrade_cluster_client_config_t config = {
      .upgrade_server_id = EZB_ZCL_OTA_UPGRADE_UPGRADE_SERVER_ID_DEFAULT_VALUE,
      .file_offset = 0,
      .image_upgrade_status = EZB_ZCL_OTA_UPGRADE_IMAGE_UPGRADE_STATUS_NORMAL,
      .manufacturer_id = OTA_MANUFACTURER_CODE,
      .image_type_id = OTA_IMAGE_TYPE,
  };

  ezb_zcl_cluster_desc_t cluster =
      ezb_zcl_ota_upgrade_create_cluster_desc(&config, EZB_ZCL_CLUSTER_CLIENT);
  ESP_ERROR_CHECK(cluster != NULL ? ESP_OK : ESP_ERR_NO_MEM);

  const uint32_t current_version = FIRMWARE_FILE_VERSION;
  check_zigbee(ezb_zcl_ota_upgrade_cluster_desc_add_attr(
      cluster, EZB_ZCL_ATTR_OTA_UPGRADE_CURRENT_FILE_VERSION_ID,
      &current_version));
  check_zigbee(ezb_af_endpoint_add_cluster_desc(endpoint, cluster));
}

void zigbee_ota_start(uint8_t endpoint) {
  s_endpoint = endpoint;
  check_zigbee(ezb_zcl_ota_upgrade_set_download_block_size(endpoint, 48));
  check_zigbee(ezb_zcl_ota_upgrade_set_download_retry(endpoint, 12, 5000));
  check_zigbee(
      ezb_zcl_ota_upgrade_set_hw_version(endpoint, OTA_HARDWARE_VERSION));
  ezb_zcl_core_action_handler_register(action_handler);
}

void zigbee_ota_poll(bool online, int64_t now) {
  if (s_phase == OTA_RESTART_PENDING) {
    return;
  }

  if (s_phase != OTA_IDLE && now - s_last_progress >= OTA_IDLE_TIMEOUT_US) {
    ESP_LOGW(TAG, "OTA transfer timed out after %lu/%lu bytes",
             s_image.received, s_image.total_size);
    discard_update();
    s_next_query = now + OTA_QUERY_RETRY_US;
  }

  confirm_running(now);
  if (!online) {
    return;
  }

  if (!s_boot_confirmed || s_phase != OTA_IDLE || now < s_next_query) {
    return;
  }

  const ezb_zcl_ota_upgrade_query_next_image_req_cmd_t query = {
      .cmd_ctrl =
          {
              .dst_addr.addr_mode = EZB_ADDR_MODE_SHORT,
              .dst_addr.u.short_addr = 0,
              .dst_ep = 1,
              .src_ep = s_endpoint,
              .dis_default_rsp = true,
          },
      .payload =
          {
              .fc = 1,
              .manuf_code = OTA_MANUFACTURER_CODE,
              .image_type = OTA_IMAGE_TYPE,
              .file_version = FIRMWARE_FILE_VERSION,
              .hw_version = OTA_HARDWARE_VERSION,
          },
  };

  ezb_err_t err = ezb_zcl_ota_upgrade_query_next_image_cmd_req(&query);
  s_next_query =
      now + (err == EZB_ERR_NONE ? OTA_QUERY_INTERVAL_US : OTA_QUERY_RETRY_US);
}
