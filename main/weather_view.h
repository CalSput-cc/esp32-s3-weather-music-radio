#pragma once

#include <cstdint>

#include "sht30.h"
#include "tea5767.h"

enum class WeatherStatus { setup, connecting, updating, live, offline };

struct WeatherView {
    WeatherStatus status = WeatherStatus::setup;
    bool has_weather = false;
    char city[48]{};
    char clock[6]{};
    int utc_offset = 0;
    char update_time[6]{};
    float temperature = 0;
    float feels_like = 0;
    float humidity = 0;
    float wind = 0;
    int code = 0;
    bool is_day = true;
    IndoorReading indoor{};
    RadioView radio{};
};

void init_lcd();
void show_weather(const WeatherView &view, bool radio_only = false);
void overlay_weather(const WeatherView &view, int first_row, int rows, std::uint8_t *pixels);
void weather_task(void *);
