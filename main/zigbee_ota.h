#pragma once

#include "esp_err.h"
#include "ezbee/af.h"

esp_err_t zigbee_ota_init(void);
void zigbee_ota_confirm_running(void);
void zigbee_ota_add_cluster(ezb_af_ep_desc_t endpoint);
void zigbee_ota_start(uint8_t endpoint);
void zigbee_ota_poll(bool online, int64_t now);
