#include "alert.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ALERT";

/* Measured with the output probe */
#define LED_RED_GPIO 20
#define LED_GREEN_GPIO 46
#define LED_BLUE_GPIO 21
#define SPEAKER_GPIO 3

/* 0 = LED lit when pin is HIGH, 1 = LED lit when pin is LOW.
   If the LED is lit while it should be off in the test, flip this value. */
#define LED_ACTIVE_LOW 1

#define SPEAKER_LEDC_MODE LEDC_LOW_SPEED_MODE
#define SPEAKER_LEDC_TIMER LEDC_TIMER_0
#define SPEAKER_LEDC_CHANNEL LEDC_CHANNEL_0
#define SPEAKER_MAX_DUTY 128 /* 50 % with 8-bit resolution = loudest */

static uint32_t speaker_duty = SPEAKER_MAX_DUTY;

static void led_write(int gpio, bool on)
{
    gpio_set_level(gpio, (on ^ LED_ACTIVE_LOW) ? 1 : 0);
}

void alert_led_set(alert_color_t color)
{
    led_write(LED_RED_GPIO, color & 1);
    led_write(LED_GREEN_GPIO, color & 2);
    led_write(LED_BLUE_GPIO, color & 4);
}

void alert_set_volume(int percent)
{
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;

    speaker_duty = ((uint32_t)SPEAKER_MAX_DUTY * (uint32_t)percent) / 100U;

    if (percent > 0 && speaker_duty == 0)
        speaker_duty = 1;
}

void alert_tone_on(uint32_t frequency_hz)
{
    ledc_set_freq(SPEAKER_LEDC_MODE, SPEAKER_LEDC_TIMER, frequency_hz);
    ledc_set_duty(SPEAKER_LEDC_MODE, SPEAKER_LEDC_CHANNEL, speaker_duty);
    ledc_update_duty(SPEAKER_LEDC_MODE, SPEAKER_LEDC_CHANNEL);
}

void alert_tone_off(void)
{
    ledc_stop(SPEAKER_LEDC_MODE, SPEAKER_LEDC_CHANNEL, 0);
}

void alert_beep(uint32_t frequency_hz, uint32_t duration_ms)
{
    alert_tone_on(frequency_hz);
    vTaskDelay(pdMS_TO_TICKS(duration_ms));
    alert_tone_off();
}

esp_err_t alert_init(void)
{
    gpio_config_t leds = {
        .pin_bit_mask = (1ULL << LED_RED_GPIO) |
                        (1ULL << LED_GREEN_GPIO) |
                        (1ULL << LED_BLUE_GPIO),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&leds), TAG, "LED GPIO config failed");

    alert_led_set(ALERT_LED_OFF);

    ledc_timer_config_t timer = {
        .speed_mode = SPEAKER_LEDC_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = SPEAKER_LEDC_TIMER,
        .freq_hz = 2000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "LEDC timer config failed");

    ledc_channel_config_t channel = {
        .gpio_num = SPEAKER_GPIO,
        .speed_mode = SPEAKER_LEDC_MODE,
        .channel = SPEAKER_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = SPEAKER_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&channel), TAG, "LEDC channel config failed");

    ESP_LOGI(TAG, "Alert ready (R=%d G=%d B=%d speaker=%d, LED active-%s)",
             LED_RED_GPIO, LED_GREEN_GPIO, LED_BLUE_GPIO, SPEAKER_GPIO,
             LED_ACTIVE_LOW ? "low" : "high");

    return ESP_OK;
}