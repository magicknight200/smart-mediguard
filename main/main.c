
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "medication.h"
#include "esp_littlefs.h"
static const char *TAG = "MEDIGUARD";

static void initialize_littlefs(void)
{
    ESP_LOGI("LITTLEFS", "Initializing LittleFS");

    esp_vfs_littlefs_conf_t conf = {
        .base_path = "/littlefs",
        .partition_label = "storage",
        .format_if_mount_failed = false,
        .dont_mount = false,
    };

    ESP_ERROR_CHECK(esp_vfs_littlefs_register(&conf));

    ESP_LOGI("LITTLEFS", "LittleFS mounted successfully");
}
void app_main(void)
{
    initialize_littlefs();

    medication_t med1 = {
        .id = 1,
        .name = "Vitamin D",
        .dosage = "1 tablet",
        .hour = 8,
        .minute = 30,
        .days_mask = MEDICATION_MONDAY | MEDICATION_WEDNESDAY | MEDICATION_FRIDAY,
        .enabled = true
    };

    medication_t med2 = {
        .id = 2,
        .name = "Magnesium",
        .dosage = "1 capsule",
        .hour = 20,
        .minute = 0,
        .days_mask = MEDICATION_MONDAY | MEDICATION_TUESDAY |
                     MEDICATION_WEDNESDAY | MEDICATION_THURSDAY |
                     MEDICATION_FRIDAY | MEDICATION_SATURDAY |
                     MEDICATION_SUNDAY,
        .enabled = true
    };

    /* Register medications */
    ESP_ERROR_CHECK(medication_add(&med1));
    ESP_ERROR_CHECK(medication_add(&med2));

    /* Display registered medications */
    uint8_t count = medication_get_count();

    ESP_LOGI(TAG, "Registered medications: %d", count);

    for (uint8_t i = 0; i < count; i++) {
        medication_t med;

        if (medication_get(i, &med) == ESP_OK) {
            ESP_LOGI(TAG, "Medication: %s", med.name);
            ESP_LOGI(TAG, "Dosage: %s", med.dosage);
            ESP_LOGI(TAG, "Time: %02d:%02d", med.hour, med.minute);
        }
    }
}
