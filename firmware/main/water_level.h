#pragma once
#include <stdbool.h>
#include <stdint.h>

#define LC_WATER_GPIO 32
#define LC_WATER_POLL_MS 50
#define LC_WATER_LOW_MS 500
#define LC_WATER_RECOVERY_MS 3000
#define LC_WATER_MAX_GAP_MS 1000

typedef enum {
    LC_WATER_UNCONFIGURED, LC_WATER_UNKNOWN, LC_WATER_LOW,
    LC_WATER_OK, LC_WATER_FAULT
} lc_water_status_t;

typedef struct {
    lc_water_status_t status;
    int safe_level; // -1 until measured; otherwise the measured GPIO level with sufficient water.
    int raw;
    bool seen;
    int64_t stable_since_ms, last_sample_ms;
    uint32_t low_events; // Per boot, including events occurring while offline.
} lc_water_t;

void lc_water_init(lc_water_t *water, int safe_level);
bool lc_water_sample(lc_water_t *water, int raw, int64_t now_ms);
bool lc_water_expire(lc_water_t *water, int64_t now_ms);
bool lc_water_can_start(const lc_water_t *water, int64_t now_ms);
const char *lc_water_name(lc_water_status_t status);
