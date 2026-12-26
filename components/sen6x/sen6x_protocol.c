#include <math.h>
#include <string.h>

#include "sen6x_protocol.h"

static const sen6x_model_info_t s_models[] = {
    [SEN6X_MODEL_62] = {"SEN62", 0x04a3, 6, false, false, false},
    [SEN6X_MODEL_63C] = {"SEN63C", 0x0471, 7, false, true, false},
    [SEN6X_MODEL_65] = {"SEN65", 0x0446, 8, true, false, false},
    [SEN6X_MODEL_66] = {"SEN66", 0x0300, 9, true, true, false},
    [SEN6X_MODEL_68] = {"SEN68", 0x0467, 9, true, false, true},
    [SEN6X_MODEL_69C] = {"SEN69C", 0x04b5, 10, true, true, true},
};

const sen6x_model_info_t *sen6x_model_info(sen6x_model_t model)
{
    if ((unsigned)model >= SEN6X_MODEL_COUNT) {
        return NULL;
    }
    return &s_models[model];
}

sen6x_model_t sen6x_model_from_name(const char *name, size_t size)
{
    if (name == NULL) {
        return SEN6X_MODEL_UNKNOWN;
    }
    for (unsigned model = 0; model < SEN6X_MODEL_COUNT; model++) {
        size_t length = strlen(s_models[model].name);
        if (size > length && name[length] == '\0' && memcmp(name, s_models[model].name, length) == 0) {
            return model;
        }
    }
    return SEN6X_MODEL_UNKNOWN;
}

uint8_t sen6x_crc(const uint8_t *data, size_t size)
{
    uint8_t crc = 0xff;

    for (size_t i = 0; i < size; i++) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

bool sen6x_unpack_words(const uint8_t *frame, size_t size, uint16_t *words, size_t count)
{
    if (frame == NULL || words == NULL || count > SIZE_MAX / 3 || size != count * 3) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (sen6x_crc(&frame[i * 3], 2) != frame[i * 3 + 2]) {
            return false;
        }
    }
    for (size_t i = 0; i < count; i++) {
        words[i] = ((uint16_t)frame[i * 3] << 8) | frame[i * 3 + 1];
    }
    return true;
}

void sen6x_sample_clear(sen6x_sample_t *sample)
{
    for (unsigned i = 0; i < SEN6X_VALUE_COUNT; i++) {
        sample->values[i] = NAN;
    }
}

static float decode_unsigned(uint16_t word, float scale)
{
    return word == UINT16_MAX ? NAN : word / scale;
}

static float decode_signed(uint16_t word, float scale)
{
    int32_t value = word < 0x8000 ? word : (int32_t)word - 0x10000;

    return word == INT16_MAX ? NAN : value / scale;
}

bool sen6x_decode_sample(sen6x_model_t model, const uint16_t *words, size_t count, sen6x_sample_t *sample)
{
    const sen6x_model_info_t *info = sen6x_model_info(model);

    if (info == NULL || words == NULL || sample == NULL || count != info->word_count) {
        return false;
    }
    sen6x_sample_clear(sample);
    for (unsigned i = 0; i < 4; i++) {
        sample->values[i] = decode_unsigned(words[i], 10.0f);
    }
    sample->values[SEN6X_HUMIDITY] = decode_signed(words[4], 100.0f);
    sample->values[SEN6X_TEMPERATURE] = decode_signed(words[5], 200.0f);

    unsigned index = 6;
    if (info->has_gas) {
        sample->values[SEN6X_VOC_INDEX] = decode_signed(words[index++], 10.0f);
        sample->values[SEN6X_NOX_INDEX] = decode_signed(words[index++], 10.0f);
    }
    if (info->has_formaldehyde) {
        sample->values[SEN6X_FORMALDEHYDE] = decode_unsigned(words[index++], 10.0f);
    }
    if (info->has_co2) {
        sample->values[SEN6X_CO2] = model == SEN6X_MODEL_66
                                    ? decode_unsigned(words[index], 1.0f)
                                    : decode_signed(words[index], 1.0f);
    }
    return true;
}
