#include "weather_view.h"

#include <algorithm>

#include <array>

#include <cstdio>

#include <cstring>

extern const std::uint8_t chinese_font_start[] asm("_binary_chinese_font_bin_start");
extern const std::uint8_t chinese_font_end[] asm("_binary_chinese_font_bin_end");

namespace {

constexpr int screen_width = 320;
constexpr int screen_height = 240;
using Glyph = std::array<std::uint8_t, 5>;

constexpr int chinese_size = 16;
constexpr int chinese_record_size = 2 + chinese_size * 2;

const std::uint8_t *chinese_glyph(unsigned codepoint)
{
    std::size_t first = 0;
    std::size_t last = (reinterpret_cast<std::uintptr_t>(chinese_font_end) -
                        reinterpret_cast<std::uintptr_t>(chinese_font_start)) / chinese_record_size;
    while (first < last) {
        const auto middle = first + (last - first) / 2;
        const auto *record = chinese_font_start + middle * chinese_record_size;
        const unsigned key = (record[0] << 8) | record[1];
        if (key == codepoint) {
            return record + 2;
        }
        if (key < codepoint) {
            first = middle + 1;
        } else {
            last = middle;
        }
    }
    return nullptr;
}

constexpr Glyph letters[] = {
    {0x7e,0x11,0x11,0x11,0x7e}, {0x7f,0x49,0x49,0x49,0x36},
    {0x3e,0x41,0x41,0x41,0x22}, {0x7f,0x41,0x41,0x22,0x1c},
    {0x7f,0x49,0x49,0x49,0x41}, {0x7f,0x09,0x09,0x09,0x01},
    {0x3e,0x41,0x49,0x49,0x7a}, {0x7f,0x08,0x08,0x08,0x7f},
    {0x00,0x41,0x7f,0x41,0x00}, {0x20,0x40,0x41,0x3f,0x01},
    {0x7f,0x08,0x14,0x22,0x41}, {0x7f,0x40,0x40,0x40,0x40},
    {0x7f,0x02,0x0c,0x02,0x7f}, {0x7f,0x04,0x08,0x10,0x7f},
    {0x3e,0x41,0x41,0x41,0x3e}, {0x7f,0x09,0x09,0x09,0x06},
    {0x3e,0x41,0x51,0x21,0x5e}, {0x7f,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7f,0x01,0x01},
    {0x3f,0x40,0x40,0x40,0x3f}, {0x1f,0x20,0x40,0x20,0x1f},
    {0x3f,0x40,0x38,0x40,0x3f}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43}
};
constexpr Glyph digits[] = {
    {0x3e,0x45,0x49,0x51,0x3e}, {0x00,0x42,0x7f,0x40,0x00},
    {0x62,0x51,0x49,0x49,0x46}, {0x22,0x41,0x49,0x49,0x36},
    {0x18,0x14,0x12,0x7f,0x10}, {0x2f,0x49,0x49,0x49,0x31},
    {0x3e,0x49,0x49,0x49,0x32}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x26,0x49,0x49,0x49,0x3e}
};

Glyph glyph(char ch)
{
    if (ch >= 'a' && ch <= 'z') {
        ch -= 'a' - 'A';
    }
    if (ch >= 'A' && ch <= 'Z') {
        return letters[ch - 'A'];
    }
    if (ch >= '0' && ch <= '9') {
        return digits[ch - '0'];
    }
    switch (ch) {
        case '-': return {8,8,8,8,8};
        case '.': return {0,0,0x60,0x60,0};
        case ':': return {0,0,0x24,0,0};
        case '%': return {0x63,0x13,0x08,0x64,0x63};
        case '/': return {0x40,0x20,0x10,0x08,0x04};
        default: return {};
    }
}

struct Color { unsigned red, green, blue; };
constexpr Color glass{8, 25, 42};
constexpr Color white{242, 249, 255};
constexpr Color muted{152, 180, 208};
constexpr Color cyan{108, 238, 226};
constexpr Color amber{253, 199, 114};

class Strip {
public:
    Strip(int first, int rows, std::uint8_t *pixels)
        : first_(first), last_(first + rows), pixels_(pixels) {}

    void rounded(int x, int y, int width, int height, int radius, Color color,
                 unsigned alpha = 255)
    {
        for (int px = std::max(first_, x); px < std::min(last_, x + width); ++px) {
            const int dx = px - std::clamp(px, x + radius, x + width - radius - 1);
            for (int py = y; py < y + height; ++py) {
                const int dy = py - std::clamp(py, y + radius, y + height - radius - 1);
                if (dx * dx + dy * dy <= radius * radius) {
                    put(px, py, color, alpha);
                }
            }
        }
    }

    void circle(int x, int y, int radius, Color color)
    {
        rounded(x - radius, y - radius, 2 * radius + 1, 2 * radius + 1, radius, color);
    }

    void text(int x, int y, const char *value, int scale, Color color, int max_chars = 64)
    {
        for (int n = 0; n < max_chars && value[n] && x < screen_width; ++n, x += scale * 6) {
            if (x + scale * 5 <= first_ || x >= last_) {
                continue;
            }
            const auto columns = glyph(value[n]);
            for (int col = 0; col < 5; ++col) {
                for (int row = 0; row < 7; ++row) {
                    if (columns[col] & (1 << row)) {
                        rounded(x + col * scale, y + row * scale, scale, scale, 0, color);
                    }
                }
            }
        }
    }

    void chinese(int x, int y, const char *value, Color color, int max_width = screen_width)
    {
        const auto *p = reinterpret_cast<const std::uint8_t *>(value);
        const int right = std::min(screen_width, x + max_width);
        while (*p && x < right) {
            if (*p < 128) {
                const char letter[]{static_cast<char>(*p++), '\0'};
                text(x, y + 4, letter, 1, color);
                x += 6;
                continue;
            }
            if ((*p & 0xf0) != 0xe0 || !p[1] || !p[2] || x + chinese_size > right) {
                break;
            }
            const unsigned codepoint = ((p[0] & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
            p += 3;
            const auto *bitmap = chinese_glyph(codepoint);
            if (bitmap && x + chinese_size > first_ && x < last_) {
                for (int px = std::max(x, first_); px < std::min(x + chinese_size, last_); ++px) {
                    const int column = px - x;
                    for (int row = 0; row < chinese_size; ++row) {
                        if (bitmap[row * 2 + column / 8] & (0x80 >> (column % 8))) {
                            put(px, y + row, color, 255);
                        }
                    }
                }
            }
            x += chinese_size;
        }
    }
private:
    void put(int x, int y, Color color, unsigned alpha)
    {
        // The panel is addressed in portrait. The wallpaper is stored rotated the same way.
        auto *target = pixels_ + 2 * ((x - first_) * screen_height + screen_height - 1 - y);
        const unsigned base = (target[0] << 8) | target[1];
        const unsigned inverse = 255 - alpha;
        const unsigned red = (color.red * alpha + ((base >> 11) * 255 / 31) * inverse) / 255;
        const unsigned green = (color.green * alpha + (((base >> 5) & 63) * 255 / 63) * inverse) / 255;
        const unsigned blue = (color.blue * alpha + ((base & 31) * 255 / 31) * inverse) / 255;
        const unsigned rgb = ((red & 248) << 8) | ((green & 252) << 3) | (blue >> 3);
        target[0] = rgb >> 8;
        target[1] = rgb & 255;
    }

    int first_, last_;
    std::uint8_t *pixels_;
};

const char *description(int code)
{
    if (code == 0) return "晴朗";
    if (code < 3) return "少云";
    if (code == 3) return "阴天";
    if (code < 50) return "有雾";
    if (code < 60) return "毛毛雨";
    if (code < 70) return "下雨";
    if (code < 80 || code == 85 || code == 86) return "下雪";
    if (code < 95) return "阵雨";
    return "雷阵雨";
}

const char *status_text(WeatherStatus status)
{
    switch (status) {
        case WeatherStatus::setup: return "设置无线网";
        case WeatherStatus::connecting: return "连接中";
        case WeatherStatus::updating: return "更新中";
        case WeatherStatus::live: return "已更新";
        case WeatherStatus::offline: return "离线";
    }
    return "";
}

void weather_icon(Strip &strip, const WeatherView &view)
{
    if (!view.has_weather || view.code <= 2) {
        strip.circle(121, 92, 8, view.has_weather && !view.is_day ? muted : amber);
    }
    if (view.has_weather && view.code > 0) {
        strip.circle(112, 98, 5, white);
        strip.circle(120, 95, 7, white);
        strip.rounded(108, 98, 23, 7, 3, white);
        if (view.code >= 50) {
            for (int x = 112; x <= 126; x += 7) {
                strip.rounded(x, 107, 2, 5, 0, cyan);
            }
        }
    }
}

}  // namespace

void overlay_weather(const WeatherView &view, int first_row, int rows, std::uint8_t *pixels)
{
    Strip strip(first_row, rows, pixels);

    strip.rounded(10, 8, 137, 55, 15, glass, 243);
    strip.text(20, 16, view.clock[0] ? view.clock : "--:--", 4, white);
    strip.chinese(20, 44, view.city[0] ? view.city : "本地天气", cyan, 102);
    strip.circle(131, 51, 3, view.status == WeatherStatus::live ? cyan : amber);

    strip.rounded(10, 69, 137, 83, 15, glass, 237);
    strip.chinese(20, 76, view.has_weather ? description(view.code) : status_text(view.status),
                  cyan, 85);
    weather_icon(strip, view);
    char value[32];
    std::snprintf(value, sizeof(value), "%.0f", view.temperature);
    strip.text(21, 96, view.has_weather ? value : "--", 3, white, 3);
    strip.text(79, 99, "C", 1, muted);
    strip.chinese(19, 119, "体感", muted, 32);
    strip.chinese(58, 119, "湿度", muted, 32);
    strip.chinese(99, 119, "风速", muted, 32);
    std::snprintf(value, sizeof(value), "%.0f C", view.feels_like);
    strip.text(20, 137, view.has_weather ? value : "--", 1, white);
    std::snprintf(value, sizeof(value), "%.0f%%", view.humidity);
    strip.text(59, 137, view.has_weather ? value : "--", 1, white);
    std::snprintf(value, sizeof(value), "%.0fKM/H", view.wind);
    strip.text(97, 137, view.has_weather ? value : "--", 1, white, 7);

    strip.rounded(10, 158, 137, 69, 15, glass, 247);
    strip.chinese(20, 166, "室内温湿度", cyan);
    strip.circle(130, 174, 3, view.indoor.valid ? cyan : amber);
    strip.rounded(77, 189, 1, 27, 0, muted, 100);
    strip.chinese(21, 185, "温度", muted, 32);
    strip.chinese(85, 185, "湿度", muted, 32);
    std::snprintf(value, sizeof(value), "%.1f", view.indoor.temperature_tenths / 10.0);
    strip.text(20, 204, view.indoor.valid ? value : "--", std::strlen(value) > 4 ? 1 : 2, white, 5);
    strip.text(69, 215, "C", 1, muted);
    std::snprintf(value, sizeof(value), "%d%%", view.indoor.humidity);
    strip.text(85, 204, view.indoor.valid ? value : "--", 2, white);
    const bool pending_fm = view.radio.status != RadioStatus::tuned ||
                            view.radio.selected_tenths != view.radio.frequency_tenths;
    strip.rounded(171, 106, 139, 39, 12, glass, 232);
    if (view.radio.page == MediaPage::music) {
        strip.chinese(179, 109, "旋转调音量", cyan, 80);
        std::snprintf(value, sizeof(value), "%d%%", view.radio.music_volume);
        strip.text(275, 114, value, 1, white);
        strip.chinese(179, 126, view.radio.music_playing ? "短按暂停" : "短按播放", white, 64);
        strip.chinese(245, 126, "长按返回", muted, 64);
    } else if (view.radio.page == MediaPage::fm) {
        strip.chinese(179, 109, "旋转选台", cyan, 64);
        strip.chinese(179, 126, pending_fm ? "短按确认" :
                      (view.radio.fm_paused ? "短按继续" : "短按暂停"), white, 64);
        strip.chinese(245, 126, "长按返回", muted, 64);
    } else {
        strip.chinese(179, 109, "旋转选来源", cyan, 80);
        strip.chinese(179, 126, "短按确认", white, 64);
    }

    strip.rounded(171, 149, 139, 78, 15, glass, 240);
    if (view.radio.page == MediaPage::menu) {
        strip.chinese(181, 158, "播放来源", cyan, 64);
        const int start = view.radio.menu_music ? 244 : 181;
        strip.rounded(start, 184, 55, 28, 14, cyan, 230);
        strip.chinese(192, 190, "电台", view.radio.menu_music ? white : glass, 32);
        strip.chinese(255, 190, "音乐", view.radio.menu_music ? glass : white, 32);
    } else if (view.radio.page == MediaPage::music) {
        strip.chinese(181, 156, "音乐播放", cyan, 64);
        strip.chinese(262, 156, view.radio.music_playing ? "播放中" : "已暂停", muted, 48);
        strip.chinese(181, 177, view.radio.music_total ? "本地音乐" : "未添加音乐", white, 112);
        strip.rounded(181, 201, 119, 3, 1, muted, 124);
        const unsigned total = view.radio.music_total;
        const unsigned current = view.radio.music_elapsed;
        const int progress = total ? std::min(119u, (119 * current) / total) : 0;
        if (progress) strip.rounded(181, 201, progress, 3, 0, cyan);
        strip.circle(181 + std::min(progress, 118), 202, 3, cyan);
        std::snprintf(value, sizeof(value), "%02u:%02u / %02u:%02u",
                      current / 60, current % 60, total / 60, total % 60);
        strip.text(181, 213, value, 1, white);
    } else {
        strip.chinese(181, 157, "调频电台", cyan, 64);

        if (view.radio.status == RadioStatus::ready || view.radio.status == RadioStatus::tuned) {
            std::snprintf(value, sizeof(value), "%.1f", view.radio.selected_tenths / 10.0);
            strip.text(182, 183, value, 2, white);
            strip.text(247, 187, "MHZ", 1, muted);
            for (int bar = 0; bar < 4; ++bar) {
                const int height = 3 + bar * 3;
                const Color color = view.radio.level > bar * 4 ? cyan : muted;
                const unsigned alpha = view.radio.level > bar * 4 ? 255 : 85;
                strip.rounded(269 + bar * 7, 198 - height, 4, height, 1, color, alpha);
            }
            strip.chinese(182, 205, pending_fm ? "待确认" : (view.radio.fm_paused ? "已暂停" :
                          (view.radio.stereo ? "立体声" : "单声道")), muted, 64);
        } else {
            strip.chinese(181, 187, view.radio.status == RadioStatus::scanning ?
                          "正在搜台" : "模块未连接", white, 112);
        }
    }
    strip.text(20, 231, "OPEN-METEO", 1, glass);
}
