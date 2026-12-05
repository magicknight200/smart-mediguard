#include "display.h"
#include "medication.h"
#include "wifi_time.h"
#include "lcd.h"

#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdbool.h>

#include "esp_log.h"

static const char *TAG = "DISPLAY";

#define MENU_ITEMS_COUNT 4
#define LCD_ROWS 4
#define LCD_ROW_HEIGHT 8

static const char *menu_items[MENU_ITEMS_COUNT] = {
    "Medications",
    "Next Reminder",
    "Settings",
    "About"};

static const char *day_names[] = {
    "Monday", "Tuesday", "Wednesday", "Thursday",
    "Friday", "Saturday", "Sunday"};

static const char *day_short[] = {
    "MON", "TUE", "WED", "THU", "FRI", "SAT", "SUN"};

static int selected_item = 0;
static display_screen_t current_screen = DISPLAY_SCREEN_HOME;

/* ==========================================
   LCD helpers: the screen has 4 text rows
   ========================================== */

static void lcd_row(int row, const char *text)
{
    lcd_draw_text(0, row * LCD_ROW_HEIGHT, text);
}

static void lcd_rowf(int row, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void lcd_rowf(int row, const char *fmt, ...)
{
    char line[32];
    va_list args;

    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);

    lcd_row(row, line);
}

static void lcd_present(void)
{
    esp_err_t err = lcd_refresh();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "LCD refresh failed: %s", esp_err_to_name(err));
    }
}

/* ==========================================
   NEXT DOSE CALCULATION
   ========================================== */

typedef struct
{
    char name[MEDICATION_NAME_MAX_LEN];
    char dosage[MEDICATION_DOSAGE_MAX_LEN];
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
} next_dose_t;

/*
 * Finds the earliest dose strictly after "now", looking from today
 * up to the same weekday of next week (offsets 0..7).
 */
static bool find_next_dose(const medication_datetime_t *now,
                           next_dose_t *result)
{
    uint32_t best_key = UINT32_MAX;
    uint16_t now_minutes =
        (uint16_t)(now->hour * 60U + now->minute);
    uint8_t count = medication_get_count();

    for (uint8_t i = 0; i < count; i++)
    {
        medication_t med;

        if (medication_get(i, &med) != ESP_OK || !med.enabled)
            continue;

        for (uint8_t offset = 0; offset <= 7; offset++)
        {
            uint8_t day = (uint8_t)((now->day_of_week + offset) % 7);
            const medication_daily_schedule_t *daily = &med.schedule[day];

            for (uint8_t dose = 0; dose < daily->dose_count; dose++)
            {
                uint16_t dose_minutes =
                    (uint16_t)(daily->doses[dose].hour * 60U +
                               daily->doses[dose].minute);

                if (offset == 0 && dose_minutes <= now_minutes)
                    continue;

                uint32_t key = (uint32_t)offset * 1440U + dose_minutes;

                if (key < best_key)
                {
                    best_key = key;
                    snprintf(result->name, sizeof(result->name), "%s", med.name);
                    snprintf(result->dosage, sizeof(result->dosage), "%s", med.dosage);
                    result->day = day;
                    result->hour = daily->doses[dose].hour;
                    result->minute = daily->doses[dose].minute;
                }
            }
        }
    }

    return best_key != UINT32_MAX;
}

/* ==========================================
   SCREENS
   ========================================== */

static int med_scroll = 0; /* index of the first row shown */
static int med_cursor = 0; /* selected row: a medication, or ADD NEW after the last one */

#define MED_ROWS (LCD_ROWS - 1) /* rows 1..3 */

static int med_row_count(uint8_t count)
{
    return (int)count + (count < MEDICATION_MAX_COUNT ? 1 : 0); /* + ADD NEW */
}

static void show_medications(bool verbose)
{
    uint8_t count = medication_get_count();
    int rows = med_row_count(count);

    if (verbose)
        ESP_LOGI(TAG, "========== MEDICATIONS ==========");

    /* keep the cursor and scroll offset valid (e.g. a medication was deleted) */
    if (med_cursor > rows - 1)
        med_cursor = rows - 1;
    if (med_cursor < 0)
        med_cursor = 0;
    if (med_cursor < med_scroll)
        med_scroll = med_cursor;
    if (med_cursor >= med_scroll + MED_ROWS)
        med_scroll = med_cursor - MED_ROWS + 1;
    if (med_scroll > rows - MED_ROWS)
        med_scroll = rows - MED_ROWS;
    if (med_scroll < 0)
        med_scroll = 0;

    lcd_clear();
    lcd_rowf(0, "MEDICATIONS %u/%d", (unsigned)count, MEDICATION_MAX_COUNT);

    for (uint8_t i = 0; i < count; i++)
    {
        medication_t med;

        if (medication_get(i, &med) != ESP_OK)
            continue;

        if (verbose)
        {
            ESP_LOGI(TAG, "%s | %s | %s",
                     med.name,
                     med.dosage,
                     med.enabled ? "ACTIVE" : "DISABLED");

            for (uint8_t day = 0; day < 7; day++)
            {
                const medication_daily_schedule_t *schedule = &med.schedule[day];

                for (uint8_t dose = 0; dose < schedule->dose_count; dose++)
                {
                    ESP_LOGI(TAG, "  %s: %02u:%02u",
                             day_names[day],
                             (unsigned)schedule->doses[dose].hour,
                             (unsigned)schedule->doses[dose].minute);
                }
            }
        }

        if ((int)i >= med_scroll && (int)i < med_scroll + MED_ROWS)
        {
            lcd_rowf((int)i - med_scroll + 1, "%s %s %s",
                     (int)i == med_cursor ? ">" : " ",
                     med.name,
                     med.enabled ? med.dosage : "OFF");
        }
    }

    if (verbose && count == 0)
        ESP_LOGI(TAG, "No medications registered.");

    /* the ADD NEW row follows the last medication */
    if (rows > (int)count && (int)count >= med_scroll && (int)count < med_scroll + MED_ROWS)
    {
        lcd_rowf((int)count - med_scroll + 1, "%s ADD NEW",
                 (int)count == med_cursor ? ">" : " ");
    }

    lcd_present();
}

static void show_next_reminder(void)
{
    ESP_LOGI(TAG, "========== NEXT REMINDER ==========");

    lcd_clear();
    lcd_row(0, "NEXT REMINDER");

    if (medication_get_count() == 0)
    {
        ESP_LOGI(TAG, "No medications registered.");
        lcd_row(1, "NONE REGISTERED");
        lcd_present();
        return;
    }

    medication_datetime_t now;

    if (wifi_time_get_datetime(&now) != ESP_OK)
    {
        ESP_LOGW(TAG, "Clock not synchronized yet.");
        lcd_row(1, "CLOCK NOT SYNCED");
        lcd_present();
        return;
    }

    next_dose_t next;

    if (!find_next_dose(&now, &next))
    {
        ESP_LOGI(TAG, "No upcoming dose scheduled.");
        lcd_row(1, "NO UPCOMING DOSE");
        lcd_present();
        return;
    }

    ESP_LOGI(TAG, "Next: %s - %s at %s %02u:%02u",
             next.name, next.dosage,
             day_names[next.day],
             (unsigned)next.hour, (unsigned)next.minute);

    lcd_row(1, next.name);
    lcd_row(2, next.dosage);
    lcd_rowf(3, "%s %02u:%02u",
             day_short[next.day],
             (unsigned)next.hour,
             (unsigned)next.minute);

    lcd_present();
}

static void show_settings(void)
{
    ESP_LOGI(TAG, "========== SETTINGS ==========");
    ESP_LOGI(TAG, "Settings will be implemented next.");

    lcd_clear();
    lcd_row(0, "SETTINGS");
    lcd_row(1, "COMING SOON");
    lcd_present();
}

static int about_page = 0; /* 0 = project, 1 and 2 = team */
#define ABOUT_PAGES 3

static void show_about(void)
{
    ESP_LOGI(TAG, "========== ABOUT %d/%d ==========", about_page + 1, ABOUT_PAGES);

    lcd_clear();

    if (about_page == 0)
    {
        lcd_row(0, "SMART MEDIGUARD");
        lcd_row(1, "MEDICATION REMINDER");
        lcd_row(2, "ESP32-S3");
        lcd_row(3, "UP/DN: TEAM");
    }
    else if (about_page == 1)
    {
        lcd_rowf(0, "DONE BY %d/%d", about_page + 1, ABOUT_PAGES);
        lcd_row(1, "EMNA SIALA");
        lcd_row(2, "SAMAR BARHOUMI");
    }
    else
    {
        lcd_rowf(0, "DONE BY %d/%d", about_page + 1, ABOUT_PAGES);
        lcd_row(1, "AMIN HARZALLAH");
        lcd_row(2, "AZER BEDOUI");
    }

    lcd_present();
}

/* ==========================================
   PUBLIC API
   ========================================== */

esp_err_t display_init(void)
{
    selected_item = 0;
    current_screen = DISPLAY_SCREEN_HOME;

    ESP_LOGI(TAG, "Initializing physical LCD...");

    esp_err_t err = lcd_init();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "LCD init failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Physical LCD initialized");

    return ESP_OK;
}

void display_show_boot_screen(void)
{
    ESP_LOGI(TAG, "==============================");
    ESP_LOGI(TAG, "       SMART MEDIGUARD");
    ESP_LOGI(TAG, "        INITIALIZING");
    ESP_LOGI(TAG, "==============================");

    lcd_clear();
    lcd_row(0, "SMART MEDIGUARD");
    lcd_row(2, "INITIALIZING...");
    lcd_present();
}

void display_show_home_screen(void)
{
    current_screen = DISPLAY_SCREEN_HOME;

    ESP_LOGI(TAG, "========== HOME ==========");
    ESP_LOGI(TAG, "      SMART MEDIGUARD");

    lcd_clear();

    for (int i = 0; i < MENU_ITEMS_COUNT; i++)
    {
        ESP_LOGI(TAG, "%s %s",
                 i == selected_item ? ">" : " ",
                 menu_items[i]);

        lcd_rowf(i, "%s %s",
                 i == selected_item ? ">" : " ",
                 menu_items[i]);
    }

    lcd_present();
}

void display_menu_move(int direction)
{
    if (current_screen == DISPLAY_SCREEN_ABOUT)
    {
        about_page = (about_page + (direction > 0 ? 1 : ABOUT_PAGES - 1)) % ABOUT_PAGES;
        show_about();
        return;
    }
    if (current_screen == DISPLAY_SCREEN_MEDICATIONS)
    {
        med_cursor += (direction > 0) - (direction < 0);
        show_medications(false); /* clamps the cursor, scrolls and redraws */
        return;
    }

    if (current_screen != DISPLAY_SCREEN_HOME)
        return;

    if (direction > 0)
        selected_item = (selected_item + 1) % MENU_ITEMS_COUNT;
    else if (direction < 0)
        selected_item =
            (selected_item - 1 + MENU_ITEMS_COUNT) % MENU_ITEMS_COUNT;

    display_show_home_screen();
}

void display_menu_select(void)
{
    if (current_screen != DISPLAY_SCREEN_HOME)
        return;

    switch (selected_item)
    {
    case 0:
        current_screen = DISPLAY_SCREEN_MEDICATIONS;
        med_scroll = 0;
        med_cursor = 0;
        break;
    case 1:
        current_screen = DISPLAY_SCREEN_NEXT_REMINDER;
        break;
    case 2:
        current_screen = DISPLAY_SCREEN_SETTINGS;
        break;
    case 3:
        current_screen = DISPLAY_SCREEN_ABOUT;
        about_page = 0;
        break;
    default:
        return;
    }

    display_show_selected_screen();
}

void display_show_selected_screen(void)
{
    switch (current_screen)
    {
    case DISPLAY_SCREEN_MEDICATIONS:
        show_medications(true);
        break;

    case DISPLAY_SCREEN_NEXT_REMINDER:
        show_next_reminder();
        break;

    case DISPLAY_SCREEN_SETTINGS:
        show_settings();
        break;

    case DISPLAY_SCREEN_ABOUT:
        show_about();
        break;

    default:
        display_show_home_screen();
        break;
    }
}

void display_go_home(void)
{
    selected_item = 0;
    current_screen = DISPLAY_SCREEN_HOME;
    display_show_home_screen();
}

void display_go_back(void)
{
    display_go_home();
}

void display_show_reminder_alert(const char *name, const char *dosage,
                                 uint8_t hour, uint8_t minute)
{
    ESP_LOGI(TAG, "REMINDER: take %s (%s) scheduled %02u:%02u",
             name, dosage, (unsigned)hour, (unsigned)minute);

    lcd_clear();
    lcd_row(0, "TAKE NOW!");
    lcd_row(1, name);
    lcd_rowf(2, "%s  %02u:%02u", dosage, (unsigned)hour, (unsigned)minute);
    lcd_row(3, "PRESS CENTER");
    lcd_present();
}

void display_show_notice(const char *line1, const char *line2)
{
    lcd_clear();
    lcd_row(1, line1);
    lcd_row(2, line2);
    lcd_present();
}

display_screen_t display_get_screen(void)
{
    return current_screen;
}

int display_med_cursor(void)
{
    return med_cursor;
}

void display_med_refresh(void)
{
    show_medications(false);
}

void display_show_idle_screen(bool wifi_ok, bool has_temp, int temp_tenths)
{
    medication_datetime_t now;
    bool clock_ok = (wifi_time_get_datetime(&now) == ESP_OK) && now.day_of_week < 7;

    lcd_clear();

    if (clock_ok)
    {
        lcd_rowf(0, "%s %02u:%02u  %s",
                 day_short[now.day_of_week],
                 (unsigned)now.hour,
                 (unsigned)now.minute,
                 wifi_ok ? "WIFI:ON" : "WIFI:--");
    }
    else
    {
        lcd_rowf(0, "--:--      %s", wifi_ok ? "WIFI:ON" : "WIFI:--");
    }

    if (has_temp)
    {
        int a = temp_tenths < 0 ? -temp_tenths : temp_tenths;
        lcd_rowf(1, "TEMP %s%d.%d C", temp_tenths < 0 ? "-" : "", a / 10, a % 10);
    }
    else
    {
        lcd_row(1, "TEMP --");
    }

    if (!clock_ok)
    {
        lcd_row(2, "CLOCK NOT SYNCED");
    }
    else
    {
        next_dose_t next;

        if (medication_get_count() > 0 && find_next_dose(&now, &next))
        {
            lcd_rowf(2, "NEXT: %s", next.name);
            lcd_rowf(3, "%s %02u:%02u %s",
                     day_short[next.day],
                     (unsigned)next.hour,
                     (unsigned)next.minute,
                     next.dosage);
        }
        else
        {
            lcd_row(2, "NO UPCOMING DOSE");
        }
    }

    lcd_present();
}

void display_show_settings_screen(int volume_pct, int contrast_pct)
{
    ESP_LOGI(TAG, "SETTINGS: volume=%d%% contrast=%d%%", volume_pct, contrast_pct);

    lcd_clear();
    lcd_row(0, "SETTINGS");
    lcd_rowf(1, "POT1 VOLUME %3d%%", volume_pct);
    lcd_rowf(2, "POT2 CONTRAST %3d%%", contrast_pct);
    lcd_row(3, "OK:TEST LEFT:BACK");
    lcd_present();
}

void display_show_fall_alert(int seconds_left)
{
    if (seconds_left < 0)
        seconds_left = 0;

    lcd_clear();
    lcd_row(0, "FALL DETECTED?");
    lcd_row(1, "ARE YOU OK?");
    lcd_row(2, "PRESS OK TO CANCEL");
    lcd_rowf(3, "ALERT IN %d S", seconds_left);
    lcd_present();
}
