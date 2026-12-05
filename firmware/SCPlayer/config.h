// Cau hinh cho SoundCloud player tren ESP32-S3 SuperMini
#pragma once

// ---- Wi-Fi ----
#define STA_SSID     "Nminhh"
#define STA_PASS     "12345678l"
#define AP_SSID      "SoundCloud-ESP32"
#define AP_PASS      "soundcloud"
#define AP_CHANNEL   6
#define AP_MAX_CONN  4

// ---- SoundCloud ----
#define SC_WEB_HOST  "soundcloud.com"
#define SC_API_HOST  "api-v2.soundcloud.com"
#define SC_UA        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 " \
                     "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36 Edg/131.0.0.0"
#define SC_APP_VER   "1796370523"

// client_id tu do lai khi het han / bi 401
#define SC_SEED_CID  "AAAABBBBCCCCDDDDEEEEFFFF"

// ---- bo dem / kich thuoc ----
#define SC_SLOTS        3
#define NET_RX_BUF      2048
#define NET_IO_TIMEOUT  15000
#define SEARCH_LIMIT    15
#define TITLE_MAX       96
#define URL_MAX         1024
#define JSON_STR_MAX    1024

// ---- trang thai client_id ----
enum CidState : int { CID_IDLE = 0, CID_SCAN = 1, CID_OK = 2, CID_FAIL = 3 };

// ID track SoundCloud vuot qua 2^31 -> dung int64 in qua chuoi
static inline String i64s(long long v) {
  char b[24];
  snprintf(b, sizeof(b), "%lld", v);
  return String(b);
}
static inline long long toI64(const String &s) {
  return atoll(s.c_str());
}