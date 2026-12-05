#include <stdio.h>

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "JOY_WIZARD";

/* Excluded on purpose: 10-14 LCD, 43/44 console, 26-32 flash/PSRAM.
   GPIO 0 is usually the BOOT button, so don't touch that during the test. */
static const int candidates[] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9,
    15, 16, 17, 18, 19, 20, 21,
    33, 34, 35, 36, 37,
    38, 39, 40, 41, 42,
    45, 46, 47, 48};

#define N_PINS (sizeof(candidates) / sizeof(candidates[0]))

static const char *dir_names[] = {"UP", "DOWN", "LEFT", "RIGHT", "CENTER (push down)"};
#define N_DIRS 5

static int baseline[N_PINS];

/* Pins that are HIGH now but were LOW at idle. Fills idx[], returns count. */
static int count_high(int *idx)
{
    int n = 0;

    for (size_t i = 0; i < N_PINS; i++)
    {
        if (!baseline[i] && gpio_get_level(candidates[i]))
        {
            idx[n++] = (int)i;
        }
    }

    return n;
}

void app_main(void)
{
    int idx[N_PINS];
    char summary[N_DIRS][160];

    for (size_t i = 0; i < N_PINS; i++)
    {
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << candidates[i],
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_ENABLE,
        };
        gpio_config(&cfg);
    }

    vTaskDelay(pdMS_TO_TICKS(500));

    for (size_t i = 0; i < N_PINS; i++)
    {
        baseline[i] = gpio_get_level(candidates[i]);
    }

    ESP_LOGI(TAG, "Wizard ready (pull-down mode). Do NOT touch the joystick yet.");
    vTaskDelay(pdMS_TO_TICKS(2000));

    for (int d = 0; d < N_DIRS; d++)
    {
        while (1)
        {
            ESP_LOGI(TAG, ">>> Press and HOLD %s for about 1 second, then release.", dir_names[d]);

            /* Wait for a stable press (5 samples = 100 ms). */
            int stable = 0;

            while (stable < 5)
            {
                if (count_high(idx) > 0)
                    stable++;
                else
                    stable = 0;

                vTaskDelay(pdMS_TO_TICKS(20));
            }

            vTaskDelay(pdMS_TO_TICKS(400));

            int n = count_high(idx);

            if (n == 0)
            {
                ESP_LOGW(TAG, "Press was too short, try again.");
                continue;
            }

            char list[96] = "";
            size_t len = 0;

            for (int k = 0; k < n && len < sizeof(list) - 8; k++)
            {
                len += snprintf(list + len, sizeof(list) - len, "%d ", candidates[idx[k]]);
            }

            ESP_LOGI(TAG, "%s -> GPIO %s%s", dir_names[d], list,
                     n == 1 ? "" : " (several pins: ambiguous)");
            snprintf(summary[d], sizeof(summary[d]), "%s: GPIO %s", dir_names[d], list);

            ESP_LOGI(TAG, "Release now...");

            /* Wait until everything is back to LOW for 200 ms. */
            int released = 0;

            while (released < 10)
            {
                if (count_high(idx) == 0)
                    released++;
                else
                    released = 0;

                vTaskDelay(pdMS_TO_TICKS(20));
            }

            vTaskDelay(pdMS_TO_TICKS(500));
            break;
        }
    }

    ESP_LOGI(TAG, "========== RESULT ==========");

    for (int d = 0; d < N_DIRS; d++)
    {
        ESP_LOGI(TAG, "%s", summary[d]);
    }

    ESP_LOGI(TAG, "============================");

    while (1)
    {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}