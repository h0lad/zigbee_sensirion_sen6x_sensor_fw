#include <string.h>

#include "ota_image.h"

static uint16_t read_u16(const uint8_t *data)
{
    return (uint16_t)data[0] | (uint16_t)data[1] << 8;
}

static uint32_t read_u32(const uint8_t *data)
{
    return (uint32_t)read_u16(data) | (uint32_t)read_u16(data + 2) << 16;
}

static bool validate_prefix(ota_image_t *image)
{
    const uint8_t *header = image->prefix;
    image->payload_size = read_u32(header + OTA_HEADER_SIZE + 2);
    return read_u32(header) == 0x0beef11e &&
           read_u16(header + 4) == 0x0100 &&
           read_u16(header + 6) == OTA_HEADER_SIZE &&
           read_u16(header + 8) == 4 &&
           read_u16(header + 10) == OTA_MANUFACTURER_CODE &&
           read_u16(header + 12) == OTA_IMAGE_TYPE &&
           read_u32(header + 14) == image->file_version &&
           read_u16(header + 18) == 2 &&
           read_u32(header + 52) == image->total_size &&
           read_u16(header + 56) == OTA_HARDWARE_VERSION &&
           read_u16(header + 58) == OTA_HARDWARE_VERSION &&
           read_u16(header + OTA_HEADER_SIZE) == 0 &&
           image->payload_size == image->total_size - OTA_PREFIX_SIZE &&
           image->payload_size <= image->capacity;
}

bool ota_image_begin(ota_image_t *image, uint32_t size, uint32_t version, uint32_t capacity,
                     ota_image_write_t write, void *context)
{
    if (image == NULL) {
        return false;
    }
    *image = (ota_image_t) {
        .total_size = size,
        .file_version = version,
        .capacity = capacity,
        .write = write,
        .context = context,
        .failed = size <= OTA_PREFIX_SIZE || size - OTA_PREFIX_SIZE > capacity || write == NULL,
    };
    return !image->failed;
}

bool ota_image_receive(ota_image_t *image, uint32_t offset, const uint8_t *data, size_t size)
{
    if (image == NULL || image->failed) {
        return false;
    }
    if (data == NULL || size == 0 || offset > image->received || offset > image->total_size ||
            size > image->total_size - offset) {
        image->failed = true;
        return false;
    }
    if (offset < image->received) {
        if (size <= image->received - offset) {
            return true;
        }
        image->failed = true;
        return false;
    }
    if (image->received < OTA_PREFIX_SIZE) {
        size_t remaining = OTA_PREFIX_SIZE - image->received;
        size_t count = size < remaining ? size : remaining;
        memcpy(image->prefix + image->received, data, count);
        image->received += count;
        data += count;
        size -= count;
        if (image->received == OTA_PREFIX_SIZE && !validate_prefix(image)) {
            image->failed = true;
            return false;
        }
    }
    if (size > 0) {
        if (!image->write(image->context, data, size)) {
            image->failed = true;
            return false;
        }
        image->received += size;
    }
    return true;
}

bool ota_image_complete(const ota_image_t *image)
{
    return image != NULL && !image->failed && image->payload_size > 0 && image->received == image->total_size;
}

bool ota_version_parse(const char *text, size_t capacity, uint32_t *version)
{
    if (text == NULL || version == NULL) {
        return false;
    }
    size_t offset = 0;
    uint32_t result = 0;
    for (unsigned part = 0; part < 3; part++) {
        unsigned value = 0;
        size_t start = offset;
        while (offset < capacity && text[offset] >= '0' && text[offset] <= '9') {
            value = value * 10 + (unsigned)(text[offset++] - '0');
            if (value > UINT8_MAX || offset - start > 3) {
                return false;
            }
        }
        if (offset == start || offset >= capacity || (offset - start > 1 && text[start] == '0') ||
                text[offset++] != (part < 2 ? '.' : '\0')) {
            return false;
        }
        result |= (uint32_t)value << (24 - part * 8);
    }
    *version = result;
    return true;
}
