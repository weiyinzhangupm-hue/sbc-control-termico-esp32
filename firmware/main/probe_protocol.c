#include "probe_protocol.h"

uint8_t probe_crc8(const uint8_t *bytes, size_t count)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < count; ++i) {
        uint8_t value = bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            uint8_t mix = (crc ^ value) & 1u;
            crc >>= 1;
            if (mix) crc ^= 0x8cu;
            value >>= 1;
        }
    }
    return crc;
}

static int all_equal(const uint8_t *bytes, size_t count, uint8_t value)
{
    for (size_t i = 0; i < count; ++i) if (bytes[i] != value) return 0;
    return 1;
}

probe_result_t probe_validate_rom(const uint8_t rom[8])
{
    if (all_equal(rom, 8, 0) || all_equal(rom, 8, 0xff)) return PROBE_EMPTY_DATA;
    if (probe_crc8(rom, 7) != rom[7]) return PROBE_ROM_CRC;
    if (rom[0] != 0x28) return PROBE_ROM_FAMILY;
    return PROBE_OK;
}

probe_result_t probe_decode_scratchpad(const uint8_t scratch[9], int16_t *sixteenths)
{
    *sixteenths = 0; /* Never leave a stale sample in the caller's output. */
    if (all_equal(scratch, 9, 0) || all_equal(scratch, 9, 0xff)) return PROBE_EMPTY_DATA;
    if (probe_crc8(scratch, 8) != scratch[8]) return PROBE_SCRATCH_CRC;
    if ((scratch[4] & 0x9fu) != 0x1fu) return PROBE_CONFIGURATION;
    /* Rev 6 specifies bytes 5 and 7 only. Byte 6 is reserved, not fixed. */
    if (scratch[5] != 0xff || scratch[7] != 0x10) return PROBE_RESERVED_BYTES;
    unsigned resolution = (scratch[4] >> 5) & 3u;
    static const uint16_t masks[4] = {0xfff8, 0xfffc, 0xfffe, 0xffff};
    uint16_t bits = ((uint16_t)scratch[1] << 8) | scratch[0];
    bits &= masks[resolution];
    int32_t signed_raw = (bits & 0x8000u) ? (int32_t)bits - 65536 : bits;
    if (signed_raw < -55 * 16 || signed_raw > 125 * 16) return PROBE_TEMPERATURE_RANGE;
    if (signed_raw == 85 * 16) return PROBE_85C_AMBIGUOUS;
    *sixteenths = (int16_t)signed_raw;
    return PROBE_OK;
}

const char *probe_result_name(probe_result_t result)
{
    switch (result) {
    case PROBE_OK: return "OK";
    case PROBE_EMPTY_DATA: return "EMPTY_OR_CONSTANT_DATA";
    case PROBE_ROM_FAMILY: return "ROM_FAMILY_NOT_28";
    case PROBE_ROM_CRC: return "ROM_CRC_FAILED";
    case PROBE_SCRATCH_CRC: return "SCRATCHPAD_CRC_FAILED";
    case PROBE_CONFIGURATION: return "INVALID_CONFIGURATION";
    case PROBE_RESERVED_BYTES: return "UNEXPECTED_RESERVED_BYTES";
    case PROBE_TEMPERATURE_RANGE: return "TEMPERATURE_OUT_OF_RANGE";
    case PROBE_85C_AMBIGUOUS: return "85C_DEFAULT_VALUE_AMBIGUOUS_RETEST";
    default: return "UNKNOWN_ERROR";
    }
}
