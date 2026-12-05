#include "wifi_time.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "nvs_flash.h"

static const char *TAG = "WIFI_TIME";

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_TIMEOUT_MS 20000
#define SNTP_TIMEOUT_MS 15000

#define WIFI_SSID "Ooredoo 5G_B470DD"
#define WIFI_PASSWORD "2WG2672B54"

static EventGroupHandle_t wifi_event_group;

static void wifi_event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data)
{
    if (event_base == WIFI_EVENT &&
        event_id == WIFI_EVENT_STA_START)
    {

        esp_wifi_connect();
    }
    else if (event_base == WIFI_EVENT &&
             event_id == WIFI_EVENT_STA_DISCONNECTED)
    {

        xEventGroupClearBits(
            wifi_event_group,
            WIFI_CONNECTED_BIT);

        ESP_LOGW(TAG, "Wi-Fi disconnected. Reconnecting...");
        esp_wifi_connect();
    }
    else if (event_base == IP_EVENT &&
             event_id == IP_EVENT_STA_GOT_IP)
    {

        ip_event_got_ip_t *event =
            (ip_event_got_ip_t *)event_data;

        ESP_LOGI(TAG, "Connected. IP: " IPSTR,
                 IP2STR(&event->ip_info.ip));

        xEventGroupSetBits(
            wifi_event_group,
            WIFI_CONNECTED_BIT);
    }
}

esp_err_t wifi_time_init(void)
{
    esp_err_t err;

    ESP_LOGI(TAG, "Initializing Wi-Fi...");
    /* Initialize NVS required by the Wi-Fi driver */
    esp_err_t nvs_result = nvs_flash_init();

    if (nvs_result == ESP_ERR_NVS_NO_FREE_PAGES ||
        nvs_result == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {

        ESP_LOGW(TAG, "NVS needs recovery");

        ESP_ERROR_CHECK(nvs_flash_erase());

        nvs_result = nvs_flash_init();
    }

    if (nvs_result != ESP_OK &&
        nvs_result != ESP_ERR_INVALID_STATE)
    {

        ESP_LOGE(TAG, "NVS initialization failed: %s",
                 esp_err_to_name(nvs_result));

        return nvs_result;
    }

    ESP_LOGI(TAG, "NVS initialized successfully");

    wifi_event_group = xEventGroupCreate();

    if (wifi_event_group == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
    {
        return err;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
    {
        return err;
    }

    esp_netif_create_default_wifi_sta();

    wifi_init_config_t wifi_config = WIFI_INIT_CONFIG_DEFAULT();

    err = esp_wifi_init(&wifi_config);
    if (err != ESP_OK)
    {
        return err;
    }

    err = esp_event_handler_register(
        WIFI_EVENT,
        ESP_EVENT_ANY_ID,
        &wifi_event_handler,
        NULL);
    if (err != ESP_OK)
        return err;

    err = esp_event_handler_register(
        IP_EVENT,
        IP_EVENT_STA_GOT_IP,
        &wifi_event_handler,
        NULL);
    if (err != ESP_OK)
        return err;

    wifi_config_t station_config = {0};

    snprintf(
        (char *)station_config.sta.ssid,
        sizeof(station_config.sta.ssid),
        "%s",
        WIFI_SSID);

    snprintf(
        (char *)station_config.sta.password,
        sizeof(station_config.sta.password),
        "%s",
        WIFI_PASSWORD);

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK)
        return err;

    err = esp_wifi_set_config(
        WIFI_IF_STA,
        &station_config);
    if (err != ESP_OK)
        return err;

    err = esp_wifi_start();
    if (err != ESP_OK)
        return err;

    EventBits_t bits = xEventGroupWaitBits(
        wifi_event_group,
        WIFI_CONNECTED_BIT,
        pdFALSE,
        pdTRUE,
        pdMS_TO_TICKS(WIFI_TIMEOUT_MS));

    if (!(bits & WIFI_CONNECTED_BIT))
    {
        ESP_LOGE(TAG, "Wi-Fi connection timeout");
        return ESP_ERR_TIMEOUT;
    }

    ESP_LOGI(TAG, "Wi-Fi connected successfully");

    /* Tunisia uses UTC+1 without daylight-saving changes. */
    setenv("TZ", "CET-1", 1);
    tzset();

    ESP_LOGI(TAG, "Starting NTP synchronization...");

    esp_sntp_config_t sntp_config =
        ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");

    err = esp_netif_sntp_init(&sntp_config);
    if (err != ESP_OK)
    {
        return err;
    }

    err = esp_netif_sntp_sync_wait(
        pdMS_TO_TICKS(SNTP_TIMEOUT_MS));

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "NTP synchronization failed");
        return err;
    }

    ESP_LOGI(TAG, "Time synchronized successfully");

    return ESP_OK;
}

/*
 * Convert a Gregorian calendar date to days since
 * 1970-01-01. This avoids timezone-related midnight errors.
 */
static int64_t days_from_civil(
    int year,
    unsigned month,
    unsigned day)
{
    year -= (month <= 2);

    int era = (year >= 0 ? year : year - 399) / 400;

    unsigned year_of_era =
        (unsigned)(year - era * 400);

    unsigned month_prime =
        month > 2 ? month - 3 : month + 9;

    unsigned day_of_year =
        (153 * month_prime + 2) / 5 + day - 1;

    unsigned day_of_era =
        year_of_era * 365 +
        year_of_era / 4 -
        year_of_era / 100 +
        day_of_year;

    return (int64_t)era * 146097 +
           (int64_t)day_of_era - 719468;
}

esp_err_t wifi_time_get_datetime(
    medication_datetime_t *current_time)
{
    if (current_time == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    time_t now;
    struct tm local_time;

    time(&now);

    /* Reject time before successful synchronization. */
    if (now < 1700000000)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (localtime_r(&now, &local_time) == NULL)
    {
        return ESP_FAIL;
    }

    int64_t epoch_days = days_from_civil(
        local_time.tm_year + 1900,
        (unsigned)(local_time.tm_mon + 1),
        (unsigned)local_time.tm_mday);

    /*
     * 1970-01-01 was Thursday.
     * Adding 3 aligns day_number % 7 with:
     * Monday=0 ... Sunday=6.
     */
    current_time->day_number =
        (uint32_t)(epoch_days + 3);

    current_time->day_of_week =
        (uint8_t)((local_time.tm_wday + 6) % 7);

    current_time->hour =
        (uint8_t)local_time.tm_hour;

    current_time->minute =
        (uint8_t)local_time.tm_min;

    return ESP_OK;
}