#include "sht30.h"

#include <cmath>
#include <cstdint>

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

constexpr char tag[] = "sht30";
constexpr int timeout_ms = 60;
i2c_master_bus_handle_t bus;
i2c_master_dev_handle_t sensor;
bool last_read_valid;
bool reported_failure;

bool open_sensor()
{
    if (!bus) {
        i2c_master_bus_config_t config{};
        config.i2c_port = I2C_NUM_0;
        config.sda_io_num = GPIO_NUM_4;
        config.scl_io_num = GPIO_NUM_5;
        config.clk_source = I2C_CLK_SRC_DEFAULT;
        config.glitch_ignore_cnt = 7;
        config.flags.enable_internal_pullup = true;
        if (i2c_new_master_bus(&config, &bus) != ESP_OK) {
            return false;
        }
    }

    constexpr std::uint16_t addresses[] = {0x44, 0x45};
    for (const auto address : addresses) {
        if (i2c_master_probe(bus, address, timeout_ms) != ESP_OK) {
            continue;
        }
        i2c_device_config_t config{};
        config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        config.device_address = address;
        config.scl_speed_hz = 100000;
        if (i2c_master_bus_add_device(bus, &config, &sensor) == ESP_OK) {
            ESP_LOGI(tag, "SHT30 detected at 0x%02x", address);
            return true;
        }
    }
    return false;
}

std::uint8_t crc(const std::uint8_t *bytes)
{
    std::uint8_t value = 0xff;
    for (int index = 0; index < 2; ++index) {
        value ^= bytes[index];
        for (int bit = 0; bit < 8; ++bit) {
            value = (value << 1) ^ ((value & 0x80) ? 0x31 : 0x00);
        }
    }
    return value;
}

IndoorReading unavailable()
{
    if (!reported_failure || last_read_valid) {
        ESP_LOGW(tag, "SHT30 reading unavailable");
        reported_failure = true;
    }
    last_read_valid = false;
    return {};
}

}  // namespace

IndoorReading read_sht30()
{
    if (!sensor && !open_sensor()) {
        return unavailable();
    }
    constexpr std::uint8_t measure[] = {0x24, 0x00};
    std::uint8_t response[6];
    if (i2c_master_transmit(sensor, measure, sizeof(measure), timeout_ms) == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(25));
        if (i2c_master_receive(sensor, response, sizeof(response), timeout_ms) == ESP_OK &&
            crc(response) == response[2] && crc(response + 3) == response[5]) {
            const int raw_temperature = (response[0] << 8) | response[1];
            const int raw_humidity = (response[3] << 8) | response[4];
            const int temperature = std::lround(-450.0 + 1750.0 * raw_temperature / 65535.0);
            const int humidity = std::lround(100.0 * raw_humidity / 65535.0);
            if (!last_read_valid) {
                ESP_LOGI(tag, "SHT30 sample: %.1f C, %d%% RH", temperature / 10.0, humidity);
            }
            last_read_valid = true;
            return {true, temperature, humidity};
        }
    }
    if (i2c_master_bus_rm_device(sensor) == ESP_OK) {
        sensor = nullptr;
    }
    return unavailable();
}
