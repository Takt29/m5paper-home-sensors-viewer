#pragma once

#include <Arduino.h>

struct SensorData {
    float temperature;
    float humidity;
    uint16_t co2;
    bool hasData;
    uint32_t receivedAtMs;

    SensorData() : temperature(0), humidity(0), co2(0),
                   hasData(false), receivedAtMs(0) {}
};

// Bluetooth runs only during a scan: its memory is needed for HTTPS in between.
// Starts a background scan. False if it could not be started.
bool bleStartScan(int durationSec);
// Returns true once after each scan ends. The data below is stable until the next scan.
bool bleScanFinished();

SensorData& getCO2SensorData();
SensorData& getOutdoorMeterData();
