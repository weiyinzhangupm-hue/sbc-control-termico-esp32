#include "probe_protocol.h"

static unsigned checks;
#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)
static void seal(uint8_t scratch[9]) { scratch[8] = probe_crc8(scratch, 8); }
static void make_scratch(uint8_t scratch[9], int16_t raw, uint8_t config)
{
    scratch[0] = (uint16_t)raw & 0xff;
    scratch[1] = (uint16_t)raw >> 8;
    scratch[2] = 75;
    scratch[3] = 70;
    scratch[4] = config;
    scratch[5] = 0xff;
    scratch[6] = 0x0c;
    scratch[7] = 0x10;
    seal(scratch);
}

int probe_selftest(void)
{
    checks = 0;
    const uint8_t check_vector[] = {'1','2','3','4','5','6','7','8','9'};
    CHECK(probe_crc8(check_vector, sizeof(check_vector)) == 0xa1);
    uint8_t default_scratch[9] = {0x50,0x05,0x4b,0x46,0x7f,0xff,0x0c,0x10,0x1c};
    CHECK(probe_crc8(default_scratch, 8) == 0x1c);
    int16_t value = 123;
    CHECK(probe_decode_scratchpad(default_scratch, &value) == PROBE_85C_AMBIGUOUS);
    CHECK(value == 0);
    uint8_t rom[8] = {0x28,1,2,3,4,5,6,0};
    rom[7] = probe_crc8(rom, 7);
    CHECK(probe_validate_rom(rom) == PROBE_OK);
    rom[3] ^= 0x80;
    CHECK(probe_validate_rom(rom) == PROBE_ROM_CRC);
    rom[3] ^= 0x80;
    rom[0] = 0x10;
    rom[7] = probe_crc8(rom, 7);
    CHECK(probe_validate_rom(rom) == PROBE_ROM_FAMILY);
    for (unsigned i = 0; i < 8; ++i) rom[i] = 0;
    CHECK(probe_validate_rom(rom) == PROBE_EMPTY_DATA);
    for (unsigned i = 0; i < 8; ++i) rom[i] = 0xff;
    CHECK(probe_validate_rom(rom) == PROBE_EMPTY_DATA);
    uint8_t scratch[9];
    make_scratch(scratch, 401, 0x7f);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_OK && value == 401);
    make_scratch(scratch, -162, 0x7f);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_OK && value == -162);
    make_scratch(scratch, -880, 0x7f);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_OK && value == -880);
    make_scratch(scratch, 2000, 0x7f);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_OK && value == 2000);
    make_scratch(scratch, -881, 0x7f);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_TEMPERATURE_RANGE && value == 0);
    make_scratch(scratch, 2001, 0x7f);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_TEMPERATURE_RANGE && value == 0);
    for (unsigned resolution = 0; resolution < 4; ++resolution) {
        const int16_t positive[4] = {408,412,414,415};
        const int16_t negative[4] = {-168,-164,-162,-161};
        make_scratch(scratch, 415, (uint8_t)(0x1f | (resolution << 5)));
        CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_OK && value == positive[resolution]);
        make_scratch(scratch, -161, (uint8_t)(0x1f | (resolution << 5)));
        CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_OK && value == negative[resolution]);
    }
    make_scratch(scratch, 320, 0x7f);
    scratch[6] = 0x55; seal(scratch);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_OK && value == 320);
    scratch[4] = 0xff; seal(scratch);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_CONFIGURATION);
    scratch[4] = 0x70; seal(scratch);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_CONFIGURATION);
    make_scratch(scratch, 320, 0x7f);
    scratch[5] = 0; seal(scratch);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_RESERVED_BYTES);
    make_scratch(scratch, 320, 0x7f);
    scratch[7] = 0; seal(scratch);
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_RESERVED_BYTES);
    make_scratch(scratch, 320, 0x7f);
    scratch[0] ^= 1;
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_SCRATCH_CRC && value == 0);
    for (unsigned i = 0; i < 9; ++i) scratch[i] = 0;
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_EMPTY_DATA);
    for (unsigned i = 0; i < 9; ++i) scratch[i] = 0xff;
    CHECK(probe_decode_scratchpad(scratch, &value) == PROBE_EMPTY_DATA);
    return 0;
}

unsigned probe_selftest_count(void) { return checks; }
