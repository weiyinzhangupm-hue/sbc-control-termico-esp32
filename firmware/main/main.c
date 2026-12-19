#include <inttypes.h>
#include <limits.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sen62_hal.h"
#include "sen62_i2c.h"
#include "sensirion_i2c_hal.h"
#include "cloud.h"
#include "relay_output.h"
#include "water_input.h"
#include "probe_service.h"

static const char *TAG = "SEN62_TEST";

static bool sensor_start(void) {
    esp_err_t found = sen62_probe();
    if (found != ESP_OK) {
        ESP_LOGE(TAG, "SEN62 not detected at 0x6B: %s; SDA=%d SCL=%d. Power OFF before checking wires.",
                 esp_err_to_name(found), gpio_get_level(GPIO_NUM_21), gpio_get_level(GPIO_NUM_22));
        return false;
    }
    ESP_LOGI(TAG, "FOUND SEN62 address 0x6B");
    int16_t result = sen62_device_reset();
    if (result != 0) {
        ESP_LOGE(TAG, "Sensor reset failed: %d", result);
        return false;
    }
    int8_t serial[33] = {0};
    result = sen62_get_serial_number(serial, 32);
    if (result != 0) {
        ESP_LOGE(TAG, "Serial/CRC check failed: %d", result);
        return false;
    }
    ESP_LOGI(TAG, "Sensor serial: %s", (char *)serial);
    result = sen62_start_continuous_measurement();
    if (result != 0) {
        ESP_LOGE(TAG, "Start measurement failed: %d", result);
        return false;
    }
    ESP_LOGI(TAG, "Measurement started. Waiting for fresh temperature and humidity.");
    return true;
}

void app_main(void) {
    ESP_ERROR_CHECK(relay_output_init());
    esp_err_t water_error = water_input_init();
    if (water_error != ESP_OK)
        ESP_LOGE(TAG, "Water input init failed; starts blocked: %s", esp_err_to_name(water_error));
    ESP_LOGI(TAG, "LiquidCooling SEN62 + ThingsBoard v%s; reset_reason=%d", LC_FIRMWARE_VERSION, (int)esp_reset_reason());
    ESP_LOGI(TAG, "THERMAL CONTROL: pump GPIO%d=%d TEC GPIO%d=%d; active HIGH; fan independently powered; no actuator/flow feedback",
             LC_RELAY_GPIO, relay_output_level(), LC_PELTIER_GPIO, peltier_output_level());
#if CONFIG_LC_DIRECTION_BENCH_ONLY
    ESP_LOGW(TAG, "DIRECTION BENCH ONLY: pump and TEC master physically commanded LOW");
#endif
    ESP_LOGI(TAG, "Common direction GPIO%d=%d; LOW cooling, HIGH heating. GPIO27 controls power.",
             LC_DIRECTION_GPIO, direction_output_level());
    ESP_LOGI(TAG, "SDA=GPIO21 SCL=GPIO22 I2C=100kHz VDD=3.3V; external pull-ups required");
    sensirion_i2c_hal_init();
    sen62_init(SEN62_I2C_ADDR_6B);
    cloud_init();
    probe_service_start();
    vTaskDelay(pdMS_TO_TICKS(1500));
    while (!sensor_start()) {
        cloud_poll();
        vTaskDelay(pdMS_TO_TICKS(5000));
    }

    uint32_t samples = 0, errors = 0, invalid = 0, waiting = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        cloud_poll();
        bool ready = false;
        uint8_t padding = 0;
        int16_t result = sen62_get_data_ready(&padding, &ready);
        if (result != 0) {
            errors++;
            ESP_LOGE(TAG, "Data-ready read failed: %d; errors=%" PRIu32, result, errors);
            continue;
        }
        if (!ready) {
            waiting++;
            if (waiting == 10 || waiting % 30 == 0)
                ESP_LOGW(TAG, "No fresh measurement for %" PRIu32 " polls", waiting);
            continue;
        }
        waiting = 0;
        uint16_t pm1, pm25, pm4, pm10;
        int16_t rh_raw, t_raw;
        result = sen62_read_measured_values_as_integers(&pm1, &pm25, &pm4, &pm10, &rh_raw, &t_raw);
        if (result != 0) {
            errors++;
            ESP_LOGE(TAG, "Measurement/CRC check failed: %d; errors=%" PRIu32, result, errors);
            continue;
        }
        if (rh_raw == INT16_MAX || t_raw == INT16_MAX || rh_raw < 0 || rh_raw > 10000) {
            invalid++;
            ESP_LOGW(TAG, "Invalid/unavailable T/RH skipped; invalid=%" PRIu32, invalid);
            continue;
        }
        samples++;
        cloud_publish(t_raw / 200.0, rh_raw / 100.0, samples, errors);
        ESP_LOGI(TAG, "sample=%" PRIu32 " uptime_ms=%" PRId64 " temperature=%.2f C humidity=%.2f %%RH errors=%" PRIu32 " invalid=%" PRIu32,
                 samples, esp_timer_get_time() / 1000, t_raw / 200.0, rh_raw / 100.0, errors, invalid);
        if (samples == 1 || samples % 30 == 0) {
            sen62_device_status status = { .value = 0 };
            result = sen62_read_device_status(&status);
            if (result != 0) {
                errors++;
                ESP_LOGE(TAG, "Device status read failed: %d", result);
            } else if (status.value) {
                ESP_LOGW(TAG, "Device status=0x%08" PRIx32 " fan_error=%u rht_error=%u pm_error=%u fan_speed_warning=%u",
                         status.value, (unsigned)status.fan_error, (unsigned)status.rht_error,
                         (unsigned)status.pm_error, (unsigned)status.fan_speed_warning);
            } else {
                ESP_LOGI(TAG, "Device status=0x00000000 (no reported flags)");
            }
        }
    }
}
