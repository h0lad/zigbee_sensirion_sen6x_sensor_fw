#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
  SEN6X_MODEL_62,
  SEN6X_MODEL_63C,
  SEN6X_MODEL_65,
  SEN6X_MODEL_66,
  SEN6X_MODEL_68,
  SEN6X_MODEL_69C,
  SEN6X_MODEL_COUNT,
  SEN6X_MODEL_UNKNOWN = SEN6X_MODEL_COUNT,
} sen6x_model_t;

typedef enum {
  SEN6X_PM1,
  SEN6X_PM2_5,
  SEN6X_PM4,
  SEN6X_PM10,

  SEN6X_HUMIDITY,
  SEN6X_TEMPERATURE,
  SEN6X_VOC_INDEX,
  SEN6X_NOX_INDEX,
  SEN6X_CO2,
  SEN6X_FORMALDEHYDE,

  SEN6X_PARTICLES_03_05,
  SEN6X_PARTICLES_05_1,
  SEN6X_PARTICLES_1_25,
  SEN6X_PARTICLES_25_4,
  SEN6X_PARTICLES_4_10,
  SEN6X_VALUE_COUNT,
} sen6x_value_t;

#define SEN6X_PM_MASS_COUNT (SEN6X_PM10 - SEN6X_PM1 + 1)
#define SEN6X_PARTICLE_BAND_COUNT                                              \
  (SEN6X_PARTICLES_4_10 - SEN6X_PARTICLES_03_05 + 1)

typedef struct {
  const char *name;
  uint16_t read_command;
  uint8_t word_count;
  bool has_gas;
  bool has_co2;
  bool has_formaldehyde;
} sen6x_model_info_t;

typedef struct {
  float values[SEN6X_VALUE_COUNT];
} sen6x_sample_t;

const sen6x_model_info_t *sen6x_model_info(sen6x_model_t model);
sen6x_model_t sen6x_model_from_name(const char *name, size_t size);

uint8_t sen6x_crc(const uint8_t *data, size_t size);
bool sen6x_unpack_words(const uint8_t *frame, size_t size, uint16_t *words,
                        size_t count);

bool sen6x_decode_sample(sen6x_model_t model, const uint16_t *words,
                         size_t count, sen6x_sample_t *sample);
void sen6x_sample_clear(sen6x_sample_t *sample);
