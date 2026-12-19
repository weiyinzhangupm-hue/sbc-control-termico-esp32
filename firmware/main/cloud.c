// Wi-Fi/SNTP/MQTT flow adapted from the existing Reto6 project.
// Separate credentials namespace, telemetry and sequenced thermal control RPC.
#include "cloud.h"
#include "rpc_control.h"
#include "relay_output.h"
#include "water_input.h"
#include "probe_service.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mqtt_client.h"
#include "nvs.h"
#include "nvs_flash.h"

#define WIFI_OK BIT0
#define WIFI_CONNECTING BIT1
#define MQTT_OK BIT2
#define RPC_READY BIT3
#define RPC_SUBSCRIBING BIT4
#define CONTROL_DIRTY BIT5
static const char *TAG = "LC_CLOUD";
static EventGroupHandle_t events;
static QueueHandle_t acknowledgements;
static esp_mqtt_client_handle_t mqtt;
static bool configured, sntp_started, mqtt_started;
static int pending_id = -1;
static uint32_t pending_sample, boot_id;
// ESP-MQTT owns the QoS 1 payloads. Track their receipts independently so a
// slow PUBACK cannot block the next reading. Only the main task touches these.
typedef struct { int id; uint32_t number; int64_t queued_ms; } probe_receipt_t;
static probe_receipt_t probe_receipts[4]; // QoS 1 message IDs are nonzero.
static uint32_t last_queued_probe;
// One minute at the normal sample rate. All storage belongs to cloud_poll;
// no flash writes, blocking locks or additional sockets on the probe task.
#define PROBE_HISTORY 12
typedef struct {
    probe_sample_t sample;
    int64_t stamp;
    int id;  // 0 unsent, >0 awaiting receipt, -1 confirmed
} probe_entry_t;
static probe_entry_t history[PROBE_HISTORY];
static size_t history_count;
static int64_t next_wifi_attempt, next_report, last_publish;
static unsigned wifi_backoff = 1000;
static portMUX_TYPE control_lock = portMUX_INITIALIZER_UNLOCKED;
static lc_control_t control;
static lc_rpc_frame_t rpc_frame; // Only accessed by the MQTT event task.
static int rpc_subscription_id = -1;
static int64_t next_subscription_attempt, last_state_report;
static uint32_t last_state_revision = UINT32_MAX;
typedef struct { int id; bool ok; } acknowledgement_t;
typedef struct {
    uint32_t schema;
    char ssid[33], password[65], token[129], host[128];
} credentials_t;
static credentials_t credentials;

static int64_t wall_time_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec >= 1704067200 ? (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000 : 0;
}

#if CONFIG_LC_DIRECTION_BENCH_ONLY
#define BENCH_ONLY true
#define PHASE_PREFIX "prueba - "
#else
#define BENCH_ONLY false
#define PHASE_PREFIX ""
#endif

typedef struct { int pump, tec, direction; bool fault; } output_levels_t;
static bool gpio_fault;
static lc_control_state_t control_snapshot(output_levels_t *pins) {
    portENTER_CRITICAL(&control_lock);
    lc_control_state_t state = control.state;
    *pins = (output_levels_t){ relay_output_level(), peltier_output_level(),
                             direction_output_level(), gpio_fault };
    portEXIT_CRITICAL(&control_lock);
    return state;
}

static const char *json_bool(bool flag) { return flag ? "true" : "false"; }

// Keep RPC and telemetry identical. Distinguish the requested cycle from
// actual pad levels, especially with the commissioning mask enabled.
static bool mode_json(const lc_control_state_t *s, output_levels_t pins, char *out, size_t cap) {
    int n = snprintf(out, cap,
        "\"thermal_mode\":\"%s\",\"direction_bench_only\":%s,\"cycle_requested\":%s,"
        "\"direction_gpio\":%d,\"direction_output\":%d,\"direction_feedback_available\":false,"
        "\"gpio_fault\":%s,\"switching\":%s",
        lc_mode_name(s->mode), json_bool(BENCH_ONLY), json_bool(s->running),
        LC_DIRECTION_GPIO, pins.direction, json_bool(pins.fault),
        json_bool(s->phase == LC_SWITCHING));
    return n >= 0 && (size_t)n < cap;
}

// Keep GPIO writes inside the SAME lock as state mutations. Otherwise a delayed
// start write could re-energize the relay after a concurrent disconnect/stop.
static bool control_apply_output_locked(void) {
    if (relay_output_set(control.state.pump_on, control.state.peltier_on,
                         control.state.dir1_on, control.state.dir2_on) == ESP_OK) return true;
    if (!gpio_fault) control.state.revision++;
    gpio_fault = true;
    lc_control_stop(&control, "fallo_gpio");
    return false;
}

// Independent of SEN62 I2C reads, telemetry, SNTP and network availability.
// All state changes and GPIO writes share the RPC/disconnect lock.
static void local_protection_task(void *arg) {
    (void)arg;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        int raw = water_input_read();
        const probe_sample_t probe = probe_snapshot();
        int64_t now = esp_timer_get_time() / 1000;
        portENTER_CRITICAL(&control_lock);
        bool changed = lc_control_water_sample(&control, raw, now);
        changed = lc_guard_heating(&control, probe, now) || changed;
        changed = lc_control_tick(&control, now) || changed;
        const uint32_t before = control.state.revision;
        const int direction = direction_output_level();
        (void)control_apply_output_locked(); // also service delayed direction release
        if (direction != direction_output_level())
            control.state.revision++;
        changed = changed || before != control.state.revision;
        lc_water_status_t status = control.state.water.status;
        portEXIT_CRITICAL(&control_lock);
        if (changed) {
            xEventGroupSetBits(events, CONTROL_DIRTY);
            ESP_LOGI(TAG, "Water GPIO%d=%d state=%s", LC_WATER_GPIO, raw, lc_water_name(status));
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(LC_WATER_POLL_MS));
    }
}

static void water_json(const lc_water_t *water, char *out, size_t capacity) {
    snprintf(out, capacity,
        "\"water_state\":\"%s\",\"water_level_ok\":%s,\"water_level_low\":%s,"
        "\"water_gpio\":%d,\"water_raw\":%d,\"water_safe_level\":%d,"
        "\"water_configured\":%s,\"water_low_events\":%" PRIu32,
        lc_water_name(water->status), water->status == LC_WATER_OK ? "true" : "false",
        water->status == LC_WATER_LOW ? "true" : "false", LC_WATER_GPIO, water->raw,
        water->safe_level, water->safe_level >= 0 ? "true" : "false", water->low_events);
}

static void control_connection_lost(void) {
    portENTER_CRITICAL(&control_lock);
    bool changed = lc_control_stop(&control, "conexion_perdida");
    bool applied = control_apply_output_locked();
    int level = relay_output_level();
    portEXIT_CRITICAL(&control_lock);
    ESP_LOGW(TAG, "RELAY disconnect: stopped=%d GPIO%d=%d applied=%d", changed, LC_RELAY_GPIO, level, applied);
    xEventGroupSetBits(events, CONTROL_DIRTY);
}

static void rpc_reply(const char *request_id, bool ok, const char *code) {
    output_levels_t pins;
    lc_control_state_t state = control_snapshot(&pins);
    char topic[80], payload[1280], water_fields[384], mode_fields[256];
    if (!mode_json(&state, pins, mode_fields, sizeof(mode_fields))) return;
    water_json(&state.water, water_fields, sizeof(water_fields));
    snprintf(topic, sizeof(topic), "v1/devices/me/rpc/response/%s", request_id);
    int length = snprintf(payload, sizeof(payload),
        "{\"ok\":%s,\"code\":\"%s\",\"request_id\":\"%s\",\"running\":%s,"
        "\"mode\":\"" LC_CONTROL_MODE "\",\"state_version\":%" PRIu32
        ",\"reason\":\"%s\",\"relay_gpio\":%d,\"relay_output\":%d,\"relay_feedback_available\":false,"
        "\"control_state\":\"" PHASE_PREFIX "%s\",\"pump_on\":%s,\"peltier_on\":%s,"
        "\"peltier_gpio\":%d,\"peltier_output\":%d,\"flow_feedback_available\":false,"
        "\"fan_control\":\"alimentacion_independiente\",%s,%s}",
        ok ? "true" : "false", code, request_id,
        json_bool(state.running && !BENCH_ONLY), state.revision, state.reason, LC_RELAY_GPIO, pins.pump,
        lc_control_phase_name(state.phase), json_bool(pins.pump), json_bool(pins.tec),
        LC_PELTIER_GPIO, pins.tec, water_fields, mode_fields);
    if (length < 0 || length >= sizeof(payload)) {
        ESP_LOGE(TAG, "RPC response exceeds output buffer");
        return;
    }
    int id = esp_mqtt_client_enqueue(mqtt, topic, payload, length, 1, 0, true);
    ESP_LOGI(TAG, "RPC reply request=%s ok=%d code=%s running=%d GPIO%d=%d mode=%s bench=%d direction=%d msg_id=%d",
             request_id, ok, code, state.running && !BENCH_ONLY, LC_RELAY_GPIO, pins.pump,
             lc_mode_name(state.mode), BENCH_ONLY, pins.direction, id);
    if (id < 0) ESP_LOGE(TAG, "RPC reply not queued; MQTT outbox unavailable");
}

static void rpc_receive(esp_mqtt_event_handle_t e) {
    if (e->topic_len < 0 || e->data_len < 0 || e->total_data_len < 0 || e->current_data_offset < 0)
        return;
    lc_frame_result_t result = lc_rpc_frame_feed(&rpc_frame,
        e->topic, (size_t)e->topic_len, e->data, (size_t)e->data_len,
        (size_t)e->total_data_len, (size_t)e->current_data_offset, e->retain);
    if (result == LC_FRAME_ERROR) {
        rpc_reply(rpc_frame.id, false, rpc_frame.error);
    } else if (result == LC_FRAME_READY) {
        lc_command_t command;
        const char *error = lc_rpc_parse(rpc_frame.payload, rpc_frame.used, &command);
        if (error) { rpc_reply(rpc_frame.id, false, error); return; }
        if (!(xEventGroupGetBits(events) & RPC_READY)) {
            rpc_reply(rpc_frame.id, false, "not_ready");
            return;
        }
        bool ok;
        const probe_sample_t probe = probe_snapshot();
        portENTER_CRITICAL(&control_lock);
        // A Wi-Fi disconnect may occur between parsing and taking this lock.
        const EventBits_t required = WIFI_OK | MQTT_OK | RPC_READY;
        bool connected = (xEventGroupGetBits(events) & required) == required;
        const char *code;
        const int64_t now = esp_timer_get_time() / 1000;
        const char *heat_error = lc_heating_block(probe, now);
        if (gpio_fault && command != LC_CMD_STOP && command != LC_CMD_STATUS) {
            ok = false;
            code = "gpio_error";
        } else if (connected && command == LC_CMD_START &&
                   control.state.mode == LC_MODE_HEATING && heat_error) {
            ok = false;
            code = heat_error;
            (void)lc_guard_heating(&control, probe, now);
        } else if (connected) {
            code = lc_control_execute(&control, rpc_frame.id, command, now, &ok);
        } else {
            lc_control_stop(&control, "conexion_perdida");
            ok = false;
            code = "not_ready";
        }
        if (!control_apply_output_locked()) { ok = false; code = "gpio_error"; }
        portEXIT_CRITICAL(&control_lock);
        ESP_LOGI(TAG, "RPC received request=%s method=%s", rpc_frame.id,
                 command == LC_CMD_START ? "start" : command == LC_CMD_STOP ? "stop" :
                 command == LC_CMD_STATUS ? "getStatus" : "setMode");
        rpc_reply(rpc_frame.id, ok, code);
        xEventGroupSetBits(events, CONTROL_DIRTY);
    }
}

static void control_poll(int64_t now) {
    EventBits_t bits = xEventGroupGetBits(events);
    if (!(bits & MQTT_OK)) return;
    if (!(bits & (RPC_READY | RPC_SUBSCRIBING)) && now >= next_subscription_attempt) {
        next_subscription_attempt = now + 5000;
        xEventGroupSetBits(events, RPC_SUBSCRIBING);
        rpc_subscription_id = esp_mqtt_client_subscribe(mqtt, LC_RPC_REQUEST_PREFIX "+", 1);
        if (rpc_subscription_id < 0) {
            xEventGroupClearBits(events, RPC_SUBSCRIBING);
            ESP_LOGW(TAG, "RPC subscribe failed; retry in 5 s");
        }
    }
    output_levels_t pins;
    lc_control_state_t state = control_snapshot(&pins);
    if (!(bits & CONTROL_DIRTY) && state.revision == last_state_revision && now - last_state_report < 30000)
        return;
    const int64_t timestamp = wall_time_ms();
    if (!timestamp) return;
    char payload[1280], water_fields[384], mode_fields[256];
    if (!mode_json(&state, pins, mode_fields, sizeof(mode_fields))) return;
    water_json(&state.water, water_fields, sizeof(water_fields));
    int length = snprintf(payload, sizeof(payload),
        "{\"ts\":%" PRId64 ",\"values\":{\"running\":%s,\"control_state\":\"" PHASE_PREFIX "%s\","
        "\"control_mode\":\"" LC_CONTROL_MODE "\",\"rpc_ready\":%s,"
        "\"control_revision\":%" PRIu32 ",\"control_reason\":\"%s\","
        "\"firmware_version\":\"" LC_FIRMWARE_VERSION "\",\"boot_id\":%" PRIu32
        ",\"relay_gpio\":%d,\"relay_output\":%d,\"relay_feedback_available\":false,"
        "\"pump_on\":%s,\"peltier_on\":%s,\"peltier_gpio\":%d,\"peltier_output\":%d,"
        "\"flow_feedback_available\":false,\"fan_control\":\"alimentacion_independiente\",%s,%s}}",
        timestamp, json_bool(state.running && !BENCH_ONLY), lc_control_phase_name(state.phase),
        json_bool(bits & RPC_READY), state.revision, state.reason, boot_id, LC_RELAY_GPIO, pins.pump,
        json_bool(pins.pump), json_bool(pins.tec), LC_PELTIER_GPIO, pins.tec, water_fields, mode_fields);
    if (length < 0 || length >= sizeof(payload)) return;
    if (esp_mqtt_client_enqueue(mqtt, "v1/devices/me/telemetry", payload, length, 1, 0, true) >= 0) {
        last_state_report = now;
        last_state_revision = state.revision;
        xEventGroupClearBits(events, CONTROL_DIRTY);
    }
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *e = data;
        xEventGroupClearBits(events, WIFI_OK | WIFI_CONNECTING | MQTT_OK | RPC_READY | RPC_SUBSCRIBING);
        control_connection_lost();
        ESP_LOGW(TAG, "Wi-Fi disconnected, reason=%d; reconnecting", e->reason);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupClearBits(events, WIFI_CONNECTING);
        xEventGroupSetBits(events, WIFI_OK);
        ESP_LOGI(TAG, "Wi-Fi connected; IP acquired");
    }
}

static void mqtt_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg; (void)base;
    esp_mqtt_event_handle_t e = data;
    if (id == MQTT_EVENT_CONNECTED) {
        lc_rpc_frame_reset(&rpc_frame);
        portENTER_CRITICAL(&control_lock);
        lc_control_new_session(&control);
        bool applied = control_apply_output_locked();
        portEXIT_CRITICAL(&control_lock);
        if (!applied) ESP_LOGE(TAG, "Could not apply relay OFF after MQTT connection");
        xEventGroupClearBits(events, RPC_READY | RPC_SUBSCRIBING);
        xEventGroupSetBits(events, MQTT_OK | CONTROL_DIRTY);
        ESP_LOGI(TAG, "ThingsBoard MQTT connected (TLS 8883)");
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        lc_rpc_frame_reset(&rpc_frame);
        xEventGroupClearBits(events, MQTT_OK | RPC_READY | RPC_SUBSCRIBING);
        control_connection_lost();
        ESP_LOGW(TAG, "MQTT disconnected; automatic reconnect enabled");
    } else if (id == MQTT_EVENT_SUBSCRIBED && e->msg_id == rpc_subscription_id) {
        xEventGroupClearBits(events, RPC_SUBSCRIBING);
        if (e->error_handle && e->error_handle->error_type == MQTT_ERROR_TYPE_SUBSCRIBE_FAILED) {
            ESP_LOGE(TAG, "RPC subscription rejected");
        } else {
            xEventGroupSetBits(events, RPC_READY | CONTROL_DIRTY);
            ESP_LOGI(TAG, "RPC ready: setMode / start / stop / getStatus; direction bench=%d", BENCH_ONLY);
        }
    } else if (id == MQTT_EVENT_DATA) {
        rpc_receive(e);
    } else if (id == MQTT_EVENT_PUBLISHED || id == MQTT_EVENT_DELETED) {
        acknowledgement_t ack = {e->msg_id, id == MQTT_EVENT_PUBLISHED};
        if (xQueueSend(acknowledgements, &ack, 0) != pdTRUE)
            ESP_LOGE(TAG, "MQTT acknowledgement queue full");
    } else if (id == MQTT_EVENT_ERROR) {
        if (e->error_handle) {
            ESP_LOGW(TAG, "MQTT error type=%d broker_code=%d tls=0x%x socket=%d",
                     e->error_handle->error_type, e->error_handle->connect_return_code,
                     e->error_handle->esp_tls_last_esp_err, e->error_handle->esp_transport_sock_errno);
        }
    }
}

void cloud_init(void) {
    lc_control_init(&control);
    lc_control_configure_water(&control, CONFIG_LC_WATER_SAFE_LEVEL);
    events = xEventGroupCreate();
    acknowledgements = xQueueCreate(32, sizeof(acknowledgement_t));
    configASSERT(events && acknowledgements);
    boot_id = esp_random();
    // Failure to create this task must not leave an unprotected control path.
    BaseType_t created = xTaskCreate(local_protection_task, "lc_protection", 3072, NULL, 5, NULL);
    configASSERT(created == pdPASS);
    if (created != pdPASS) abort();
    esp_err_t result = nvs_flash_init();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s; local sensor mode only", esp_err_to_name(result));
        return; // Never erase existing course-project NVS automatically.
    }
    nvs_handle_t handle;
    ESP_ERROR_CHECK(nvs_open("lc_net", NVS_READWRITE, &handle));
    size_t size = sizeof(credentials);
    bool stored = nvs_get_blob(handle, "credentials", &credentials, &size) == ESP_OK &&
                  size == sizeof(credentials) && credentials.schema == 1;
    if (CONFIG_LC_WIFI_SSID[0] && CONFIG_LC_TB_TOKEN[0]) {
        credentials_t candidate = {.schema = 1};
        if (strlen(CONFIG_LC_WIFI_SSID) >= sizeof(candidate.ssid) ||
            strlen(CONFIG_LC_WIFI_PASSWORD) >= sizeof(candidate.password) ||
            strlen(CONFIG_LC_TB_TOKEN) >= sizeof(candidate.token) ||
            strlen(CONFIG_LC_MQTT_HOST) >= sizeof(candidate.host)) {
            nvs_close(handle);
            ESP_LOGE(TAG, "Configuration value too long; local sensor mode only");
            return;
        }
        snprintf(candidate.ssid, sizeof(candidate.ssid), "%s", CONFIG_LC_WIFI_SSID);
        snprintf(candidate.password, sizeof(candidate.password), "%s", CONFIG_LC_WIFI_PASSWORD);
        snprintf(candidate.token, sizeof(candidate.token), "%s", CONFIG_LC_TB_TOKEN);
        snprintf(candidate.host, sizeof(candidate.host), "%s", CONFIG_LC_MQTT_HOST);
        if (!stored || memcmp(&candidate, &credentials, sizeof(candidate))) {
            ESP_ERROR_CHECK(nvs_set_blob(handle, "credentials", &candidate, sizeof(candidate)));
            ESP_ERROR_CHECK(nvs_commit(handle));
        }
        credentials = candidate;
        stored = true;
    }
    nvs_close(handle);
    credentials.ssid[32] = credentials.password[64] = credentials.token[128] = credentials.host[127] = 0;
    configured = stored && credentials.ssid[0] && credentials.token[0] && credentials.host[0] &&
                 !strpbrk(credentials.host, "/: \r\n") && !strpbrk(credentials.token, " \r\n\t");
    if (!configured) {
        ESP_LOGW(TAG, "Local sensor mode: configure Wi-Fi and ThingsBoard token first");
        return;
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    configASSERT(esp_netif_create_default_wifi_sta());
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));
    wifi_config_t station = {0};
    memcpy(station.sta.ssid, credentials.ssid, strlen(credentials.ssid));
    memcpy(station.sta.password, credentials.password, strlen(credentials.password));
    station.sta.pmf_cfg.capable = true;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &station));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_MIN_MODEM));
    ESP_LOGI(TAG, "Cloud configured; host=%s; period=%d ms", credentials.host, CONFIG_LC_UPLOAD_PERIOD_MS);
}

static void probe_capture(void) {
    probe_sample_t s = probe_snapshot();
    if (!s.number || (history_count && history[history_count-1].sample.number == s.number)) return;
    // Never replay previously valid temperatures after a fault or user stop.
    if (!s.valid) history_count = 0;
    if (history_count == PROBE_HISTORY) {
        memmove(history, history + 1, (PROBE_HISTORY - 1) * sizeof(history[0]));
        --history_count;
    }
    history[history_count++] = (probe_entry_t){.sample = s};
}

static void probe_retire(int id, bool confirmed) {
    for (size_t i = 0; i < history_count; ++i) {
        if (history[i].id == id) history[i].id = confirmed ? -1 : 0;
    }
}

static void probe_ack(int id, bool ok) {
    if (id <= 0) return;
    probe_receipt_t *match = NULL;
    bool ambiguous = id == pending_id;
    for (size_t i = 0; i < sizeof(probe_receipts) / sizeof(probe_receipts[0]); ++i) {
        probe_receipt_t *slot = &probe_receipts[i];
        if (slot->id != id) continue;
        if (match) ambiguous = true;
        match = slot;
        slot->id = 0;
    }
    if (!match) return;
    probe_retire(id, ok && !ambiguous);
    if (ambiguous) {
        ESP_LOGW(TAG, "Probe ambiguous MQTT id=%d; receipt not attributed", id);
        return;
    }
    ESP_LOGI(TAG, "Probe %s id=%d sample=%" PRIu32,
             ok ? "PUBACK" : "EXPIRED", id, match->number);
}

// Independent stream. A water sample must never refresh the SEN62 watchdog,
// block a control-state update or get mixed with the air readings.
static void probe_poll(void) {
    if (!history_count || !(xEventGroupGetBits(events) & MQTT_OK)) return;
    probe_entry_t *latest = &history[history_count - 1];
    probe_sample_t sample = latest->sample;
    const int64_t now = esp_timer_get_time() / 1000;
    probe_receipt_t *free_slot = NULL;
    for (size_t i = 0; i < sizeof(probe_receipts) / sizeof(probe_receipts[0]); ++i) {
        probe_receipt_t *slot = &probe_receipts[i];
        // A dropped ACK/deletion event must not occupy a slot indefinitely.
        if (slot->id && now - slot->queued_ms >= CONFIG_MQTT_OUTBOX_EXPIRED_TIMEOUT_MS + 5000LL) {
            ESP_LOGW(TAG, "Probe receipt timeout id=%d sample=%" PRIu32, slot->id, slot->number);
            probe_retire(slot->id, false);
            slot->id = 0;
        }
        if (!slot->id) free_slot = slot;
    }
    if (!free_slot || latest->id || last_queued_probe == sample.number) return;
    // Only send history with a fresh terminal reading. A new measurement
    // carries the original timestamps of any missed, still recent samples.
    const int64_t wall = wall_time_ms();
    static char payload[1536];
    char fresh[160];
    if (!probe_payload(fresh, sizeof(fresh), sample, now, wall)) return;
    size_t included[PROBE_HISTORY], count = 0;
    for (size_t i = 0; i < history_count; ++i) {
        probe_entry_t *e = &history[i];
        int64_t age = now - e->sample.acquired_ms;
        if (e->id || age < 0 || age >= 65000 || wall <= age) continue;
        if (e == latest || !e->stamp) e->stamp = wall - age;
        if (e != latest && e->stamp >= wall - (now - sample.acquired_ms)) continue;
        included[count++] = i;
    }
    if (!count || included[count - 1] != history_count - 1) return;
    size_t length = 0;
    if (count > 1) payload[length++] = '[';
    for (size_t j = 0; j < count; ++j) {
        probe_entry_t *e = &history[included[j]];
        if (j) payload[length++] = ',';
        int written = e == latest
            ? snprintf(payload + length, sizeof(payload) - length - 1, "%s", fresh)
            : probe_at_stamp(payload + length, sizeof(payload) - length - 1,
                             e->sample, e->stamp);
        if (written <= 0 || (size_t)written >= sizeof(payload) - length - 1) return;
        length += written;
    }
    if (count > 1) payload[length++] = ']';
    payload[length] = 0;
    int id = esp_mqtt_client_enqueue(mqtt, "v1/devices/me/telemetry", payload, length, 1, 0, true);
    if (id <= 0) return;
    *free_slot = (probe_receipt_t){id, sample.number, now};
    for (size_t j = 0; j < count; ++j) history[included[j]].id = id;
    if (count > 1) ESP_LOGI(TAG, "Probe batch id=%d count=%u last=%" PRIu32,
                           id, (unsigned)count, sample.number);
    last_queued_probe = sample.number;
    ESP_LOGI(TAG, "Probe queued id=%d sample=%" PRIu32 " valid=%d", id, sample.number, sample.valid);
}

void cloud_poll(void) {
    // Run local deadlines even when cloud time/MQTT is unavailable.
    const int64_t now = esp_timer_get_time() / 1000;
    portENTER_CRITICAL(&control_lock);
    bool changed = lc_control_tick(&control, now);
    if (changed) (void)control_apply_output_locked();
    portEXIT_CRITICAL(&control_lock);
    if (changed) xEventGroupSetBits(events, CONTROL_DIRTY);
    acknowledgement_t ack;
    while (xQueueReceive(acknowledgements, &ack, 0) == pdTRUE) {
        probe_ack(ack.id, ack.ok);
        if (ack.id == pending_id) {
            ESP_LOGI(TAG, "Telemetry %s id=%d sample=%" PRIu32,
                     ack.ok ? "PUBACK" : "EXPIRED", ack.id, pending_sample);
            pending_id = -1;
        }
    }
    if (!configured) return;
    probe_capture();
    EventBits_t bits = xEventGroupGetBits(events);
    if (!(bits & WIFI_OK)) {
        if (!(bits & WIFI_CONNECTING) && now >= next_wifi_attempt) {
            xEventGroupSetBits(events, WIFI_CONNECTING);
            if (esp_wifi_connect() != ESP_OK) xEventGroupClearBits(events, WIFI_CONNECTING);
            next_wifi_attempt = now + wifi_backoff;
            wifi_backoff = wifi_backoff < 15000 ? wifi_backoff * 2 : 30000;
        }
        return;
    }
    wifi_backoff = 1000;
    if (!sntp_started) {
        esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(2,
            ESP_SNTP_SERVER_LIST(CONFIG_LC_NTP_SERVER, "time.cloudflare.com"));
        ESP_ERROR_CHECK(esp_netif_sntp_init(&config));
        sntp_started = true;
    }
    if (!wall_time_ms()) {
        if (now >= next_report) {
            ESP_LOGI(TAG, "Waiting for SNTP time before TLS connection");
            next_report = now + 15000;
        }
        return;
    }
    if (mqtt_started) {
        control_poll(now);
        probe_poll();
        return;
    }
    esp_mqtt_client_config_t config = {
        .broker.address.hostname = credentials.host,
        .broker.address.transport = MQTT_TRANSPORT_OVER_SSL,
        .broker.address.port = 8883,
        .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,
        .credentials.username = credentials.token,
        .network.timeout_ms = 10000,
        .network.reconnect_timeout_ms = 5000,
        .session.keepalive = 30,
        .buffer.size = 1024,
        .buffer.out_size = 1536,
        .outbox.limit = 4096,
    };
    mqtt = esp_mqtt_client_init(&config);
    configASSERT(mqtt);
    ESP_ERROR_CHECK(esp_mqtt_client_register_event(mqtt, ESP_EVENT_ANY_ID, mqtt_event, NULL));
    ESP_ERROR_CHECK(esp_mqtt_client_start(mqtt));
    mqtt_started = true;
}

bool cloud_publish(double temperature, double humidity, uint32_t sample, uint32_t errors) {
    const int64_t now = esp_timer_get_time() / 1000;
    // Called only for a valid CRC-checked sample, independently of upload success.
    portENTER_CRITICAL(&control_lock);
    lc_control_sample(&control, now);
    portEXIT_CRITICAL(&control_lock);
    const int64_t timestamp = wall_time_ms();
    if (!configured || !mqtt_started || !timestamp || pending_id >= 0 ||
        !(xEventGroupGetBits(events) & MQTT_OK) ||
        (last_publish && now - last_publish < CONFIG_LC_UPLOAD_PERIOD_MS)) return false;
    char payload[320];
    int length = snprintf(payload, sizeof(payload),
        "{\"ts\":%" PRId64 ",\"values\":{\"temperature\":%.2f,\"humidity\":%.2f,"
        "\"sample_seq\":%" PRIu32 ",\"uptime_ms\":%" PRId64 ",\"sensor_errors\":%" PRIu32
        ",\"boot_id\":%" PRIu32 "}}", timestamp, temperature, humidity, sample, now, errors, boot_id);
    if (length < 0 || length >= sizeof(payload)) return false;
    int id = esp_mqtt_client_enqueue(mqtt, "v1/devices/me/telemetry", payload, length, 1, 0, true);
    if (id < 0) return false;
    pending_id = id;
    pending_sample = sample;
    last_publish = now;
    ESP_LOGI(TAG, "Telemetry queued id=%d sample=%" PRIu32 " ts=%" PRId64 " temperature=%.2f humidity=%.2f",
             id, sample, timestamp, temperature, humidity);
    return true;
}
