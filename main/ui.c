#include "ui.h"

#include "alert.h"
#include "display.h"
#include "input.h"
#include "lcd.h"
#include "med_editor.h"
#include "medication.h"
#include "sensors.h"
#include "wifi_time.h"

#include <stdbool.h>
#include <stdlib.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "UI";

#define LOOP_MS 50
#define POLL_MS 500
#define ALERT_FREQ_HZ 2000
#define CONFIRM_NOTICE_MS 2000
#define MISSED_NOTICE_MS 4000

#define EDITOR_TIMEOUT_MS 60000 /* no input in the medication editor -> discard and leave */
#define IDLE_TIMEOUT_MS 15000   /* no input for this long -> idle screen */
#define IDLE_REFRESH_MS 1000    /* idle screen redraw period */
#define TEMP_REFRESH_MS 2000    /* temperature read period on idle screen */

/* LCD contrast range used by the CONTRAST pot (controller range is 0..63) */
#define CONTRAST_MIN 0x08
#define CONTRAST_MAX 0x2F

typedef enum
{
    UI_MODE_MENU,
    UI_MODE_ALERT,
    UI_MODE_NOTICE,
    UI_MODE_IDLE,
    UI_MODE_SETTINGS,
    UI_MODE_FALL,
    UI_MODE_EDITOR
} ui_mode_t;

static QueueHandle_t input_queue;

static ui_mode_t mode = UI_MODE_MENU;
static TickType_t mode_since;
static uint32_t notice_ms;
static TickType_t last_input;

/* Fall verification */
#define FALL_TIMEOUT_MAX_S 120
#define FALL_RESULT_NOTICE_MS 4000
static volatile int fall_pending_s = 0; /* written by any task, read by the UI task */
static ui_fall_callback_t fall_callback = NULL;
static int fall_timeout_s;
static int fall_shown_s;

/* Settings (RAM only for now) */
static int volume_pct = 70;
static int contrast_pct = 38; /* about the 0x17 value used at start-up */
static bool settings_dirty = false;
static int pot_base[2];
static bool pot_active[2];

/* Idle screen cache */
static TickType_t idle_last_draw;
static TickType_t temp_last_read;
static bool temp_valid = false;
static int temp_tenths = 0;

/* The dose currently being alerted */
static uint8_t due_med, due_day, due_dose;

/* Avoid re-driving the hardware every 50 ms */
static bool tone_state = false;
static alert_color_t led_state = ALERT_LED_OFF;

static uint32_t ms_since(TickType_t t)
{
    return (uint32_t)(xTaskGetTickCount() - t) * portTICK_PERIOD_MS;
}

static void hardware_quiet(void)
{
    tone_state = false;
    led_state = ALERT_LED_OFF;
    alert_tone_off();
    alert_led_set(ALERT_LED_OFF);
}

static void leave_to_menu(void)
{
    hardware_quiet();
    last_input = xTaskGetTickCount();
    mode = UI_MODE_MENU;
    display_show_selected_screen(); /* redraws the current menu screen */
}

static bool wifi_connected(void)
{
    wifi_ap_record_t ap;
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
}

static uint8_t contrast_from_percent(int pct)
{
    return (uint8_t)(CONTRAST_MIN + (pct * (CONTRAST_MAX - CONTRAST_MIN)) / 100);
}

/* ---------- settings persistence (own NVS namespace) ---------- */

#define SETTINGS_NAMESPACE "ui_cfg"

static void settings_load(void)
{
    nvs_handle_t h;

    if (nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &h) != ESP_OK)
        return; /* first boot or NVS not ready: keep the defaults */

    int8_t v;

    if (nvs_get_i8(h, "volume", &v) == ESP_OK && v >= 0 && v <= 100)
        volume_pct = v;

    if (nvs_get_i8(h, "contrast", &v) == ESP_OK && v >= 0 && v <= 100)
        contrast_pct = v;

    nvs_close(h);
    ESP_LOGI(TAG, "Settings loaded: volume=%d%% contrast=%d%%", volume_pct, contrast_pct);
}

static void settings_save_if_dirty(void)
{
    if (!settings_dirty)
        return;

    nvs_handle_t h;

    if (nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK)
    {
        ESP_LOGW(TAG, "Could not open NVS to save settings");
        return;
    }

    esp_err_t err = nvs_set_i8(h, "volume", (int8_t)volume_pct);

    if (err == ESP_OK)
        err = nvs_set_i8(h, "contrast", (int8_t)contrast_pct);

    if (err == ESP_OK)
        err = nvs_commit(h);

    nvs_close(h);

    if (err == ESP_OK)
    {
        settings_dirty = false;
        ESP_LOGI(TAG, "Settings saved");
    }
    else
    {
        ESP_LOGW(TAG, "Saving settings failed: %s", esp_err_to_name(err));
    }
}

/* ---------- idle screen ---------- */

static void idle_draw(void)
{
    if (ms_since(temp_last_read) >= TEMP_REFRESH_MS)
    {
        temp_last_read = xTaskGetTickCount();
        temp_valid = (sensors_read_temperature(&temp_tenths) == ESP_OK);
    }

    idle_last_draw = xTaskGetTickCount();
    display_show_idle_screen(wifi_connected(), temp_valid, temp_tenths);
}

static void enter_idle(void)
{
    ESP_LOGI(TAG, "Idle screen");
    mode = UI_MODE_IDLE;
    temp_last_read = xTaskGetTickCount() - pdMS_TO_TICKS(TEMP_REFRESH_MS);
    idle_draw();
}

/* ---------- settings screen ---------- */

static void enter_settings(void)
{
    pot_base[0] = sensors_read_pot_percent(0);
    pot_base[1] = sensors_read_pot_percent(1);
    pot_active[0] = false;
    pot_active[1] = false;

    mode = UI_MODE_SETTINGS;
    display_show_settings_screen(volume_pct, contrast_pct);
}

/* A pot only takes control once it has been moved, so entering the screen
   does not make the stored values jump to wherever the knobs happen to be. */
static void settings_poll(void)
{
    bool changed = false;

    for (int i = 0; i < 2; i++)
    {
        int p = sensors_read_pot_percent(i);

        if (p < 0)
            continue;

        if (!pot_active[i])
        {
            if (pot_base[i] < 0 || abs(p - pot_base[i]) >= 4)
                pot_active[i] = true;
            else
                continue;
        }

        int *target = (i == 0) ? &volume_pct : &contrast_pct;

        if (abs(p - *target) >= 2 || (p != *target && (p == 0 || p == 100)))
        {
            *target = p;
            changed = true;
            settings_dirty = true;

            if (i == 0)
                alert_set_volume(volume_pct);
            else
                lcd_set_contrast(contrast_from_percent(contrast_pct));
        }
    }

    if (changed)
        display_show_settings_screen(volume_pct, contrast_pct);
}

static void enter_notice(const char *line1, const char *line2,
                         alert_color_t color, uint32_t duration_ms);

/* ---------- fall verification ---------- */

static void fall_finish(bool cancelled)
{
    if (fall_callback != NULL)
        fall_callback(cancelled);

    if (cancelled)
    {
        ESP_LOGI(TAG, "Fall alert cancelled by user");
        enter_notice("ALERT CANCELED", "FALSE ALARM", ALERT_LED_GREEN, CONFIRM_NOTICE_MS);
        alert_beep(ALERT_FREQ_HZ, 100);
    }
    else
    {
        ESP_LOGW(TAG, "Fall alert not cancelled: alert triggered");
        enter_notice("ALERT TRIGGERED", "NOTIFYING CAREGIVER", ALERT_LED_RED, FALL_RESULT_NOTICE_MS);
        alert_beep(ALERT_FREQ_HZ, 600);
    }
}

static void enter_fall(int timeout_s)
{
    if (mode == UI_MODE_FALL)
        return; /* already verifying */

    if (mode == UI_MODE_SETTINGS)
    {
        settings_save_if_dirty();
        display_go_home(); /* so the menu is sane afterwards */
    }
    else if (mode == UI_MODE_EDITOR)
    {
        med_editor_abort(); /* the unsaved draft is dropped */
        display_go_home();
    }

    hardware_quiet();

    fall_timeout_s = timeout_s;
    fall_shown_s = timeout_s;
    mode_since = xTaskGetTickCount();
    last_input = mode_since;
    mode = UI_MODE_FALL;

    ESP_LOGW(TAG, "FALL verification started (%d s)", timeout_s);
    display_show_fall_alert(timeout_s);
}

/* Fast red blink + fast beeps, countdown on the LCD. */
static void fall_tick(void)
{
    uint32_t elapsed = ms_since(mode_since);

    if (elapsed >= (uint32_t)fall_timeout_s * 1000U)
    {
        fall_finish(false);
        return;
    }

    bool beep = ((elapsed / 200) % 2) == 0;

    if (beep != tone_state)
    {
        tone_state = beep;

        if (beep)
            alert_tone_on(ALERT_FREQ_HZ);
        else
            alert_tone_off();
    }

    alert_color_t color = ((elapsed / 250) % 2 == 0) ? ALERT_LED_RED : ALERT_LED_OFF;

    if (color != led_state)
    {
        led_state = color;
        alert_led_set(color);
    }

    int left = fall_timeout_s - (int)(elapsed / 1000U);

    if (left != fall_shown_s)
    {
        fall_shown_s = left;
        display_show_fall_alert(left);
    }
}

static void enter_notice(const char *line1, const char *line2,
                         alert_color_t color, uint32_t duration_ms)
{
    display_show_notice(line1, line2);

    tone_state = false;
    alert_tone_off();
    led_state = color;
    alert_led_set(color);

    notice_ms = duration_ms;
    mode_since = xTaskGetTickCount();
    mode = UI_MODE_NOTICE;
}

static void enter_alert(uint8_t med_index, uint8_t day, uint8_t dose)
{
    medication_t med;

    if (medication_get(med_index, &med) != ESP_OK)
        return;

    due_med = med_index;
    due_day = day;
    due_dose = dose;

    display_show_reminder_alert(med.name, med.dosage,
                                med.schedule[day].doses[dose].hour,
                                med.schedule[day].doses[dose].minute);

    ESP_LOGI(TAG, "ALERT: %s due", med.name);

    mode_since = xTaskGetTickCount();
    mode = UI_MODE_ALERT;
}

/* First DUE dose scheduled for today, if any. */
static bool find_due_dose(const medication_datetime_t *now,
                          uint8_t *med_index, uint8_t *dose_index)
{
    uint8_t count = medication_get_count();

    for (uint8_t i = 0; i < count; i++)
    {
        medication_t med;

        if (medication_get(i, &med) != ESP_OK || !med.enabled)
            continue;

        const medication_daily_schedule_t *daily = &med.schedule[now->day_of_week];

        for (uint8_t d = 0; d < daily->dose_count; d++)
        {
            medication_reminder_state_t state;

            if (medication_get_reminder_state(i, now->day_of_week, d, &state) == ESP_OK &&
                state == REMINDER_DUE)
            {
                *med_index = i;
                *dose_index = d;
                return true;
            }
        }
    }

    return false;
}

static void poll_reminders(void)
{
    medication_datetime_t now;

    if (wifi_time_get_datetime(&now) != ESP_OK)
        return;

    if (mode == UI_MODE_MENU || mode == UI_MODE_IDLE || mode == UI_MODE_SETTINGS ||
        mode == UI_MODE_EDITOR)
    {
        uint8_t med_index, dose_index;

        if (find_due_dose(&now, &med_index, &dose_index))
        {
            if (mode != UI_MODE_MENU)
            {
                if (mode == UI_MODE_SETTINGS)
                    settings_save_if_dirty();
                else if (mode == UI_MODE_EDITOR)
                    med_editor_abort(); /* the unsaved draft is dropped */

                mode = UI_MODE_MENU;
                display_go_home(); /* so the menu is sane after the alert */
            }

            enter_alert(med_index, now.day_of_week, dose_index);
        }
    }
    else if (mode == UI_MODE_ALERT)
    {
        medication_reminder_state_t state;

        if (medication_get_reminder_state(due_med, due_day, due_dose, &state) != ESP_OK)
        {
            leave_to_menu();
            return;
        }

        if (state == REMINDER_MISSED)
        {
            medication_t med;
            const char *name = "";

            if (medication_get(due_med, &med) == ESP_OK)
                name = med.name;

            ESP_LOGW(TAG, "Dose missed: %s", name);
            enter_notice("MISSED DOSE", name, ALERT_LED_RED, MISSED_NOTICE_MS);
            alert_beep(ALERT_FREQ_HZ, 600);
        }
        else if (state != REMINDER_DUE)
        {
            leave_to_menu(); /* confirmed elsewhere, or reset */
        }
    }
}

/* ---------- medication editor ---------- */

static void open_editor(void)
{
    int cursor = display_med_cursor();
    bool opened;

    if (cursor < (int)medication_get_count())
        opened = med_editor_open_existing((uint8_t)cursor);
    else
        opened = med_editor_open_new();

    if (opened)
        mode = UI_MODE_EDITOR;
    else
        alert_beep(ALERT_FREQ_HZ, 60); /* e.g. list full */
}

static void editor_event(input_event_t event)
{
    med_editor_status_t status = med_editor_handle(event);

    switch (status)
    {
    case MED_EDITOR_RUNNING:
        break;

    case MED_EDITOR_CLOSED:
        leave_to_menu(); /* back to the medications list */
        break;

    case MED_EDITOR_DONE_OK:
        enter_notice(med_editor_result_title(), med_editor_result_detail(),
                     ALERT_LED_GREEN, CONFIRM_NOTICE_MS);
        alert_beep(ALERT_FREQ_HZ, 100);
        break;

    case MED_EDITOR_DONE_ERROR:
        enter_notice(med_editor_result_title(), med_editor_result_detail(),
                     ALERT_LED_RED, MISSED_NOTICE_MS);
        alert_beep(ALERT_FREQ_HZ, 400);
        break;
    }
}

static void handle_input(input_event_t event)
{
    last_input = xTaskGetTickCount();

    switch (mode)
    {
    case UI_MODE_MENU:
        if (event == INPUT_EVENT_SELECT && display_get_screen() == DISPLAY_SCREEN_MEDICATIONS)
        {
            open_editor(); /* OK on a medication opens its menu, OK on ADD NEW starts adding */
            break;
        }

        input_process_event(event);

        if (display_get_screen() == DISPLAY_SCREEN_SETTINGS)
            enter_settings();
        break;

    case UI_MODE_IDLE:
        /* any button wakes the screen; the press itself is not used */
        mode = UI_MODE_MENU;
        display_go_home();
        break;

    case UI_MODE_SETTINGS:
        if (event == INPUT_EVENT_BACK)
        {
            settings_save_if_dirty();
            mode = UI_MODE_MENU;
            display_go_home();
        }
        else if (event == INPUT_EVENT_SELECT)
        {
            alert_beep(ALERT_FREQ_HZ, 150); /* volume test */
        }
        break;

    case UI_MODE_ALERT:
        if (event == INPUT_EVENT_SELECT)
        {
            esp_err_t err = medication_acknowledge(due_med, due_day, due_dose);

            if (err == ESP_OK)
            {
                medication_t med;
                const char *name = "";

                if (medication_get(due_med, &med) == ESP_OK)
                    name = med.name;

                ESP_LOGI(TAG, "Dose confirmed by user");
                enter_notice("CONFIRMED", name, ALERT_LED_GREEN, CONFIRM_NOTICE_MS);
                alert_beep(ALERT_FREQ_HZ, 100);
            }
            else
            {
                ESP_LOGW(TAG, "Acknowledge failed: %s", esp_err_to_name(err));
                leave_to_menu();
            }
        }
        /* other buttons are ignored while an alert is active */
        break;

    case UI_MODE_EDITOR:
        editor_event(event);
        break;

    case UI_MODE_FALL:
        if (event == INPUT_EVENT_SELECT)
            fall_finish(true); /* OK pressed: cancel the alert */
        /* other buttons are ignored during the verification */
        break;

    case UI_MODE_NOTICE:
        leave_to_menu(); /* any button dismisses the notice */
        break;
    }
}

/* Blinking yellow LED + three beeps every 2 seconds. */
static void alert_effects(void)
{
    uint32_t elapsed = ms_since(mode_since);
    uint32_t phase = elapsed % 2000;

    bool beep = (phase < 100) ||
                (phase >= 200 && phase < 300) ||
                (phase >= 400 && phase < 500);

    if (beep != tone_state)
    {
        tone_state = beep;

        if (beep)
            alert_tone_on(ALERT_FREQ_HZ);
        else
            alert_tone_off();
    }

    alert_color_t color = ((elapsed / 500) % 2 == 0) ? ALERT_LED_YELLOW : ALERT_LED_OFF;

    if (color != led_state)
    {
        led_state = color;
        alert_led_set(color);
    }
}

static void ui_task(void *arg)
{
    (void)arg;

    TickType_t last_poll = xTaskGetTickCount();

    while (1)
    {
        input_event_t event;

        int fall_request = __atomic_exchange_n(&fall_pending_s, 0, __ATOMIC_SEQ_CST);

        if (fall_request > 0)
            enter_fall(fall_request);

        if (xQueueReceive(input_queue, &event, pdMS_TO_TICKS(LOOP_MS)) == pdTRUE)
        {
            handle_input(event);
        }

        if (mode == UI_MODE_ALERT)
        {
            alert_effects();
        }
        else if (mode == UI_MODE_FALL)
        {
            fall_tick();
        }
        else if (mode == UI_MODE_NOTICE && ms_since(mode_since) >= notice_ms)
        {
            leave_to_menu();
        }
        else if (mode == UI_MODE_SETTINGS)
        {
            settings_poll();
        }
        else if (mode == UI_MODE_EDITOR)
        {
            if (ms_since(last_input) >= EDITOR_TIMEOUT_MS)
            {
                ESP_LOGI(TAG, "Medication editor timed out, draft discarded");
                med_editor_abort();
                leave_to_menu();
            }
        }
        else if (mode == UI_MODE_IDLE)
        {
            if (ms_since(idle_last_draw) >= IDLE_REFRESH_MS)
                idle_draw();
        }
        else if (mode == UI_MODE_MENU && ms_since(last_input) >= IDLE_TIMEOUT_MS)
        {
            enter_idle();
        }

        if (ms_since(last_poll) >= POLL_MS)
        {
            last_poll = xTaskGetTickCount();
            poll_reminders();
        }
    }
}

void ui_post_input(input_event_t event)
{
    if (input_queue != NULL)
    {
        xQueueSend(input_queue, &event, 0);
    }
}

void ui_set_fall_callback(ui_fall_callback_t callback)
{
    fall_callback = callback;
}

void ui_fall_alert_start(uint32_t timeout_seconds)
{
    if (timeout_seconds < 1)
        timeout_seconds = 1;
    if (timeout_seconds > FALL_TIMEOUT_MAX_S)
        timeout_seconds = FALL_TIMEOUT_MAX_S;

    __atomic_store_n(&fall_pending_s, (int)timeout_seconds, __ATOMIC_SEQ_CST);
}

esp_err_t ui_start(void)
{
    input_queue = xQueueCreate(8, sizeof(input_event_t));
    ESP_RETURN_ON_FALSE(input_queue != NULL, ESP_ERR_NO_MEM, TAG, "queue creation failed");

    last_input = xTaskGetTickCount();
    settings_load();
    alert_set_volume(volume_pct);
    lcd_set_contrast(contrast_from_percent(contrast_pct));

    BaseType_t ok = xTaskCreate(ui_task, "ui", 6144, NULL, 5, NULL);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "UI task creation failed");

    ESP_LOGI(TAG, "UI task started");
    return ESP_OK;
}
