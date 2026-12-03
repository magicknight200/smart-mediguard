
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_littlefs.h"

#include "medication.h"

static const char *TAG = "MEDIGUARD";

/*
 * TIME SERVICE ADAPTER
 *
 * Temporary placeholder.
 * Member 3 will connect this function to the synchronized
 * real-time clock and fill the medication_datetime_t structure.
 */
static esp_err_t get_current_datetime(medication_datetime_t *current_time)
{
    (void)current_time;

    /* Clock is not connected yet. */
    return ESP_ERR_INVALID_STATE;
}


/* ==========================================
   LITTLEFS INITIALIZATION
   ========================================== */

static void initialize_littlefs(void)
{
    ESP_LOGI(TAG, "Initializing LittleFS");

    esp_vfs_littlefs_conf_t conf = {
        .base_path = "/littlefs",
        .partition_label = "storage",
        .format_if_mount_failed = false,
        .dont_mount = false,
    };

    ESP_ERROR_CHECK(esp_vfs_littlefs_register(&conf));

    ESP_LOGI(TAG, "LittleFS mounted successfully");
}


/* ==========================================
   LOAD MEDICATIONS
   ========================================== */

static void load_medications(void)
{
    esp_err_t result = medication_load();

    if (result == ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "No saved medications found");
        return;
    }

    ESP_ERROR_CHECK(result);

    ESP_LOGI(TAG, "Medications loaded successfully");
    ESP_LOGI(TAG, "Registered medications: %u",
             (unsigned)medication_get_count());
}


/* ==========================================
   PERIODIC MEDICATION REMINDER TASK
   ========================================== */

static void medication_reminder_task(void *pvParameters)
{
    (void)pvParameters;

    ESP_LOGI(TAG, "Medication reminder task started");

    while (1) {
        medication_datetime_t current_time;

        esp_err_t time_result =
            get_current_datetime(&current_time);

        if (time_result == ESP_OK) {

            esp_err_t reminder_result =
                medication_check_reminders(&current_time);

            if (reminder_result != ESP_OK) {
                ESP_LOGE(TAG,
                         "Reminder check failed: %s",
                         esp_err_to_name(reminder_result));
            }
        }
        else if (time_result != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG,
                     "Could not obtain current time: %s",
                     esp_err_to_name(time_result));
        }

        /* Check once every second. */
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}


/* ==========================================
   MAIN APPLICATION
   ========================================== */

void app_main(void)
{
    ESP_LOGI(TAG, "Starting Smart MediGuard");

    /* 1. Initialize persistent storage. */
    initialize_littlefs();

    /* 2. Load saved medication schedules. */
    load_medications();

    /* 3. Start the periodic reminder task. */
    BaseType_t task_result = xTaskCreate(
        medication_reminder_task,
        "medication_task",
        4096,
        NULL,
        5,
        NULL
    );

    if (task_result != pdPASS) {
        ESP_LOGE(TAG, "Failed to create medication task");
        return;
    }

    ESP_LOGI(TAG, "Smart MediGuard initialization completed");
}
