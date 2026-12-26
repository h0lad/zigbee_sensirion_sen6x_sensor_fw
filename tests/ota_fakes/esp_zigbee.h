#pragma once

#include <stddef.h>

#include "esp_err.h"
#include "ezbee/zcl/zcl_core.h"
#include "ezbee/zcl/zcl_general_cmd.h"

esp_err_t esp_zigbee_err_to_esp(ezb_err_t error);
