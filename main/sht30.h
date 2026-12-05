#pragma once

struct IndoorReading {
    bool valid = false;
    int temperature_tenths = 0;
    int humidity = 0;
};

IndoorReading read_sht30();
