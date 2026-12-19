#pragma once
#include <stddef.h>
#include <stdint.h>

typedef enum {
    PROBE_OK = 0,
    PROBE_EMPTY_DATA,
    PROBE_ROM_FAMILY,
    PROBE_ROM_CRC,
    PROBE_SCRATCH_CRC,
    PROBE_CONFIGURATION,
    PROBE_RESERVED_BYTES,
    PROBE_TEMPERATURE_RANGE,
    PROBE_85C_AMBIGUOUS
} probe_result_t;

uint8_t probe_crc8(const uint8_t *bytes, size_t count);
probe_result_t probe_validate_rom(const uint8_t rom[8]);
probe_result_t probe_decode_scratchpad(const uint8_t scratch[9], int16_t *sixteenths);
const char *probe_result_name(probe_result_t result);
int probe_selftest(void); /* 0 is pass, otherwise failing source line. */
unsigned probe_selftest_count(void);
