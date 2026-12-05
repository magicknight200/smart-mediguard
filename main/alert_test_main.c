#include "alert.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ALERT_TEST";

static void show(const char *name, alert_color_t color)
{
    ESP_LOGI(TAG, "LED: %s", name);
    alert_led_set(color);
    vTaskDelay(pdMS_TO_TICKS(1500));
}

void app_main(void)
{
    ESP_ERROR_CHECK(alert_init());

    while (1)
    {
        ESP_LOGI(TAG, "===== LED TEST =====");
        show("ALL OFF (the LED should be dark)", ALERT_LED_OFF);
        show("RED", ALERT_LED_RED);
        show("GREEN", ALERT_LED_GREEN);
        show("BLUE", ALERT_LED_BLUE);
        show("YELLOW (red + green)", ALERT_LED_YELLOW);
        show("WHITE (all three)", ALERT_LED_WHITE);
        show("ALL OFF", ALERT_LED_OFF);

        ESP_LOGI(TAG, "===== SPEAKER TEST =====");
        const uint32_t freqs[] = {500, 1000, 2000, 3000, 4000};

        for (int i = 0; i < 5; i++)
        {
            ESP_LOGI(TAG, "Beep %u Hz", (unsigned)freqs[i]);
            alert_beep(freqs[i], 500);
            vTaskDelay(pdMS_TO_TICKS(500));
        }

        ESP_LOGI(TAG, "Pattern: three short beeps at 2000 Hz");
        for (int i = 0; i < 3; i++)
        {
            alert_beep(2000, 150);
            vTaskDelay(pdMS_TO_TICKS(150));
        }

        ESP_LOGI(TAG, "----- cycle done, restarting in 3 s -----");
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}