#ifndef ALERT_H
#define ALERT_H

#include <stdint.h>
#include "esp_err.h"

/* Bit 0 = red, bit 1 = green, bit 2 = blue */
typedef enum
{
    ALERT_LED_OFF = 0,
    ALERT_LED_RED = 1,
    ALERT_LED_GREEN = 2,
    ALERT_LED_YELLOW = 3,
    ALERT_LED_BLUE = 4,
    ALERT_LED_MAGENTA = 5,
    ALERT_LED_CYAN = 6,
    ALERT_LED_WHITE = 7
} alert_color_t;

esp_err_t alert_init(void);

void alert_led_set(alert_color_t color);

/* Speaker volume 0..100 (0 = mute). Affects later tones. */
void alert_set_volume(int percent);

/* Continuous tone until alert_tone_off() */
void alert_tone_on(uint32_t frequency_hz);
void alert_tone_off(void);

/* Blocking beep (caller sleeps for duration_ms, use >= 20 ms) */
void alert_beep(uint32_t frequency_hz, uint32_t duration_ms);

#endif