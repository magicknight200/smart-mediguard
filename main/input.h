#ifndef INPUT_H
#define INPUT_H

typedef enum {
    INPUT_EVENT_UP,
    INPUT_EVENT_DOWN,
    INPUT_EVENT_SELECT,
    INPUT_EVENT_BACK
} input_event_t;

void input_process_event(input_event_t event);

#endif