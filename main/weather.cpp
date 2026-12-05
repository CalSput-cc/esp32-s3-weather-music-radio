#include "weather_view.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

namespace {

constexpr char tag[] = "weather";
constexpr EventBits_t connected = BIT0;
constexpr unsigned refresh_ms = 15 * 60 * 1000;
constexpr unsigned retry_ms = 30 * 1000;
EventGroupHandle_t wifi_events;

struct Response {
    char data[2048]{};
    size_t size = 0;
    bool overflow = false;
};

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

esp_err_t on_http_event(esp_http_client_event_t *event)
{
    if (event->event_id == HTTP_EVENT_ON_DATA) {
        auto &body = *static_cast<Response *>(event->user_data);
        const auto bytes = static_cast<size_t>(event->data_len);
        if (bytes > sizeof(body.data) - body.size - 1) {
            body.overflow = true;
            return ESP_ERR_INVALID_SIZE;
        }
        std::memcpy(body.data + body.size, event->data, bytes);
        body.size += bytes;
        body.data[body.size] = '\0';
    }
    return ESP_OK;
}

Json get_json(const char *url, const char *service)
{
    Response body;
    esp_http_client_config_t config{};
    config.url = url;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.event_handler = on_http_event;
    config.user_data = &body;
    config.timeout_ms = 8000;

    const auto client = esp_http_client_init(&config);
    if (!client) {
        return Json(nullptr, cJSON_Delete);
    }
    const esp_err_t error = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (error != ESP_OK || status != 200 || body.overflow) {
        ESP_LOGW(tag, "%s: %s (HTTP %d)", service, esp_err_to_name(error), status);
        return Json(nullptr, cJSON_Delete);
    }
    return Json(cJSON_Parse(body.data), cJSON_Delete);
}

void on_network_event(void *, esp_event_base_t base, int32_t id, void *)
{
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(wifi_events, connected);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(wifi_events, connected);
    }
}

void init_wifi()
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_events = xEventGroupCreate();
    const auto station = esp_netif_create_default_wifi_sta();
    if (!wifi_events || !station) {
        ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    }

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                               on_network_event, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                                               on_network_event, nullptr));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));

    wifi_config_t config{};
    constexpr char ssid[] = CONFIG_WEATHER_WIFI_SSID;
    constexpr char password[] = CONFIG_WEATHER_WIFI_PASSWORD;
    static_assert(sizeof(ssid) <= sizeof(config.sta.ssid) + 1, "Wi-Fi SSID is too long");
    static_assert(sizeof(password) <= sizeof(config.sta.password) + 1, "Wi-Fi password is too long");
    std::memcpy(config.sta.ssid, ssid, sizeof(ssid) - 1);
    std::memcpy(config.sta.password, password, sizeof(password) - 1);
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
    ESP_ERROR_CHECK(esp_wifi_start());
}

bool locate(double &latitude, double &longitude, char (&city)[48])
{
    const Json data = get_json("https://ipwho.is/?fields=success,city,latitude,longitude&lang=zh-CN",
                               "IP geolocation");
    const auto success = cJSON_GetObjectItemCaseSensitive(data.get(), "success");
    const auto lat = cJSON_GetObjectItemCaseSensitive(data.get(), "latitude");
    const auto lon = cJSON_GetObjectItemCaseSensitive(data.get(), "longitude");
    if (!cJSON_IsTrue(success) || !cJSON_IsNumber(lat) || !cJSON_IsNumber(lon) ||
        lat->valuedouble < -90 || lat->valuedouble > 90 ||
        lon->valuedouble < -180 || lon->valuedouble > 180) {
        return false;
    }

    latitude = lat->valuedouble;
    longitude = lon->valuedouble;
    const auto name = cJSON_GetObjectItemCaseSensitive(data.get(), "city");
    const char *label = cJSON_IsString(name) && name->valuestring[0] ? name->valuestring : "本地天气";
    std::snprintf(city, sizeof(city), "%s", label);
    return true;
}

bool fetch_weather(WeatherView &view)
{
    WeatherView next{};
    double latitude, longitude;
    if (!locate(latitude, longitude, next.city)) {
        return false;
    }

    char url[320];
    std::snprintf(url, sizeof(url),
                  "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
                  "&current=temperature_2m,apparent_temperature,relative_humidity_2m,"
                  "wind_speed_10m,weather_code,is_day&timezone=auto",
                  latitude, longitude);
    const Json data = get_json(url, "Open-Meteo");
    const auto current = cJSON_GetObjectItemCaseSensitive(data.get(), "current");

    struct Reading { const char *name; float *value; };
    const Reading readings[] = {
        {"temperature_2m", &next.temperature}, {"apparent_temperature", &next.feels_like},
        {"relative_humidity_2m", &next.humidity}, {"wind_speed_10m", &next.wind}
    };
    for (const auto &reading : readings) {
        const auto value = cJSON_GetObjectItemCaseSensitive(current, reading.name);
        if (!cJSON_IsNumber(value)) {
            return false;
        }
        *reading.value = static_cast<float>(value->valuedouble);
    }
    const auto code = cJSON_GetObjectItemCaseSensitive(current, "weather_code");
    const auto day = cJSON_GetObjectItemCaseSensitive(current, "is_day");
    const auto offset = cJSON_GetObjectItemCaseSensitive(data.get(), "utc_offset_seconds");
    const auto time = cJSON_GetObjectItemCaseSensitive(current, "time");
    if (!cJSON_IsNumber(code) || !cJSON_IsNumber(day) || !cJSON_IsString(time) || !cJSON_IsNumber(offset) ||
        std::strlen(time->valuestring) < 16 || time->valuestring[10] != 'T') {
        return false;
    }
    next.code = code->valueint;
    next.utc_offset = offset->valueint;
    next.is_day = day->valueint != 0;
    std::memcpy(next.update_time, time->valuestring + 11, 5);
    next.has_weather = true;
    next.status = WeatherStatus::live;
    view = next;
    return true;
}

}  // namespace

void weather_task(void *context)
{
    const auto updates = static_cast<QueueHandle_t>(context);
    WeatherView view{};
    xQueueOverwrite(updates, &view);
    if (CONFIG_WEATHER_WIFI_SSID[0] == '\0') {
        ESP_LOGI(tag, "Wi-Fi setup needed: set Weather dashboard credentials in menuconfig");
        vTaskDelete(nullptr);
        return;
    }

    init_wifi();
    bool sntp_started = false;
    while (true) {
        if (!(xEventGroupGetBits(wifi_events) & connected)) {
            view.status = WeatherStatus::connecting;
            xQueueOverwrite(updates, &view);
            const esp_err_t result = esp_wifi_connect();
            if (result != ESP_OK && result != ESP_ERR_WIFI_CONN) {
                ESP_LOGW(tag, "Wi-Fi: %s", esp_err_to_name(result));
            }
            if (!(xEventGroupWaitBits(wifi_events, connected, pdFALSE, pdTRUE,
                                      pdMS_TO_TICKS(20000)) & connected)) {
                view.status = WeatherStatus::offline;
                xQueueOverwrite(updates, &view);
                vTaskDelay(pdMS_TO_TICKS(retry_ms));
                continue;
            }
        }

        view.status = WeatherStatus::updating;
        xQueueOverwrite(updates, &view);
        if (!sntp_started) {
            esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("time.cloudflare.com");
            sntp_started = esp_netif_sntp_init(&config) == ESP_OK;
        }
        if (std::time(nullptr) < 1700000000 && sntp_started) {
            esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000));
        }
        const bool ok = std::time(nullptr) >= 1700000000 && fetch_weather(view);
        if (!ok) {
            view.status = WeatherStatus::offline;
            ESP_LOGW(tag, "Weather update unavailable; retrying");
        } else {
            ESP_LOGI(tag, "Weather updated");
        }
        xQueueOverwrite(updates, &view);
        vTaskDelay(pdMS_TO_TICKS(ok ? refresh_ms : retry_ms));
    }
}
