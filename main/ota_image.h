#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OTA_MANUFACTURER_CODE 0xfff1
#define OTA_IMAGE_TYPE 0x0661
#define OTA_HARDWARE_VERSION 1
#define OTA_HEADER_SIZE 60
#define OTA_PREFIX_SIZE 66
#define OTA_SLOT_SIZE 0x180000
#define OTA_PROJECT_NAME "sen6x_zigbee"

typedef bool (*ota_image_write_t)(void *context, const uint8_t *data,
                                  size_t size);

typedef struct {
  uint8_t prefix[OTA_PREFIX_SIZE];
  uint32_t total_size;
  uint32_t file_version;
  uint32_t received;
  uint32_t payload_size;
  uint32_t capacity;
  ota_image_write_t write;
  void *context;
  bool failed;
} ota_image_t;

bool ota_image_begin(ota_image_t *image, uint32_t size, uint32_t version,
                     uint32_t capacity, ota_image_write_t write, void *context);
bool ota_image_receive(ota_image_t *image, uint32_t offset, const uint8_t *data,
                       size_t size);
bool ota_image_complete(const ota_image_t *image);
bool ota_version_parse(const char *text, size_t capacity, uint32_t *version);
