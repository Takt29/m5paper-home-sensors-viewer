#pragma once

#include "secrets.h"

// --- NTP ---
#ifndef NTP_SERVER
#define NTP_SERVER "ntp.nict.jp"
#endif
#define GMT_OFFSET_SEC (9 * 3600)  // JST = UTC+9
#define DAYLIGHT_OFFSET_SEC 0
#ifndef NTP_SYNC_INTERVAL_SEC
#define NTP_SYNC_INTERVAL_SEC 3600  // 1時間
#endif
#ifndef NTP_SYNC_TIMEOUT_MS
#define NTP_SYNC_TIMEOUT_MS 10000
#endif

// --- BLE scan ---
#ifndef BLE_SCAN_DURATION_SEC
#define BLE_SCAN_DURATION_SEC 15
#endif

// --- Sensor update ---
#ifndef UPDATE_INTERVAL_SEC
#define UPDATE_INTERVAL_SEC 300  // 5分
#endif

// --- Data staleness ---
#define DATA_STALE_SEC 1800  // 30分間データ未取得でハイフン表示

// --- CO2 thresholds for face icon (3段階) ---
#define CO2_GOOD 1000
#define CO2_WARNING 1500
