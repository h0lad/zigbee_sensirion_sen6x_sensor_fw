#pragma once

#include <assert.h>

#include "../fakes/esp_check.h"

#define ESP_ERROR_CHECK(expression) assert((expression) == ESP_OK)
#define ESP_LOGW(tag, ...) ((void)(tag))
#define ESP_LOGE(tag, ...) ((void)(tag))
#define ESP_LOGD(tag, ...) ((void)(tag))
