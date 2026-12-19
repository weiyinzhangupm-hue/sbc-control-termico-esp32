#include "relay_output.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "sdkconfig.h"

// Each interval starts AFTER the corresponding pad has been read back.
// Pads do not measure relay position, load voltage, water flow or cooling.
#define GUARD_US 250000LL
static int64_t master_off_at, direction_at;
// Idle and cooling share the same pad level. Only a selected mode may run.
static bool ready, fault, master, pump, selected, heating;

int peltier_output_level(void) { return gpio_get_level(LC_PELTIER_GPIO); }
int relay_output_level(void) { return gpio_get_level(LC_RELAY_GPIO); }
int direction_output_level(void) { return gpio_get_level(LC_DIRECTION_GPIO); }

static bool set_pin(int pin, bool high) {
    return gpio_set_level(pin, high) == ESP_OK && gpio_get_level(pin) == (int)high;
}

static bool pads_match(void) {
    return peltier_output_level() == master && relay_output_level() == pump &&
           direction_output_level() == heating;
}

// On an I/O fault retry the master cutoff on every tick. If cutoff cannot
// be confirmed, never commute the direction relays or remove an active pump.
static esp_err_t trip(void) {
    bool restart_guard = !fault || master || peltier_output_level();
    fault = true;
    if (!set_pin(LC_PELTIER_GPIO, false)) {
        master = true; // unknown, require a new full guard after cutoff
        return ESP_FAIL;
    }
    if (restart_guard) master_off_at = esp_timer_get_time();
    master = false;
    (void)set_pin(LC_RELAY_GPIO, false);
    if (esp_timer_get_time() - master_off_at >= GUARD_US && !peltier_output_level()) {
        (void)set_pin(LC_DIRECTION_GPIO, false);
    }
    return ESP_FAIL;
}

esp_err_t relay_output_init(void) {
    // Preload LOW before enabling output so initialization cannot pulse ON.
    if (ready || fault) return ESP_FAIL;
    if (gpio_set_level(LC_PELTIER_GPIO, 0) != ESP_OK ||
        gpio_set_level(LC_RELAY_GPIO, 0) != ESP_OK ||
        gpio_set_level(LC_DIRECTION_GPIO, 0) != ESP_OK) {
        fault = true;
        return ESP_FAIL;
    }
    const gpio_config_t config = {
        .pin_bit_mask = (1ULL << LC_RELAY_GPIO) | (1ULL << LC_PELTIER_GPIO) |
                        (1ULL << LC_DIRECTION_GPIO),
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&config) != ESP_OK || !pads_match()) {
        fault = true;
        return ESP_FAIL;
    }
    master_off_at = direction_at = esp_timer_get_time();
    ready = true;
    return ESP_OK;
}

esp_err_t relay_output_set(bool pump_on, bool peltier_on, bool dir1_req, bool dir2_req) {
    if (!ready) return ESP_FAIL;
    if (fault || !pads_match() || (dir1_req && dir2_req)) return trip();
    const bool requested = dir1_req || dir2_req;
    const bool change = selected != requested || heating != dir2_req;
    if (!requested && (pump_on || peltier_on)) return trip();
    if (peltier_on && (!pump_on || change ||
        esp_timer_get_time() - direction_at < GUARD_US)) return trip();
#if CONFIG_LC_DIRECTION_BENCH_ONLY
    pump_on = peltier_on = false;
#endif
    if (master && !peltier_on) {
        if (!set_pin(LC_PELTIER_GPIO, false)) return trip();
        master = false;
        master_off_at = esp_timer_get_time();
    }
    if (pump != pump_on) {
        if (!set_pin(LC_RELAY_GPIO, pump_on)) return trip();
        pump = pump_on;
    }
    if (change) {
        if (master || peltier_output_level()) return trip();
        if (esp_timer_get_time() - master_off_at < GUARD_US) return ESP_OK;
        // Both coils share one control line. GPIO27 provides the off state.
        if (heating != dir2_req && !set_pin(LC_DIRECTION_GPIO, dir2_req)) return trip();
        heating = dir2_req;
        selected = requested;
        direction_at = esp_timer_get_time();
    }
    if (!master && peltier_on) {
        if (!pads_match() || !set_pin(LC_PELTIER_GPIO, true)) return trip();
        master = true;
    }
    return ESP_OK;
}
