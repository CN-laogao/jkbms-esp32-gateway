#pragma once
// 让 lambda 里能直接用 json::parse_json()（ESPHome 的 json 组件只加了 using 声明）
#include "esphome/components/json/json_util.h"
// 热点开关要用 esp_wifi_set_mode / esp_wifi_get_mode
#include "esp_wifi.h"
#include <cmath>

// ============================================================
// 这里以前放着两套"编数据"的模型，现在全部删掉了：
//
//   1. 环境模拟（sim::ambient / humidity / pressure、env_pick 选择器）
//      → 已换成 AHT20 + BMP280 真实传感器
//
//   2. 电池模拟（sim::soc / current / ocv / cell_offset / cycle_count、
//      sim_bms 开关、30 秒推送 24 串电压的那整段 interval）
//      → 已整段删除。BMS 数据以后只来自真实保护板的 BLE 解析，
//        本机不再按时间"编"任何电池读数。
//
// 所以 Grafana 上电池面板现在不会再更新，停在最后一次写入的值上；
// 等保护板接上、启用 jk_bms_ble 组件后才会重新有数据。
// ============================================================
