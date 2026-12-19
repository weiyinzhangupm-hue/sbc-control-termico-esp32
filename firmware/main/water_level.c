#include "water_level.h"
#include <string.h>

void lc_water_init(lc_water_t *w, int safe_level) {
    memset(w, 0, sizeof(*w));
    w->safe_level = (safe_level == 0 || safe_level == 1) ? safe_level : -1;
    w->raw = -1;
    w->status = w->safe_level < 0 ? LC_WATER_UNCONFIGURED : LC_WATER_UNKNOWN;
}

const char *lc_water_name(lc_water_status_t status) {
    switch (status) {
    case LC_WATER_UNCONFIGURED: return "sin_configurar";
    case LC_WATER_LOW: return "bajo";
    case LC_WATER_OK: return "suficiente";
    case LC_WATER_FAULT: return "fallo_sensor";
    default: return "desconocido";
    }
}

bool lc_water_expire(lc_water_t *w, int64_t now_ms) {
    if (!w->seen || (now_ms >= w->last_sample_ms &&
        now_ms - w->last_sample_ms <= LC_WATER_MAX_GAP_MS)) return false;
    w->seen = false;
    w->raw = -1;
    w->status = w->safe_level < 0 ? LC_WATER_UNCONFIGURED : LC_WATER_UNKNOWN;
    return true;
}

bool lc_water_sample(lc_water_t *w, int raw, int64_t now_ms) {
    lc_water_status_t before = w->status;
    int old_raw = w->raw;
    // A sampling gap never counts as time with a stable contact.
    bool expired = lc_water_expire(w, now_ms);
    if (!w->seen || raw != w->raw) w->stable_since_ms = now_ms;
    w->seen = true;
    w->raw = raw;
    w->last_sample_ms = now_ms;
    if (w->safe_level < 0) {
        w->status = LC_WATER_UNCONFIGURED;
    } else if (raw != 0 && raw != 1) {
        w->status = LC_WATER_FAULT;
    } else {
        bool safe = raw == w->safe_level;
        int delay = safe ? LC_WATER_RECOVERY_MS : LC_WATER_LOW_MS;
        if (now_ms - w->stable_since_ms >= delay) {
            lc_water_status_t next = safe ? LC_WATER_OK : LC_WATER_LOW;
            if (next == LC_WATER_LOW && w->status != LC_WATER_LOW) w->low_events++;
            w->status = next;
        }
    }
    return expired || w->status != before || raw != old_raw;
}

bool lc_water_can_start(const lc_water_t *w, int64_t now_ms) {
    return w->status == LC_WATER_OK && w->raw == w->safe_level && w->seen &&
           now_ms >= w->last_sample_ms && now_ms - w->last_sample_ms <= LC_WATER_MAX_GAP_MS;
}
