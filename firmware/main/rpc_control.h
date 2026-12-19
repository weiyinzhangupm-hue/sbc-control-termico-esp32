#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "water_level.h"
#include "probe_service.h"

#define LC_RPC_PAYLOAD_MAX 512
#define LC_RPC_ID_MAX 20
#define LC_RPC_CACHE_SIZE 8
#define LC_RPC_REQUEST_PREFIX "v1/devices/me/rpc/request/"

// Initial supervised-demo timings; these are not flow/temperature interlocks.
#define LC_PRIME_MS 5000
#define LC_POSTRUN_MS 30000
#define LC_MAX_RUN_MS 600000
#define LC_SENSOR_MAX_AGE_MS 15000
// Supervised commissioning cap for heating. Does not monitor the TEC surface.
#define LC_HEAT_STOP_C 35
#define LC_HEAT_SAMPLE_MAX_AGE_MS 15000

#define LC_DIR_RELEASE_MS 500
#define LC_DIR_SETTLE_MS 500
#define LC_MASTER_OFF_MS 250

typedef enum {
    LC_CMD_START, LC_CMD_STOP, LC_CMD_STATUS, LC_CMD_SET_COOLING, LC_CMD_SET_HEATING
} lc_command_t;
typedef enum { LC_IDLE, LC_PRIMING, LC_COOLING, LC_POSTRUN, LC_SWITCHING, LC_HEATING } lc_phase_t;
typedef enum { LC_MODE_COOLING = 0, LC_MODE_HEATING } lc_mode_t;
typedef struct {
    bool running; // Requested thermal cycle; false during pump-only postrun.
    bool pump_on, peltier_on;
    bool dir1_on, dir2_on; // Requests, not relay contact feedback.
    lc_mode_t mode;
    lc_phase_t phase;
    uint32_t revision;
    const char *reason;
    lc_water_t water;
} lc_control_state_t;
typedef struct {
    char id[LC_RPC_ID_MAX + 1];
    lc_command_t command;
    int64_t time_ms;
    bool used;
} lc_seen_request_t;
typedef struct {
    lc_control_state_t state;
    lc_seen_request_t seen[LC_RPC_CACHE_SIZE];
    unsigned next_seen;
    int64_t phase_since_ms, run_since_ms, last_sample_ms;
    bool sample_seen;
    bool master_off_pending;
    int64_t master_off_since_ms;
    lc_mode_t prior_mode;
} lc_control_t;

typedef struct {
    char id[LC_RPC_ID_MAX + 1];
    char payload[LC_RPC_PAYLOAD_MAX + 1];
    size_t total, used;
    bool active;
    const char *error;
} lc_rpc_frame_t;
typedef enum { LC_FRAME_IGNORE, LC_FRAME_MORE, LC_FRAME_READY, LC_FRAME_ERROR } lc_frame_result_t;

void lc_control_init(lc_control_t *control);
void lc_control_configure_water(lc_control_t *control, int safe_level);
bool lc_control_water_sample(lc_control_t *control, int raw, int64_t now_ms);
bool lc_control_stop(lc_control_t *control, const char *reason);
// Immediate stop above is for faults/disconnects; RPC stop runs a bounded postrun.
bool lc_control_tick(lc_control_t *control, int64_t now_ms);
const char *lc_heating_block(probe_sample_t sample, int64_t now_ms);
bool lc_guard_heating(lc_control_t *control, probe_sample_t sample, int64_t now_ms);
void lc_control_sample(lc_control_t *control, int64_t now_ms);
const char *lc_control_phase_name(lc_phase_t phase);
const char *lc_mode_name(lc_mode_t mode);
void lc_control_new_session(lc_control_t *control);
const char *lc_rpc_parse(const char *payload, size_t length, lc_command_t *command);
// Caller serializes access. Duplicate mutating requests cannot undo a later stop.
const char *lc_control_execute(lc_control_t *control, const char *id,
                               lc_command_t command, int64_t now_ms, bool *ok);
void lc_rpc_frame_reset(lc_rpc_frame_t *frame);
lc_frame_result_t lc_rpc_frame_feed(lc_rpc_frame_t *frame,
    const char *topic, size_t topic_len, const char *data, size_t data_len,
    size_t total_len, size_t offset, bool retained);
