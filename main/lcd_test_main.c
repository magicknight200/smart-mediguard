#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "lcd.h"

static const char *TAG = "LCD_TEST";

void app_main(void)
{
    ESP_LOGI(TAG, "LCD standalone test");

    esp_err_t err = lcd_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "lcd_init failed: %s", esp_err_to_name(err));
        return;
    }

    /* TEST 1: hardware "all pixels on" - bypasses display RAM */
    ESP_LOGI(TAG, "TEST 1: all pixels ON (2 s). Is the screen fully dark/filled?");
    lcd_all_pixels_on(true);
    vTaskDelay(pdMS_TO_TICKS(2000));
    lcd_all_pixels_on(false);

    /* TEST 2: stripe pattern through the framebuffer */
    ESP_LOGI(TAG, "TEST 2: stripes (2 s)");
    lcd_fill(0x55);
    lcd_refresh();
    vTaskDelay(pdMS_TO_TICKS(2000));

    /* TEST 3: text */
    ESP_LOGI(TAG, "TEST 3: text + counter");
    int seconds = 0;
    while (1) {
        char line[24];
        snprintf(line, sizeof(line), "T=%d", seconds++);

        lcd_clear();
        lcd_draw_text(4, 2, "HELLO MEDIGUARD");
        lcd_draw_text(4, 14, line);
        lcd_refresh();

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}