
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

/* Days of the week represented using bits */
#define MEDICATION_MONDAY    (1U << 0)
#define MEDICATION_TUESDAY   (1U << 1)
#define MEDICATION_WEDNESDAY (1U << 2)
#define MEDICATION_THURSDAY  (1U << 3)
#define MEDICATION_FRIDAY    (1U << 4)
#define MEDICATION_SATURDAY  (1U << 5)
#define MEDICATION_SUNDAY    (1U << 6)

/* Possible states of a medication reminder */
typedef enum {
    REMINDER_UPCOMING,
    REMINDER_DUE,
    REMINDER_CONFIRMED,
    REMINDER_MISSED
} medication_reminder_state_t;

/* Medication information and its schedule */
typedef struct {
    uint32_t id;

    char name[MEDICATION_NAME_MAX_LEN];
    char dosage[MEDICATION_DOSAGE_MAX_LEN];

    uint8_t hour;
    uint8_t minute;

    uint8_t days_mask;

    bool enabled;

} medication_t;
esp_err_t medication_add(const medication_t *medication);
esp_err_t medication_get(uint8_t index, medication_t *medication);
uint8_t medication_get_count(void);
/* Save all registered medications to LittleFS */
esp_err_t medication_save(void);

/* Load registered medications from LittleFS */
esp_err_t medication_load(void);
#endif
