#include "sen62_hal.h"
#include "sensirion_i2c_hal.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t device;
static const char *TAG = "SEN62_I2C";

void sensirion_i2c_hal_init(void) {
    const i2c_master_bus_config_t config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = GPIO_NUM_21,
        .scl_io_num = GPIO_NUM_22,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = false,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&config, &bus));
    const i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x6b,
        .scl_speed_hz = 100000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_config, &device));
}

esp_err_t sen62_probe(void) {
    return i2c_master_probe(bus, 0x6b, 100);
}

int16_t sensirion_i2c_hal_select_bus(uint8_t index) {
    return index == 0 ? 0 : -1;
}

void sensirion_i2c_hal_free(void) {
    if (device) { i2c_master_bus_rm_device(device); device = NULL; }
    if (bus) { i2c_del_master_bus(bus); bus = NULL; }
}

static int8_t transfer_result(esp_err_t error) {
    if (error == ESP_OK) return 0;
    ESP_LOGE(TAG, "Transfer failed: %s", esp_err_to_name(error));
    return -1;
}

int8_t sensirion_i2c_hal_read(uint8_t address, uint8_t *data, uint8_t count) {
    if (address != 0x6b || !device) return -1;
    return transfer_result(i2c_master_receive(device, data, count, 200));
}

int8_t sensirion_i2c_hal_write(uint8_t address, const uint8_t *data, uint8_t count) {
    if (address != 0x6b || !device) return -1;
    return transfer_result(i2c_master_transmit(device, data, count, 200));
}

void sensirion_i2c_hal_sleep_usec(uint32_t useconds) {
    // Round up and add a tick so a partial current tick cannot shorten the delay.
    const uint64_t tick_us = (uint64_t)portTICK_PERIOD_MS * 1000;
    vTaskDelay((TickType_t)(((uint64_t)useconds + tick_us - 1) / tick_us + 1));
}
