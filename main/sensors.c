#include "sensors.h"

#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "SENSORS";

/* Measured with the probes */
#define I2C_SDA_GPIO 8
#define I2C_SCL_GPIO 9
#define TEMP_SENSOR_ADDR 0x48

#define POT1_GPIO 2
#define POT2_GPIO 1

/* 0 = raw ADC 4095 is 100 %. Set to 1 if turning the knob clockwise lowers the value. */
#define POT_INVERT 0

#define ADC_SAMPLES 8

static i2c_master_bus_handle_t i2c_bus;
static i2c_master_dev_handle_t temp_dev;
static adc_oneshot_unit_handle_t adc;
static adc_channel_t pot_channel[2];
static bool ready = false;

i2c_master_bus_handle_t sensors_get_i2c_bus(void)
{
    return i2c_bus;
}

esp_err_t sensors_init(void)
{
    /* ----- I2C bus + temperature sensor ----- */
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = I2C_SDA_GPIO,
        .scl_io_num = I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &i2c_bus), TAG, "I2C bus init failed");

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TEMP_SENSOR_ADDR,
        .scl_speed_hz = 100000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(i2c_bus, &dev_cfg, &temp_dev),
                        TAG, "temperature device add failed");

    /* ----- ADC for the potentiometers (ADC1 works with Wi-Fi) ----- */
    adc_oneshot_unit_init_cfg_t unit_cfg = {.unit_id = ADC_UNIT_1};
    ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&unit_cfg, &adc), TAG, "ADC unit init failed");

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };

    const int gpios[2] = {POT1_GPIO, POT2_GPIO};

    for (int i = 0; i < 2; i++)
    {
        adc_unit_t unit;
        ESP_RETURN_ON_ERROR(adc_oneshot_io_to_channel(gpios[i], &unit, &pot_channel[i]),
                            TAG, "GPIO %d is not an ADC pin", gpios[i]);
        ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(adc, pot_channel[i], &chan_cfg),
                            TAG, "ADC channel config failed");
    }

    ready = true;
    ESP_LOGI(TAG, "Sensors ready (I2C SDA=%d SCL=%d, temp 0x%02X, pots GPIO %d/%d)",
             I2C_SDA_GPIO, I2C_SCL_GPIO, TEMP_SENSOR_ADDR, POT1_GPIO, POT2_GPIO);

    return ESP_OK;
}

esp_err_t sensors_read_temperature(int *tenths_c)
{
    ESP_RETURN_ON_FALSE(ready && tenths_c != NULL, ESP_ERR_INVALID_STATE, TAG, "not ready");

    uint8_t reg = 0x00; /* temperature register */
    uint8_t data[2];

    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(temp_dev, &reg, 1, data, 2, 100),
                        TAG, "temperature read failed");

    /* 11-bit signed value in the upper bits, 0.125 C per step */
    int16_t raw = (int16_t)(((uint16_t)data[0] << 8) | data[1]);
    raw >>= 5;

    *tenths_c = (raw * 10) / 8;

    return ESP_OK;
}

int sensors_read_pot_percent(int pot_index)
{
    if (!ready || pot_index < 0 || pot_index > 1)
        return -1;

    int sum = 0;

    for (int i = 0; i < ADC_SAMPLES; i++)
    {
        int raw = 0;

        if (adc_oneshot_read(adc, pot_channel[pot_index], &raw) != ESP_OK)
            return -1;

        sum += raw;
    }

    int avg = sum / ADC_SAMPLES;
    int pct = (avg * 100 + 2047) / 4095;

    if (pct > 100)
        pct = 100;
    if (pct < 0)
        pct = 0;

    return POT_INVERT ? (100 - pct) : pct;
}