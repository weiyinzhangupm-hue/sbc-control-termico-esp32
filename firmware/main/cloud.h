#pragma once
#include <stdbool.h>
#include <stdint.h>
void cloud_init(void);
void cloud_poll(void);
bool cloud_publish(double temperature, double humidity, uint32_t sample, uint32_t errors);
