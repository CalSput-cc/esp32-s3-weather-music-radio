#include <cstring>
#include <ctime>

#include "audio.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "weather_view.h"

void rgb_led_task(void *);

namespace {

bool update_clock(WeatherView &view)
{
    const auto now = std::time(nullptr);
    if (!view.has_weather || now < 1700000000) {
        return false;
    }

    const auto local = now + view.utc_offset;
    std::tm time{};
    char clock[6]{};
    if (!gmtime_r(&local, &time) ||
        std::strftime(clock, sizeof(clock), "%H:%M", &time) == 0 ||
        std::strcmp(clock, view.clock) == 0) {
        return false;
    }
    std::memcpy(view.clock, clock, sizeof(clock));
    return true;
}

}  // namespace

extern "C" void app_main()
{
    init_lcd();
    set_music_playing(true);
    if (xTaskCreate(rgb_led_task, "rgb_led", 4096, nullptr, 3, nullptr) != pdPASS) {
        ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    }

    const auto updates = xQueueCreate(1, sizeof(WeatherView));
    const auto radio_updates = xQueueCreate(1, sizeof(RadioView));
    const auto events = xQueueCreateSet(2);
    if (!updates || !radio_updates || !events ||
        xQueueAddToSet(updates, events) != pdPASS ||
        xQueueAddToSet(radio_updates, events) != pdPASS ||
        xTaskCreate(weather_task, "weather", 12288, updates, 4, nullptr) != pdPASS ||
        xTaskCreate(fm_audio_task, "fm_audio", 6144, nullptr, 5, nullptr) != pdPASS ||
        xTaskCreate(radio_task, "radio", 4096, radio_updates, 4, nullptr) != pdPASS) {
        ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    }


    constexpr TickType_t sensor_interval = pdMS_TO_TICKS(5000);
    WeatherView view{};
    RadioView radio{};
    auto indoor = read_sht30();
    auto last_sample = xTaskGetTickCount();
    view.indoor = indoor;
    radio.music_total = music_duration();
    radio.music_playing = music_is_playing();
    view.radio = radio;
    show_weather(view);
    while (true) {
        WeatherView next{};
        const auto event = xQueueSelectFromSet(events, pdMS_TO_TICKS(100));
        bool redraw = event == updates && xQueueReceive(updates, &next, 0) == pdTRUE;
        const bool radio_changed = event == radio_updates &&
                                   xQueueReceive(radio_updates, &radio, 0) == pdTRUE;
        if (redraw) {
            view = next;
        }
        const TickType_t now = xTaskGetTickCount();
        if (now - last_sample >= sensor_interval) {
            last_sample = now;
            const auto reading = read_sht30();
            if (reading.valid != indoor.valid ||
                reading.temperature_tenths != indoor.temperature_tenths ||
                reading.humidity != indoor.humidity) {
                redraw = true;
            }
            indoor = reading;
        }
        const unsigned elapsed = music_elapsed();
        const bool playing = music_is_playing();
        const bool music_changed = radio.page == MediaPage::music &&
                                   (radio.music_elapsed != elapsed || radio.music_playing != playing);
        radio.music_elapsed = elapsed;
        radio.music_playing = playing;
        radio.music_total = music_duration();
        redraw = update_clock(view) || redraw;
        if (redraw || radio_changed || music_changed) {
            view.indoor = indoor;
            view.radio = radio;
            show_weather(view, !redraw);
        }
    }
}
