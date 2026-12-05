#ifndef JOYSTICK_H
#define JOYSTICK_H

#include "esp_err.h"

/* Starts a task that polls the 5-way joystick and feeds input_process_event(). */
esp_err_t joystick_init(void);

#endif