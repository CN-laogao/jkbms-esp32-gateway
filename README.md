# JK-BMS ESP32-S3 蓝牙网关

把**极空（JK）保护板**的蓝牙数据，用一块 ESP32-S3 采集下来，通过 MQTT 送到自建 NAS（飞牛 fnOS），存进 InfluxDB、画成 Grafana 看板。**不依赖极空 APP，不需要拆开电池包，不用接通信线。**

> **关键词**：极空保护板 · JK-BMS · 蓝牙 BMS · 磷酸铁锂 · 24S · ESP32-S3 · ESPHome · 电池监控 · 单体电压 · 均衡电流 · InfluxDB · Grafana

支持两个场景：

| 场景       | 说明                                                       |
| -------- | -------------------------------------------------------- |
| **家内直连** | 板子和电池在同一个屋檐下，MQTT 走局域网                                   |
| **远端中继** | 板子装在外地（比如另一辆车），数据经云端 broker 回传，本地 mosquitto 用 bridge 拉回来 |

> 本仓库是实际跑在一套 24S3P 45Ah 磷酸铁锂上的配置，含踩坑记录，不是"理论可行"的示例。

---

## 特性

- **纯蓝牙采集**：不拆电池、不接 UART，保护板保持原样
- **离线缓存补传**：断网时数据写进 6 MB flash 环形缓存（约 67 天），联网后按**原始时间戳**补发
- **自动配网**：连不上已知 WiFi 时自动开热点，手机浏览器选网填密码，**换网络不用刷固件**
- **蓝牙扫描面板**：网页点一下扫 10 秒，直接给出 JK 设备的 MAC / 信号 / 名称
- **链路自检**：BLE 信号强度、WiFi 信号、数据延迟（秒）全部上 MQTT，看板一眼看出"断没断"
- **流量可控**：120 秒节流，30 个指标 ≈ 50 MB/月，免费额度够用
- **时间可靠**：DS3231 硬件 RTC + NTP 校时，断网期间时间戳不飘

---

## 架构

![架构](docs/architecture.svg)

**一条直线走到底**：保护板 → 网关 → MQTT → InfluxDB → Grafana。  
断网期间网关自己写 flash 缓存，联网后按原始时间戳补传，所以曲线上的空档只会出现在"板子断电"的时候。

### 各模块作用

图里除了主链路，还有两个容易忽略但缺一不可的模块：

| 模块 | 接法 | 作用 |
|---|---|---|
| **取电 DC-DC 降压模块** | 24S 锂电组 72–80 V → 模块 → **5 V** → 接板子 `5V` 脚（**不是 3V3**） | 把高压母线降到板子能吃的 5 V。输入端串 **1 A 自恢复保险**，输出端并 **470 µF + 0.1 µF** 滤波。磷酸铁锂 24 串满电约 80 V，直连会烧板子；也不建议用板载 LDO 从 80 V 硬降（压差太大、发热严重） |
| **DS3231 时钟模块** | `VCC→3V3`、`GND→GND`、`SDA→GPIO4`、`SCL→GPIO5` | 给网关一个**断网也准的本地时间**。没它的话，断网期间写进缓存的数据只能带"开机时长"，补传回去时间戳全错。它自己走时（CR2032 保电），网关每小时 NTP 校时后回写；开机时还会校验"时间不能倒退"，芯片停过就不用它的时间 |

> ⚠ 用 CR2032 时要把模块上的充电电阻（201/200）拆掉或断开，否则会持续给不可充电池充电（发热、漏液）。用 LIR2032 才留着。

远端场景多一跳：

```
远端网关 ──TLS 8883──▶ EMQX Cloud ──bridge──▶ 本地 mosquitto ──▶ InfluxDB(jkbms_remote) ──▶ Grafana
```

云端只做中转，不存数据：一块板子一个月流量约 50 MB，远低于免费额度。

<img src="docs/img/emqx-console.png" width="620" alt="EMQX Serverless 控制台">

---

## 效果

看板实时状态（单位、阈值、颜色都按磷酸铁锂的特性调过）：

| 看板总览 | 历史曲线 |
|---|---|
| ![看板总览](docs/img/dashboard-stats.png) | ![历史曲线](docs/img/dashboard-charts.png) |

![单体与链路](docs/img/dashboard-cells.png)

> 24 个单体方格 10 分钟刷一次（固件节流决定）；右下角的「数据延迟」是判断链路断没断的硬指标。

官方 APP 能看实时值，但没有历史曲线、出不了手机、更不能远程：

<img src="docs/img/jk-app.jpg" width="300" alt="极空官方 APP">

---

## 硬件清单

详细选型说明见 [`docs/BOM.md`](docs/BOM.md)。

| # | 器件  | 型号 / 规格                        | 数量 | 说明                                      |
| - | --- | ------------------------------ | -- | --------------------------------------- |
| 1 | 主控  | **ESP32-S3-WROOM-1U N16R8**    | 1  | 16 MB Flash + 8 MB PSRAM，**带 IPEX 天线座** |
| 2 | 天线  | 2.4G 外置天线 + IPEX 转接            | 1  | 1U 版本没有板载天线，**必须接**                     |
| 3 | 时钟  | DS3231 模块（CR2032）              | 1  | I2C，地址 0x68                             |
| 4 | 电源  | DC-DC 降压模块（输入覆盖电池电压，输出 5V/1A+） | 1  | 从电瓶取电                                   |
| 5 | 保护板 | 极空 JK-BD6A24S6PD（24S）          | 1  | 蓝牙名一般以 `JK-` 开头                         |

> ⚠️ **1U 版本一定要接天线**。天线没扣紧的典型症状：WiFi 在 -50 / -85 之间乱跳，  
> BLE 和 MQTT 每 30 秒同时掉线（见文末"已知问题"）。

### 实物

自制的 24S3P 45Ah 磷酸铁锂电池组，采集板挂在同一个箱子里：

| 电池包内部 | 点焊 + 镍片 |
|---|---|
| ![电池包内部](docs/img/pack-inside.jpg) | ![点焊](docs/img/spot-weld.jpg) |
| **电芯内阻抽检（RC3563）** | **保护板自带显示屏** |
| ![内阻测试](docs/img/ir-tester.jpg) | ![JK 显示屏](docs/img/jk-display.jpg) |

> 组包前逐颗测内阻（这批 3.1 mΩ 左右），压差和自放电才压得住。

---

## 接线

**① 供电（电瓶 → DC-DC → 板子）**

![供电接线](docs/wiring-power.svg)

- 电瓶正极 → DC-DC `IN+`；负极 → `IN-`
- DC-DC `OUT+` → 板子 **5V 脚**（**不要接 3V3**，那是有输出的 LDO）
- `OUT-` → 板子 `GND`，**必须共地**
- 建议输出端就近并一个 100 µF 以上的电解电容（**本项目实际没加**，长线时再补）
- **先把 DC-DC 输出调到 5.0 V 再接板子**（很多模块出厂是 12 V）

**② DS3231 时钟**

![DS3231 接线](docs/wiring-ds3231.svg)

| ESP32-S3 | DS3231       |
| -------- | ------------ |
| 3V3      | VCC          |
| GND      | GND          |
| GPIO4    | SDA          |
| GPIO5    | SCL          |
| —        | SQW / 32K 不接 |

> ⚠️ 用 **CR2032** 时，必须把模块背面标 `201` / `200` 的**充电电阻拆掉**，  
> 否则会持续给不可充电池充电（发热、漏液）。用 LIR2032 才保留。

---

## 快速开始

### 1. 准备 secrets

```bash
cd firmware
cp secrets.example.yaml secrets.yaml
# 填 WiFi / MQTT / 保护板 MAC
```

**不知道保护板 MAC？** 先按占位符刷进去，上电后打开 `http://<板子IP>`，  
用手机蓝牙列表或 APP 的「关于」页抄 MAC。**注意：这块板的广播名是序列号**，不是 `JK-xxx`：

```
AA:BB:CC:DD:EE:FF  -52 dBm  JK-BD6A24S6PD
```

抄进 `secrets.yaml` 的 `jkbms_mac`，再 OTA 一次即可（不用插线）。

### 2. 编译烧录

用 ESPHome（CLI 或 Device Builder 都行）：

```bash
esphome run firmware/jkbms-ble-node.yaml
```

> 第一次必须 **USB** 烧：分区表是自定义的（16 MB Flash，app 4.75 MB × 2 + battlog 6 MB），  
> OTA 刷不进分区表。之后改配置全部走 OTA。

### 3. 确认数据通了

```bash
mosquitto_sub -h <你的broker> -u <user> -P <pass> -t 'jkbms/sensor/total_voltage/state' -v
```

正常应该**每 120 秒**来一条（默认节流）。

### 4. NAS 侧：MQTT → InfluxDB → Grafana（可选）

本仓库不绑定后端，任何能订阅 MQTT 的都能用。参考实现是一套 docker compose（`nas/`）：

```
nas/
  docker-compose.yml     5 个容器：mosquitto / influxdb / telegraf / grafana / gfauth
  telegraf.conf          两路输入：实时 + 断点补传，按 sensor 前缀分流到两个桶
  mosquitto/mosquitto.conf
  mosquitto/bridge.example.conf   远端场景才需要
  .env.example           所有凭据走环境变量
```

```bash
cd nas
cp .env.example .env && vi .env      # 填密码，INFLUX_TOKEN 用 openssl rand -hex 32
docker compose up -d
```

启动后：

- MQTT：`mqtt://<NAS_IP>:1883`
- InfluxDB：`http://<NAS_IP>:8086`，桶 `jkbms`
- Grafana：`http://<NAS_IP>:3000`，导入 [`dashboard/`](dashboard/) 里的 JSON

**telegraf 的分流规则**（这是远端场景能共用一个 topic 的关键）：

| 前缀 | 去向 |
|---|---|
| `total_voltage` … | bucket `jkbms`（家里） |
| `remote01_*` | bucket `jkbms_remote`（远端） |

补传数据的 `ts` 字段会被 telegraf 还原成**原始时间戳**，所以历史会直接补到曲线上，
不会堆在"received now"那个点上。

---

## 数据契约

所有指标发布到 `jkbms/sensor/<指标>/state`，payload 是纯数字字符串。

| 类别 | 指标名                                                                                         |
| -- | ------------------------------------------------------------------------------------------- |
| 总览 | `total_voltage` `current` `power` `state_of_charge` `capacity_remaining` `nominal_capacity` |
| 单体 | `cell_1` … `cell_24`、`delta_cell_voltage`、`max_cell_num`、`min_cell_num`                     |
| 温度 | `temp_1` `temp_2` `temp_mos`（未接探头会被过滤，不发）                                                   |
| 均衡 | `balancing_current`（>0.05 A 视为均衡中）                                                          |
| 健康 | `ble_gw_ble_rssi`（BLE 信号）、`ble_gw_wifi_signal`、`evt_*`（事件）                                  |

远端节点全部加前缀 `remote01_`，写入独立 bucket，方便 telegraf 用 `tagpass` / `tagdrop` 分流。

---

## 关键参数（改之前先读）

| 参数                         | 值                                          | 为什么                                                            |
| -------------------------- | ------------------------------------------ | -------------------------------------------------------------- |
| `protocol_version`         | `JK02_32S`                                 | **24 串的 PD 系列也用 32 串帧布局**。填 `JK02_24S` 会让单体之后的字段整体错位，总压能读出两万多伏 |
| 传感器 `filters: throttle`    | 120s（单体 600s）                              | 保护板 2.5 秒推一帧，不限制每天 100 万条消息                                    |
| `esp32_ble_tracker` window | 30ms / 1100ms                              | 扫描会抢射频，占空降到 2.7% 给连接让路                                         |
| `jk_bms_ble` `update_interval` | **10s** | **保护板 30 秒收不到请求就断线**（实测），10 秒问一次才稳 |
| 缓存写入间隔 | **120s** | 和上报同频。原来 30s，补传时成了「30 秒一个点」，比在线还费流量 |
| 补传 `publish` QoS | **1** | QoS 0 是「发出即忘」，断线瞬间补传全丢还照样推进指针 |
| `wifi` `reboot_timeout` | **0s** | 断网满 N 分钟会自动重启；实测断网 10 分钟重启一次，重启后又丢 10 分钟 |
| 温度过滤                       | `x > -50`                                  | JK 对未接探头报 **-200.0** 的哨兵值                                      |
| `logger.logs`              | `jk_bms_ble / sensor / text_sensor = WARN` | 否则每帧、每 10 秒刷屏                                                  |

> ❌ **不要**把节流写成 `jk_bms_ble: throttle:`（组件级）。它拦的是**解帧**而不是上报，  
> 会让数据直接断流。节流要写在传感器 `filters` 上。

---

## 踩过的坑（真实记录）

| 现象                     | 真因                                  | 处置                                     |
| ---------------------- | ----------------------------------- | -------------------------------------- |
| 总压 20840 V、容量 11665 Ah | 24 串用了 32 串帧布局，按 24S 解析偏移少 32 字节    | `JK02_24S` → `JK02_32S`                |
| 温度恒为 -200.0 ℃          | 未接探头的哨兵值                            | 固件 `x > -50` 才发                        |
| 一个指标显示两个值              | 断点补传的数据多带 `topic` 标签，Influx 视为第二条序列 | 查询加 `drop(columns: ["topic"])`         |
| 加节流后完全没数据              | 节流写在组件上，拦的是解帧                       | 改到传感器 `filters`                        |
| 流量将超 1.2 GB/月          | 每 2.5 秒全量上报                         | 120 秒节流，降到 ~50 MB/月                    |
| 曲线空白（有轴没线）             | 5 分钟窗口 + 2 分钟一点，孤立点不画               | `showPoints: auto`                     |
| 单体方格全是 `--`            | 查询窗口 6 分钟 < 单体 10 分钟更新周期            | 窗口放宽到 20 分钟                            |
| 最高/最低单体数字叠成一片          | `limit(n:1)` 是按表生效，24 串 = 24 张表     | 改由固件上报 `max_cell_num` / `min_cell_num` |
| BLE 每 25~30 秒断一次（rsn 0x8） | **保护板嫌客户端太安静**：120 秒才发一次请求，它 30 秒就踢 | 请求间隔改 10 秒，断连消失 |
| 找保护板时搜不到 `JK-` 开头的设备 | 这块板的广播名是**序列号** `<保护板序列号>`，不是 `JK-xxx`；而且被连着时根本不广播 | 按 MAC 找，别按名字找；找之前先给板子断电 |

完整复盘（含判断失误）见台账第五十节。

---

## 已知问题

1. ~~BLE 每 25~30 秒断一次~~ —— **已解决（2026-12-01）**：
   保护板 30 秒收不到请求就踢线。把 `update_interval` 改成 **10 秒**后断连消失，
   上报频率不受影响（仍是 120 秒，靠传感器 `filters: throttle`）。
2. ~~MQTT 每 ~31 秒 `No PING_RESP` 掉线~~ —— **已定位（2026-12-01 夜，待 24h 验证）**：
   补传「每秒 40 条 + 指针照常前进」导致永远补不完 → MQTT 客户端持续满载 → 心跳超时 → 断线 →
   重连 → 再补传，**自激循环**。改成「每轮 2 条 + QoS 1 + 补完即停」后，实测 14 分钟零断开。
3. ~~断网 10 分钟自动重启~~ —— **已修**：`wifi.reboot_timeout: 10min → 0s`。实测断网 21 分钟，uptime 连续、数据一格不缺。
4. EMQX 侧 ACL 需要自己配（默认已认证账号可读写全部 topic）。
5. 单体 24 格是 24S 布局，串数不同要自己改 `cell_1..N`。
6. 🔴 **断网期间蓝牙被“挤断”，补传后仍有 20~65 分钟空白 —— 未解决（2026-12-08）**

   单板单射频，WiFi 断开后 station 反复**全信道扫描**，射频时间被占满，
   BLE connection event 被错过 → supervision timeout（`rsn 0x8`）→ 链路断开 →
   传感器读数变 `NAN` → **缓存不写**，所以那段时间根本没有数据可补。

   ```
   12-08 14:33 断网 → 15:49 恢复（76 分钟）
   15:49:31  首批补传 2 条，ts 14:32:09 ~ 14:34:09     ← 只有 2 条
   15:50:15  补传结束，已补到时间戳 15:49:12           ← 已追平，能补的都补了
   ```
   76 分钟应有约 38 条，实际只采到约 5 条 —— **不是补传丢，是没采到**。

   ![断网期间曲线空白](docs/img/wifi-offline-gap-1504.png)

   完整证据、已排除项、根因推理和 5 个候选方案（扫描被动化 / `fast_connect` /
   MQTT 侧节流 / 双板 / 4G）见
   **[docs/issue-wifi-offline-ble-dropout.md](docs/issue-wifi-offline-ble-dropout.md)**。

## Roadmap

- [x] ~~BLE 30 秒断连~~ —— 2026-12-01 解决（保护板 30 秒无请求就踢线，改 10 秒轮询）
- [x] ~~MQTT 每 31 秒 No PING_RESP~~ —— 2026-12-01 定位为补传死循环，待 24h 验证
- [ ] 均衡状态用 binary_sensor 表达（现在靠阈值推）
- [ ] 多保护板支持（一个网关连多块 BMS）
- [ ] 🔴 **断网期间蓝牙断采**（单射频抢占）—— 见[已知问题 6](#已知问题)，
      候选方案：扫描被动化 → `fast_connect` → WiFi 节流 → 双板 / 4G

---

## 目录结构

```
firmware/
  jkbms-ble-node.yaml      家内网关（本地 MQTT）
  jkbms-remote-node.yaml   远端节点（云端 MQTT + 前缀 remote01_）
  includes/battlog.h       6MB flash 环形缓存 + 补传
  includes/jkbms_json.h    调试用 JSON 序列化
  secrets.example.yaml
docs/
  architecture.svg         链路图
  BOM.md                   器件选型说明
  issue-wifi-offline-ble-dropout.md  断网期间蓝牙断采的问题记录（未解决）
  wiring-power.svg         供电接线
  wiring-ds3231.svg        时钟接线
  img/                     看板截图与实物照片（9 张）
nas/
  docker-compose.yml       MQTT + InfluxDB + telegraf + Grafana
  telegraf.conf            实时 + 补传两路输入，按前缀分流
  mosquitto/               listener 配置与 bridge 示例
  .env.example
dashboard/                 Grafana 看板 JSON
```

---

## 第三方

- [syssi/esphome-jk-bms](https://github.com/syssi/esphome-jk-bms) — JK BMS 协议解析组件（本仓库按其 3.0.0 版本调参）
- [ESPHome](https://esphome.io/)

## License

MIT（本仓库自有代码与文档）。`syssi`**`/esphome-jk-bms`** 遵循其原始授权。
