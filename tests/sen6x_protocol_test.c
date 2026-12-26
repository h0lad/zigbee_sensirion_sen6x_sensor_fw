#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "sen6x_protocol.h"

static void test_crc(void)
{
    const uint8_t reference[] = {0xbe, 0xef};
    assert(sen6x_crc(reference, sizeof(reference)) == 0x92);

    const uint8_t valid[] = {0xbe, 0xef, 0x92, 0x00, 0x00, 0x81};
    uint16_t words[2] = {0};
    assert(sen6x_unpack_words(valid, sizeof(valid), words, 2));
    assert(words[0] == 0xbeef && words[1] == 0);

    for (unsigned i = 0; i < sizeof(valid) * 8; i++) {
        uint8_t corrupt[sizeof(valid)];
        memcpy(corrupt, valid, sizeof(valid));
        corrupt[i / 8] ^= 1U << (i % 8);
        words[0] = 123;
        assert(!sen6x_unpack_words(corrupt, sizeof(corrupt), words, 2));
        assert(words[0] == 123);
    }
    assert(!sen6x_unpack_words(valid, sizeof(valid) - 1, words, 2));
    assert(!sen6x_unpack_words(NULL, sizeof(valid), words, 2));
    assert(!sen6x_unpack_words(valid, sizeof(valid), NULL, 2));
    assert(!sen6x_unpack_words(valid, sizeof(valid), words, SIZE_MAX));
}

static void test_models(void)
{
    const uint16_t commands[] = {0x04a3, 0x0471, 0x0446, 0x0300, 0x0467, 0x04b5};
    const unsigned counts[] = {6, 7, 8, 9, 9, 10};

    for (unsigned model = 0; model < SEN6X_MODEL_COUNT; model++) {
        const sen6x_model_info_t *info = sen6x_model_info(model);
        assert(info->read_command == commands[model]);
        assert(info->word_count == counts[model]);

        uint16_t words[10] = {123, 456, 789, 1000, 4567, (uint16_t) -1050, 1234, 321, 99, 987};
        if (model == SEN6X_MODEL_63C) {
            words[6] = 1200;
        }
        if (model == SEN6X_MODEL_66) {
            words[8] = 1200;
        }
        sen6x_sample_t sample;
        assert(sen6x_decode_sample(model, words, info->word_count, &sample));
        assert(fabsf(sample.values[SEN6X_PM1] - 12.3f) < 0.001f);
        assert(fabsf(sample.values[SEN6X_PM2_5] - 45.6f) < 0.001f);
        assert(fabsf(sample.values[SEN6X_PM4] - 78.9f) < 0.001f);
        assert(fabsf(sample.values[SEN6X_PM10] - 100.0f) < 0.001f);
        assert(fabsf(sample.values[SEN6X_HUMIDITY] - 45.67f) < 0.001f);
        assert(fabsf(sample.values[SEN6X_TEMPERATURE] + 5.25f) < 0.001f);
        assert(info->has_gas ? fabsf(sample.values[SEN6X_VOC_INDEX] - 123.4f) < 0.001f : isnan(sample.values[SEN6X_VOC_INDEX]));
        assert(info->has_gas ? fabsf(sample.values[SEN6X_NOX_INDEX] - 32.1f) < 0.001f : isnan(sample.values[SEN6X_NOX_INDEX]));
        assert(info->has_formaldehyde ? fabsf(sample.values[SEN6X_FORMALDEHYDE] - 9.9f) < 0.001f : isnan(sample.values[SEN6X_FORMALDEHYDE]));
        assert(info->has_co2 ? sample.values[SEN6X_CO2] == (model == SEN6X_MODEL_69C ? 987.0f : 1200.0f) : isnan(sample.values[SEN6X_CO2]));
        assert(!sen6x_decode_sample(model, words, info->word_count - 1, &sample));

        for (unsigned i = 0; i < info->word_count; i++) {
            words[i] = i < 4 ? UINT16_MAX : INT16_MAX;
        }
        if (info->has_formaldehyde || model == SEN6X_MODEL_66) {
            words[8] = UINT16_MAX;
        }
        assert(sen6x_decode_sample(model, words, info->word_count, &sample));
        if (info->has_co2) {
            assert(isnan(sample.values[SEN6X_CO2]));
            words[info->word_count - 1] = UINT16_MAX;
            assert(sen6x_decode_sample(model, words, info->word_count, &sample));
            assert(isnan(sample.values[SEN6X_CO2]));
        }
        for (unsigned i = 0; i < SEN6X_VALUE_COUNT; i++) {
            assert(isnan(sample.values[i]));
        }
    }
    assert(sen6x_model_info(SEN6X_MODEL_COUNT) == NULL);
    assert(sen6x_model_info((sen6x_model_t) -1) == NULL);
    sen6x_sample_t sample;
    uint16_t words[10] = {0};
    assert(!sen6x_decode_sample(SEN6X_MODEL_COUNT, words, 10, &sample));
    assert(!sen6x_decode_sample(SEN6X_MODEL_66, NULL, 9, &sample));
    assert(!sen6x_decode_sample(SEN6X_MODEL_66, words, 9, NULL));
}

static void test_identification(void)
{
    const char *names[] = {"SEN62", "SEN63C", "SEN65", "SEN66", "SEN68", "SEN69C"};

    for (unsigned model = 0; model < SEN6X_MODEL_COUNT; model++) {
        char product[32] = {0};
        size_t length = strlen(names[model]);
        memcpy(product, names[model], length);
        assert(sen6x_model_from_name(product, sizeof(product)) == (sen6x_model_t)model);
        assert(sen6x_model_from_name(product, length + 1) == (sen6x_model_t)model);
        assert(sen6x_model_from_name(product, length) == SEN6X_MODEL_UNKNOWN);
        memset(product + length, 'X', sizeof(product) - length);
        assert(sen6x_model_from_name(product, sizeof(product)) == SEN6X_MODEL_UNKNOWN);
    }
    const char *invalid[] = {"", "SEN60", "SEN63", "SEN69", "SEN660", "sen66", "SEN66 ", "SEN66-Router"};
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        assert(sen6x_model_from_name(invalid[i], strlen(invalid[i]) + 1) == SEN6X_MODEL_UNKNOWN);
    }
    assert(sen6x_model_from_name(NULL, 32) == SEN6X_MODEL_UNKNOWN);
    assert(sen6x_model_from_name("SEN66", 0) == SEN6X_MODEL_UNKNOWN);
}

int main(void)
{
    test_crc();
    test_models();
    test_identification();
    puts("SEN6x protocol tests passed");
    return 0;
}
