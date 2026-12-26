#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ota_image.h"

#define TEST_PAYLOAD_SIZE 512
#define TEST_FILE_SIZE (OTA_PREFIX_SIZE + TEST_PAYLOAD_SIZE)
#define TEST_VERSION 0x01040000

static uint8_t s_output[OTA_SLOT_SIZE];
static size_t s_written;
static bool s_write_error;

static void put_u16(uint8_t *data, uint16_t value)
{
    data[0] = value;
    data[1] = value >> 8;
}

static void put_u32(uint8_t *data, uint32_t value)
{
    put_u16(data, value);
    put_u16(data + 2, value >> 16);
}

static bool write_image(void *context, const uint8_t *data, size_t size)
{
    assert(context == s_output);
    if (s_write_error) {
        return false;
    }
    assert(s_written + size <= sizeof(s_output));
    memcpy(s_output + s_written, data, size);
    s_written += size;
    return true;
}

static void make_file(uint8_t *data)
{
    memset(data, 0, TEST_FILE_SIZE);
    put_u32(data, 0x0beef11e);
    put_u16(data + 4, 0x0100);
    put_u16(data + 6, OTA_HEADER_SIZE);
    put_u16(data + 8, 4);
    put_u16(data + 10, OTA_MANUFACTURER_CODE);
    put_u16(data + 12, OTA_IMAGE_TYPE);
    put_u32(data + 14, TEST_VERSION);
    put_u16(data + 18, 2);
    put_u32(data + 52, TEST_FILE_SIZE);
    put_u16(data + 56, OTA_HARDWARE_VERSION);
    put_u16(data + 58, OTA_HARDWARE_VERSION);
    put_u32(data + 62, TEST_PAYLOAD_SIZE);
    for (unsigned i = OTA_PREFIX_SIZE; i < TEST_FILE_SIZE; i++) {
        data[i] = (uint8_t)(i * 13);
    }
}

static void begin(ota_image_t *image)
{
    s_written = 0;
    s_write_error = false;
    assert(ota_image_begin(image, TEST_FILE_SIZE, TEST_VERSION, OTA_SLOT_SIZE, write_image, s_output));
}

static void test_fragmentation(void)
{
    uint8_t data[TEST_FILE_SIZE];
    make_file(data);
    for (unsigned block = 1; block <= 255; block++) {
        ota_image_t image;
        begin(&image);
        for (size_t offset = 0; offset < sizeof(data);) {
            size_t count = sizeof(data) - offset;
            if (count > block) {
                count = block;
            }
            assert(!ota_image_complete(&image));
            assert(ota_image_receive(&image, offset, data + offset, count));
            assert(ota_image_receive(&image, offset, data + offset, count));
            offset += count;
        }
        assert(ota_image_complete(&image));
        assert(s_written == TEST_PAYLOAD_SIZE);
        assert(memcmp(s_output, data + OTA_PREFIX_SIZE, s_written) == 0);
    }
}

static void test_rejected_headers(void)
{
    const unsigned fields[] = {0, 4, 6, 8, 10, 12, 14, 18, 52, 56, 58, 60, 62};
    for (unsigned i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        uint8_t data[TEST_FILE_SIZE];
        make_file(data);
        data[fields[i]] ^= 1;
        ota_image_t image;
        begin(&image);
        assert(!ota_image_receive(&image, 0, data, sizeof(data)));
        assert(!ota_image_complete(&image));
        assert(s_written == 0);
        assert(!ota_image_receive(&image, 0, data, sizeof(data)));
    }
}

static void test_invalid_streams(void)
{
    uint8_t data[TEST_FILE_SIZE];
    make_file(data);
    ota_image_t image;
    begin(&image);
    assert(!ota_image_receive(&image, 1, data, 1));
    begin(&image);
    assert(!ota_image_receive(&image, UINT32_MAX, data, 10));
    begin(&image);
    assert(!ota_image_receive(&image, 0, NULL, 1));
    begin(&image);
    assert(!ota_image_receive(&image, 0, data, 0));
    begin(&image);
    assert(!ota_image_receive(&image, 0, data, SIZE_MAX));
    begin(&image);
    assert(ota_image_receive(&image, 0, data, 48));
    assert(!ota_image_receive(&image, 40, data + 40, 20));
    begin(&image);
    assert(ota_image_receive(&image, 0, data, sizeof(data) - 1));
    assert(!ota_image_complete(&image));
    begin(&image);
    s_write_error = true;
    assert(!ota_image_receive(&image, 0, data, sizeof(data)));
    assert(!ota_image_complete(&image));
    assert(!ota_image_begin(&image, OTA_PREFIX_SIZE, TEST_VERSION, OTA_SLOT_SIZE, write_image, s_output));
    assert(!ota_image_begin(&image, UINT32_MAX, TEST_VERSION, OTA_SLOT_SIZE, write_image, s_output));
    assert(!ota_image_begin(&image, TEST_FILE_SIZE, TEST_VERSION, TEST_PAYLOAD_SIZE - 1, write_image, s_output));
    assert(!ota_image_begin(&image, TEST_FILE_SIZE, TEST_VERSION, OTA_SLOT_SIZE, NULL, s_output));
    assert(!ota_image_begin(NULL, TEST_FILE_SIZE, TEST_VERSION, OTA_SLOT_SIZE, write_image, s_output));
    assert(!ota_image_receive(NULL, 0, data, 1));
    assert(!ota_image_complete(NULL));
}

static void test_versions(void)
{
    uint32_t version = 0;
    assert(ota_version_parse("1.3.0", 6, &version) && version == 0x01030000);
    assert(ota_version_parse("255.255.255", 12, &version) && version == 0xffffff00);
    const char *invalid[] = {"1.3", "1.3.0.0", "1.3.0-rc1", "256.0.0", "1.03.0", "01.0.0", "-1.0.0", ".0.0", "1..0", ""};
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(!ota_version_parse(invalid[i], strlen(invalid[i]) + 1, &version));
    }
    assert(!ota_version_parse("1.3.0", 5, &version));
    assert(!ota_version_parse(NULL, 6, &version));
    assert(!ota_version_parse("1.3.0", 6, NULL));
}

static void test_generated_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    assert(fseek(file, 0, SEEK_END) == 0);
    long length = ftell(file);
    assert(length > OTA_PREFIX_SIZE && length <= OTA_SLOT_SIZE + OTA_PREFIX_SIZE);
    rewind(file);
    uint8_t *data = malloc(length);
    assert(data != NULL && fread(data, 1, length, file) == (size_t)length);
    fclose(file);
    uint32_t version = (uint32_t)data[14] | (uint32_t)data[15] << 8 | (uint32_t)data[16] << 16 | (uint32_t)data[17] << 24;
    ota_image_t image;
    s_written = 0;
    s_write_error = false;
    assert(ota_image_begin(&image, length, version, OTA_SLOT_SIZE, write_image, s_output));
    for (size_t offset = 0; offset < (size_t)length;) {
        size_t count = (size_t)length - offset;
        if (count > 48) {
            count = 48;
        }
        assert(ota_image_receive(&image, offset, data + offset, count));
        offset += count;
    }
    assert(ota_image_complete(&image));
    assert(s_written == (size_t)length - OTA_PREFIX_SIZE);
    assert(memcmp(s_output, data + OTA_PREFIX_SIZE, s_written) == 0);
    free(data);
}

int main(int argc, char **argv)
{
    test_fragmentation();
    test_rejected_headers();
    test_invalid_streams();
    test_versions();
    if (argc > 1) {
        test_generated_file(argv[1]);
    }
    return 0;
}
