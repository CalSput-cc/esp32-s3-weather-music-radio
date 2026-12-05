#include "audio.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_adc/adc_continuous.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/soc_caps.h"

#ifdef DASHBOARD_MUSIC
extern const std::int16_t music_start[] asm("_binary_demo_music_pcm_start");
extern const std::uint8_t music_end[] asm("_binary_demo_music_pcm_end");
#else
constexpr std::int16_t music_start[]{0};
#endif

namespace {
constexpr char tag[] = "fm_audio";
constexpr unsigned rate = 32000;
constexpr unsigned samples = 256;
constexpr unsigned frame_bytes = samples * SOC_ADC_DIGI_RESULT_BYTES;
constexpr gpio_num_t shutdown_pin = GPIO_NUM_1;
constexpr gpio_num_t gain_pin = GPIO_NUM_2;
constexpr int adc_channel = ADC_CHANNEL_7;  // ADC1, GPIO8
std::atomic<bool> playback_requested{false};
std::atomic<bool> playing_music{false};
std::atomic<int> music_volume{35};
std::atomic<unsigned> music_offset{0};
constexpr unsigned music_rate = 16000;

unsigned music_sample_count()
{
#ifdef DASHBOARD_MUSIC
    return (reinterpret_cast<std::uintptr_t>(music_end) -
            reinterpret_cast<std::uintptr_t>(music_start)) / sizeof(music_start[0]);
#else
    return 0;
#endif
}

esp_err_t start_i2s(i2s_chan_handle_t &transmit)
{
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    channel.auto_clear = true;
    channel.dma_frame_num = samples;
    esp_err_t error = i2s_new_channel(&channel, &transmit, nullptr);
    if (error != ESP_OK) return error;

    i2s_std_config_t config{};
    config.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    config.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                          I2S_SLOT_MODE_STEREO);
    config.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    config.gpio_cfg.bclk = GPIO_NUM_41;
    config.gpio_cfg.ws = GPIO_NUM_40;
    config.gpio_cfg.dout = GPIO_NUM_42;
    config.gpio_cfg.din = I2S_GPIO_UNUSED;
    error = i2s_channel_init_std_mode(transmit, &config);
    return error == ESP_OK ? i2s_channel_enable(transmit) : error;
}

esp_err_t start_adc(adc_continuous_handle_t &input)
{
    adc_continuous_handle_cfg_t handle{};
    handle.max_store_buf_size = frame_bytes * 8;
    handle.conv_frame_size = frame_bytes;
    handle.flags.flush_pool = true;
    esp_err_t error = adc_continuous_new_handle(&handle, &input);
    if (error != ESP_OK) return error;

    adc_digi_pattern_config_t pattern{};
    pattern.atten = ADC_ATTEN_DB_12;
    pattern.channel = adc_channel;
    pattern.unit = ADC_UNIT_1;
    pattern.bit_width = SOC_ADC_DIGI_MAX_BITWIDTH;
    adc_continuous_config_t config{};
    config.sample_freq_hz = rate;
    config.conv_mode = ADC_CONV_SINGLE_UNIT_1;
    config.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
    config.pattern_num = 1;
    config.adc_pattern = &pattern;
    error = adc_continuous_config(input, &config);
    return error;
}
}  // namespace

void request_fm_audio(bool enabled)
{
    playback_requested.store(enabled, std::memory_order_relaxed);
}

void set_music_playing(bool enabled)
{
    if (enabled && music_offset.load() >= music_sample_count()) music_offset.store(0);
    playing_music.store(enabled && music_sample_count() != 0);
}

void set_music_volume(int percent)
{
    music_volume.store(std::clamp(percent, 0, 100), std::memory_order_relaxed);
}

bool music_is_playing() { return playing_music.load(); }
unsigned music_elapsed() { return music_offset.load() / music_rate; }
unsigned music_duration() { return music_sample_count() / music_rate; }

void fm_audio_task(void *)
{
    gpio_set_level(shutdown_pin, 0);
    gpio_set_direction(shutdown_pin, GPIO_MODE_OUTPUT);
    gpio_set_direction(gain_pin, GPIO_MODE_INPUT);
    gpio_set_pull_mode(gain_pin, GPIO_FLOATING);

    i2s_chan_handle_t transmit = nullptr;
    adc_continuous_handle_t input = nullptr;
    esp_err_t error = start_i2s(transmit);
    if (error != ESP_OK) {
        ESP_LOGE(tag, "MAX98357A unavailable: %s", esp_err_to_name(error));
        if (transmit) i2s_del_channel(transmit);
        vTaskDelete(nullptr);
        return;
    }
    error = start_adc(input);
    if (error != ESP_OK) {
        ESP_LOGW(tag, "FM ADC unavailable: %s", esp_err_to_name(error));
        if (input) adc_continuous_deinit(input);
        input = nullptr;
    }
    ESP_LOGI(tag, "MAX98357A I2S initialized; music length %u seconds", music_duration());

    alignas(adc_digi_output_data_t) std::uint8_t raw[frame_bytes];
    std::int16_t pcm[samples * 2];
    int dc = 0;
    bool amplifier_on = false;
    bool reported_wait = false;
    unsigned biased_frames = 0;
    bool adc_running = false;
    while (true) {
        if (music_is_playing()) {
            if (adc_running) {
                adc_continuous_stop(input);
                adc_running = false;
            }
            const unsigned start = music_offset.load();
            const unsigned length = music_sample_count();
            if (start >= length) {
                set_music_playing(false);
                gpio_set_level(shutdown_pin, 0);
                amplifier_on = false;
                continue;
            }
            const unsigned count = std::min(samples / 2, length - start);
            const int volume = music_volume.load(std::memory_order_relaxed);
            for (unsigned n = 0; n < count; ++n) {
                const int first = music_start[start + n];
                const int next = start + n + 1 < length ? music_start[start + n + 1] : first;
                pcm[n * 4] = pcm[n * 4 + 1] = first * volume / 100;
                pcm[n * 4 + 2] = pcm[n * 4 + 3] = (first + next) * volume / 200;
            }
            if (!amplifier_on) {
                gpio_set_level(shutdown_pin, 1);
                amplifier_on = true;
                ESP_LOGI(tag, "Music output active: Demo melody");
            }
            std::size_t written = 0;
            i2s_channel_write(transmit, pcm, count * 4 * sizeof(pcm[0]), &written, 50);
            music_offset.store(start + written / (4 * sizeof(pcm[0])));
            continue;
        }

        const bool requested = input && playback_requested.load(std::memory_order_relaxed);
        if (!requested) {
            if (adc_running) {
                adc_continuous_stop(input);
                adc_running = false;
            }
            if (amplifier_on) {
                gpio_set_level(shutdown_pin, 0);
                amplifier_on = false;
            }
            reported_wait = false;
            biased_frames = 0;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (!adc_running) {
            if (adc_continuous_start(input) != ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            adc_running = true;
        }
        std::uint32_t bytes = 0;
        error = adc_continuous_read(input, raw, sizeof(raw), &bytes, 50);
        unsigned count = 0;
        unsigned sum = 0;
        if (error == ESP_OK) {
            for (unsigned index = 0; index + SOC_ADC_DIGI_RESULT_BYTES <= bytes;
                 index += SOC_ADC_DIGI_RESULT_BYTES) {
                adc_digi_output_data_t sample{};
                std::memcpy(&sample, raw + index, sizeof(sample));
                if (sample.type2.channel != adc_channel) continue;
                const int value = sample.type2.data;
                sum += value;
                if (!dc) dc = value * 256;
                dc += (value * 256 - dc) / 64;
                const int amplitude = std::clamp((value - dc / 256) * 20, -24000, 24000);
                pcm[count * 2] = pcm[count * 2 + 1] = static_cast<std::int16_t>(amplitude);
                ++count;
            }
        }
        const bool biased = count && sum / count >= 950 && sum / count <= 3450;
        biased_frames = requested && biased ? std::min(biased_frames + 1, 4u) : 0;
        const bool enabled = biased_frames == 4;
        if (enabled != amplifier_on) {
            gpio_set_level(shutdown_pin, enabled);
            amplifier_on = enabled;
            if (enabled) ESP_LOGI(tag, "FM audio enabled");
        }
        if (requested && !biased && !reported_wait) {
            ESP_LOGW(tag, "Waiting for biased analog audio on GPIO8");
            reported_wait = true;
        }
        if (count) {
            if (!enabled) std::fill_n(pcm, count * 2, 0);
            std::size_t written = 0;
            i2s_channel_write(transmit, pcm, count * 2 * sizeof(pcm[0]), &written, 20);
        }
    }
}



