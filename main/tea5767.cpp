#include "tea5767.h"
#include "audio.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

namespace {

constexpr char tag[] = "tea5767";
constexpr std::uint16_t address = 0x60;
constexpr int timeout_ms = 60;
// Common TEA5767 breakout: 32.768 kHz reference, 225 kHz IF.
constexpr int reference_hz = 32768;
constexpr int intermediate_hz = 225000;
constexpr int first_channel = 875;
constexpr int last_channel = 1080;
constexpr int min_level = 7;

struct Signal {
    int level = 0;
    int if_count = 0;
    bool stereo = false;
};

bool tune(i2c_master_dev_handle_t radio, int channel, bool muted)
{
    const int rf_hz = channel * 100000;
    const int pll = (4 * (rf_hz + intermediate_hz) + reference_hz / 2) / reference_hz;
    constexpr std::uint8_t high_side = 0x10;
    constexpr std::uint8_t crystal_32khz = 0x10;
    constexpr std::uint8_t soft_mute = 0x08;
    const std::uint8_t bytes[] = {
        static_cast<std::uint8_t>((pll >> 8) | (muted ? 0x80 : 0)),
        static_cast<std::uint8_t>(pll),
        high_side,
        static_cast<std::uint8_t>(crystal_32khz | soft_mute),
        0 // 50 us FM de-emphasis.
    };
    return i2c_master_transmit(radio, bytes, sizeof(bytes), timeout_ms) == ESP_OK;
}

bool read_signal(i2c_master_dev_handle_t radio, Signal &signal)
{
    std::uint8_t bytes[5]{};
    if (i2c_master_receive(radio, bytes, sizeof(bytes), timeout_ms) != ESP_OK) {
        return false;
    }
    signal = {(bytes[3] >> 4) & 0x0f, bytes[2] & 0x7f, (bytes[2] & 0x80) != 0};
    return true;
}

RadioView scan_band(i2c_master_dev_handle_t radio, QueueHandle_t knob_events)
{
    RadioView best{.status = RadioStatus::no_station};
    int best_score = 0;
    int peak = 0;
    for (int channel = first_channel; channel <= last_channel; ++channel) {
        if (uxQueueMessagesWaiting(knob_events) || gpio_get_level(GPIO_NUM_16) == 0) {
            ESP_LOGI(tag, "FM scan interrupted by encoder");
            return best;
        }
        if (!tune(radio, channel, true)) {
            return {.status = RadioStatus::unavailable};
        }
        vTaskDelay(pdMS_TO_TICKS(50));

        Signal signal;
        if (!read_signal(radio, signal)) {
            return {.status = RadioStatus::unavailable};
        }
        if (signal.level > peak) {
            peak = signal.level;
        }
        if (signal.level < min_level || signal.if_count < 0x29 || signal.if_count > 0x3d) {
            continue;
        }
        // Favor strong signals, then those whose IF count is closest to channel center.
        const int score = signal.level * 32 - std::abs(signal.if_count - 0x37) +
                          (signal.stereo ? 2 : 0);
        if (score > best_score) {
            best_score = score;
            best = {.status = RadioStatus::tuned, .frequency_tenths = channel, .level = signal.level, .stereo = signal.stereo};
        }
    }
    ESP_LOGI(tag, "FM scan complete, strongest level %d/15", peak);
    return best;
}

struct Button {
    bool stable = true;
    bool last_raw = true;
    TickType_t changed = 0;
    TickType_t pressed_at = 0;
    bool long_sent = false;
};

constexpr gpio_num_t key_pin = GPIO_NUM_16;
constexpr gpio_num_t s2_pin = GPIO_NUM_17;
constexpr gpio_num_t s1_pin = GPIO_NUM_18;
QueueHandle_t rotation_events;
int encoder_phase;
int encoder_steps;

int phase()
{
    return (gpio_get_level(s1_pin) << 1) | gpio_get_level(s2_pin);
}

enum class Press { none, short_press, long_press };

Press read_button(Button &button)
{
    const bool raw = gpio_get_level(key_pin) != 0;
    const auto now = xTaskGetTickCount();
    if (raw != button.last_raw) {
        button.last_raw = raw;
        button.changed = now;
    }
    if (raw != button.stable && now - button.changed >= pdMS_TO_TICKS(20)) {
        button.stable = raw;
        if (!raw) {
            button.pressed_at = now;
            button.long_sent = false;
        } else if (!button.long_sent) {
            return Press::short_press;
        }
    }
    if (!button.stable && !raw && !button.long_sent &&
        now - button.pressed_at >= pdMS_TO_TICKS(650)) {
        button.long_sent = true;
        return Press::long_press;
    }
    return Press::none;
}

void on_encoder_edge(void *)
{
    constexpr int directions[] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
    const int current = phase();
    if ((current ^ encoder_phase) == 3) {
        encoder_steps = 0;
    }
    encoder_steps += directions[encoder_phase * 4 + current];
    encoder_phase = current;
    if (encoder_steps >= 4 || encoder_steps <= -4) {
        const int direction = encoder_steps > 0 ? 1 : -1;
        encoder_steps = 0;
        BaseType_t task_woken = pdFALSE;
        xQueueSendFromISR(rotation_events, &direction, &task_woken);
        if (task_woken) {
            portYIELD_FROM_ISR();
        }
    }
}

void start_encoder()
{
    rotation_events = xQueueCreate(32, sizeof(int));
    if (!rotation_events) {
        ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    }

    gpio_config_t input{};
    input.pin_bit_mask = (1ULL << key_pin) | (1ULL << s1_pin) | (1ULL << s2_pin);
    input.mode = GPIO_MODE_INPUT;
    input.pull_up_en = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK(gpio_config(&input));
    encoder_phase = phase();

    const esp_err_t service = gpio_install_isr_service(0);
    if (service != ESP_OK && service != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(service);
    }
    ESP_ERROR_CHECK(gpio_set_intr_type(s1_pin, GPIO_INTR_ANYEDGE));
    ESP_ERROR_CHECK(gpio_set_intr_type(s2_pin, GPIO_INTR_ANYEDGE));
    ESP_ERROR_CHECK(gpio_isr_handler_add(s1_pin, on_encoder_edge, nullptr));
    ESP_ERROR_CHECK(gpio_isr_handler_add(s2_pin, on_encoder_edge, nullptr));
    ESP_LOGI(tag, "Encoder interrupts initialized: KEY GPIO16, S2 GPIO17, S1 GPIO18");
}

}  // namespace

void radio_task(void *context)
{
    const auto updates = static_cast<QueueHandle_t>(context);
    i2c_master_bus_config_t config{};
    config.i2c_port = I2C_NUM_1;
    config.sda_io_num = GPIO_NUM_6;
    config.scl_io_num = GPIO_NUM_7;
    config.clk_source = I2C_CLK_SRC_DEFAULT;
    config.glitch_ignore_cnt = 7;
    config.flags.enable_internal_pullup = true;
    i2c_master_bus_handle_t bus = nullptr;
    i2c_master_dev_handle_t radio = nullptr;
    if (i2c_new_master_bus(&config, &bus) == ESP_OK) {
        i2c_device_config_t device{};
        device.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        device.device_address = address;
        device.scl_speed_hz = 100000;
        if (i2c_master_bus_add_device(bus, &device, &radio) != ESP_OK) {
            ESP_LOGW(tag, "TEA5767 I2C device unavailable");
        }
    } else {
        ESP_LOGW(tag, "TEA5767 I2C bus unavailable");
    }
    start_encoder();
    RadioView view{};
    view.selected_tenths = first_channel;
    view.status = RadioStatus::unavailable;
    auto last_probe = xTaskGetTickCount() - pdMS_TO_TICKS(1000);
    auto last_status = xTaskGetTickCount();
    bool available = false;
    bool scanned = false;
    Button button;
    while (true) {
        int delta = 0;
        int step = 0;
        if (xQueueReceive(rotation_events, &step, pdMS_TO_TICKS(10)) == pdTRUE) {
            delta = step;
            while (xQueueReceive(rotation_events, &step, 0) == pdTRUE) delta += step;
        }
        const auto press = read_button(button);
        const auto now = xTaskGetTickCount();
        bool changed = false;
        if (!available && radio && now - last_probe >= pdMS_TO_TICKS(1000)) {
            last_probe = now;
            available = i2c_master_probe(bus, address, timeout_ms) == ESP_OK;
            if (available) {
                ESP_LOGI(tag, "TEA5767 ready at 0x60");
                view.status = RadioStatus::ready;
                changed = true;
            } else if (view.status != RadioStatus::unavailable) {
                view.status = RadioStatus::unavailable;
                changed = true;
            }
        }
        if (press == Press::long_press && view.page != MediaPage::menu) {
            view.menu_music = view.page == MediaPage::music;
            view.page = MediaPage::menu;
            changed = true;
        } else if (view.page == MediaPage::menu) {
            if (delta % 2) {
                view.menu_music = !view.menu_music;
                changed = true;
            }
            if (press == Press::short_press) {
                view.page = view.menu_music ? MediaPage::music : MediaPage::fm;
                if (view.page == MediaPage::music) {
                    request_fm_audio(false);
                    if (available && view.status == RadioStatus::tuned &&
                        !tune(radio, view.frequency_tenths, true)) {
                        available = false;
                        view.status = RadioStatus::unavailable;
                    }
                    set_music_playing(true);
                } else {
                    set_music_playing(false);
                    const bool resume = available && view.status == RadioStatus::tuned &&
                                        !view.fm_paused;
                    const bool resumed = resume && tune(radio, view.frequency_tenths, false);
                    request_fm_audio(resumed);
                    if (resume && !resumed) {
                        available = false;
                        view.status = RadioStatus::unavailable;
                    }
                    if (available && !scanned) {
                        view.status = RadioStatus::scanning;
                        xQueueOverwrite(updates, &view);
                        const auto best = scan_band(radio, rotation_events);
                        scanned = true;
                        if (best.frequency_tenths) view.selected_tenths = best.frequency_tenths;
                        view.status = best.status == RadioStatus::unavailable
                            ? RadioStatus::unavailable : RadioStatus::ready;
                    }
                }
                changed = true;
            }
        } else if (view.page == MediaPage::music) {
            if (delta) {
                const int volume = std::clamp(view.music_volume + delta * 5, 0, 100);
                if (volume != view.music_volume) {
                    view.music_volume = volume;
                    set_music_volume(volume);
                    ESP_LOGI(tag, "Music volume %d%%", volume);
                    changed = true;
                }
            }
            if (press == Press::short_press) {
                set_music_playing(!music_is_playing());
                changed = true;
            }
        } else if (view.page == MediaPage::fm) {
            if (delta) {
                constexpr int channels = last_channel - first_channel + 1;
                const int index = view.selected_tenths - first_channel;
                view.selected_tenths = first_channel + ((index + delta) % channels + channels) % channels;
                changed = true;
            }
            if (press == Press::short_press && available) {
                if (view.status == RadioStatus::tuned &&
                    view.selected_tenths == view.frequency_tenths) {
                    const bool pause = !view.fm_paused;
                    if (tune(radio, view.frequency_tenths, pause)) {
                        view.fm_paused = pause;
                        request_fm_audio(!pause);
                        ESP_LOGI(tag, "FM %s %.1f MHz", pause ? "paused" : "resumed",
                                 view.frequency_tenths / 10.0);
                    }
                } else {
                    request_fm_audio(false);
                    if (tune(radio, view.selected_tenths, false)) {
                        vTaskDelay(pdMS_TO_TICKS(50));
                        Signal signal;
                        if (read_signal(radio, signal)) {
                            view.frequency_tenths = view.selected_tenths;
                            view.level = signal.level;
                            view.stereo = signal.stereo;
                            view.status = RadioStatus::tuned;
                            view.fm_paused = false;
                            request_fm_audio(true);
                            ESP_LOGI(tag, "FM confirmed %.1f MHz", view.frequency_tenths / 10.0);
                        }
                    }
                }
                changed = true;
            }
            if (available && view.status == RadioStatus::tuned &&
                now - last_status >= pdMS_TO_TICKS(2000)) {
                last_status = now;
                Signal signal;
                if (!read_signal(radio, signal)) {
                    available = false;
                    view.status = RadioStatus::unavailable;
                    request_fm_audio(false);
                    changed = true;
                } else if (signal.level != view.level || signal.stereo != view.stereo) {
                    view.level = signal.level;
                    view.stereo = signal.stereo;
                    changed = true;
                }
            }
        }
        if (changed) xQueueOverwrite(updates, &view);
    }
}
