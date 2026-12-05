#include <cstring>
#include <cstdint>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_commands.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "weather_view.h"

#ifdef DASHBOARD_WALLPAPER
extern const std::uint8_t image_start[] asm("_binary_display_image_rgb565_start");
#endif

namespace {

constexpr int width = 240;
constexpr int height = 320;
constexpr int rows_per_transfer = 8;
constexpr spi_host_device_t spi_host = SPI2_HOST;
constexpr gpio_num_t scl_pin = GPIO_NUM_12;
constexpr gpio_num_t sda_pin = GPIO_NUM_11;
constexpr gpio_num_t cs_pin = GPIO_NUM_10;
constexpr gpio_num_t dc_pin = GPIO_NUM_9;
constexpr gpio_num_t reset_pin = GPIO_NUM_14;

DMA_ATTR std::uint16_t pixels[width * rows_per_transfer];
StaticSemaphore_t transfer_semaphore;
esp_lcd_panel_handle_t panel = nullptr;
SemaphoreHandle_t done = nullptr;

bool on_transfer_done(esp_lcd_panel_io_handle_t,
                      esp_lcd_panel_io_event_data_t *, void *context)
{
    BaseType_t task_woken = pdFALSE;
    xSemaphoreGiveFromISR(static_cast<SemaphoreHandle_t>(context), &task_woken);
    return task_woken == pdTRUE;
}

}  // namespace

void init_lcd()
{
    spi_bus_config_t bus{};
    bus.sclk_io_num = scl_pin;
    bus.mosi_io_num = sda_pin;
    bus.miso_io_num = -1;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.data4_io_num = -1;
    bus.data5_io_num = -1;
    bus.data6_io_num = -1;
    bus.data7_io_num = -1;
    bus.max_transfer_sz = sizeof(pixels);
    ESP_ERROR_CHECK(spi_bus_initialize(spi_host, &bus, SPI_DMA_CH_AUTO));

    done = xSemaphoreCreateBinaryStatic(&transfer_semaphore);
    esp_lcd_panel_io_spi_config_t io_config{};
    io_config.cs_gpio_num = cs_pin;
    io_config.dc_gpio_num = dc_pin;
    io_config.spi_mode = 0;
    io_config.pclk_hz = 2 * 1000 * 1000;
    io_config.trans_queue_depth = 1;
    io_config.on_color_trans_done = on_transfer_done;
    io_config.user_ctx = done;
    io_config.lcd_cmd_bits = 8;
    io_config.lcd_param_bits = 8;

    esp_lcd_panel_io_handle_t io = nullptr;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(spi_host, &io_config, &io));

    esp_lcd_panel_dev_config_t panel_config{};
    panel_config.reset_gpio_num = reset_pin;
    panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_config.data_endian = LCD_RGB_DATA_ENDIAN_BIG;
    panel_config.bits_per_pixel = 16;

    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &panel_config, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    vTaskDelay(pdMS_TO_TICKS(150));
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, LCD_CMD_SWRESET, nullptr, 0));
    vTaskDelay(pdMS_TO_TICKS(150));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, LCD_CMD_NORON, nullptr, 0));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, false));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
    vTaskDelay(pdMS_TO_TICKS(100));

}

void show_weather(const WeatherView &view, bool radio_only)
{
    const int start = radio_only ? 168 : 0;
    const int end = radio_only ? 312 : height;
    for (int y = start; y < end; y += rows_per_transfer) {
#ifdef DASHBOARD_WALLPAPER
        std::memcpy(pixels, image_start + y * width * sizeof(pixels[0]), sizeof(pixels));
#else
        std::memset(pixels, 0, sizeof(pixels));
#endif
        overlay_weather(view, y, rows_per_transfer, reinterpret_cast<std::uint8_t *>(pixels));
        // The LCD uses portrait addresses. Crop each strip to the FM card's height.
        const int left = radio_only ? 12 : 0;
        const int right = radio_only ? 136 : width;
        if (radio_only) {
            const int columns = right - left;
            for (int row = 0; row < rows_per_transfer; ++row) {
                std::memmove(pixels + row * columns, pixels + row * width + left,
                             columns * sizeof(pixels[0]));
            }
        }
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, left, y, right,
                                                  y + rows_per_transfer, pixels));
        // Wait for DMA before loading the next strip.
        if (xSemaphoreTake(done, pdMS_TO_TICKS(1000)) != pdTRUE) {
            ESP_ERROR_CHECK(ESP_ERR_TIMEOUT);
        }
    }
    if (!radio_only) ESP_LOGI("lcd", "Weather dashboard drawn");
}
