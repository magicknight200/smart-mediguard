#include <stdio.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "I2C_PROBE";

static const int free_pins[] = {8, 9, 15, 16, 17, 18, 38, 39, 40, 41, 42, 47, 48};
#define N_FREE ((int)(sizeof(free_pins) / sizeof(free_pins[0])))

static uint8_t full_list[112];
static const uint8_t key_list[] = {0x48, 0x4C};

/* Returns the number of devices found, or -1 if the bus could not be created. */
static int scan(int sda, int scl, const uint8_t *addrs, int n_addrs, bool log_hits)
{
    i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };

    i2c_master_bus_handle_t bus;

    if (i2c_new_master_bus(&cfg, &bus) != ESP_OK)
        return -1;

    int found = 0;

    for (int i = 0; i < n_addrs; i++)
    {
        if (i2c_master_probe(bus, addrs[i], 30) == ESP_OK)
        {
            found++;

            if (log_hits)
            {
                ESP_LOGI(TAG, "  FOUND device 0x%02X with SDA=GPIO%d SCL=GPIO%d", addrs[i], sda, scl);
            }
        }
    }

    i2c_del_master_bus(bus);
    gpio_reset_pin(sda);
    gpio_reset_pin(scl);

    return found;
}

void app_main(void)
{
    for (int i = 0; i < 112; i++)
        full_list[i] = (uint8_t)(0x08 + i);

    ESP_LOGI(TAG, "=== Step 1: full scan on the most likely pins (GPIO 8 / 9) ===");

    int total = 0;
    int r;

    ESP_LOGI(TAG, "SDA=GPIO8 SCL=GPIO9");
    r = scan(8, 9, full_list, 112, true);
    if (r > 0)
        total += r;

    ESP_LOGI(TAG, "SDA=GPIO9 SCL=GPIO8");
    r = scan(9, 8, full_list, 112, true);
    if (r > 0)
        total += r;

    if (total == 0)
    {
        ESP_LOGW(TAG, "Nothing on 8/9. === Step 2: trying every pair of free pins (addresses 0x48 and 0x4C) ===");

        for (int a = 0; a < N_FREE; a++)
        {
            for (int b = 0; b < N_FREE; b++)
            {
                if (a == b)
                    continue;

                r = scan(free_pins[a], free_pins[b], key_list, 2, true);

                if (r > 0)
                    total += r;

                vTaskDelay(pdMS_TO_TICKS(10));
            }
        }
    }

    ESP_LOGI(TAG, "=== DONE: %d device hit(s) in total ===", total);

    while (1)
    {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}