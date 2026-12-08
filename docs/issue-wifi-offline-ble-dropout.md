# 问题：远端节点在 WiFi 断网期间蓝牙被“挤断”，补传后仍有大段空白

> 状态：**未解决**。补传链路本身已验证正常，空白是“采不到”而非“没传上去”。
> 记录于 2026-12-08，硬件 ESP32-S3（单板单射频）。

## 一、现象

关闭 2.4G WiFi 若干分钟后再恢复，Grafana 曲线出现 **20～65 分钟空白**，且这部分数据**补不回来**。

![15:04-15:40 空白](img/wifi-offline-gap-1504.png)
![11:00-13:00 多处空白](img/wifi-offline-gap-1100.png)

同一次断网中，有的地方断 20 分钟就自己恢复了，有的断了一个多小时——不固定。

## 二、环境

| 项 | 值 |
|---|---|
| 板子 | ESP32-S3（16MB flash，外置天线） |
| 固件 | ESPHome 2026.10.2 |
| 采集 | 极空 BMS，BLE `ble_client`，2 分钟写一条缓存 |
| 上传 | WiFi → 云端 broker（8883/TLS）→ 内网 NAS 的 mosquitto 桥接 → telegraf → InfluxDB |
| WiFi | 2.4G，**隐藏 SSID**，RSSI -54 ~ -60 dBm |
| 蓝牙 | 断网期间 RSSI -28 ~ -52 dBm（很近，不是距离问题） |
| 缓存 | 6 MB 环形，32 B/条 ≈ **19.6 万条 ≈ 273 天** |

## 三、关键证据

### 1. 三次实测

| 时间 | 断网时长 | 空白 | 说明 |
|---|---|---|---|
| 12-07 08:40–11:50 | 约 3 小时 | 全程 | 当时 telegraf 另有 bug（已修复），不作为本次证据 |
| 12-08 13:00–14:05 | 约 65 分钟 | 前 20 分钟 | 蓝牙 20 分钟后自行恢复，其余全部补回 |
| 12-08 14:33–15:49 | 约 76 分钟 | 约 65 分钟 | 蓝牙几乎全程断，只采到约 5 条 |

### 2. 日志证明“缓存里没有”，不是“补传丢了”

```
15:49:26  MQTT 已连上，开始检查缓存（已补传到 1796711358）   # 14:30:20
15:49:31  首批补传 2 条，ts 1796711469 ~ 1796711589         # 14:32:09 ~ 14:34:09
15:50:07  已补传到 1796715552                               # 15:39:12
15:50:15  补传结束，已补到时间戳 1796716152                 # 15:49:12
```

离线 76 分钟，按 2 分钟一条应有约 38 条，实际首批只有 2 条，
且 **14:34 → 15:39 之间缓存里一条记录都没有**。
最后的 `补传结束，已补到时间戳 …` 追平了当前时间，说明补传本身是通的。

### 3. 心跳缺失与空白完全对齐

`ble_state` 每 10 分钟写一条在线心跳。12-08 13:04、13:14 两个心跳缺失，
13:24 恢复 —— 与曲线 13:00–13:20 的空白完全对应。

### 4. 历史同类证据

固件里 2026-11-30 的记录：

```
# 2026-11-30：330 → 110 → 30ms（占空 30% → 10% → 2.7%）。
#   连上 25~30 秒就被断（rsn 0x8 超时），但 RSSI -36~-54 说明不是距离，
#   那只能是扫描把射频时间抢走了。压到 2.7% 给连接让路。
```

`rsn 0x8` = HCI `CONNECTION_TIMEOUT`，即 supervision timeout，不是信号弱。

## 四、已排除

- **缓存写满**：容量约 273 天，76 分钟只需约 38 条
- **补传指针 / 断点续传**：日志显示追平当前时间
- **telegraf 丢数据**：实时数据与补传数据均正常入库（已修 `json_v2` 字段 `optional` 问题）
- **板子重启**：`uptime` 连续，复位原因非复位
- **蓝牙信号弱**：断网期间 -28 ~ -52 dBm
- **MQTT 凭据 / 桥接**：均已单独用探针验证通过

## 五、根因判断

ESP32-S3 只有**一个 2.4 GHz 射频**，WiFi 和 BLE 靠分时复用：

1. WiFi 断开后，station 进入重连循环，每次尝试都要**全信道扫描**（1–13 信道逐个探）
2. 扫描期间射频被占满，BLE 的 connection event 被错过，超过 supervision timeout（数秒）→ 链路被判超时断开（`rsn 0x8`）
3. `jk_bms_ble` 的电压/电流变 `NAN`，2 分钟写缓存的逻辑直接跳过 → **这段时间没有任何记录**
4. ESP-IDF 的重连退避让扫描间隔逐渐拉长，BLE 才“碰运气”在 20～65 分钟后重新连上

因此：**BLE 活着时，断网多久都能补；BLE 一死，那段时间就是真的没有数据。**

## 六、已做的缓解（都有效但不解决根因）

| 措施 | 效果 |
|---|---|
| BLE 扫描占空 30% → 2.7%（window 30ms / interval 1100ms） | 解决“连上就断”，但管不到 WiFi 扫描 |
| `power_save_mode: none` | 保住 MQTT 心跳（light sleep 会拖超时） |
| `reboot_timeout: 0s` | 断网不重启，避免“断网 + 重启”双重损失 |
| 板载环形缓存 + MQTT 补传 | BLE 活着时断多久都能补回（已验证 65 分钟完整补回） |
| 蓝牙状态 120 秒实时上报 + 10 分钟缓存心跳写 0/1 | 面板可实时看到状态、断链一定留痕 |

## 七、未解决 / 待验证

1. **WiFi 重连时的扫描无法限制** —— ESPHome 没有暴露 scan 参数，属 ESP-IDF 内部行为
2. **BLE 连接参数无法调整** —— 连接间隔由对端（BMS）决定，ESPHome 未暴露 `ble_client` 的 interval
3. 候选方案：

| 方案 | 风险 | 状态 |
|---|---|---|
| a) `esp32_ble_tracker.scan_parameters.active: false` + `window: 15ms` | 低（只影响扫描，不影响连接） | 待验证 |
| b) `wifi.fast_connect: true`（跳过扫描直连 BSSID） | 中（隐藏 SSID 下有已知问题；板子在电池盒内，不便 USB 回滚） | 暂缓 |
| c) `wifi.disable` / `wifi.enable` 节流（静默 8 分钟 + 尝试 2 分钟） | 中（需处理 AP 回退，且恢复延迟最多 8 分钟） | 待设计 |
| d) 双板方案（一块只管 WiFi 上传、一块只管 BLE 采集，UART 互联） | 成本 +1 块 S3 | 待评估 |
| e) 4G 模块（A7670 / Air724） | 成本 +流量卡 | 待评估 |

## 八、待讨论

- 隐藏 SSID 是否放大了问题？（需要靠扫描发现目标网络，扫描时间更长）
- ESP-IDF 的共存参数（`CONFIG_ESP_COEX_*`）能否通过 `sdkconfig_options` 调优，让 BLE 在扫描期间获得更多时隙
- 有没有办法让 WiFi 扫描“单信道 + 短驻留”（目前 ESPHome 无接口，需自定义组件）

## 附录：相关配置片段

```yaml
wifi:
  networks:
    - ssid: !secret wifi_ssid
      password: !secret wifi_password
      hidden: true
  power_save_mode: none
  reboot_timeout: 0s

esp32_ble_tracker:
  scan_parameters:
    interval: 1100ms
    window: 30ms        # 占空 2.7%

ble_client:
  - mac_address: !secret jkbms_mac
```

```toml
# telegraf：补传通道
[[inputs.mqtt_consumer]]
  topics = ["jkbms/battlog/replay"]
  data_format = "json_v2"
  [[inputs.mqtt_consumer.json_v2.field]]
    path = "t"
    rename = "err"
    type = "string"
    optional = true     # 缺这行会让所有不带 t 的补传消息被整条丢弃
```
