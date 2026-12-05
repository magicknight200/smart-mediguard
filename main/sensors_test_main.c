#include <stdio.h>
#include <stdlib.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "sensors.h"

static const char *TAG = "SENSORS_TEST";

void app_main(void)
{
    ESP_ERROR_CHECK(sensors_init());

    while (1)
    {
        int tenths = 0;
        esp_err_t err = sensors_read_temperature(&tenths);

        int p1 = sensors_read_pot_percent(0);
        int p2 = sensors_read_pot_percent(1);

        if (err == ESP_OK)
        {
            ESP_LOGI(TAG, "T = %s%d.%d C    pot1 = %3d %%    pot2 = %3d %%",
                     tenths < 0 ? "-" : "", abs(tenths) / 10, abs(tenths) % 10, p1, p2);
        }
        else
        {
            ESP_LOGE(TAG, "temperature read failed: %s", esp_err_to_name(err));
        }

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}