#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// number is local to this boot. Zero means no measurement has been requested.
typedef struct {
    int64_t acquired_ms;
    uint32_t number;
    int16_t raw;
    bool valid;
} probe_sample_t;

void probe_service_start(void);
probe_sample_t probe_snapshot(void);
int probe_payload(char *dst, size_t capacity, probe_sample_t sample,
                  int64_t now_ms, int64_t unix_ms);
// Encode a recorded sample with its original timestamp for a history batch.
int probe_at_stamp(char *dst, size_t capacity, probe_sample_t sample, int64_t stamp);
