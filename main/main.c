
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_littlefs.h"

#include "display.h"
#include "medication.h"
#include "input.h"
#include "wifi_time.h"
#include "joystick.h"
#include "alert.h"
#include "sensors.h"
#include "ui.h"

static const char *TAG = "MEDIGUARD";

/*
 * TIME SERVICE ADAPTER
 *
 * Temporary placeholder.
 * Member 3 will connect this function to the synchronized
 * real-time clock and fill the medication_datetime_t structure.
 */
static esp_err_t get_current_datetime(
    medication_datetime_t *current_time)
{
    return wifi_time_get_datetime(current_time);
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

    if (result == ESP_ERR_NOT_FOUND)
    {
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

    while (1)
    {
        medication_datetime_t current_time;

        esp_err_t time_result =
            get_current_datetime(&current_time);

        if (time_result == ESP_OK)
        {

            esp_err_t reminder_result =
                medication_check_reminders(&current_time);

            if (reminder_result != ESP_OK)
            {
                ESP_LOGE(TAG,
                         "Reminder check failed: %s",
                         esp_err_to_name(reminder_result));
            }
        }
        else if (time_result != ESP_ERR_INVALID_STATE)
        {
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

    ESP_ERROR_CHECK(display_init());
    display_show_boot_screen();

    initialize_littlefs();
    load_medications();
    esp_err_t time_result = wifi_time_init();

    if (time_result == ESP_OK)
    {
        medication_datetime_t current_time;

        if (get_current_datetime(&current_time) == ESP_OK)
        {
            ESP_LOGI(
                TAG,
                "Current time: weekday=%u, %02u:%02u, day=%lu",
                (unsigned)current_time.day_of_week,
                (unsigned)current_time.hour,
                (unsigned)current_time.minute,
                (unsigned long)current_time.day_number);
        }
    }
    else
    {
        ESP_LOGW(
            TAG,
            "Clock initialization failed: %s",
            esp_err_to_name(time_result));
    }

    display_show_home_screen();

    /* Sensors (temperature, potentiometers), then LED/speaker, UI task and joystick */
    esp_err_t sensors_result = sensors_init();

    if (sensors_result != ESP_OK)
    {
        ESP_LOGW(TAG, "Sensors unavailable: %s", esp_err_to_name(sensors_result));
    }

    ESP_ERROR_CHECK(alert_init());
    ESP_ERROR_CHECK(ui_start());
    ESP_ERROR_CHECK(joystick_init());

    /* Start reminder task ONCE */
    BaseType_t task_result = xTaskCreate(
        medication_reminder_task,
        "medication_task",
        4096,
        NULL,
        5,
        NULL);

    if (task_result != pdPASS)
    {
        ESP_LOGE(TAG, "Failed to create medication task");
        return;
    }

    ESP_LOGI(TAG, "Smart MediGuard initialization completed");
}