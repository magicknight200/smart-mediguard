
#include "medication.h"
#include <string.h>

/* Stores the medications currently registered in RAM */
static medication_t medications[MEDICATION_MAX_COUNT];

/* Number of medications currently registered */
static uint8_t medication_count = 0;

esp_err_t medication_add(const medication_t *medication)
{
    /* Check whether the pointer is valid */
    if (medication == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Check whether we have reached the maximum capacity */
    if (medication_count >= MEDICATION_MAX_COUNT) {
        return ESP_ERR_NO_MEM;
    }

    /* Validate the medication's schedule */
    if (medication->hour > 23 || medication->minute > 59) {
        return ESP_ERR_INVALID_ARG;
    }

    if (medication->name[0] == '\0' || medication->days_mask == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Copy the medication into our internal array */
    medications[medication_count] = *medication;

    medication_count++;

    return ESP_OK;
}
esp_err_t medication_get(uint8_t index, medication_t *medication)
{
    if (medication == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (index >= medication_count) {
        return ESP_ERR_NOT_FOUND;
    }

    *medication = medications[index];

    return ESP_OK;
}
uint8_t medication_get_count(void)
{
    return medication_count;
}