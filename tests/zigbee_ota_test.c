#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "esp_zigbee.h"
#include "ezbee/aps.h"
#include "ezbee/zcl/cluster/ota_upgrade.h"

#include "firmware_version.h"
#include "ota_image.h"
#include "zigbee_ota.h"

#define COORDINATOR 0x00124b0012345678ULL
#define NEXT_VERSION 0x01040000
#define PAYLOAD_SIZE 512
#define FILE_SIZE (OTA_PREFIX_SIZE + PAYLOAD_SIZE)

struct test_timer {
  void (*callback)(void *arg);
  uint64_t delay;
  bool active;
};

static struct test_timer s_timers[2];
static unsigned s_timer_count;
static int64_t s_now;
static const esp_partition_t s_running = {.size = OTA_SLOT_SIZE};
static const esp_partition_t s_target = {.size = OTA_SLOT_SIZE};
static const esp_partition_t *s_boot = &s_running;
static esp_ota_img_states_t s_boot_state = ESP_OTA_IMG_VALID;
static esp_app_desc_t s_description = {.project_name = OTA_PROJECT_NAME,
                                       .version = "1.4.0"};
static ezb_zcl_core_action_callback_t s_handler;
static uint8_t s_file[FILE_SIZE];
static uint8_t s_written[PAYLOAD_SIZE];
static size_t s_written_size;
static unsigned s_begin_count;
static unsigned s_end_count;
static unsigned s_abort_count;
static unsigned s_valid_count;
static unsigned s_rollback_count;
static unsigned s_restart_count;
static unsigned s_query_count;
static unsigned s_fail_stage;
static bool s_partition_missing;
static bool s_valid_ignored;

void ezb_aps_get_trust_center_address(ezb_extaddr_t *address) {
  address->u64 = COORDINATOR;
}

esp_err_t esp_zigbee_err_to_esp(ezb_err_t error) {
  return error == EZB_ERR_NONE ? ESP_OK : ESP_FAIL;
}

const esp_partition_t *esp_ota_get_running_partition(void) {
  return &s_running;
}

const esp_partition_t *
esp_ota_get_next_update_partition(const esp_partition_t *partition) {
  (void)partition;
  return s_partition_missing ? NULL : &s_target;
}

esp_err_t esp_ota_get_state_partition(const esp_partition_t *partition,
                                      esp_ota_img_states_t *state) {
  assert(partition == &s_running);
  *state = s_boot_state;
  return ESP_OK;
}

esp_err_t esp_ota_mark_app_valid_cancel_rollback(void) {
  s_valid_count++;
  if (!s_valid_ignored) {
    s_boot_state = ESP_OTA_IMG_VALID;
  }
  return ESP_OK;
}

esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void) {
  s_rollback_count++;
  return ESP_OK;
}

esp_err_t esp_ota_begin(const esp_partition_t *partition, size_t size,
                        esp_ota_handle_t *handle) {
  assert(partition == &s_target && size == OTA_WITH_SEQUENTIAL_WRITES);
  s_begin_count++;
  s_written_size = 0;
  if (s_fail_stage == 1) {
    return ESP_FAIL;
  }

  *handle = 7;
  return ESP_OK;
}

esp_err_t esp_ota_write(esp_ota_handle_t handle, const void *data,
                        size_t size) {
  assert(handle == 7);
  if (s_fail_stage == 2) {
    return ESP_FAIL;
  }

  assert(s_written_size + size <= sizeof(s_written));

  memcpy(s_written + s_written_size, data, size);
  s_written_size += size;
  return ESP_OK;
}

esp_err_t esp_ota_end(esp_ota_handle_t handle) {
  assert(handle == 7);
  s_end_count++;
  return s_fail_stage == 3 ? ESP_FAIL : ESP_OK;
}

esp_err_t esp_ota_abort(esp_ota_handle_t handle) {
  assert(handle == 7);
  s_abort_count++;
  return ESP_OK;
}

esp_err_t esp_ota_set_boot_partition(const esp_partition_t *partition) {
  assert(partition == &s_target || partition == &s_running);
  if (s_fail_stage == 4 && partition == &s_target) {
    return ESP_FAIL;
  }

  s_boot = partition;
  return ESP_OK;
}

esp_err_t esp_ota_get_partition_description(const esp_partition_t *partition,
                                            esp_app_desc_t *description) {
  assert(partition == &s_target);
  *description = s_description;
  return ESP_OK;
}

esp_err_t esp_timer_create(const esp_timer_create_args_t *arguments,
                           esp_timer_handle_t *timer) {
  assert(s_timer_count < 2);
  *timer = &s_timers[s_timer_count++];
  (*timer)->callback = arguments->callback;
  return ESP_OK;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t delay) {
  assert(!timer->active);
  if (s_fail_stage == 5 && timer == &s_timers[0]) {
    return ESP_FAIL;
  }

  timer->delay = delay;
  timer->active = true;
  return ESP_OK;
}

esp_err_t esp_timer_stop(esp_timer_handle_t timer) {
  timer->active = false;
  return ESP_OK;
}

int64_t esp_timer_get_time(void) { return s_now; }

void esp_restart(void) { s_restart_count++; }

ezb_zcl_cluster_desc_t
ezb_zcl_ota_upgrade_create_cluster_desc(const void *config, uint8_t role) {
  const ezb_zcl_ota_upgrade_cluster_client_config_t *client = config;
  assert(role == EZB_ZCL_CLUSTER_CLIENT);
  assert(client->manufacturer_id == OTA_MANUFACTURER_CODE &&
         client->image_type_id == OTA_IMAGE_TYPE);
  assert(client->upgrade_server_id == UINT64_MAX);
  return (void *)1;
}

ezb_err_t ezb_zcl_ota_upgrade_cluster_desc_add_attr(
    ezb_zcl_cluster_desc_t cluster, uint16_t attribute, const void *value) {
  assert(cluster == (void *)1 &&
         attribute == EZB_ZCL_ATTR_OTA_UPGRADE_CURRENT_FILE_VERSION_ID);
  assert(*(const uint32_t *)value == FIRMWARE_FILE_VERSION);
  return EZB_ERR_NONE;
}

ezb_err_t ezb_af_endpoint_add_cluster_desc(ezb_af_ep_desc_t endpoint,
                                           ezb_zcl_cluster_desc_t cluster) {
  assert(endpoint == (void *)2 && cluster == (void *)1);
  return EZB_ERR_NONE;
}

ezb_err_t ezb_zcl_ota_upgrade_set_download_block_size(uint8_t endpoint,
                                                      uint8_t size) {
  assert(endpoint == 1 && size == 48);
  return EZB_ERR_NONE;
}

ezb_err_t ezb_zcl_ota_upgrade_set_download_retry(uint8_t endpoint,
                                                 uint8_t retries,
                                                 uint32_t timeout) {
  assert(endpoint == 1 && retries == 12 && timeout == 5000);
  return EZB_ERR_NONE;
}

ezb_err_t ezb_zcl_ota_upgrade_set_hw_version(uint8_t endpoint,
                                             uint16_t version) {
  assert(endpoint == 1 && version == OTA_HARDWARE_VERSION);
  return EZB_ERR_NONE;
}

void ezb_zcl_core_action_handler_register(
    ezb_zcl_core_action_callback_t handler) {
  s_handler = handler;
}

ezb_err_t ezb_zcl_ota_upgrade_query_next_image_cmd_req(
    const ezb_zcl_ota_upgrade_query_next_image_req_cmd_t *query) {
  assert(query->cmd_ctrl.src_ep == 1 && query->cmd_ctrl.dst_ep == 1);
  assert(query->cmd_ctrl.dst_addr.addr_mode == EZB_ADDR_MODE_SHORT &&
         query->cmd_ctrl.dst_addr.u.short_addr == 0);
  assert(query->payload.fc == 1 &&
         query->payload.hw_version == OTA_HARDWARE_VERSION);
  assert(query->payload.manuf_code == OTA_MANUFACTURER_CODE &&
         query->payload.image_type == OTA_IMAGE_TYPE);
  assert(query->payload.file_version == FIRMWARE_FILE_VERSION);
  s_query_count++;
  return EZB_ERR_NONE;
}

static void put_u16(unsigned offset, uint16_t value) {
  s_file[offset] = value;
  s_file[offset + 1] = value >> 8;
}

static void put_u32(unsigned offset, uint32_t value) {
  put_u16(offset, value);
  put_u16(offset + 2, value >> 16);
}

static void initialize(bool pending) {
  if (pending) {
    s_boot_state = ESP_OTA_IMG_PENDING_VERIFY;
  }

  assert(zigbee_ota_init() == ESP_OK);
  zigbee_ota_add_cluster((void *)2);
  zigbee_ota_start(1);
  put_u32(0, 0x0beef11e);
  put_u16(4, 0x0100);
  put_u16(6, OTA_HEADER_SIZE);
  put_u16(8, 4);
  put_u16(10, OTA_MANUFACTURER_CODE);
  put_u16(12, OTA_IMAGE_TYPE);
  put_u32(14, NEXT_VERSION);
  put_u16(18, 2);
  put_u32(52, FILE_SIZE);
  put_u16(56, OTA_HARDWARE_VERSION);
  put_u16(58, OTA_HARDWARE_VERSION);
  put_u32(62, PAYLOAD_SIZE);
  for (unsigned i = OTA_PREFIX_SIZE; i < FILE_SIZE; i++) {
    s_file[i] = (uint8_t)(i * 13);
  }
}

static void progress(ezb_zcl_ota_upgrade_client_progress_message_t *message,
                     bool success) {
  message->out.result = 0xff;
  s_handler(EZB_ZCL_CORE_OTA_UPGRADE_CLIENT_PROGRESS_CB_ID, message);
  assert(message->out.result ==
         (success ? EZB_ZCL_STATUS_SUCCESS : EZB_ZCL_STATUS_ABORT));
}

static void offer(uint64_t server, bool success) {
  ezb_zcl_ota_upgrade_query_next_image_rsp_message_t query = {
      .in.image =
          {
              .status = EZB_ZCL_OTA_UPGRADE_STATUS_CODE_SUCCESS,
              .server_address.u64 = server,
              .ep_id = 1,
              .manuf_code = OTA_MANUFACTURER_CODE,
              .image_type = OTA_IMAGE_TYPE,
              .file_version = NEXT_VERSION,
              .size = FILE_SIZE,
          },
  };
  s_handler(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &query);
  assert(query.out.result ==
         (success ? EZB_ZCL_STATUS_SUCCESS : EZB_ZCL_STATUS_ABORT));
}

static void start(bool success) {
  if (success) {
    offer(COORDINATOR, true);
  }

  ezb_zcl_ota_upgrade_client_progress_message_t message = {
      .in.progress = EZB_ZCL_OTA_UPGRADE_PROGRESS_START,
      .in.start = {OTA_MANUFACTURER_CODE, OTA_IMAGE_TYPE, NEXT_VERSION,
                   FILE_SIZE},
  };
  progress(&message, success);
}

static void download(bool success) {
  for (unsigned offset = 0; offset < FILE_SIZE;) {
    unsigned count = FILE_SIZE - offset;
    if (count > 48) {
      count = 48;
    }

    ezb_zcl_ota_upgrade_client_progress_message_t message = {
        .in.progress = EZB_ZCL_OTA_UPGRADE_PROGRESS_RECEIVING,
        .in.receiving = {.file_offset = offset,
                         .block_size = count,
                         .block = s_file + offset},
    };
    bool expected = success || offset == 0;
    progress(&message, expected);
    if (!expected) {
      return;
    }

    offset += count;
    uint32_t received, total;
    assert(!strcmp(zigbee_ota_progress(&received, &total), "downloading"));
    assert(received == offset && total == FILE_SIZE);
  }

  assert(s_written_size == PAYLOAD_SIZE &&
         memcmp(s_written, s_file + OTA_PREFIX_SIZE, PAYLOAD_SIZE) == 0);
}

static void check(bool success) {
  ezb_zcl_ota_upgrade_client_progress_message_t message = {
      .in.progress = EZB_ZCL_OTA_UPGRADE_PROGRESS_CHECK,
      .in.check = {OTA_MANUFACTURER_CODE, OTA_IMAGE_TYPE, NEXT_VERSION},
  };
  progress(&message, success);
}

static void apply(bool success) {
  ezb_zcl_ota_upgrade_client_progress_message_t message = {
      .in.progress = EZB_ZCL_OTA_UPGRADE_PROGRESS_APPLY,
      .in.apply = {OTA_MANUFACTURER_CODE, OTA_IMAGE_TYPE, NEXT_VERSION},
  };
  progress(&message, success);
}

static void finish(bool success) {
  ezb_zcl_ota_upgrade_client_progress_message_t message = {
      .in.progress = EZB_ZCL_OTA_UPGRADE_PROGRESS_FINISH,
      .in.finish.count_down_delay = 10,
  };
  progress(&message, success);
}

static void abort_update(void) {
  ezb_zcl_ota_upgrade_client_progress_message_t message = {
      .in.progress = EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT};
  progress(&message, true);
  assert(s_boot == &s_running && !s_timers[0].active);
}

static void test_success(void) {
  initialize(false);
  start(true);
  download(true);
  check(true);
  assert(s_end_count == 1 && s_boot == &s_running);
  apply(true);
  assert(s_boot == &s_running);
  finish(true);
  assert(s_boot == &s_target && s_timers[0].active &&
         s_timers[0].delay == 10000000);
  assert(s_restart_count == 0 && s_abort_count == 0);
  s_timers[0].callback(NULL);
  assert(s_restart_count == 1);
}

static void test_failure(unsigned stage) {
  initialize(false);
  s_fail_stage = stage;
  start(true);
  download(stage > 2);
  if (stage <= 2) {
    assert(s_abort_count == (stage == 2 ? 1U : 0U));
  } else {
    check(stage != 3);
    assert(s_end_count == 1 && s_abort_count == 0);
    if (stage > 3) {
      apply(true);
      finish(false);
    }
  }

  assert(s_boot == &s_running && s_restart_count == 0 && !s_timers[0].active);
  s_fail_stage = 0;
  start(true);
  download(true);
  check(true);
  apply(true);
  finish(true);
  abort_update();
}

static void test_rejections(void) {
  initialize(false);
  ezb_zcl_ota_upgrade_query_next_image_rsp_message_t query = {
      .in.image =
          {
              .status = EZB_ZCL_OTA_UPGRADE_STATUS_CODE_SUCCESS,
              .server_address.u64 = COORDINATOR,
              .ep_id = 1,
              .manuf_code = OTA_MANUFACTURER_CODE,
              .image_type = OTA_IMAGE_TYPE,
              .file_version = FIRMWARE_FILE_VERSION,
              .size = FILE_SIZE,
          },
  };
  s_handler(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &query);
  assert(query.out.result == EZB_ZCL_STATUS_ABORT);
  query.in.image.file_version = NEXT_VERSION;
  s_handler(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &query);
  assert(query.out.result == EZB_ZCL_STATUS_SUCCESS && s_begin_count == 0);
  query.in.image.file_version = FIRMWARE_FILE_VERSION - 0x100;
  s_handler(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &query);
  assert(query.out.result == EZB_ZCL_STATUS_ABORT);
  query.in.image.file_version = NEXT_VERSION;
  query.in.image.manuf_code ^= 1;
  s_handler(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &query);
  assert(query.out.result == EZB_ZCL_STATUS_ABORT);
  query.in.image.manuf_code = OTA_MANUFACTURER_CODE;
  query.in.image.image_type ^= 1;
  s_handler(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &query);
  assert(query.out.result == EZB_ZCL_STATUS_ABORT);
  query.in.image.image_type = OTA_IMAGE_TYPE;
  query.in.image.size = OTA_SLOT_SIZE + OTA_PREFIX_SIZE + 1;
  s_handler(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &query);
  assert(query.out.result == EZB_ZCL_STATUS_ABORT);
  query.in.image.status = EZB_ZCL_OTA_UPGRADE_STATUS_CODE_NO_IMAGE_AVAILABLE;
  s_handler(EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID, &query);
  assert(query.out.result == EZB_ZCL_STATUS_SUCCESS && s_begin_count == 0);
  s_partition_missing = true;
  offer(COORDINATOR, false);
  start(false);
  assert(s_begin_count == 0);
  s_partition_missing = false;
  start(true);
  check(false);
  assert(s_abort_count == 0 && s_begin_count == 0);
  start(true);
  s_file[0] ^= 1;
  download(false);
  s_file[0] ^= 1;
  assert(s_begin_count == 0);
  start(true);
  download(true);
  strcpy(s_description.project_name, "wrong_project");
  check(false);
  assert(s_end_count == 1 && s_boot == &s_running);
  strcpy(s_description.project_name, OTA_PROJECT_NAME);
  strcpy(s_description.version, "1.5.0");
  start(true);
  download(true);
  check(false);
  apply(false);
  finish(false);
  assert(s_boot == &s_running && !s_timers[0].active);
}

static void test_abort(void) {
  initialize(false);
  start(true);
  download(true);
  abort_update();
  assert(s_abort_count == 1);
  start(true);
  download(true);
  check(true);
  abort_update();
  assert(s_abort_count == 1 && s_end_count == 1);
  start(true);
  download(true);
  check(true);
  apply(true);
  finish(true);
  abort_update();
  assert(s_abort_count == 1 && s_end_count == 2);
}

static void test_boot(bool healthy) {
  initialize(true);
  assert(s_timers[1].active && s_timers[1].delay == 120000000);
  offer(COORDINATOR, false);
  if (healthy) {
    s_now = 59999999;
    zigbee_ota_poll(false, s_now);
    assert(s_valid_count == 0);

    s_now = 60000000;
    s_valid_ignored = true;
    zigbee_ota_poll(false, s_now);
    assert(s_valid_count == 1 && s_timers[1].active &&
           s_boot_state == ESP_OTA_IMG_PENDING_VERIFY && s_query_count == 0);
    s_valid_ignored = false;
    zigbee_ota_poll(false, s_now);
    assert(s_valid_count == 2 && s_boot_state == ESP_OTA_IMG_VALID &&
           !s_timers[1].active && s_query_count == 0);
    zigbee_ota_poll(true, s_now);
    assert(s_valid_count == 2 && s_query_count == 1);
    s_timers[1].callback(NULL);
    assert(s_rollback_count == 0);
  } else {
    s_timers[1].callback(NULL);
    assert(s_rollback_count == 1 && s_restart_count == 1 && s_valid_count == 0);
  }
}

static void test_timeout(void) {
  initialize(false);
  offer(COORDINATOR + 1, false);
  start(false);
  start(true);
  download(true);
  zigbee_ota_poll(false, 179999999);
  assert(s_abort_count == 0);
  zigbee_ota_poll(false, 180000000);
  uint32_t received, total;
  assert(!strcmp(zigbee_ota_progress(&received, &total), "idle"));
  assert(!received && !total);
  assert(s_abort_count == 1 && s_boot == &s_running);
  zigbee_ota_poll(true, 240000000);
  assert(s_query_count == 1);

  s_now = 240000000;
  start(true);
  download(true);
  check(true);
  zigbee_ota_poll(true, 420000000);
  apply(false);
  assert(s_abort_count == 1 && s_boot == &s_running);
  start(true);
  download(true);
  check(true);
  apply(true);
  finish(true);
  zigbee_ota_poll(true, 660000000);
  assert(s_boot == &s_target && s_timers[0].active);
}

static void test_queries(void) {
  initialize(false);
  zigbee_ota_poll(false, 60000000);
  zigbee_ota_poll(true, 59999999);
  assert(s_query_count == 0);
  zigbee_ota_poll(true, 60000000);
  assert(s_query_count == 1);
  zigbee_ota_poll(true, 60000001);
  assert(s_query_count == 1);

  s_now = 86460000000LL;
  start(true);
  zigbee_ota_poll(true, s_now);
  assert(s_query_count == 1);
  abort_update();
  zigbee_ota_poll(true, 86460000000LL);
  assert(s_query_count == 2);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  if (strcmp(argv[1], "success") == 0) {
    test_success();
  } else if (strcmp(argv[1], "rejections") == 0) {
    test_rejections();
  } else if (strcmp(argv[1], "abort") == 0) {
    test_abort();
  } else if (strcmp(argv[1], "confirm") == 0) {
    test_boot(true);
  } else if (strcmp(argv[1], "rollback") == 0) {
    test_boot(false);
  } else if (strcmp(argv[1], "timeout") == 0) {
    test_timeout();
  } else if (strcmp(argv[1], "queries") == 0) {
    test_queries();
  } else {
    unsigned stage = strtoul(argv[1], NULL, 10);
    assert(stage >= 1 && stage <= 5);
    test_failure(stage);
  }

  return 0;
}
