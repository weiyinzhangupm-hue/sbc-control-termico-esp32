#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "probe_protocol.h"

#include "probe_service.h"
#include "relay_output.h"
#include "sdkconfig.h"
#include "esp_log.h"

#define DQ_GPIO GPIO_NUM_33
#define PERIOD_US (1000LL * CONFIG_LC_UPLOAD_PERIOD_MS)
#define RECONNECT_US 5000000LL
static const char *TAG = "LC_PROBE";
static bool continuous;
static bool manual_ok;
static int64_t next_read_us;
// Armed once at startup. Manual operations and runtime faults never re-arm it.
static bool boot_pending;
static unsigned boot_attempts;
static int64_t boot_due_us;
// Only a previously verified ROM can be recovered after a runtime failure.
static uint8_t expected_rom[8];
static bool reconnect_pending;
static int64_t reconnect_due_us;
// Owned by the serial/probe task. Retry deadlines leave the UART responsive.
static bool periodic_attempt;
static unsigned retry_count;
static uint32_t read_errors, recoveries;
static const char *last_fault = "NONE";
static portMUX_TYPE sample_lock = portMUX_INITIALIZER_UNLOCKED;
static probe_sample_t latest;

static bool discovering(void)
{
    return boot_pending || reconnect_pending;
}

static void cancel_discovery(void)
{
    boot_pending = false;
    reconnect_pending = false;
}

// Only the probe task operates the bus. The cloud task takes a short snapshot
// and never blocks on a conversion. Nothing here owns either relay output.
probe_sample_t probe_snapshot(void)
{
    portENTER_CRITICAL(&sample_lock);
    probe_sample_t copy = latest;
    portEXIT_CRITICAL(&sample_lock);
    return copy;
}

static void record_sample(bool valid, int16_t raw)
{
    int64_t ms = esp_timer_get_time() / 1000;
    portENTER_CRITICAL(&sample_lock);
    latest.acquired_ms = ms;
    latest.raw = valid ? raw : 0;
    latest.valid = valid;
    if (++latest.number == 0) ++latest.number;
    portEXIT_CRITICAL(&sample_lock);
}

static void set_continuous(bool enabled)
{
    continuous = enabled;
}

static portMUX_TYPE wire_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t identified_rom[8];
static bool identified;
static bool selftest_passed;

typedef enum { WIRE_OK, WIRE_IDLE_LOW, WIRE_NO_PRESENCE, WIRE_STUCK_AFTER_RESET } wire_result_t;

static void wire_end(void)
{
    /* In OD mode, a latch value of one releases rather than drives the bus. */
    gpio_set_level(DQ_GPIO, 1);
    gpio_set_direction(DQ_GPIO, GPIO_MODE_INPUT);
    gpio_set_pull_mode(DQ_GPIO, GPIO_FLOATING);
}

// Count digital HIGH samples, not volts. Never actively drive the line here.
static bool sample_line(int bias, unsigned *high)
{
    if (gpio_set_pull_mode(DQ_GPIO, bias) != ESP_OK) return false;
    esp_rom_delay_us(1000);
    *high = 0;
    for (unsigned i = 0; i < 16; ++i) {
        *high += gpio_get_level(DQ_GPIO) != 0;
        esp_rom_delay_us(100);
    }
    return true;
}

static bool check_line(void)
{
    if (identified || continuous ||
        (!discovering() && (relay_output_level() || peltier_output_level()))) {
        if (!discovering()) printf("PROBE_ERROR LINE_REQUIRES_IDLE\n");
        return false;
    }
    unsigned idle, down, up, released;
    wire_end();
    bool ok = sample_line(GPIO_FLOATING, &idle)
           && sample_line(GPIO_PULLDOWN_ONLY, &down)
           && sample_line(GPIO_PULLUP_ONLY, &up)
           && sample_line(GPIO_FLOATING, &released);
    wire_end();
    if (!ok) {
        if (discovering()) {
            last_fault = "LINE_CONFIG_FAILED";
            if (boot_pending) printf("PROBE_BOOT_ERROR LINE_CONFIG_FAILED\n");
            cancel_discovery();
        } else {
            printf("PROBE_ERROR LINE_CONFIG_FAILED\n");
        }
        return false;
    }
    if (!discovering()) {
        printf("PROBE_LINE idle=%u down=%u up=%u released=%u n=16\n",
               idle, down, up, released);
    }
    bool high = idle == 16 && down == 16 && up == 16 && released == 16;
    if (!high && discovering()) last_fault = "LINE_NOT_HIGH";
    return high;
}

static bool wire_begin(void)
{
    gpio_set_level(DQ_GPIO, 1);
    gpio_config_t config = {
        .pin_bit_mask = 1ULL << DQ_GPIO,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    if (gpio_config(&config) != ESP_OK) return false;
    esp_rom_delay_us(20);
    return true;
}

static wire_result_t wire_reset(void)
{
    gpio_set_level(DQ_GPIO, 1);
    esp_rom_delay_us(20);
    if (!gpio_get_level(DQ_GPIO)) return WIRE_IDLE_LOW;
    portENTER_CRITICAL(&wire_lock);
    gpio_set_level(DQ_GPIO, 0);
    esp_rom_delay_us(500);
    gpio_set_level(DQ_GPIO, 1);
    esp_rom_delay_us(70);
    bool presence = !gpio_get_level(DQ_GPIO);
    portEXIT_CRITICAL(&wire_lock);
    esp_rom_delay_us(410);
    bool released = gpio_get_level(DQ_GPIO);
    if (!released) return WIRE_STUCK_AFTER_RESET;
    return presence ? WIRE_OK : WIRE_NO_PRESENCE;
}

static void wire_write_bit(unsigned bit)
{
    portENTER_CRITICAL(&wire_lock);
    gpio_set_level(DQ_GPIO, 0);
    esp_rom_delay_us(bit ? 6 : 60);
    gpio_set_level(DQ_GPIO, 1);
    esp_rom_delay_us(bit ? 64 : 10);
    portEXIT_CRITICAL(&wire_lock);
}

static unsigned wire_read_bit(void)
{
    // Sample within 15 us of the falling edge, allowing time for GPIO calls.
    portENTER_CRITICAL(&wire_lock);
    gpio_set_level(DQ_GPIO, 0);
    esp_rom_delay_us(2);
    gpio_set_level(DQ_GPIO, 1);
    esp_rom_delay_us(10);
    unsigned bit = gpio_get_level(DQ_GPIO);
    esp_rom_delay_us(54);
    portEXIT_CRITICAL(&wire_lock);
    return bit;
}

static void wire_write_byte(uint8_t value)
{
    for (unsigned i = 0; i < 8; ++i) wire_write_bit((value >> i) & 1u);
}

static uint8_t wire_read_byte(void)
{
    uint8_t result = 0;
    for (unsigned i = 0; i < 8; ++i) result |= wire_read_bit() << i;
    return result;
}

static void forget_rom(void)
{
    set_continuous(false);
    retry_count = 0;
    manual_ok = false;
    if (probe_snapshot().valid) record_sample(false, 0);
    identified = false;
    memset(identified_rom, 0, sizeof(identified_rom));
}

static void fail(const char *reason)
{
    if (identified) ++read_errors;
    last_fault = reason;
    // A failed conversion also invalidates a first reading. Absent hardware
    // during an initial SCAN leaves the dashboard in the no-data state.
    if (identified && !probe_snapshot().valid && !reconnect_pending) record_sample(false, 0);
    forget_rom();
    wire_end();
    if (reconnect_pending) printf("PROBE_RECONNECT_ERROR %s / DQ released\n", reason);
    else if (boot_pending) printf("PROBE_BOOT_ERROR %s / DQ released\n", reason);
    else printf("PROBE_ERROR %s / identity cleared / DQ released\n", reason);
}

static void permanent_failure(const char *reason)
{
    fail(reason);
    cancel_discovery();
}

static void read_error(const char *reason)
{
    // Only failed periodic conversions may schedule same-ROM recovery.
    if (!periodic_attempt || !continuous || !identified) {
        fail(reason);
        return;
    }
    if (retry_count >= 2) {
        memcpy(expected_rom, identified_rom, sizeof(expected_rom));
        fail(reason);
        reconnect_due_us = esp_timer_get_time() + RECONNECT_US;
        reconnect_pending = true;
        return;
    }
    wire_end();
    ++read_errors;
    last_fault = reason;
    manual_ok = false;
    // During short retries leave the previous timestamp and sequence alone.
    // On exhaustion fail() invalidates the sample and starts discovery.
    ++retry_count;
    next_read_us = esp_timer_get_time() + retry_count * 1000000LL;
    printf("PROBE_RETRY %s attempt=%u delay_ms=%u / DQ released\n",
           reason, retry_count, retry_count * 1000U);
}

static bool reset_checked(void)
{
    wire_result_t result = wire_reset();
    switch (result) {
    case WIRE_OK: return true;
    case WIRE_IDLE_LOW: read_error("BUS_LOW_OR_MISSING_PULLUP_CHECK_WIRING"); break;
    case WIRE_NO_PRESENCE: read_error("NO_PRESENCE_DEVICE_NOT_DETECTED"); break;
    case WIRE_STUCK_AFTER_RESET: read_error("BUS_NOT_RELEASED_AFTER_RESET_CHECK_WIRING"); break;
    }
    return false;
}

static bool match_rom(void)
{
    if (!reset_checked()) return false;
    wire_write_byte(0x55);
    for (unsigned i = 0; i < 8; ++i) wire_write_byte(identified_rom[i]);
    return true;
}

static void print_rom(const uint8_t rom[8])
{
    for (unsigned i = 0; i < 8; ++i) printf("%02X%s", rom[i], i == 7 ? "" : "-");
}

static void scan(bool diagnostic_pullup)
{
    if (diagnostic_pullup && (identified || continuous || relay_output_level() || peltier_output_level())) {
        printf("PROBE_ERROR LINE_REQUIRES_IDLE\n");
        return;
    }
    forget_rom();
    if (!wire_begin()) { permanent_failure("DQ_INIT_FAILED"); return; }
    if (diagnostic_pullup) {
        if (gpio_set_pull_mode(DQ_GPIO, GPIO_PULLUP_ONLY) != ESP_OK) {
            fail("LINE_CONFIG_FAILED");
            return;
        }
        esp_rom_delay_us(1000);
    }
    uint8_t first[8] = {0};
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        uint8_t rom[8];
        if (!reset_checked()) return;
        wire_write_byte(0x33); /* Only one physically connected device is permitted. */
        for (unsigned i = 0; i < 8; ++i) rom[i] = wire_read_byte();
        probe_result_t result = probe_validate_rom(rom);
        if (result != PROBE_OK) { fail(probe_result_name(result)); return; }
        if (attempt == 0) memcpy(first, rom, sizeof(first));
        else if (memcmp(first, rom, sizeof(first)) != 0) { fail("ROM_NOT_REPEATABLE"); return; }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (diagnostic_pullup) {
        wire_end();
        printf("SCAN_WEAK_OK family=28 crc=OK repeated=3 / restore external pullup and SCAN before TEMP\n");
        return;
    }
    if (discovering()) {
        if (expected_rom[0] && memcmp(expected_rom, first, sizeof(first))) {
            fail(reconnect_pending ? "ROM_CHANGED_DURING_RECOVERY" :
                                     "ROM_CHANGED_DURING_STARTUP");
            return;
        }
        memcpy(expected_rom, first, sizeof(first));
    }
    memcpy(identified_rom, first, sizeof(first));
    identified = true;
    wire_end();
    if (reconnect_pending) return;
    if (boot_pending) {
        printf("PROBE_BOOT_SCAN_OK family=28 crc=OK repeated=3\n");
        return;
    }
    printf("SCAN_OK DS18B20_COMPATIBLE_CANDIDATE family=28 crc=OK repeated=3 ROM=");
    print_rom(identified_rom);
    printf("\nThis does not establish cable colours, physical model or safe supply.\n");
}

static bool read_scratch(uint8_t scratch[9])
{
    if (!match_rom()) return false;
    wire_write_byte(0xbe);
    for (unsigned i = 0; i < 9; ++i) scratch[i] = wire_read_byte();
    return true;
}

static void temperature(void)
{
    if (!identified) { fail("SCAN_REQUIRED"); return; }
    if (!wire_begin()) { permanent_failure("DQ_INIT_FAILED"); return; }
    if (!match_rom()) return;
    wire_write_byte(0xb4);
    if (!wire_read_bit()) { read_error("PARASITE_POWER_OR_BUS_LOW_NOT_SUPPORTED"); return; }
    uint8_t before[9];
    int16_t unused;
    if (!read_scratch(before)) return;
    probe_result_t result = probe_decode_scratchpad(before, &unused);
    if (result != PROBE_OK && result != PROBE_85C_AMBIGUOUS) { read_error(probe_result_name(result)); return; }
    if (!match_rom()) return;
    wire_write_byte(0x44);
    int64_t start = esp_timer_get_time();
    if (wire_read_bit()) { read_error("CONVERSION_BUSY_NOT_OBSERVED_NO_FRESH_SAMPLE"); return; }
    bool ready = false;
    while (esp_timer_get_time() - start < 1000000) {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (wire_read_bit()) { ready = true; break; }
    }
    if (!ready) { read_error("CONVERSION_TIMEOUT_OR_BUS_LOW"); return; }
    /* Keep a full 12-bit conversion interval before accepting a fresh sample. */
    while (esp_timer_get_time() - start < 750000) vTaskDelay(pdMS_TO_TICKS(10));
    uint8_t scratch[9];
    int16_t raw;
    if (!read_scratch(scratch)) return;
    result = probe_decode_scratchpad(scratch, &raw);
    if (result != PROBE_OK) { read_error(probe_result_name(result)); return; }
    if (scratch[4] != before[4]) { read_error("CONFIGURATION_CHANGED_DURING_CONVERSION"); return; }
    wire_end();
    record_sample(true, raw);
    manual_ok = true;
    if (discovering()) return; // Report the first conversion with the discovery result.
    if (retry_count) {
        ++recoveries;
        printf("PROBE_RECOVERED retries=%u after=%s\n", retry_count, last_fault);
        retry_count = 0;
    }
    unsigned magnitude = raw < 0 ? (unsigned)-raw : (unsigned)raw;
    printf("TEMP_OK candidate_c=%s%u.%04u raw_sixteenths=%d crc=OK fresh_busy_ready=YES\n",
           raw < 0 ? "-" : "", magnitude / 16, (magnitude % 16) * 625, (int)raw);

}

static void try_discovery(void)
{
    const bool reconnect = reconnect_pending;
    if (!selftest_passed) {
        permanent_failure("SELFTEST_FAILED");
        if (reconnect) printf("PROBE_RECONNECT_STOPPED reason=%s\n", last_fault);
        return;
    }
    // GPIO33 is independent of cooling. Try one bounded discovery per deadline
    // even during priming, cooling or postrun. Never request an output change.
    if (!reconnect && boot_attempts < UINT32_MAX) ++boot_attempts;
    if (check_line()) {
        scan(false);
        if (identified) temperature();
    }
    probe_sample_t sample = probe_snapshot();
    if (identified && manual_ok && sample.valid) {
        cancel_discovery();
        set_continuous(true);
        next_read_us = esp_timer_get_time() + PERIOD_US;
        if (reconnect) {
            ++recoveries;
            printf("PROBE_RECONNECT_OK same_rom=YES auto=ON raw_sixteenths=%d\n", (int)sample.raw);
        } else {
            printf("PROBE_BOOT_OK attempt=%u period_ms=%d auto=ON raw_sixteenths=%d\n",
                   boot_attempts, CONFIG_LC_UPLOAD_PERIOD_MS, (int)sample.raw);
        }
    } else if (reconnect_pending) {
        reconnect_due_us = esp_timer_get_time() + RECONNECT_US;
        printf("PROBE_RECONNECT_WAIT delay_ms=%u reason=%s\n",
               (unsigned)(RECONNECT_US / 1000), last_fault);
    } else if (reconnect) {
        printf("PROBE_RECONNECT_STOPPED reason=%s\n", last_fault);
    } else if (boot_pending) {
        unsigned delay_ms = boot_attempts == 1 ? 2000U : 5000U;
        boot_due_us = esp_timer_get_time() + delay_ms * 1000LL;
        printf("PROBE_BOOT_RETRY attempt=%u delay_ms=%u reason=%s\n",
               boot_attempts, delay_ms, last_fault);
    } else {
        boot_pending = false;
        printf("PROBE_BOOT_STOPPED attempts=%u reason=%s\n", boot_attempts, last_fault);
    }
}

static void command(char *line)
{
    size_t n = strlen(line);
    while (n && isspace((unsigned char)line[n - 1])) line[--n] = 0;
    while (*line && isspace((unsigned char)*line)) ++line;
    for (char *p = line; *p; ++p) *p = (char)toupper((unsigned char)*p);
    if (!*line) return;
    if (strcmp(line, "HELP") == 0) {
        printf("PROBE HELP STATUS LINE SCAN SCAN WEAK TEMP AUTO ON AUTO OFF STOP\n"
               "Startup is automatic. STOP or AUTO OFF cancels it for this boot.\n"
               "LINE reads digital levels only. SCAN WEAK never enables TEMP.\n"
               "One externally powered probe only. SCAN reads ROM only. TEMP requests one conversion.\n"
               "AUTO ON requires a good TEMP. Probe commands do not control cooling.\n");
    } else if (strcmp(line, "STATUS") == 0) {
        probe_sample_t s = probe_snapshot();
        printf("PROBE_STATUS version=%s selftest=%s identified=%s auto=%s dq33=INPUT_NO_PULL "
               "sample=%lu last_valid=%d age_ms=%lld gpio26=%d gpio27=%d "
               "retry=%u read_errors=%lu recovered=%lu last_fault=%s boot_pending=%d boot_attempts=%u "
               "reconnect_pending=%d direction_gpio=%d direction_output=%d\n",
               LC_FIRMWARE_VERSION, selftest_passed ? "PASS" : "FAIL",
               identified ? "YES" : "NO", continuous ? "ON" : "OFF",
               (unsigned long)s.number, (int)s.valid, s.number ?
               (long long)(esp_timer_get_time() / 1000 - s.acquired_ms) : -1LL,
               relay_output_level(), peltier_output_level(), retry_count,
               (unsigned long)read_errors, (unsigned long)recoveries, last_fault,
               (int)boot_pending, boot_attempts, (int)reconnect_pending,
               LC_DIRECTION_GPIO, direction_output_level());
    } else if (strcmp(line, "STOP") == 0) {
        cancel_discovery();
        forget_rom();
        wire_end();
        printf("PROBE_STOPPED identity cleared / DQ released / cooling unaffected\n");
    } else if (!selftest_passed) {
        fail("SELFTEST_FAILED_COMMAND_BLOCKED");
    } else if (strcmp(line, "LINE") == 0) {
        cancel_discovery();
        check_line();
    } else if (strcmp(line, "SCAN") == 0) {
        cancel_discovery();
        scan(false);
    } else if (strcmp(line, "SCAN WEAK") == 0) {
        cancel_discovery();
        scan(true);
    } else if (strcmp(line, "TEMP") == 0) {
        cancel_discovery();
        temperature();
        next_read_us = esp_timer_get_time() + PERIOD_US;
    } else if (strcmp(line, "AUTO ON") == 0) {
        cancel_discovery();
        if (!identified || !manual_ok) {
            printf("PROBE_ERROR SCAN_AND_TEMP_REQUIRED\n");
        } else {
            set_continuous(true);
            printf("PROBE_AUTO ON period_ms=%d\n", CONFIG_LC_UPLOAD_PERIOD_MS);
        }
    } else if (strcmp(line, "AUTO OFF") == 0) {
        cancel_discovery();
        set_continuous(false);
        retry_count = 0;
        if (probe_snapshot().valid) record_sample(false, 0);
        printf("PROBE_AUTO OFF\n");
    } else {
        printf("PROBE_ERROR UNKNOWN_COMMAND\n");
    }
    fflush(stdout);
}

static void probe_task(void *arg)
{
    (void)arg;
    char line[64];
    size_t used = 0;
    bool overflow = false;
    for (;;) {
        uint8_t byte;
        int received = uart_read_bytes(UART_NUM_0, &byte, 1, pdMS_TO_TICKS(100));
        if (received == 1) {
            if (byte == '\r' || byte == '\n') {
                if (overflow) { printf("PROBE_ERROR COMMAND_TOO_LONG\n"); fflush(stdout); }
                else { line[used] = 0; command(line); }
                used = 0;
                overflow = false;
            } else if (byte == 8 || byte == 127) {
                if (used) --used;
            } else if (byte >= 32 && byte < 127) {
                if (used + 1 < sizeof(line) && !overflow) line[used++] = (char)byte;
                else overflow = true;
            }
        }
        int64_t now = esp_timer_get_time();
        // Let a command already arriving finish before touching the bus.
        if (((boot_pending && now >= boot_due_us) ||
             (reconnect_pending && now >= reconnect_due_us)) && (received != 1 || !used)) {
            try_discovery();
            fflush(stdout);
        }
        if (continuous && now >= next_read_us) {
            next_read_us = now + PERIOD_US;
            periodic_attempt = true;
            temperature();
            periodic_attempt = false;
            fflush(stdout);
        }
    }
}

void probe_service_start(void)
{
    // Serial RX only. Preserve the existing ESP-IDF console and boot settings.
    const gpio_config_t dq = {
        .pin_bit_mask = 1ULL << DQ_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    if (gpio_config(&dq) != ESP_OK) {
        ESP_LOGE(TAG, "GPIO33 unavailable, probe service disabled");
        return;
    }
    wire_end();
    int failed_line = probe_selftest();
    selftest_passed = failed_line == 0;
    ESP_LOGI(TAG, "PROBE_SELFTEST %s checks=%u failed_line=%d", selftest_passed ? "PASS" : "FAIL",
             probe_selftest_count(), failed_line);
    if (uart_driver_install(UART_NUM_0, 512, 0, 0, NULL, 0) != ESP_OK) {
        ESP_LOGE(TAG, "Console RX unavailable, probe service disabled");
        return;
    }
    boot_pending = selftest_passed;
    boot_attempts = 0;
    boot_due_us = esp_timer_get_time() + 1500000LL;
    if (xTaskCreatePinnedToCore(probe_task, "lc_probe", 4096, NULL, 2, NULL,
                                CONFIG_FREERTOS_NUMBER_OF_CORES - 1) != pdPASS) {
        boot_pending = false;
        ESP_LOGE(TAG, "Probe task allocation failed");
        uart_driver_delete(UART_NUM_0);
        return;
    }
    ESP_LOGI(TAG, "PROBE_BOOT_%s dq33=INPUT_NO_PULL / local commands: HELP STATUS LINE SCAN SCAN WEAK TEMP AUTO ON AUTO OFF STOP",
             selftest_passed ? "ARMED" : "BLOCKED");
}
