#ifndef UI_H
#define UI_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "input.h"

/* Starts the UI task: owns the LCD, LED and speaker. */
esp_err_t ui_start(void);

/* Called by the joystick driver (safe from any task). */
void ui_post_input(input_event_t event);

/*
 * Fall alert (for the fall detection module).
 *
 * ui_fall_alert_start() opens the verification screen: red blinking LED, fast
 * beeps and a countdown. The user cancels with CENTER/RIGHT (OK).
 * When it ends, the callback is called once, from the UI task:
 *   cancelled == true   -> the user cancelled: record a possible false alarm
 *   cancelled == false  -> the countdown expired: send the alert
 * The callback must return quickly (e.g. post to a queue, do not block).
 * ui_fall_alert_start() is safe to call from any task and ignored while a
 * fall verification is already running. It takes priority over a medication alert.
 */
typedef void (*ui_fall_callback_t)(bool cancelled);

void ui_set_fall_callback(ui_fall_callback_t callback);
void ui_fall_alert_start(uint32_t timeout_seconds);

#endif