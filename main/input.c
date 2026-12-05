#include "input.h"
#include "display.h"
#include "esp_log.h"

static const char *TAG = "INPUT";

void input_process_event(input_event_t event)
{
    switch (event)
    {
    case INPUT_EVENT_UP:
        ESP_LOGI(TAG, "UP event");
        display_menu_move(-1);
        break;

    case INPUT_EVENT_DOWN:
        ESP_LOGI(TAG, "DOWN event");
        display_menu_move(1);
        break;

    case INPUT_EVENT_SELECT:
        ESP_LOGI(TAG, "SELECT event");
        display_menu_select();
        break;

    case INPUT_EVENT_BACK:
        ESP_LOGI(TAG, "BACK event");
        display_go_back();
        break;

    default:
        ESP_LOGW(TAG, "Unknown input event");
        break;
    }
}