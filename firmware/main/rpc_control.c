#include "rpc_control.h"
#include <string.h>
#include "cJSON.h"

void lc_control_init(lc_control_t *c) {
    memset(c, 0, sizeof(*c));
    c->state.reason = "reinicio";
    lc_water_init(&c->state.water, -1);
}

void lc_control_configure_water(lc_control_t *c, int safe_level) {
    // Commissioning is local/compile-time only, never a remote bypass.
    lc_control_stop(c, "configuracion_nivel_agua");
    lc_water_init(&c->state.water, safe_level);
    c->state.revision++;
}

static const char *water_error(const lc_control_t *c) {
    switch (c->state.water.status) {
    case LC_WATER_UNCONFIGURED: return "water_not_configured";
    case LC_WATER_LOW: return "water_low";
    case LC_WATER_FAULT: return "water_sensor_fault";
    default: return "water_not_ready";
    }
}

bool lc_control_water_sample(lc_control_t *c, int raw, int64_t now_ms) {
    bool changed = lc_water_sample(&c->state.water, raw, now_ms);
    if (changed) c->state.revision++;
    // Fault stop deliberately overrides the normal 30 s pump postrun.
    if (c->state.water.status != LC_WATER_OK)
        changed = lc_control_stop(c, water_error(c)) || changed;
    return changed;
}

bool lc_control_stop(lc_control_t *c, const char *reason) {
    if (c->state.phase == LC_IDLE && !c->state.dir1_on && !c->state.dir2_on) return false;
    if (c->state.peltier_on) {
        // A fault can arrive between ticks. Begin the lockout at the first
        // subsequent tick, never at the last tick preceding the fault.
        c->master_off_pending = true;
        c->master_off_since_ms = -1;
    }
    if (c->state.phase == LC_SWITCHING) c->state.mode = c->prior_mode;
    c->state.running = false;
    c->state.pump_on = c->state.peltier_on = false;
    // The GPIO driver independently holds direction through master release.
    c->state.dir1_on = c->state.dir2_on = false;
    c->state.phase = LC_IDLE;
    c->state.reason = reason;
    c->state.revision++;
    return true;
}

const char *lc_control_phase_name(lc_phase_t phase) {
    switch (phase) {
    case LC_PRIMING: return "circulacion_previa";
    case LC_COOLING: return "refrigerando";
    case LC_HEATING: return "calentando";
    case LC_SWITCHING: return "cambiando_modo";
    case LC_POSTRUN: return "circulacion_posterior";
    default: return "detenido";
    }
}

const char *lc_mode_name(lc_mode_t mode) {
    return mode == LC_MODE_HEATING ? "heating" : "cooling";
}

static void select_direction(lc_control_t *c) {
    c->state.dir1_on = c->state.mode == LC_MODE_COOLING;
    c->state.dir2_on = c->state.mode == LC_MODE_HEATING;
}

void lc_control_sample(lc_control_t *c, int64_t now_ms) {
    c->sample_seen = true;
    c->last_sample_ms = now_ms;
}

static bool sample_fresh(const lc_control_t *c, int64_t now_ms) {
    return c->sample_seen && now_ms >= c->last_sample_ms &&
           now_ms - c->last_sample_ms <= LC_SENSOR_MAX_AGE_MS;
}

static void normal_stop(lc_control_t *c, int64_t now_ms, const char *reason) {
    if (c->state.phase == LC_COOLING || c->state.phase == LC_HEATING) {
        c->master_off_pending = true;
        c->master_off_since_ms = now_ms;
        c->state.running = false;
        c->state.peltier_on = false;
        c->state.phase = LC_POSTRUN;
        c->phase_since_ms = now_ms;
        c->state.reason = reason;
        c->state.revision++;
    } else if (c->state.phase != LC_POSTRUN) {
        // No TEC heat to remove when the pending start is cancelled.
        lc_control_stop(c, reason);
    }
    // Repeated STOP must not extend the postrun deadline.
}

const char *lc_heating_block(probe_sample_t sample, int64_t now_ms) {
    if (!sample.valid || !sample.number || sample.acquired_ms < 0 ||
        now_ms < sample.acquired_ms || now_ms - sample.acquired_ms >= LC_HEAT_SAMPLE_MAX_AGE_MS ||
        sample.raw < -55 * 16 || sample.raw > 125 * 16 || sample.raw == 85 * 16)
        return "water_temperature_unavailable";
    if (sample.raw >= LC_HEAT_STOP_C * 16) return "water_temperature_limit";
    return NULL;
}

bool lc_guard_heating(lc_control_t *c, probe_sample_t sample, int64_t now_ms) {
    if (c->state.mode != LC_MODE_HEATING || !c->state.running) return false;
    const char *reason = lc_heating_block(sample, now_ms);
    if (!reason) return false;
    // Drop the master now. Keep the usual pump overrun if TEC was active.
    normal_stop(c, now_ms, reason);
    return true;
}

bool lc_control_tick(lc_control_t *c, int64_t now_ms) {
    uint32_t before = c->state.revision;
    if (lc_water_expire(&c->state.water, now_ms)) c->state.revision++;
    if (c->master_off_pending) {
        if (c->master_off_since_ms < 0) c->master_off_since_ms = now_ms;
        if (now_ms - c->master_off_since_ms >= LC_MASTER_OFF_MS)
            c->master_off_pending = false;
    }
    if (c->state.phase == LC_IDLE && !c->state.dir1_on && !c->state.dir2_on)
        return c->state.revision != before;
    if (c->state.water.status != LC_WATER_OK) {
        lc_control_stop(c, water_error(c));
    } else if (!sample_fresh(c, now_ms)) {
        lc_control_stop(c, "sensor_sin_datos");
    } else if (c->state.phase == LC_SWITCHING) {
        // Timestamp each actual request transition. A delayed tick cannot
        // skip the settling delay by crossing two deadlines simultaneously.
        if (!c->state.dir1_on && !c->state.dir2_on) {
            if (now_ms - c->phase_since_ms >= LC_DIR_RELEASE_MS &&
                lc_water_can_start(&c->state.water, now_ms)) {
                select_direction(c);
                c->phase_since_ms = now_ms;
                c->state.revision++;
            }
        } else if (now_ms - c->phase_since_ms >= LC_DIR_SETTLE_MS) {
            c->state.phase = LC_IDLE;
            c->state.reason = "modo_seleccionado";
            c->state.revision++;
        }
    } else if (c->state.running && now_ms - c->run_since_ms >= LC_MAX_RUN_MS) {
        normal_stop(c, now_ms, "limite_de_tiempo");
    } else if (c->state.phase == LC_PRIMING && now_ms - c->phase_since_ms >= LC_PRIME_MS &&
               lc_water_can_start(&c->state.water, now_ms)) {
        if (c->state.dir1_on != (c->state.mode == LC_MODE_COOLING) ||
            c->state.dir2_on != (c->state.mode == LC_MODE_HEATING) ||
            c->state.dir1_on == c->state.dir2_on)
            return lc_control_stop(c, "direccion_invalida");
        c->state.phase = c->state.mode == LC_MODE_HEATING ? LC_HEATING : LC_COOLING;
        c->state.peltier_on = true;
        c->phase_since_ms = now_ms;
        c->state.revision++;
    } else if (c->state.phase == LC_POSTRUN && now_ms - c->phase_since_ms >= LC_POSTRUN_MS) {
        lc_control_stop(c, c->state.reason);
    }
    return c->state.revision != before;
}

void lc_control_new_session(lc_control_t *c) {
    lc_control_stop(c, "conexion_perdida");
    memset(c->seen, 0, sizeof(c->seen));
    c->next_seen = 0;
}

const char *lc_rpc_parse(const char *payload, size_t length, lc_command_t *command) {
    if (!payload || !command || !length || length > LC_RPC_PAYLOAD_MAX || memchr(payload, 0, length))
        return "invalid_json";
    // cJSON represents strings as NUL-terminated buffers. An escaped NUL
    // could turn a malformed method or direction into a valid prefix.
    for (size_t i = 0; i < length; ++i) {
        if (length - i >= 6 && !memcmp(payload + i, "\\u0000", 6)) return "invalid_json";
        const unsigned char ch = payload[i];
        if (ch < 32 && ch != '\r' && ch != '\n' && ch != '\t') return "invalid_json";
    }
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(payload, length, &end, false);
    if (!root) return "invalid_json";
    while (end < payload + length && strchr(" \r\n\t", *end)) ++end;
    const char *error = NULL;
    const cJSON *method = cJSON_GetObjectItemCaseSensitive(root, "method");
    const cJSON *params = cJSON_GetObjectItemCaseSensitive(root, "params");
    unsigned methods = 0, parameters = 0;
    for (const cJSON *item = root->child; item; item = item->next) {
        if (item->string && !strcmp(item->string, "method")) methods++;
        if (item->string && !strcmp(item->string, "params")) parameters++;
    }
    if (end != payload + length) {
        error = "invalid_json";
    } else if (!cJSON_IsObject(root) || !cJSON_IsString(method) || methods != 1 || parameters > 1) {
        error = "invalid_request";
    } else if (!strcmp(method->valuestring, "setMode")) {
        const cJSON *value = cJSON_GetObjectItemCaseSensitive(params, "mode");
        if (cJSON_GetArraySize(root) != 2 || !cJSON_IsObject(params) ||
            cJSON_GetArraySize(params) != 1 || !cJSON_IsString(value)) {
            error = "invalid_params";
        } else if (!strcmp(value->valuestring, "cooling")) {
            *command = LC_CMD_SET_COOLING;
        } else if (!strcmp(value->valuestring, "heating")) {
            *command = LC_CMD_SET_HEATING;
        } else {
            error = "invalid_mode";
        }
    } else if (params && !cJSON_IsNull(params) && !(cJSON_IsObject(params) && !params->child)) {
        error = "invalid_params";
    } else if (!strcmp(method->valuestring, "start")) {
        *command = LC_CMD_START;
    } else if (!strcmp(method->valuestring, "stop")) {
        *command = LC_CMD_STOP;
    } else if (!strcmp(method->valuestring, "getStatus")) {
        *command = LC_CMD_STATUS;
    } else {
        error = "unknown_method";
    }
    cJSON_Delete(root);
    return error;
}

const char *lc_control_execute(lc_control_t *c, const char *id,
                               lc_command_t command, int64_t now_ms, bool *ok) {
    *ok = true;
    for (unsigned i = 0; i < LC_RPC_CACHE_SIZE; i++) {
        lc_seen_request_t *entry = &c->seen[i];
        if (!entry->used || now_ms < entry->time_ms || now_ms - entry->time_ms > 120000)
            continue;
        if (!strcmp(entry->id, id)) {
            if (entry->command != command) { *ok = false; return "request_id_conflict"; }
            return "duplicate_ignored";
        }
    }
    // Failed requests are not cached. They never defer or queue a start.
    const bool select = command == LC_CMD_SET_COOLING || command == LC_CMD_SET_HEATING;
    if (select && (c->state.phase != LC_IDLE || c->state.running ||
                   c->state.pump_on || c->state.peltier_on)) {
        *ok = false;
        return "mode_requires_idle";
    }
    if (command == LC_CMD_START && c->state.phase == LC_SWITCHING) {
        *ok = false;
        return "mode_switching";
    }
    if (command == LC_CMD_START && c->state.phase == LC_POSTRUN) {
        *ok = false;
        return "cooldown_active";
    }
    if ((select || command == LC_CMD_START) && c->master_off_pending) {
        *ok = false;
        return "master_releasing";
    }
    if ((select || command == LC_CMD_START) && !sample_fresh(c, now_ms)) {
        *ok = false;
        return "sensor_not_ready";
    }
    if ((select || command == LC_CMD_START) && !lc_water_can_start(&c->state.water, now_ms)) {
        *ok = false;
        return water_error(c);
    }
    lc_seen_request_t *entry = &c->seen[c->next_seen++ % LC_RPC_CACHE_SIZE];
    // IDs have already been validated by the frame receiver.
    memcpy(entry->id, id, strlen(id) + 1);
    entry->used = true;
    entry->command = command;
    entry->time_ms = now_ms;
    if (select) {
        const lc_mode_t requested = command == LC_CMD_SET_HEATING ? LC_MODE_HEATING : LC_MODE_COOLING;
        if (requested == c->state.mode && (c->state.dir1_on != c->state.dir2_on))
            return "accepted";
        c->prior_mode = c->state.mode;
        c->state.mode = requested;
        c->state.phase = LC_SWITCHING;
        c->state.dir1_on = c->state.dir2_on = false;
        c->phase_since_ms = now_ms;
        c->state.reason = "seleccion_modo";
        c->state.revision++;
    } else if (command == LC_CMD_START && !c->state.running) {
        select_direction(c);
        c->state.running = true;
        c->state.pump_on = true;
        c->state.peltier_on = false;
        c->state.phase = LC_PRIMING;
        c->phase_since_ms = c->run_since_ms = now_ms;
        c->state.reason = "orden_remota";
        c->state.revision++;
    } else if (command == LC_CMD_STOP) {
        normal_stop(c, now_ms, "orden_remota");
    }
    return command == LC_CMD_STATUS ? "status" : "accepted";
}

void lc_rpc_frame_reset(lc_rpc_frame_t *frame) {
    memset(frame, 0, sizeof(*frame));
}

lc_frame_result_t lc_rpc_frame_feed(lc_rpc_frame_t *f,
    const char *topic, size_t topic_len, const char *data, size_t data_len,
    size_t total_len, size_t offset, bool retained) {
    if (offset == 0) {
        lc_rpc_frame_reset(f);
        const size_t prefix = sizeof(LC_RPC_REQUEST_PREFIX) - 1;
        if (!topic || topic_len <= prefix || topic_len > prefix + LC_RPC_ID_MAX ||
            memcmp(topic, LC_RPC_REQUEST_PREFIX, prefix)) return LC_FRAME_IGNORE;
        for (size_t i = prefix; i < topic_len; i++)
            if (topic[i] < '0' || topic[i] > '9') return LC_FRAME_IGNORE;
        memcpy(f->id, topic + prefix, topic_len - prefix);
        if (retained) { f->error = "retained_not_allowed"; return LC_FRAME_ERROR; }
        if (!total_len || total_len > LC_RPC_PAYLOAD_MAX) {
            f->error = "invalid_payload_size"; return LC_FRAME_ERROR;
        }
        f->active = true;
        f->total = total_len;
    }
    if (!f->active) return LC_FRAME_IGNORE;
    if (offset != f->used || total_len != f->total || data_len > f->total - f->used ||
        (!data && data_len) || retained) {
        f->active = false;
        f->error = "invalid_fragment";
        return LC_FRAME_ERROR;
    }
    if (data_len) memcpy(f->payload + f->used, data, data_len);
    f->used += data_len;
    if (f->used != f->total) return LC_FRAME_MORE;
    f->payload[f->used] = 0;
    f->active = false;
    return LC_FRAME_READY;
}
