#include "joystick.h"
#include "input.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ui.h"

static const char *TAG = "JOYSTICK";

/* Measured with the probe wizard. The joystick is ACTIVE-HIGH. */
#define JOY_UP_GPIO 7
#define JOY_DOWN_GPIO 6
#define JOY_LEFT_GPIO 5
#define JOY_RIGHT_GPIO 4
#define JOY_CENTER_GPIO 19

#define POLL_INTERVAL_MS 20
#define DEBOUNCE_SAMPLES 2 /* 2 x 20 ms = 40 ms */

/* UP and DOWN repeat while held (for scrolling lists and setting times quickly) */
#define REPEAT_DELAY_POLLS 25 /* 25 x 20 ms = 500 ms before the first repeat */
#define REPEAT_EVERY_POLLS 5  /* then one event every 100 ms */

typedef struct
{
    int gpio;
    input_event_t event;
    const char *name;
    bool repeat;
} joy_button_t;

static const joy_button_t buttons[] = {
    {JOY_UP_GPIO, INPUT_EVENT_UP, "UP", true},
    {JOY_DOWN_GPIO, INPUT_EVENT_DOWN, "DOWN", true},
    {JOY_LEFT_GPIO, INPUT_EVENT_BACK, "LEFT (back)", false},
    {JOY_RIGHT_GPIO, INPUT_EVENT_SELECT, "RIGHT (select)", false},
    {JOY_CENTER_GPIO, INPUT_EVENT_SELECT, "CENTER (select)", false},
};

#define N_BUTTONS (sizeof(buttons) / sizeof(buttons[0]))

static void joystick_task(void *arg)
{
    (void)arg;

    bool pressed[N_BUTTONS] = {false};
    int stable[N_BUTTONS] = {0};
    int held[N_BUTTONS] = {0};

    while (1)
    {
        for (size_t i = 0; i < N_BUTTONS; i++)
        {
            bool level = gpio_get_level(buttons[i].gpio) != 0;

            if (level == pressed[i])
            {
                stable[i] = 0;

                if (!pressed[i])
                {
                    held[i] = 0;
                }
                else if (buttons[i].repeat && ++held[i] >= REPEAT_DELAY_POLLS &&
                         ((held[i] - REPEAT_DELAY_POLLS) % REPEAT_EVERY_POLLS) == 0)
                {
                    ui_post_input(buttons[i].event); /* key repeat */
                }

                continue;
            }

            if (++stable[i] >= DEBOUNCE_SAMPLES)
            {
                pressed[i] = level;
                stable[i] = 0;
                held[i] = 0;

                if (level) /* act on press only, not on release */
                {
                    ESP_LOGI(TAG, "%s pressed", buttons[i].name);
                    ui_post_input(buttons[i].event);
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(POLL_INTERVAL_MS));
    }
}

esp_err_t joystick_init(void)
{
    for (size_t i = 0; i < N_BUTTONS; i++)
    {
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << buttons[i].gpio,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_ENABLE, /* idle LOW, press = HIGH */
        };

        ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "GPIO %d config failed", buttons[i].gpio);
    }

    BaseType_t ok = xTaskCreate(joystick_task, "joystick", 4096, NULL, 5, NULL);

    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "joystick task creation failed");

    ESP_LOGI(TAG, "Joystick ready (UP=%d DOWN=%d LEFT=%d RIGHT=%d CENTER=%d)",
             JOY_UP_GPIO, JOY_DOWN_GPIO, JOY_LEFT_GPIO, JOY_RIGHT_GPIO, JOY_CENTER_GPIO);

    return ESP_OK;
}
