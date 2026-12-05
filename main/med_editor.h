#ifndef MED_EDITOR_H
#define MED_EDITOR_H

#include <stdbool.h>
#include <stdint.h>
#include "input.h"

/*
 * Medication editor for the 128x32 LCD and the 5-way joystick (feature F1).
 *
 * It draws on the LCD by itself while it is active and is driven only by
 * joystick events, so it must be called from the UI task only.
 *
 * Keys inside the editor (RIGHT and CENTER both arrive as SELECT):
 *   UP / DOWN   change the value or move in a list
 *   SELECT      accept / next step
 *   BACK        go back one step (cancels from the first step)
 *
 * Flow for a new medication:
 *   name (preset or custom) -> dose -> days -> doses per day -> times -> save?
 * Flow for an existing medication: action menu (EDIT / ENABLE or DISABLE /
 * DELETE), then the same steps as above for EDIT.
 */

typedef enum
{
    MED_EDITOR_RUNNING,   /* still active, keep sending events */
    MED_EDITOR_CLOSED,    /* closed without a result: go back to the list */
    MED_EDITOR_DONE_OK,   /* something was saved/changed: show the result text */
    MED_EDITOR_DONE_ERROR /* an operation failed: show the result text */
} med_editor_status_t;

/* Start adding a new medication. Returns false if the list is full. */
bool med_editor_open_new(void);

/* Open the action menu of the medication at 'index'. Returns false if it does not exist. */
bool med_editor_open_existing(uint8_t index);

/* Feed one joystick event. */
med_editor_status_t med_editor_handle(input_event_t event);

/* Throw the current editing session away (alert, fall, time-out). */
void med_editor_abort(void);

bool med_editor_is_active(void);

/* Two short lines describing the last DONE_OK / DONE_ERROR result. */
const char *med_editor_result_title(void);
const char *med_editor_result_detail(void);

#endif
