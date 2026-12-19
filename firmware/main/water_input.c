#include "water_input.h"
#include "water_level.h"
#include "driver/gpio.h"
static bool ready;

esp_err_t water_input_init(void) {
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << LC_WATER_GPIO,
        .mode = GPIO_MODE_INPUT,
        // External 940-ohm / 1410-ohm divider: about 3 V closed, 0 V open.
        // Do not connect a 5 V float signal directly to this GPIO.
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    esp_err_t error = gpio_config(&config);
    ready = error == ESP_OK;
    return error;
}

int water_input_read(void) {
    return ready ? gpio_get_level(LC_WATER_GPIO) : -1;
}
