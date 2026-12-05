#include "medication.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "MEDICATION";

/* Medication definitions stored in RAM */
static medication_t medications[MEDICATION_MAX_COUNT];

/*
 * Runtime reminder information is tracked separately for each:
 * medication, weekday, and dose slot.
 *
 * Runtime states are not persisted yet; they reset after reboot/load.
 */
static medication_reminder_state_t reminder_states
    [MEDICATION_MAX_COUNT][7][MEDICATION_MAX_DAILY_DOSES];

static uint64_t reminder_due_absolute_minute
    [MEDICATION_MAX_COUNT][7][MEDICATION_MAX_DAILY_DOSES];

static uint64_t last_reminder_occurrence
    [MEDICATION_MAX_COUNT][7][MEDICATION_MAX_DAILY_DOSES];

static bool has_reminder_occurrence
    [MEDICATION_MAX_COUNT][7][MEDICATION_MAX_DAILY_DOSES];

static uint8_t medication_count = 0;

/*
 * Thread safety: the reminder task, the UI task and (later) the Wi-Fi/MQTT
 * task all use this module. Every public function takes this recursive mutex
 * (recursive because medication_delete() saves internally).
 * The mutex is created on first use, so no init call is needed.
 */
static SemaphoreHandle_t lock_handle = NULL;
static StaticSemaphore_t lock_storage;
static portMUX_TYPE lock_init_mux = portMUX_INITIALIZER_UNLOCKED;

static void med_lock(void)
{
    SemaphoreHandle_t handle = __atomic_load_n(&lock_handle, __ATOMIC_ACQUIRE);

    if (handle == NULL)
    {
        portENTER_CRITICAL(&lock_init_mux);
        handle = __atomic_load_n(&lock_handle, __ATOMIC_ACQUIRE);
        if (handle == NULL)
        {
            handle = xSemaphoreCreateRecursiveMutexStatic(&lock_storage);
            __atomic_store_n(&lock_handle, handle, __ATOMIC_RELEASE);
        }
        portEXIT_CRITICAL(&lock_init_mux);
    }

    xSemaphoreTakeRecursive(handle, portMAX_DELAY);
}

static void med_unlock(void)
{
    xSemaphoreGiveRecursive(lock_handle);
}

static esp_err_t save_locked(void);

/* Reset all runtime reminder information for one medication */
static void reset_reminder_runtime(uint8_t medication_index)
{
    for (uint8_t day = 0; day < 7; day++)
    {
        for (uint8_t dose = 0; dose < MEDICATION_MAX_DAILY_DOSES; dose++)
        {
            reminder_states[medication_index][day][dose] = REMINDER_UPCOMING;
            reminder_due_absolute_minute[medication_index][day][dose] = 0;
            last_reminder_occurrence[medication_index][day][dose] = 0;
            has_reminder_occurrence[medication_index][day][dose] = false;
        }
    }
}

/* Validate a medication before adding or updating it */
static bool medication_is_valid(const medication_t *medication)
{
    if (medication == NULL || medication->name[0] == '\0')
    {
        return false;
    }

    bool has_at_least_one_dose = false;

    for (uint8_t day = 0; day < 7; day++)
    {
        const medication_daily_schedule_t *daily = &medication->schedule[day];

        if (daily->dose_count > MEDICATION_MAX_DAILY_DOSES)
        {
            return false;
        }

        if (daily->dose_count > 0)
        {
            has_at_least_one_dose = true;
        }

        /* Require dose times to be in chronological order. */
        for (uint8_t dose = 0; dose < daily->dose_count; dose++)
        {
            const medication_dose_t *current = &daily->doses[dose];

            if (current->hour > 23 || current->minute > 59)
            {
                return false;
            }

            if (dose > 0)
            {
                const medication_dose_t *previous = &daily->doses[dose - 1];

                uint16_t previous_minutes =
                    (uint16_t)previous->hour * 60U + previous->minute;

                uint16_t current_minutes =
                    (uint16_t)current->hour * 60U + current->minute;

                if (current_minutes <= previous_minutes)
                {
                    return false;
                }
            }
        }
    }

    return has_at_least_one_dose;
}

static esp_err_t add_locked(const medication_t *medication)
{
    if (!medication_is_valid(medication))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (medication_count >= MEDICATION_MAX_COUNT)
    {
        return ESP_ERR_NO_MEM;
    }

    medications[medication_count] = *medication;
    reset_reminder_runtime(medication_count);

    medication_count++;

    return ESP_OK;
}

static esp_err_t update_locked(uint8_t index, const medication_t *medication)
{
    if (index >= medication_count)
    {
        return ESP_ERR_NOT_FOUND;
    }

    if (!medication_is_valid(medication))
    {
        return ESP_ERR_INVALID_ARG;
    }

    medications[index] = *medication;
    reset_reminder_runtime(index);

    return ESP_OK;
}

static esp_err_t delete_locked(uint8_t index)
{
    if (index >= medication_count)
    {
        return ESP_ERR_NOT_FOUND;
    }

    for (uint8_t i = index; i < medication_count - 1; i++)
    {
        medications[i] = medications[i + 1];

        memcpy(reminder_states[i],
               reminder_states[i + 1],
               sizeof(reminder_states[i]));

        memcpy(reminder_due_absolute_minute[i],
               reminder_due_absolute_minute[i + 1],
               sizeof(reminder_due_absolute_minute[i]));

        memcpy(last_reminder_occurrence[i],
               last_reminder_occurrence[i + 1],
               sizeof(last_reminder_occurrence[i]));

        memcpy(has_reminder_occurrence[i],
               has_reminder_occurrence[i + 1],
               sizeof(has_reminder_occurrence[i]));
    }

    medication_count--;

    if (medication_count < MEDICATION_MAX_COUNT)
    {
        memset(&medications[medication_count], 0,
               sizeof(medications[medication_count]));
        reset_reminder_runtime(medication_count);
    }

    return save_locked();
}

static esp_err_t get_locked(uint8_t index, medication_t *medication)
{
    if (medication == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (index >= medication_count)
    {
        return ESP_ERR_NOT_FOUND;
    }

    *medication = medications[index];
    return ESP_OK;
}

static uint8_t get_count_locked(void)
{
    return medication_count;
}

/*
 * JSON format:
 * [
 *   {
 *     "id": 1,
 *     "name": "Vitamin D",
 *     "dosage": "1 tablet",
 *     "enabled": true,
 *     "schedule": [
 *       [{"hour":8,"minute":0}],
 *       [],
 *       [{"hour":8,"minute":0},{"hour":14,"minute":0}],
 *       [],
 *       [],
 *       [],
 *       []
 *     ]
 *   }
 * ]
 */
static esp_err_t save_locked(void)
{
    cJSON *root = cJSON_CreateArray();

    if (root == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    for (uint8_t i = 0; i < medication_count; i++)
    {
        cJSON *item = cJSON_CreateObject();
        cJSON *schedule = cJSON_CreateArray();

        if (item == NULL || schedule == NULL)
        {
            cJSON_Delete(item);
            cJSON_Delete(schedule);
            cJSON_Delete(root);
            return ESP_ERR_NO_MEM;
        }

        cJSON_AddNumberToObject(item, "id", medications[i].id);
        cJSON_AddStringToObject(item, "name", medications[i].name);
        cJSON_AddStringToObject(item, "dosage", medications[i].dosage);
        cJSON_AddBoolToObject(item, "enabled", medications[i].enabled);

        for (uint8_t day = 0; day < 7; day++)
        {
            cJSON *daily = cJSON_CreateArray();

            if (daily == NULL)
            {
                cJSON_Delete(item);
                cJSON_Delete(schedule);
                cJSON_Delete(root);
                return ESP_ERR_NO_MEM;
            }

            for (uint8_t dose = 0;
                 dose < medications[i].schedule[day].dose_count;
                 dose++)
            {

                cJSON *dose_item = cJSON_CreateObject();

                if (dose_item == NULL)
                {
                    cJSON_Delete(daily);
                    cJSON_Delete(item);
                    cJSON_Delete(schedule);
                    cJSON_Delete(root);
                    return ESP_ERR_NO_MEM;
                }

                cJSON_AddNumberToObject(
                    dose_item, "hour",
                    medications[i].schedule[day].doses[dose].hour);

                cJSON_AddNumberToObject(
                    dose_item, "minute",
                    medications[i].schedule[day].doses[dose].minute);

                cJSON_AddItemToArray(daily, dose_item);
            }

            cJSON_AddItemToArray(schedule, daily);
        }

        cJSON_AddItemToObject(item, "schedule", schedule);
        cJSON_AddItemToArray(root, item);
    }

    char *json_string = cJSON_PrintUnformatted(root);

    if (json_string == NULL)
    {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }

    FILE *file = fopen("/littlefs/medications.json", "w");

    if (file == NULL)
    {
        cJSON_free(json_string);
        cJSON_Delete(root);
        return ESP_FAIL;
    }

    size_t length = strlen(json_string);
    size_t written = fwrite(json_string, 1, length, file);
    bool write_ok = (written == length);

    if (fclose(file) != 0)
    {
        write_ok = false;
    }

    cJSON_free(json_string);
    cJSON_Delete(root);

    return write_ok ? ESP_OK : ESP_FAIL;
}

/* Load a new schedule format, while also accepting the old single-time format. */
static esp_err_t load_locked(void)
{
    FILE *file = fopen("/littlefs/medications.json", "r");

    if (file == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }

    if (fseek(file, 0, SEEK_END) != 0)
    {
        fclose(file);
        return ESP_FAIL;
    }

    long file_size = ftell(file);

    if (file_size <= 0 || fseek(file, 0, SEEK_SET) != 0)
    {
        fclose(file);
        return ESP_FAIL;
    }

    char *json_string = malloc((size_t)file_size + 1);

    if (json_string == NULL)
    {
        fclose(file);
        return ESP_ERR_NO_MEM;
    }

    size_t bytes_read = fread(json_string, 1, (size_t)file_size, file);
    fclose(file);

    if (bytes_read != (size_t)file_size)
    {
        free(json_string);
        return ESP_FAIL;
    }

    json_string[file_size] = '\0';

    cJSON *root = cJSON_Parse(json_string);
    free(json_string);

    if (root == NULL || !cJSON_IsArray(root))
    {
        cJSON_Delete(root);
        return ESP_FAIL;
    }

    medication_count = 0;

    cJSON *item = NULL;

    cJSON_ArrayForEach(item, root)
    {
        if (medication_count >= MEDICATION_MAX_COUNT)
        {
            break;
        }

        if (!cJSON_IsObject(item))
        {
            continue;
        }

        cJSON *id = cJSON_GetObjectItem(item, "id");
        cJSON *name = cJSON_GetObjectItem(item, "name");
        cJSON *dosage = cJSON_GetObjectItem(item, "dosage");
        cJSON *enabled = cJSON_GetObjectItem(item, "enabled");

        if (!cJSON_IsNumber(id) ||
            !cJSON_IsString(name) ||
            !cJSON_IsString(dosage) ||
            !cJSON_IsBool(enabled))
        {
            continue;
        }

        if (strlen(name->valuestring) == 0 ||
            strlen(name->valuestring) >= MEDICATION_NAME_MAX_LEN ||
            strlen(dosage->valuestring) >= MEDICATION_DOSAGE_MAX_LEN)
        {
            continue;
        }

        medication_t candidate = {0};

        candidate.id = (uint32_t)id->valueint;
        strcpy(candidate.name, name->valuestring);
        strcpy(candidate.dosage, dosage->valuestring);
        candidate.enabled = cJSON_IsTrue(enabled);

        cJSON *schedule = cJSON_GetObjectItem(item, "schedule");

        if (cJSON_IsArray(schedule))
        {
            if (cJSON_GetArraySize(schedule) != 7)
            {
                continue;
            }

            bool schedule_valid = true;

            for (uint8_t day = 0; day < 7 && schedule_valid; day++)
            {
                cJSON *daily = cJSON_GetArrayItem(schedule, day);

                if (!cJSON_IsArray(daily) ||
                    cJSON_GetArraySize(daily) > MEDICATION_MAX_DAILY_DOSES)
                {
                    schedule_valid = false;
                    break;
                }

                candidate.schedule[day].dose_count =
                    (uint8_t)cJSON_GetArraySize(daily);

                for (uint8_t dose = 0;
                     dose < candidate.schedule[day].dose_count;
                     dose++)
                {

                    cJSON *dose_item = cJSON_GetArrayItem(daily, dose);
                    cJSON *hour = cJSON_GetObjectItem(dose_item, "hour");
                    cJSON *minute = cJSON_GetObjectItem(dose_item, "minute");

                    if (!cJSON_IsObject(dose_item) ||
                        !cJSON_IsNumber(hour) ||
                        !cJSON_IsNumber(minute) ||
                        hour->valueint < 0 || hour->valueint > 23 ||
                        minute->valueint < 0 || minute->valueint > 59)
                    {
                        schedule_valid = false;
                        break;
                    }

                    candidate.schedule[day].doses[dose].hour =
                        (uint8_t)hour->valueint;

                    candidate.schedule[day].doses[dose].minute =
                        (uint8_t)minute->valueint;
                }
            }

            if (!schedule_valid)
            {
                continue;
            }
        }
        else
        {
            /*
             * Backward compatibility with the old JSON format:
             * one hour/minute shared by every selected weekday.
             */
            cJSON *hour = cJSON_GetObjectItem(item, "hour");
            cJSON *minute = cJSON_GetObjectItem(item, "minute");
            cJSON *days_mask = cJSON_GetObjectItem(item, "days_mask");

            if (!cJSON_IsNumber(hour) ||
                !cJSON_IsNumber(minute) ||
                !cJSON_IsNumber(days_mask) ||
                hour->valueint < 0 || hour->valueint > 23 ||
                minute->valueint < 0 || minute->valueint > 59 ||
                days_mask->valueint < 1 || days_mask->valueint > 127)
            {
                continue;
            }

            for (uint8_t day = 0; day < 7; day++)
            {
                if ((days_mask->valueint & (1 << day)) != 0)
                {
                    candidate.schedule[day].dose_count = 1;
                    candidate.schedule[day].doses[0].hour =
                        (uint8_t)hour->valueint;
                    candidate.schedule[day].doses[0].minute =
                        (uint8_t)minute->valueint;
                }
            }
        }

        if (!medication_is_valid(&candidate))
        {
            continue;
        }

        medications[medication_count] = candidate;
        reset_reminder_runtime(medication_count);
        medication_count++;
    }

    cJSON_Delete(root);
    return ESP_OK;
}

static esp_err_t check_reminders_locked(
    const medication_datetime_t *current_time)
{
    if (current_time == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (current_time->day_of_week > 6 ||
        current_time->hour > 23 ||
        current_time->minute > 59 ||
        (current_time->day_number % 7U) != current_time->day_of_week)
    {
        return ESP_ERR_INVALID_ARG;
    }

    uint64_t now =
        ((uint64_t)current_time->day_number * 1440ULL) +
        ((uint64_t)current_time->hour * 60ULL) +
        current_time->minute;

    uint8_t day = current_time->day_of_week;

    for (uint8_t i = 0; i < medication_count; i++)
    {
        medication_t *med = &medications[i];

        if (!med->enabled)
        {
            continue;
        }

        medication_daily_schedule_t *daily = &med->schedule[day];

        for (uint8_t dose = 0; dose < daily->dose_count; dose++)
        {
            uint64_t scheduled_time =
                ((uint64_t)current_time->day_number * 1440ULL) +
                ((uint64_t)daily->doses[dose].hour * 60ULL) +
                daily->doses[dose].minute;

            /* Ignore doses whose scheduled time has not arrived. */
            if (now < scheduled_time)
            {
                continue;
            }

            /*
             * A new weekly occurrence uses a later absolute timestamp.
             * Do not generate the same occurrence more than once.
             */
            if (has_reminder_occurrence[i][day][dose] &&
                scheduled_time <= last_reminder_occurrence[i][day][dose])
            {
                continue;
            }

            last_reminder_occurrence[i][day][dose] = scheduled_time;
            has_reminder_occurrence[i][day][dose] = true;
            reminder_due_absolute_minute[i][day][dose] = scheduled_time;

            uint64_t elapsed = now - scheduled_time;

            if (elapsed >= MEDICATION_GRACE_PERIOD_MINUTES)
            {
                reminder_states[i][day][dose] = REMINDER_MISSED;

                ESP_LOGW(TAG,
                         "Missed dose %u of %s (weekday %u)",
                         (unsigned)(dose + 1),
                         med->name,
                         (unsigned)day);
            }
            else
            {
                reminder_states[i][day][dose] = REMINDER_DUE;

                ESP_LOGI(TAG,
                         "Medication due: %s, dose %u (%02u:%02u)",
                         med->name,
                         (unsigned)(dose + 1),
                         (unsigned)daily->doses[dose].hour,
                         (unsigned)daily->doses[dose].minute);
            }
        }

        /*
         * Also transition any currently due dose to MISSED after its
         * grace period. This handles repeated checks during the same day.
         */
        for (uint8_t dose = 0; dose < daily->dose_count; dose++)
        {
            if (reminder_states[i][day][dose] == REMINDER_DUE &&
                now >= reminder_due_absolute_minute[i][day][dose] &&
                (now - reminder_due_absolute_minute[i][day][dose]) >=
                    MEDICATION_GRACE_PERIOD_MINUTES)
            {

                reminder_states[i][day][dose] = REMINDER_MISSED;

                ESP_LOGW(TAG,
                         "Missed dose %u of %s",
                         (unsigned)(dose + 1),
                         med->name);
            }
        }
    }

    return ESP_OK;
}

static esp_err_t acknowledge_locked(
    uint8_t medication_index,
    uint8_t day_of_week,
    uint8_t dose_index)
{
    if (medication_index >= medication_count)
    {
        return ESP_ERR_NOT_FOUND;
    }

    if (day_of_week > 6 ||
        dose_index >= medications[medication_index].schedule[day_of_week].dose_count)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (reminder_states[medication_index][day_of_week][dose_index] !=
        REMINDER_DUE)
    {
        return ESP_ERR_INVALID_STATE;
    }

    reminder_states[medication_index][day_of_week][dose_index] =
        REMINDER_CONFIRMED;

    ESP_LOGI(TAG,
             "Reminder acknowledged: %s, dose %u",
             medications[medication_index].name,
             (unsigned)(dose_index + 1));

    return ESP_OK;
}

static esp_err_t get_reminder_state_locked(
    uint8_t medication_index,
    uint8_t day_of_week,
    uint8_t dose_index,
    medication_reminder_state_t *state)
{
    if (state == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (medication_index >= medication_count)
    {
        return ESP_ERR_NOT_FOUND;
    }

    if (day_of_week > 6 ||
        dose_index >= medications[medication_index].schedule[day_of_week].dose_count)
    {
        return ESP_ERR_INVALID_ARG;
    }

    *state = reminder_states[medication_index][day_of_week][dose_index];
    return ESP_OK;
}

const char *medication_get_state_name(
    medication_reminder_state_t state)
{
    switch (state)
    {
    case REMINDER_UPCOMING:
        return "UPCOMING";

    case REMINDER_DUE:
        return "DUE";

    case REMINDER_CONFIRMED:
        return "CONFIRMED";

    case REMINDER_MISSED:
        return "MISSED";

    default:
        return "UNKNOWN";
    }
}

/* ==========================================
   PUBLIC API (thread-safe wrappers)
   ========================================== */

esp_err_t medication_add(const medication_t *medication)
{
    med_lock();
    esp_err_t result = add_locked(medication);
    med_unlock();
    return result;
}

esp_err_t medication_update(uint8_t index, const medication_t *medication)
{
    med_lock();
    esp_err_t result = update_locked(index, medication);
    med_unlock();
    return result;
}

esp_err_t medication_delete(uint8_t index)
{
    med_lock();
    esp_err_t result = delete_locked(index);
    med_unlock();
    return result;
}

esp_err_t medication_get(uint8_t index, medication_t *medication)
{
    med_lock();
    esp_err_t result = get_locked(index, medication);
    med_unlock();
    return result;
}

uint8_t medication_get_count(void)
{
    med_lock();
    uint8_t result = get_count_locked();
    med_unlock();
    return result;
}

esp_err_t medication_save(void)
{
    med_lock();
    esp_err_t result = save_locked();
    med_unlock();
    return result;
}

esp_err_t medication_load(void)
{
    med_lock();
    esp_err_t result = load_locked();
    med_unlock();
    return result;
}

esp_err_t medication_check_reminders(
    const medication_datetime_t *current_time)
{
    med_lock();
    esp_err_t result = check_reminders_locked(current_time);
    med_unlock();
    return result;
}

esp_err_t medication_acknowledge(
    uint8_t medication_index,
    uint8_t day_of_week,
    uint8_t dose_index)
{
    med_lock();
    esp_err_t result = acknowledge_locked(medication_index, day_of_week, dose_index);
    med_unlock();
    return result;
}

esp_err_t medication_get_reminder_state(
    uint8_t medication_index,
    uint8_t day_of_week,
    uint8_t dose_index,
    medication_reminder_state_t *state)
{
    med_lock();
    esp_err_t result = get_reminder_state_locked(medication_index, day_of_week, dose_index, state);
    med_unlock();
    return result;
}
