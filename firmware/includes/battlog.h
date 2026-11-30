#pragma once
// ============================================================
//  battlog —— battlog 分区的环形缓存（JK-BMS 离线数据）
//
//  扇区 4KiB，每扇区 16 字节头 + 127 条 32 字节记录。
//  扇区数量**按分区实际大小算**，不写死：
//    6MiB  -> 1536 扇区 -> 195,072 条 -> 30 秒一条约 67 天
//    12MiB -> 3072 扇区 -> 390,144 条 -> 约 135 天
//  （2026-11-13 由 12MiB 改为 6MiB，给 app0/app1 各让出 3MB。
//    以前这里写死 3072，分区一缩小就会读到区外，所以改成动态算。）
//
//  头部：magic(4) + seq(4) + 保留(8)
//  记录：见 struct Rec
// ============================================================
#include <esp_partition.h>
#include <cstdint>
#include <cstring>

namespace battlog {

static constexpr const char *LABEL = "battlog";
static constexpr uint32_t MAGIC = 0x424C4F47u;  // "BLOG"
static constexpr uint32_t SECTOR = 4096u;
static constexpr uint16_t HDR = 16u;
static constexpr uint16_t PER_SEC = 127u;       // (4096-16)/32

struct Rec {
  uint32_t ts;                                 // epoch 秒
  float volt, curr, power;                     // 总电压/电流/功率
  uint16_t soc_x100, vmax_mv, vmin_mv;         // SOC×100、最高/最低单体 mV
  int16_t t1_x10, t2_x10;                      // 两路温度 ×10
  uint8_t pad[6];
};
static_assert(sizeof(Rec) == 32, "Rec 必须是 32 字节");
static_assert(PER_SEC * 32u + HDR <= SECTOR, "记录数超出一个扇区");

inline const esp_partition_t *part() {
  return esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                  ESP_PARTITION_SUBTYPE_ANY, LABEL);
}

// 分区里一共有几个扇区。分区没找到时返回 0。
// 所有循环都拿它当上界，所以改 partitions 的 size 不用动这个文件。
inline uint32_t sectors() {
  const esp_partition_t *p = part();
  return (p == nullptr) ? 0u : (uint32_t) (p->size / SECTOR);
}

inline uint32_t rec_addr(uint32_t sec, uint16_t idx) {
  return sec * SECTOR + HDR + (uint32_t) idx * 32u;
}

inline bool read_hdr(const esp_partition_t *p, uint32_t sec, uint32_t *seq) {
  uint32_t h[HDR / 4] = {0};
  if (esp_partition_read(p, sec * SECTOR, h, HDR) != ESP_OK) return false;
  if (h[0] != MAGIC) return false;
  *seq = h[1];
  return true;
}

// 开机定位：扫所有扇区头，找序号最大的那块，再在其中找第一条空记录。
inline bool init(uint32_t *wsec, uint16_t *widx, uint32_t *seq) {
  const esp_partition_t *p = part();
  if (p == nullptr) return false;
  const uint32_t N = sectors();
  if (N == 0) return false;
  bool found = false;
  uint32_t best = 0, best_seq = 0;
  for (uint32_t s = 0; s < N; s++) {
    uint32_t sq = 0;
    if (!read_hdr(p, s, &sq)) continue;
    if (!found || sq > best_seq) { found = true; best = s; best_seq = sq; }
  }
  if (!found) {  // 第一次用：擦 0 号扇区并写头
    if (esp_partition_erase_range(p, 0, SECTOR) != ESP_OK) return false;
    uint32_t h[HDR / 4] = {MAGIC, 0, 0, 0};
    if (esp_partition_write(p, 0, h, HDR) != ESP_OK) return false;
    *wsec = 0; *widx = 0; *seq = 0;
    return true;
  }
  uint16_t i = 0;
  for (; i < PER_SEC; i++) {
    Rec r;
    if (esp_partition_read(p, rec_addr(best, i), &r, sizeof(r)) != ESP_OK) break;
    if (r.ts == 0u || r.ts == 0xFFFFFFFFu) break;
  }
  *wsec = best; *widx = i; *seq = best_seq;
  return true;
}

// 追加一条。写满一块就换下一块（先擦再写头）。
inline bool put(uint32_t *wsec, uint16_t *widx, uint32_t *seq, const Rec &r) {
  const esp_partition_t *p = part();
  if (p == nullptr) return false;
  if (*widx >= PER_SEC) {
    const uint32_t N = sectors();
    if (N == 0) return false;
    uint32_t ns = (*wsec + 1u) % N;
    if (esp_partition_erase_range(p, ns * SECTOR, SECTOR) != ESP_OK) return false;
    uint32_t h[HDR / 4] = {MAGIC, *seq + 1u, 0, 0};
    if (esp_partition_write(p, ns * SECTOR, h, HDR) != ESP_OK) return false;
    *wsec = ns; *widx = 0; *seq += 1u;
  }
  if (esp_partition_write(p, rec_addr(*wsec, *widx), &r, sizeof(r)) != ESP_OK) return false;
  (*widx)++;
  return true;
}

// 按时间先后取最多 max 条「ts > last_ts」的记录；last_ts 会被推进。
// 整块都发过的扇区只读 2 条就跳过，否则每次连上 broker 都要把几十万条读一遍。
inline int take(uint32_t *rsec, uint16_t *ridx, uint32_t *rleft,
                uint32_t *last_ts, Rec *out, int max) {
  const esp_partition_t *p = part();
  if (p == nullptr) return 0;
  const uint32_t N = sectors();
  if (N == 0) return 0;
  int n = 0;
  while (n < max && *rleft > 0) {
    if (*ridx == 0) {
      uint32_t sq = 0;
      Rec first, tail;
      if (!read_hdr(p, *rsec, &sq)) {
        *rsec = (*rsec + 1u) % N; (*rleft)--; continue;
      }
      if (esp_partition_read(p, rec_addr(*rsec, 0), &first, sizeof(first)) != ESP_OK) {
        *rsec = (*rsec + 1u) % N; (*rleft)--; continue;
      }
      if (first.ts == 0u || first.ts == 0xFFFFFFFFu) {   // 空扇区，直接跳过
        *rsec = (*rsec + 1u) % N; (*rleft)--; continue;
      }
      if (first.ts <= *last_ts) {
        // 首条就发过了，再看末条：末条也发过 => 整块都发过
        if (esp_partition_read(p, rec_addr(*rsec, PER_SEC - 1), &tail, sizeof(tail)) == ESP_OK &&
            tail.ts != 0u && tail.ts != 0xFFFFFFFFu && tail.ts <= *last_ts) {
          *rsec = (*rsec + 1u) % N; (*rleft)--; continue;
        }
      }
    }
    Rec r;
    if (esp_partition_read(p, rec_addr(*rsec, *ridx), &r, sizeof(r)) != ESP_OK) {
      *ridx = 0; *rsec = (*rsec + 1u) % N; (*rleft)--; continue;
    }
    if (r.ts == 0u || r.ts == 0xFFFFFFFFu) {   // 没写满，跳下一块
      *ridx = 0; *rsec = (*rsec + 1u) % N; (*rleft)--; continue;
    }
    (*ridx)++;
    if (r.ts <= *last_ts) continue;            // 已发过
    out[n++] = r;
    *last_ts = r.ts;
  }
  return n;
}

}  // namespace battlog
