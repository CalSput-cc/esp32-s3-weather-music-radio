#include <cstdint>

#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

constexpr char tag[] = "rgb_led";
constexpr unsigned resolution_hz = 10000000;

struct Output {
    rmt_channel_handle_t channel = nullptr;
    rmt_encoder_handle_t encoder = nullptr;
};

bool open_output(gpio_num_t pin, Output &output)
{
    rmt_tx_channel_config_t channel{};
    channel.gpio_num = pin;
    channel.clk_src = RMT_CLK_SRC_DEFAULT;
    channel.resolution_hz = resolution_hz;
    channel.mem_block_symbols = 48;
    channel.trans_queue_depth = 1;
    esp_err_t result = rmt_new_tx_channel(&channel, &output.channel);
    if (result == ESP_OK) {
        rmt_copy_encoder_config_t encoder{};
        result = rmt_new_copy_encoder(&encoder, &output.encoder);
    }
    if (result == ESP_OK) {
        result = rmt_enable(output.channel);
    }
    if (result != ESP_OK) {
        ESP_LOGW(tag, "GPIO%d unavailable: %s", static_cast<int>(pin), esp_err_to_name(result));
        if (output.encoder) {
            rmt_del_encoder(output.encoder);
        }
        if (output.channel) {
            rmt_del_channel(output.channel);
        }
        return false;
    }
    return true;
}

bool send_pixel(const Output &output, std::uint8_t red, std::uint8_t green, std::uint8_t blue)
{
    const std::uint8_t grb[] = {green, red, blue};
    rmt_symbol_word_t symbols[25]{};
    int index = 0;
    for (auto byte : grb) {
        for (int bit = 7; bit >= 0; --bit) {
            const bool one = byte & (1 << bit);
            symbols[index].level0 = 1;
            symbols[index].duration0 = one ? 8 : 4;
            symbols[index].duration1 = one ? 5 : 9;
            ++index;
        }
    }
    // Keep the data line low long enough to latch the pixel.
    symbols[24].duration0 = 1600;
    symbols[24].duration1 = 1600;
    rmt_transmit_config_t config{};
    return rmt_transmit(output.channel, output.encoder, symbols, sizeof(symbols), &config) == ESP_OK &&
           rmt_tx_wait_all_done(output.channel, -1) == ESP_OK;
}

}  // namespace

void rgb_led_task(void *)
{
    Output output;
    if (!open_output(GPIO_NUM_48, output)) {
        vTaskDelete(nullptr);
        return;
    }
    ESP_LOGI(tag, "GPIO48 RGB color cycle running");
    constexpr unsigned brightness = 28;
    for (unsigned step = 0;; step = (step + 1) % (brightness * 3)) {
        const unsigned offset = step % brightness;
        if (step < brightness) {
            send_pixel(output, brightness - offset, offset, 0);
        } else if (step < brightness * 2) {
            send_pixel(output, 0, brightness - offset, offset);
        } else {
            send_pixel(output, offset, 0, brightness - offset);
        }
        vTaskDelay(pdMS_TO_TICKS(65));
    }
}
