#include "lcd.h"

#include <ctype.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "LCD";

/*
 * !!! THESE GPIO NUMBERS MUST BE VERIFIED against the ESP32-S3 adapter board !!!
 * Shield labels: MOSI=D11, CLK=D13, RESET=D12, A0=D7, CS=D10
 */
#define LCD_MOSI 11
#define LCD_SCK 12
#define LCD_RESET 13
#define LCD_A0 14
#define LCD_CS 10

#define LCD_WIDTH 128
#define LCD_HEIGHT 32
#define LCD_PAGES 4

#define LCD_SPI_HOST SPI2_HOST
#define LCD_SPI_HZ 1000000 /* slow for debugging; can go up to ~8 MHz later */
#define LCD_SPI_MODE 0     /* same as mbed C12832 reference */
#define LCD_CONTRAST 0x17

static spi_device_handle_t lcd_spi;
static uint8_t framebuffer[LCD_WIDTH * LCD_PAGES];

/* 5x7 font, one byte per column, LSB = top row */
static const uint8_t font_letters[26][5] = {
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, // A
    {0x7F, 0x49, 0x49, 0x49, 0x36}, // B
    {0x3E, 0x41, 0x41, 0x41, 0x22}, // C
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, // D
    {0x7F, 0x49, 0x49, 0x49, 0x41}, // E
    {0x7F, 0x09, 0x09, 0x09, 0x01}, // F
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, // G
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, // H
    {0x00, 0x41, 0x7F, 0x41, 0x00}, // I
    {0x20, 0x40, 0x41, 0x3F, 0x01}, // J
    {0x7F, 0x08, 0x14, 0x22, 0x41}, // K
    {0x7F, 0x40, 0x40, 0x40, 0x40}, // L
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, // M
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, // N
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, // O
    {0x7F, 0x09, 0x09, 0x09, 0x06}, // P
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, // Q
    {0x7F, 0x09, 0x19, 0x29, 0x46}, // R
    {0x46, 0x49, 0x49, 0x49, 0x31}, // S
    {0x01, 0x01, 0x7F, 0x01, 0x01}, // T
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, // U
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, // V
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, // W
    {0x63, 0x14, 0x08, 0x14, 0x63}, // X
    {0x07, 0x08, 0x70, 0x08, 0x07}, // Y
    {0x61, 0x51, 0x49, 0x45, 0x43}  // Z
};

static const uint8_t font_digits[10][5] = {
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, // 0
    {0x00, 0x42, 0x7F, 0x40, 0x00}, // 1
    {0x42, 0x61, 0x51, 0x49, 0x46}, // 2
    {0x21, 0x41, 0x45, 0x4B, 0x31}, // 3
    {0x18, 0x14, 0x12, 0x7F, 0x10}, // 4
    {0x27, 0x45, 0x45, 0x45, 0x39}, // 5
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, // 6
    {0x01, 0x71, 0x09, 0x05, 0x03}, // 7
    {0x36, 0x49, 0x49, 0x49, 0x36}, // 8
    {0x06, 0x49, 0x49, 0x29, 0x1E}  // 9
};

static const uint8_t *glyph_for(char c)
{
    static const uint8_t colon[5] = {0x00, 0x36, 0x36, 0x00, 0x00};
    static const uint8_t dot[5] = {0x00, 0x60, 0x60, 0x00, 0x00};
    static const uint8_t dash[5] = {0x08, 0x08, 0x08, 0x08, 0x08};
    static const uint8_t arrow[5] = {0x00, 0x41, 0x22, 0x14, 0x08};
    static const uint8_t slash[5] = {0x20, 0x10, 0x08, 0x04, 0x02};
    static const uint8_t excl[5] = {0x00, 0x00, 0x5F, 0x00, 0x00};
    static const uint8_t percent[5] = {0x23, 0x13, 0x08, 0x64, 0x62};
    static const uint8_t question[5] = {0x02, 0x01, 0x51, 0x09, 0x06};
    static const uint8_t plus[5] = {0x08, 0x08, 0x3E, 0x08, 0x08};
    static const uint8_t underscore[5] = {0x40, 0x40, 0x40, 0x40, 0x40};

    if (c >= 'A' && c <= 'Z')
        return font_letters[c - 'A'];
    if (c >= '0' && c <= '9')
        return font_digits[c - '0'];

    switch (c)
    {
    case ':':
        return colon;
    case '.':
        return dot;
    case '-':
        return dash;
    case '>':
        return arrow;
    case '/':
        return slash;
    case '!':
        return excl;
    case '%':
        return percent;
    case '?':
        return question;
    case '+':
        return plus;
    case '_':
        return underscore;
    default:
        return NULL; /* space / unknown = blank */
    }
}

/* ---------- low level SPI ---------- */

static esp_err_t lcd_write(const uint8_t *buf, size_t len, bool is_data)
{
    if (len == 0)
        return ESP_OK;

    gpio_set_level(LCD_A0, is_data ? 1 : 0);
    gpio_set_level(LCD_CS, 0);

    esp_err_t err = ESP_OK;
    size_t offset = 0;

    while (offset < len && err == ESP_OK)
    {
        size_t chunk = len - offset;
        if (chunk > 32)
            chunk = 32; /* no-DMA SPI limit is 64 bytes */

        spi_transaction_t t = {
            .length = chunk * 8,
            .tx_buffer = buf + offset,
        };
        err = spi_device_polling_transmit(lcd_spi, &t);
        offset += chunk;
    }

    gpio_set_level(LCD_CS, 1);
    return err;
}

static esp_err_t lcd_command(uint8_t cmd)
{
    return lcd_write(&cmd, 1, false);
}

/* ---------- public API ---------- */

esp_err_t lcd_init(void)
{
    gpio_config_t outputs = {
        .pin_bit_mask = (1ULL << LCD_RESET) | (1ULL << LCD_A0) | (1ULL << LCD_CS),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&outputs), TAG, "GPIO config failed");

    gpio_set_level(LCD_CS, 1);
    gpio_set_level(LCD_A0, 0);
    gpio_set_level(LCD_RESET, 0);

    spi_bus_config_t bus = {
        .mosi_io_num = LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = LCD_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_WIDTH,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_SPI_HOST, &bus, SPI_DMA_DISABLED),
                        TAG, "SPI bus init failed");

    spi_device_interface_config_t dev = {
        .clock_speed_hz = LCD_SPI_HZ,
        .mode = LCD_SPI_MODE,
        .spics_io_num = -1, /* CS handled manually */
        .queue_size = 1,
    };
    ESP_RETURN_ON_ERROR(spi_bus_add_device(LCD_SPI_HOST, &dev, &lcd_spi),
                        TAG, "SPI add device failed");

    /* Hardware reset */
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(LCD_RESET, 1);
    vTaskDelay(pdMS_TO_TICKS(50));

    /* Init sequence (ST7565-style, as in the mbed C12832 library).
       NOTE: the contrast value after 0x81 is a COMMAND byte (A0 = 0). */
    static const uint8_t init_seq[] = {
        0xAE,         /* display off */
        0xA2,         /* bias 1/9 */
        0xA0,         /* ADC normal */
        0xC8,         /* COM reversed */
        0x22,         /* regulator resistor ratio */
        0x2F,         /* power control: booster + regulator + follower on */
        0x40,         /* start line 0 */
        0x81,         /* electronic volume mode ... */
        LCD_CONTRAST, /* ... and its value (sent as command) */
        0xA6,         /* normal (not inverted) */
        0xAF,         /* display on */
    };
    for (size_t i = 0; i < sizeof(init_seq); i++)
    {
        ESP_RETURN_ON_ERROR(lcd_command(init_seq[i]), TAG, "init command %u failed", (unsigned)i);
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    lcd_clear();
    ESP_RETURN_ON_ERROR(lcd_refresh(), TAG, "first refresh failed");

    ESP_LOGI(TAG, "LCD init commands sent (MOSI=%d SCK=%d RST=%d A0=%d CS=%d)",
             LCD_MOSI, LCD_SCK, LCD_RESET, LCD_A0, LCD_CS);
    return ESP_OK;
}

void lcd_clear(void)
{
    memset(framebuffer, 0, sizeof(framebuffer));
}

void lcd_fill(uint8_t pattern)
{
    memset(framebuffer, pattern, sizeof(framebuffer));
}

esp_err_t lcd_set_contrast(uint8_t value)
{
    if (value > 0x3F)
        value = 0x3F;

    /* Electronic volume: command 0x81, then the value (also sent as a command). */
    ESP_RETURN_ON_ERROR(lcd_command(0x81), TAG, "contrast command failed");
    return lcd_command(value);
}

esp_err_t lcd_all_pixels_on(bool on)
{
    return lcd_command(on ? 0xA5 : 0xA4);
}

esp_err_t lcd_refresh(void)
{
    for (int page = 0; page < LCD_PAGES; page++)
    {
        const uint8_t pos[3] = {
            (uint8_t)(0xB0 | page), /* page address */
            0x10,                   /* column high nibble = 0 */
            0x00,                   /* column low nibble  = 0 */
        };
        ESP_RETURN_ON_ERROR(lcd_write(pos, sizeof(pos), false), TAG, "page cmd failed");
        ESP_RETURN_ON_ERROR(lcd_write(&framebuffer[page * LCD_WIDTH], LCD_WIDTH, true),
                            TAG, "page data failed");
    }
    return ESP_OK;
}

void lcd_draw_text(int x, int y, const char *text)
{
    if (!text)
        return;

    while (*text && x < LCD_WIDTH - 5)
    {
        char c = (char)toupper((unsigned char)*text++);
        const uint8_t *glyph = glyph_for(c);

        if (glyph)
        {
            for (int col = 0; col < 5; col++)
            {
                for (int row = 0; row < 7; row++)
                {
                    if (glyph[col] & (1U << row))
                    {
                        int px = x + col;
                        int py = y + row;
                        if (px >= 0 && px < LCD_WIDTH && py >= 0 && py < LCD_HEIGHT)
                        {
                            framebuffer[(py / 8) * LCD_WIDTH + px] |= (1U << (py % 8));
                        }
                    }
                }
            }
        }
        x += 6;
    }
}
