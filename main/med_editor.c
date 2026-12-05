#include "med_editor.h"

#include "lcd.h"
#include "medication.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

static const char *TAG = "MED_EDIT";

#define NAME_CAP 20 /* longest custom name typed with the joystick */
#define LIST_ROWS 3 /* LCD rows available under the title */
#define MAX_DOSAGE_OPTS 14
#define DOSAGE_TEXT_LEN MEDICATION_DOSAGE_MAX_LEN

typedef enum
{
    STEP_ACTIONS,
    STEP_CONFIRM_DELETE,
    STEP_NAME_PRESET,
    STEP_NAME_CUSTOM,
    STEP_DOSAGE,
    STEP_DAYS,
    STEP_DOSES,
    STEP_TIME,
    STEP_SUMMARY
} step_t;

static const char *const day_names[7] = {
    "MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY", "SATURDAY", "SUNDAY"};

static const char day_letters[7] = {'M', 'T', 'W', 'T', 'F', 'S', 'S'};

static const char *const name_presets[] = {
    "VITAMIN D", "ASPIRIN", "PARACETAMOL", "IBUPROFEN", "METFORMIN",
    "INSULIN", "OMEGA 3", "CALCIUM", "VITAMIN C"};
#define N_PRESETS ((int)(sizeof(name_presets) / sizeof(name_presets[0])))

static const char *const std_dosages[] = {
    "1/2 TABLET", "1 TABLET", "2 TABLETS", "3 TABLETS",
    "1 CAPSULE", "2 CAPSULES", "5 ML", "10 ML", "1 INJECTION"};
#define N_STD_DOSAGES ((int)(sizeof(std_dosages) / sizeof(std_dosages[0])))

/* Characters of the custom-name entry; one more position after them means END. */
static const char name_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ";
#define N_NAME_CHARS ((int)(sizeof(name_chars) - 1))
#define NAME_END_INDEX N_NAME_CHARS

static const medication_dose_t default_times[MEDICATION_MAX_DAILY_DOSES] = {
    {8, 0}, {14, 0}, {20, 0}};

typedef struct
{
    bool active;
    bool is_new;
    uint32_t id; /* id of the medication being edited (index is looked up again when saving) */
    bool enabled;

    char name[MEDICATION_NAME_MAX_LEN];
    char dosage[DOSAGE_TEXT_LEN];
    bool days[7];
    int dose_count;
    medication_dose_t times[MEDICATION_MAX_DAILY_DOSES];

    char dosage_opts[MAX_DOSAGE_OPTS][DOSAGE_TEXT_LEN];
    int n_dosage_opts;

    step_t step;
    int cursor;
    int scroll;
    int char_idx;
    int time_idx;
    int time_field; /* 0 = hour, 1 = minute */
    const char *error;

    char result_title[22];
    char result_detail[MEDICATION_NAME_MAX_LEN];
} editor_t;

static editor_t ed;

/* ==========================================
   LCD helpers
   ========================================== */

static void row(int r, const char *text)
{
    lcd_draw_text(0, r * 8, text);
}

static void rowf(int r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void rowf(int r, const char *fmt, ...)
{
    char line[40];
    va_list args;

    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);

    row(r, line);
}

static void present(void)
{
    esp_err_t err = lcd_refresh();

    if (err != ESP_OK)
        ESP_LOGE(TAG, "LCD refresh failed: %s", esp_err_to_name(err));
}

typedef void (*item_text_fn)(int index, char *out, size_t out_size);

/* Title + a window of LIST_ROWS items, the cursor row marked with '>'. */
static void draw_list(const char *title, int count, item_text_fn text_of)
{
    if (ed.cursor < ed.scroll)
        ed.scroll = ed.cursor;
    if (ed.cursor >= ed.scroll + LIST_ROWS)
        ed.scroll = ed.cursor - LIST_ROWS + 1;
    if (ed.scroll < 0)
        ed.scroll = 0;

    lcd_clear();
    row(0, title);

    for (int r = 0; r < LIST_ROWS; r++)
    {
        int idx = ed.scroll + r;

        if (idx >= count)
            break;

        char text[28];
        text_of(idx, text, sizeof(text));
        rowf(r + 1, "%s %s", idx == ed.cursor ? ">" : " ", text);
    }

    present();
}

/* ==========================================
   Item texts for the lists
   ========================================== */

static void action_text(int index, char *out, size_t size)
{
    switch (index)
    {
    case 0:
        snprintf(out, size, "EDIT");
        break;
    case 1:
        snprintf(out, size, "%s", ed.enabled ? "DISABLE" : "ENABLE");
        break;
    default:
        snprintf(out, size, "DELETE");
        break;
    }
}

static int preset_offset(void)
{
    return ed.is_new ? 0 : 1; /* edit mode has a "KEEP NAME" entry first */
}

static int preset_count(void)
{
    return preset_offset() + N_PRESETS + 1; /* + CUSTOM NAME */
}

static void preset_text(int index, char *out, size_t size)
{
    int k = index - preset_offset();

    if (k < 0)
        snprintf(out, size, "KEEP NAME");
    else if (k < N_PRESETS)
        snprintf(out, size, "%s", name_presets[k]);
    else
        snprintf(out, size, "CUSTOM NAME");
}

static void dosage_text(int index, char *out, size_t size)
{
    snprintf(out, size, "%s", ed.dosage_opts[index]);
}

static void days_text(int index, char *out, size_t size)
{
    if (index < 7)
        snprintf(out, size, "%-9s %s", day_names[index], ed.days[index] ? "ON" : "OFF");
    else
        snprintf(out, size, "NEXT STEP");
}

/* ==========================================
   Draft helpers
   ========================================== */

static int minutes_of(int k)
{
    return ed.times[k].hour * 60 + ed.times[k].minute;
}

/* Make dose k later than dose k-1 (one hour after it, capped at 23:59). */
static void push_after_previous(int k)
{
    if (k <= 0 || minutes_of(k) > minutes_of(k - 1))
        return;

    int m = minutes_of(k - 1) + 60;

    if (m > 23 * 60 + 59)
        m = 23 * 60 + 59;

    ed.times[k].hour = (uint8_t)(m / 60);
    ed.times[k].minute = (uint8_t)(m % 60);
}

static bool equals_ignore_case(const char *a, const char *b)
{
    while (*a && *b)
    {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b))
            return false;
        a++;
        b++;
    }

    return *a == *b;
}

/* The dose list: the standard choices, plus the current text first when it is not one of them. */
static void build_dosage_options(const char *current)
{
    ed.n_dosage_opts = 0;
    int selected = -1;
    bool add_current = (current[0] != '\0');

    for (int i = 0; i < N_STD_DOSAGES; i++)
    {
        if (equals_ignore_case(current, std_dosages[i]))
            add_current = false;
    }

    if (add_current)
    {
        snprintf(ed.dosage_opts[0], DOSAGE_TEXT_LEN, "%s", current);
        ed.n_dosage_opts = 1;
        selected = 0;
    }

    for (int i = 0; i < N_STD_DOSAGES && ed.n_dosage_opts < MAX_DOSAGE_OPTS; i++)
    {
        snprintf(ed.dosage_opts[ed.n_dosage_opts], DOSAGE_TEXT_LEN, "%s", std_dosages[i]);

        if (selected < 0 && equals_ignore_case(current, std_dosages[i]))
            selected = ed.n_dosage_opts;

        ed.n_dosage_opts++;
    }

    ed.cursor = selected < 0 ? 0 : selected;
    ed.scroll = 0;
}

static int active_day_count(void)
{
    int n = 0;

    for (int d = 0; d < 7; d++)
    {
        if (ed.days[d])
            n++;
    }

    return n;
}

/* Index of the medication with the given id, or -1 (indexes can shift if another task changes the list). */
static int find_index_by_id(uint32_t id)
{
    uint8_t count = medication_get_count();

    for (uint8_t i = 0; i < count; i++)
    {
        medication_t m;

        if (medication_get(i, &m) == ESP_OK && m.id == id)
            return i;
    }

    return -1;
}

static uint32_t next_free_id(void)
{
    uint32_t max_id = 0;
    uint8_t count = medication_get_count();

    for (uint8_t i = 0; i < count; i++)
    {
        medication_t m;

        if (medication_get(i, &m) == ESP_OK && m.id > max_id)
            max_id = m.id;
    }

    return max_id + 1;
}

/* ==========================================
   Drawing of each step
   ========================================== */

static void redraw(void)
{
    switch (ed.step)
    {
    case STEP_ACTIONS:
        draw_list(ed.name, 3, action_text);
        break;

    case STEP_CONFIRM_DELETE:
        lcd_clear();
        row(0, "DELETE THIS MEDICINE?");
        row(1, ed.name);
        row(3, "OK:YES  LEFT:NO");
        present();
        break;

    case STEP_NAME_PRESET:
        draw_list("MEDICINE NAME", preset_count(), preset_text);
        break;

    case STEP_NAME_CUSTOM:
    {
        bool at_end = (ed.char_idx == NAME_END_INDEX);

        lcd_clear();
        rowf(0, "TYPE NAME %d/%d", (int)strlen(ed.name), NAME_CAP);
        rowf(1, "%s_", ed.name);

        if (ed.error != NULL)
            row(2, ed.error);
        else if (at_end)
            row(2, "CHAR: END");
        else if (name_chars[ed.char_idx] == ' ')
            row(2, "CHAR: SPACE");
        else
            rowf(2, "CHAR: %c", name_chars[ed.char_idx]);

        row(3, at_end ? "OK:SAVE NAME LEFT:DEL" : "OK:ADD  LEFT:DEL");
        present();
        break;
    }

    case STEP_DOSAGE:
        draw_list("DOSE", ed.n_dosage_opts, dosage_text);
        break;

    case STEP_DAYS:
        draw_list(ed.error != NULL ? ed.error : "DAYS", 8, days_text);
        break;

    case STEP_DOSES:
        lcd_clear();
        row(0, "DOSES PER DAY");
        rowf(1, "%d", ed.dose_count);
        row(3, "UP/DN:+-  OK:NEXT");
        present();
        break;

    case STEP_TIME:
        lcd_clear();
        rowf(0, "DOSE %d OF %d", ed.time_idx + 1, ed.dose_count);
        rowf(1, "%02u:%02u", (unsigned)ed.times[ed.time_idx].hour, (unsigned)ed.times[ed.time_idx].minute);
        row(2, ed.time_field == 0 ? "SET HOUR" : "SET MINUTE");
        row(3, ed.error != NULL ? ed.error : "UP/DN:+-  OK:NEXT");
        present();
        break;

    case STEP_SUMMARY:
    {
        char days[8];
        char times[32];
        size_t used = 0;

        for (int d = 0; d < 7; d++)
            days[d] = ed.days[d] ? day_letters[d] : '-';
        days[7] = '\0';

        times[0] = '\0';
        for (int k = 0; k < ed.dose_count; k++)
        {
            int n = snprintf(times + used, sizeof(times) - used, "%s%02u:%02u",
                             k > 0 ? " " : "",
                             (unsigned)ed.times[k].hour, (unsigned)ed.times[k].minute);

            if (n < 0 || (size_t)n >= sizeof(times) - used)
                break;

            used += (size_t)n;
        }

        lcd_clear();
        row(0, "SAVE? OK:YES LEFT:NO");
        row(1, ed.name);
        rowf(2, "%s %s", days, ed.dosage);
        row(3, times);
        present();
        break;
    }
    }
}

static void go_step(step_t step)
{
    ed.step = step;
    ed.error = NULL;
    ed.cursor = 0;
    ed.scroll = 0;

    switch (step)
    {
    case STEP_NAME_CUSTOM:
        ed.char_idx = 0;
        break;

    case STEP_DOSAGE:
        build_dosage_options(ed.dosage);
        break;

    case STEP_TIME:
        ed.time_field = 0;
        break;

    default:
        break;
    }

    redraw();
}

/* ==========================================
   Saving and result reporting
   ========================================== */

static med_editor_status_t finish(bool ok, const char *title, const char *detail)
{
    snprintf(ed.result_title, sizeof(ed.result_title), "%s", title);
    snprintf(ed.result_detail, sizeof(ed.result_detail), "%s", detail);
    ed.active = false;

    return ok ? MED_EDITOR_DONE_OK : MED_EDITOR_DONE_ERROR;
}

static med_editor_status_t commit_draft(void)
{
    medication_t med;
    memset(&med, 0, sizeof(med));

    snprintf(med.name, sizeof(med.name), "%s", ed.name);
    snprintf(med.dosage, sizeof(med.dosage), "%s", ed.dosage);

    for (int d = 0; d < 7; d++)
    {
        if (!ed.days[d])
            continue;

        med.schedule[d].dose_count = (uint8_t)ed.dose_count;

        for (int k = 0; k < ed.dose_count; k++)
            med.schedule[d].doses[k] = ed.times[k];
    }

    esp_err_t err;

    if (ed.is_new)
    {
        med.id = next_free_id();
        med.enabled = true;
        err = medication_add(&med);
    }
    else
    {
        int index = find_index_by_id(ed.id);

        if (index < 0)
        {
            ESP_LOGW(TAG, "Medication id %lu no longer exists", (unsigned long)ed.id);
            return finish(false, "NOT FOUND", ed.name);
        }

        medication_t current;

        med.id = ed.id;
        med.enabled = (medication_get((uint8_t)index, &current) == ESP_OK) ? current.enabled : ed.enabled;
        err = medication_update((uint8_t)index, &med);
    }

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not %s medication: %s", ed.is_new ? "add" : "update", esp_err_to_name(err));
        return finish(false, err == ESP_ERR_NO_MEM ? "LIST FULL" : "INVALID DATA", ed.name);
    }

    err = medication_save();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Flash save failed: %s", esp_err_to_name(err));
        return finish(false, "FLASH SAVE FAILED", ed.name);
    }

    ESP_LOGI(TAG, "Medication %s: %s (%s)", ed.is_new ? "added" : "updated", med.name, med.dosage);
    return finish(true, "SAVED", med.name);
}

static med_editor_status_t toggle_enabled(void)
{
    int index = find_index_by_id(ed.id);
    medication_t med;

    if (index < 0 || medication_get((uint8_t)index, &med) != ESP_OK)
        return finish(false, "NOT FOUND", ed.name);

    med.enabled = !med.enabled;

    esp_err_t err = medication_update((uint8_t)index, &med);

    if (err == ESP_OK)
        err = medication_save();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Enable/disable failed: %s", esp_err_to_name(err));
        return finish(false, "SAVE FAILED", med.name);
    }

    ESP_LOGI(TAG, "Medication %s: %s", med.enabled ? "enabled" : "disabled", med.name);
    return finish(true, med.enabled ? "ENABLED" : "DISABLED", med.name);
}

static med_editor_status_t delete_medication(void)
{
    int index = find_index_by_id(ed.id);

    if (index < 0)
        return finish(false, "NOT FOUND", ed.name);

    esp_err_t err = medication_delete((uint8_t)index); /* saves to flash by itself */

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Delete failed: %s", esp_err_to_name(err));
        return finish(false, "DELETE FAILED", ed.name);
    }

    ESP_LOGI(TAG, "Medication deleted: %s", ed.name);
    return finish(true, "DELETED", ed.name);
}

/* ==========================================
   Public API
   ========================================== */

static void reset_draft(void)
{
    memset(&ed, 0, sizeof(ed));
    ed.active = true;
    ed.dose_count = 1;
    memcpy(ed.times, default_times, sizeof(ed.times));
}

bool med_editor_open_new(void)
{
    if (medication_get_count() >= MEDICATION_MAX_COUNT)
        return false;

    reset_draft();
    ed.is_new = true;
    ed.enabled = true;
    snprintf(ed.dosage, sizeof(ed.dosage), "%s", "1 TABLET");

    for (int d = 0; d < 7; d++)
        ed.days[d] = true;

    ESP_LOGI(TAG, "Add new medication");
    go_step(STEP_NAME_PRESET);
    return true;
}

bool med_editor_open_existing(uint8_t index)
{
    medication_t med;

    if (medication_get(index, &med) != ESP_OK)
        return false;

    reset_draft();
    ed.is_new = false;
    ed.id = med.id;
    ed.enabled = med.enabled;
    snprintf(ed.name, sizeof(ed.name), "%s", med.name);
    snprintf(ed.dosage, sizeof(ed.dosage), "%s", med.dosage);

    /*
     * The editor uses one list of times for all selected days. If the medication
     * has different times on different days, the first active day is used as
     * the template and saving applies it to every selected day.
     */
    bool template_found = false;

    for (int d = 0; d < 7; d++)
    {
        const medication_daily_schedule_t *daily = &med.schedule[d];

        if (daily->dose_count == 0)
            continue;

        ed.days[d] = true;

        if (!template_found)
        {
            template_found = true;
            ed.dose_count = daily->dose_count;

            for (int k = 0; k < daily->dose_count && k < MEDICATION_MAX_DAILY_DOSES; k++)
                ed.times[k] = daily->doses[k];
        }
        else if (daily->dose_count != ed.dose_count ||
                 memcmp(daily->doses, ed.times, sizeof(medication_dose_t) * (size_t)ed.dose_count) != 0)
        {
            ESP_LOGW(TAG, "%s has different times on different days: editing will use one list of times",
                     med.name);
        }
    }

    ESP_LOGI(TAG, "Open medication: %s", med.name);
    go_step(STEP_ACTIONS);
    return true;
}

void med_editor_abort(void)
{
    ed.active = false;
}

bool med_editor_is_active(void)
{
    return ed.active;
}

const char *med_editor_result_title(void)
{
    return ed.result_title;
}

const char *med_editor_result_detail(void)
{
    return ed.result_detail;
}

static int clamp_int(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static int wrap_int(int v, int lo, int hi)
{
    if (v < lo)
        return hi;
    if (v > hi)
        return lo;
    return v;
}

static int direction_of(input_event_t event)
{
    return event == INPUT_EVENT_UP ? 1 : (event == INPUT_EVENT_DOWN ? -1 : 0);
}

/* Move the list cursor: UP = previous row, DOWN = next row. */
static void move_cursor(input_event_t event, int count)
{
    if (event == INPUT_EVENT_UP)
        ed.cursor = clamp_int(ed.cursor - 1, 0, count - 1);
    else if (event == INPUT_EVENT_DOWN)
        ed.cursor = clamp_int(ed.cursor + 1, 0, count - 1);
}

med_editor_status_t med_editor_handle(input_event_t event)
{
    if (!ed.active)
        return MED_EDITOR_CLOSED;

    switch (ed.step)
    {
    case STEP_ACTIONS:
        if (event == INPUT_EVENT_BACK)
        {
            ed.active = false;
            return MED_EDITOR_CLOSED;
        }

        if (event == INPUT_EVENT_SELECT)
        {
            if (ed.cursor == 0)
                go_step(STEP_NAME_PRESET);
            else if (ed.cursor == 1)
                return toggle_enabled();
            else
                go_step(STEP_CONFIRM_DELETE);

            return MED_EDITOR_RUNNING;
        }

        move_cursor(event, 3);
        redraw();
        break;

    case STEP_CONFIRM_DELETE:
        if (event == INPUT_EVENT_SELECT)
            return delete_medication();

        if (event == INPUT_EVENT_BACK)
            go_step(STEP_ACTIONS);
        break;

    case STEP_NAME_PRESET:
        if (event == INPUT_EVENT_BACK)
        {
            if (ed.is_new)
            {
                ed.active = false;
                return MED_EDITOR_CLOSED;
            }

            go_step(STEP_ACTIONS);
            break;
        }

        if (event == INPUT_EVENT_SELECT)
        {
            int k = ed.cursor - preset_offset();

            if (k < 0) /* KEEP NAME */
            {
                go_step(STEP_DOSAGE);
            }
            else if (k < N_PRESETS)
            {
                snprintf(ed.name, sizeof(ed.name), "%s", name_presets[k]);
                go_step(STEP_DOSAGE);
            }
            else /* CUSTOM NAME */
            {
                if (ed.is_new)
                    ed.name[0] = '\0';

                go_step(STEP_NAME_CUSTOM);
            }

            break;
        }

        move_cursor(event, preset_count());
        redraw();
        break;

    case STEP_NAME_CUSTOM:
    {
        size_t len = strlen(ed.name);
        ed.error = NULL;

        if (event == INPUT_EVENT_UP)
            ed.char_idx = wrap_int(ed.char_idx + 1, 0, NAME_END_INDEX);
        else if (event == INPUT_EVENT_DOWN)
            ed.char_idx = wrap_int(ed.char_idx - 1, 0, NAME_END_INDEX);
        else if (event == INPUT_EVENT_BACK)
        {
            if (len > 0)
            {
                ed.name[len - 1] = '\0';
            }
            else
            {
                go_step(STEP_NAME_PRESET);
                break;
            }
        }
        else if (event == INPUT_EVENT_SELECT)
        {
            if (ed.char_idx == NAME_END_INDEX)
            {
                while (len > 0 && ed.name[len - 1] == ' ')
                    ed.name[--len] = '\0';

                if (len == 0)
                    ed.error = "NAME IS EMPTY";
                else
                {
                    go_step(STEP_DOSAGE);
                    break;
                }
            }
            else if (len < NAME_CAP)
            {
                ed.name[len] = name_chars[ed.char_idx];
                ed.name[len + 1] = '\0';
            }
            else
            {
                ed.error = "NAME IS FULL";
            }
        }

        redraw();
        break;
    }

    case STEP_DOSAGE:
        if (event == INPUT_EVENT_BACK)
        {
            go_step(STEP_NAME_PRESET);
            break;
        }

        if (event == INPUT_EVENT_SELECT)
        {
            snprintf(ed.dosage, sizeof(ed.dosage), "%s", ed.dosage_opts[ed.cursor]);
            go_step(STEP_DAYS);
            break;
        }

        move_cursor(event, ed.n_dosage_opts);
        redraw();
        break;

    case STEP_DAYS:
        ed.error = NULL;

        if (event == INPUT_EVENT_BACK)
        {
            go_step(STEP_DOSAGE);
            break;
        }

        if (event == INPUT_EVENT_SELECT)
        {
            if (ed.cursor < 7)
            {
                ed.days[ed.cursor] = !ed.days[ed.cursor];
            }
            else if (active_day_count() == 0)
            {
                ed.error = "PICK AT LEAST 1 DAY";
            }
            else
            {
                go_step(STEP_DOSES);
                break;
            }
        }
        else
        {
            move_cursor(event, 8);
        }

        redraw();
        break;

    case STEP_DOSES:
        if (event == INPUT_EVENT_BACK)
        {
            go_step(STEP_DAYS);
            break;
        }

        if (event == INPUT_EVENT_SELECT)
        {
            ed.time_idx = 0;
            go_step(STEP_TIME);
            break;
        }

        ed.dose_count = clamp_int(ed.dose_count + direction_of(event), 1, MEDICATION_MAX_DAILY_DOSES);
        redraw();
        break;

    case STEP_TIME:
    {
        ed.error = NULL;
        medication_dose_t *t = &ed.times[ed.time_idx];

        if (event == INPUT_EVENT_UP || event == INPUT_EVENT_DOWN)
        {
            int dir = direction_of(event);

            if (ed.time_field == 0)
                t->hour = (uint8_t)wrap_int(t->hour + dir, 0, 23);
            else
                t->minute = (uint8_t)wrap_int(t->minute + dir, 0, 59);
        }
        else if (event == INPUT_EVENT_SELECT)
        {
            if (ed.time_field == 0)
            {
                ed.time_field = 1;
            }
            else if (ed.time_idx > 0 && minutes_of(ed.time_idx) <= minutes_of(ed.time_idx - 1))
            {
                ed.error = "TIME MUST BE LATER";
            }
            else if (ed.time_idx + 1 < ed.dose_count)
            {
                ed.time_idx++;
                push_after_previous(ed.time_idx);
                ed.time_field = 0;
            }
            else
            {
                go_step(STEP_SUMMARY);
                break;
            }
        }
        else if (event == INPUT_EVENT_BACK)
        {
            if (ed.time_field == 1)
            {
                ed.time_field = 0;
            }
            else if (ed.time_idx > 0)
            {
                ed.time_idx--;
                ed.time_field = 1;
            }
            else
            {
                go_step(STEP_DOSES);
                break;
            }
        }

        redraw();
        break;
    }

    case STEP_SUMMARY:
        if (event == INPUT_EVENT_SELECT)
            return commit_draft();

        if (event == INPUT_EVENT_BACK)
        {
            ed.time_idx = ed.dose_count - 1;
            go_step(STEP_TIME);
            ed.time_field = 1;
            redraw();
        }
        break;
    }

    return ed.active ? MED_EDITOR_RUNNING : MED_EDITOR_CLOSED;
}
