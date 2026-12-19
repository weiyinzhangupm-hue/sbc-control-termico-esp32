#pragma once
#include <stdbool.h>
#include "esp_err.h"

#define LC_RELAY_GPIO 26
#define LC_PELTIER_GPIO 27
#define LC_DIRECTION_GPIO 19
#define LC_FIRMWARE_VERSION "0.8.1-gpio19"
#define LC_CONTROL_MODE "termico_secuenciado"

// Active HIGH. External ~10k pulldown is required during reset/bootloader.
esp_err_t relay_output_init(void);
// Call under the control-state lock on changes AND at each 50 ms tick.
// dir1 requests cooling (LOW), dir2 heating (HIGH). Both false means off.
// ESP_OK can mean that a direction change is pending the master cutoff guard.
// Any error latches the driver off until reset.
esp_err_t relay_output_set(bool pump_on, bool peltier_on, bool dir1_req, bool dir2_req);
int relay_output_level(void); // GPIO pad level, NOT relay-contact feedback.
int peltier_output_level(void);
int direction_output_level(void);
