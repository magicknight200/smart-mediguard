#ifndef MEDICATION_H
#define MEDICATION_H

#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>

/* Maximum number of medications supported */
#define MEDICATION_MAX_COUNT 10

/* Maximum lengths of text fields */
#define MEDICATION_NAME_MAX_LEN 32
#define MEDICATION_DOSAGE_MAX_LEN 24

/* Maximum scheduled doses for one medication on one day */
#define MEDICATION_MAX_DAILY_DOSES 3

/* Time allowed to acknowledge a reminder before it is missed */
#define MEDICATION_GRACE_PERIOD_MINUTES 30

/* Monday = 0, Sunday = 6 */
#define MEDICATION_MONDAY    (1U << 0)
#define MEDICATION_TUESDAY   (1U << 1)
#define MEDICATION_WEDNESDAY (1U << 2)
#define MEDICATION_THURSDAY  (1U << 3)
#define MEDICATION_FRIDAY    (1U << 4)
#define MEDICATION_SATURDAY  (1U << 5)
#define MEDICATION_SUNDAY   (1U << 6)

typedef enum {
    REMINDER_UPCOMING,
    REMINDER_DUE,
    REMINDER_CONFIRMED,
    REMINDER_MISSED
} medication_reminder_state_t;

typedef struct {
    uint8_t hour;
    uint8_t minute;
} medication_dose_t;

typedef struct {
    uint8_t dose_count;
    medication_dose_t doses[MEDICATION_MAX_DAILY_DOSES];
} medication_daily_schedule_t;

typedef struct {
    uint32_t id;
    char name[MEDICATION_NAME_MAX_LEN];
    char dosage[MEDICATION_DOSAGE_MAX_LEN];

    /* One schedule for each weekday: Monday = 0, Sunday = 6 */
    medication_daily_schedule_t schedule[7];

    bool enabled;
} medication_t;

typedef struct {
    /* Number of days since a Monday used as the simulation's day zero */
    uint32_t day_number;
    uint8_t day_of_week;  /* Monday = 0, Sunday = 6 */
    uint8_t hour;
    uint8_t minute;
} medication_datetime_t;

esp_err_t medication_add(const medication_t *medication);
esp_err_t medication_update(uint8_t index, const medication_t *medication);
esp_err_t medication_delete(uint8_t index);
esp_err_t medication_get(uint8_t index, medication_t *medication);
uint8_t medication_get_count(void);

esp_err_t medication_save(void);
esp_err_t medication_load(void);

esp_err_t medication_check_reminders(
    const medication_datetime_t *current_time);

/* Acknowledge one specific dose: medication index + weekday + dose index */
esp_err_t medication_acknowledge(
    uint8_t medication_index,
    uint8_t day_of_week,
    uint8_t dose_index);

/* Get the state of one specific dose */
esp_err_t medication_get_reminder_state(
    uint8_t medication_index,
    uint8_t day_of_week,
    uint8_t dose_index,
    medication_reminder_state_t *state);

const char *medication_get_state_name(
    medication_reminder_state_t state);

#endif