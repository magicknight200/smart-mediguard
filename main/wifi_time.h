#ifndef WIFI_TIME_H
#define WIFI_TIME_H

#include "esp_err.h"
#include "medication.h"

esp_err_t wifi_time_init(void);
esp_err_t wifi_time_get_datetime(medication_datetime_t *current_time);

#endif