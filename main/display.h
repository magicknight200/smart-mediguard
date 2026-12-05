#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

typedef enum
{
    DISPLAY_SCREEN_HOME = 0,
    DISPLAY_SCREEN_MEDICATIONS,
    DISPLAY_SCREEN_NEXT_REMINDER,
    DISPLAY_SCREEN_SETTINGS,
    DISPLAY_SCREEN_ABOUT
} display_screen_t;

esp_err_t display_init(void);

void display_show_boot_screen(void);
void display_show_home_screen(void);
void display_menu_move(int direction);
void display_menu_select(void);
void display_show_selected_screen(void);
void display_go_home(void);
void display_go_back(void);

/* Reminder alert screen ("TAKE NOW!") */
void display_show_reminder_alert(const char *name, const char *dosage,
                                 uint8_t hour, uint8_t minute);

/* Short two-line notice (confirmed / missed) */
void display_show_notice(const char *line1, const char *line2);

/* Which screen the menu is currently on */
display_screen_t display_get_screen(void);

/*
 * Medications list: UP/DOWN move a cursor over the medications and a final
 * "ADD NEW" row (when the list is not full). The cursor value is the medication
 * index, or medication_get_count() for the ADD NEW row.
 */
int display_med_cursor(void);

/* Redraw the medications list (after the editor closed or the list changed) */
void display_med_refresh(void);

/* Idle screen: clock, Wi-Fi state, temperature and next dose */
void display_show_idle_screen(bool wifi_ok, bool has_temp, int temp_tenths);

/* Settings screen with live values (percent) */
void display_show_settings_screen(int volume_pct, int contrast_pct);

/* Fall verification screen with a countdown */
void display_show_fall_alert(int seconds_left);

#endif
