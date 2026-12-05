#include <stdio.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "OUT_PROBE";

#define BTN_NEXT_GPIO 4 /* joystick RIGHT */
#define BTN_PREV_GPIO 5 /* joystick LEFT  */

/* Excluded on purpose:
   10-14   LCD
   4-7, 19 joystick
   43, 44  UART console
   26-32   flash/PSRAM
   0       BOOT button                                  */
static const int candidates[] = {
    1, 2, 3, 8, 9,
    15, 16, 17, 18, 20, 21,
    33, 34, 35, 36, 37,
    38, 39, 40, 41, 42,
    45, 46, 47, 48};

#define N_PINS ((int)(sizeof(candidates) / sizeof(candidates[0])))

static bool last_next = false;
static bool last_prev = false;
static int request = 0; /* +1 = next, -1 = previous */

static void poll_buttons(void)
{
    bool n = gpio_get_level(BTN_NEXT_GPIO) != 0;
    bool p = gpio_get_level(BTN_PREV_GPIO) != 0;

    if (n && !last_next)
        request = 1;
    if (p && !last_prev)
        request = -1;

    last_next = n;
    last_prev = p;
}

/* Waits ms milliseconds; returns true as soon as a button was pressed. */
static bool wait_ms(int ms)
{
    for (int t = 0; t < ms; t += 10)
    {
        poll_buttons();
        if (request)
            return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}

/* 1 kHz square wave for ms milliseconds; returns true on button press. */
static bool tone_ms(int pin, int ms)
{
    for (int k = 0; k < ms; k++)
    {
        gpio_set_level(pin, 1);
        esp_rom_delay_us(500);
        gpio_set_level(pin, 0);
        esp_rom_delay_us(500);

        if (k % 20 == 0)
        {
            poll_buttons();
            if (request)
                return true;
        }
    }
    return false;
}

void app_main(void)
{
    const int buttons[] = {BTN_NEXT_GPIO, BTN_PREV_GPIO};

    for (int i = 0; i < 2; i++)
    {
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << buttons[i],
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_ENABLE,
        };
        gpio_config(&cfg);
    }

    ESP_LOGI(TAG, "Output probe. Joystick RIGHT = next GPIO, LEFT = previous GPIO.");
    ESP_LOGI(TAG, "Each GPIO repeats: slow blink, then a short tone (LED looks dim during the tone).");
    vTaskDelay(pdMS_TO_TICKS(2000));

    int idx = 0;

    while (1)
    {
        int pin = candidates[idx];

        gpio_reset_pin(pin);
        gpio_set_direction(pin, GPIO_MODE_OUTPUT);
        gpio_set_level(pin, 0);

        ESP_LOGI(TAG, ">>> GPIO %d  (%d/%d)   RIGHT = next, LEFT = previous",
                 pin, idx + 1, N_PINS);

        request = 0;

        while (!request)
        {
            /* two slow blinks */
            for (int k = 0; k < 2 && !request; k++)
            {
                gpio_set_level(pin, 1);
                if (wait_ms(300))
                    break;
                gpio_set_level(pin, 0);
                if (wait_ms(300))
                    break;
            }

            if (request)
                break;

            /* short tone */
            tone_ms(pin, 400);

            if (request)
                break;

            gpio_set_level(pin, 0);
            wait_ms(400);
        }

        gpio_reset_pin(pin);
        gpio_set_direction(pin, GPIO_MODE_INPUT);

        idx = (idx + request + N_PINS) % N_PINS;
    }
}