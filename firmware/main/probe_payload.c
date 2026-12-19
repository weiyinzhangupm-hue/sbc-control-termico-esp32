#include "probe_service.h"
#include <inttypes.h>
#include <stdio.h>

// The ThingsBoard water card compares timestamps of the value and valid flag.
// Never give an old sample a fresh timestamp after SNTP sync or reconnection.
int probe_payload(char *dst, size_t capacity, probe_sample_t sample,
                  int64_t now_ms, int64_t unix_ms)
{
    if (!sample.number || unix_ms <= 0 || sample.acquired_ms < 0 ||
        now_ms < sample.acquired_ms) return 0;
    int64_t age = now_ms - sample.acquired_ms;
    if (age >= 15000 || unix_ms <= age) return 0;
    return probe_at_stamp(dst, capacity, sample, unix_ms - age);
}

int probe_at_stamp(char *dst, size_t capacity, probe_sample_t sample, int64_t stamp)
{
    if (!sample.number || stamp <= 0) return 0;
    int len;
    if (sample.valid && sample.raw >= -55*16 && sample.raw <= 125*16 && sample.raw != 85*16) {
        unsigned mag = sample.raw < 0 ? (unsigned)-sample.raw : (unsigned)sample.raw;
        len = snprintf(dst, capacity,
            "{\"ts\":%" PRId64 ",\"values\":{\"water_temperature\":%s%u.%04u,"
            "\"water_temperature_valid\":true}}", stamp, sample.raw < 0 ? "-" : "",
            mag / 16, (mag % 16) * 625);
    } else {
        len = snprintf(dst, capacity,
            "{\"ts\":%" PRId64 ",\"values\":{\"water_temperature_valid\":false}}", stamp);
    }
    return len > 0 && (size_t)len < capacity ? len : 0;
}
