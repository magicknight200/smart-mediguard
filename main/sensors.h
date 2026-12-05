#ifndef SENSORS_H
#define SENSORS_H

#include "driver/i2c_master.h"
#include "esp_err.h"

/* Creates the I2C bus (SDA=8, SCL=9), the temperature device (0x48)
   and the ADC channels for the two potentiometers. */
esp_err_t sensors_init(void);

/* Temperature in tenths of a degree Celsius (e.g. 245 = 24.5 C). */
esp_err_t sensors_read_temperature(int *tenths_c);

/* Potentiometer position as 0..100 percent. pot_index: 0 or 1. Returns -1 on error. */
int sensors_read_pot_percent(int pot_index);

/* The shared I2C bus, so other modules (e.g. the accelerometer at 0x4C) can add devices. */
i2c_master_bus_handle_t sensors_get_i2c_bus(void);

#endif