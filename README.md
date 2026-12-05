# SoundCloud trên ESP32-S3 SuperMini

> Một chiếc loa SoundCloud tự chứa, gói gọn trong một board ESP32-S3 bằng ngón tay.
> Không app, không server, không máy tính — chỉ cần cắm điện và bật Wi-Fi.

## Mục đích project

Biến một board **ESP32-S3 SuperMini** thành một **trình phát SoundCloud độc lập**:

- **Tự phát Wi-Fi riêng** để điện thoại kết nối thẳng vào board.
- **Tự vào mạng nhà** (STA) để lấy nhạc từ Internet.
- **Tự dò `client_id`**, tìm kiếm, resolve và **proxy luồng HLS** về trình duyệt.
- **Nhúng sẵn web player** trong flash — mở `http://192.168.4.1/` là nghe.

Nói cách khác: điện thoại chỉ cần bắt Wi-Fi của board rồi mở trình duyệt. Mọi thứ
còn lại — xác thực API, giải mã luồng, phát nhạc — do con chip 4 MB flash + 2 MB
PSRAM này lo. Đây là một **client SoundCloud không chính thức**, chạy hoàn toàn trên
thiết bị cá nhân.

```
  Điện thoại ──Wi-Fi──> ESP32 (AP 192.168.4.1)
                          │  web player (HTML/JS nằm trong flash)
                          │  /api/search  /api/resolve  /hls/...
                          └──STA──> Wi-Fi nhà ──Internet──> api-v2.soundcloud.com
                                                            playback.media-streaming.soundcloud.cloud
```

## Trạng thái

| Phần | Trạng thái |
|---|---|
| AP `192.168.4.1` + STA vào mạng nhà, mDNS `soundcloud.local` | ✅ chạy trên board |
| Tự dò `client_id` (lọc bundle `.js`, Range 32 KB, cache NVS, tự làm mới khi 401) | ✅ chạy trên board |
| `/api/search` (giữ nguyên tiếng Việt) | ✅ 13–15 kết quả / ~2–3 s |
| `/api/charts` (tab Khám phá — bảng xếp hạng) | ✅ 20 bài |
| `/api/related` (phát tiếp bài tương tự) | ✅ 12 bài |
| `/api/resolve` → playlist HLS AAC đã ký | ✅ 200 OK |
| Track **preview (policy SNIP)** chỉ có MP3 | ✅ tự chuyển sang file MP3 |
| ID track lớn hơn 2^31 | ✅ dùng int64 |
| `/hls/0/dl.m3u8` + `init.mp4` + `dataNNN.m4s` | ✅ đúng `audio/mp4`, chặn số đoạn sai (404) |
| Trang nén gzip | ✅ 29 KB → 10 KB (tải nhanh ~2 lần) |
| Trình duyệt: MSE tự viết (Android/Chromium) | ✅ test trên Edge headless |
| Trình duyệt: HLS gốc (iOS/Safari) | ✅ test trên Edge headless |
| Bấm phát nhiều lần liên tiếp | ✅ chỉ 1 luồng audio |
| **Phát liên tục trên board này** | ⚠️ giới hạn bởi sóng: RSSI **−88 dBm** |

### Tính năng trên trang

Tìm kiếm · link trực tiếp · Khám phá (bxh) · Yêu thích (lưu máy) · Gần đây · phát/tạm dừng ·
chuyển bài · trộn bài · lặp (tắt / cả danh sách / một bài) · tua · âm lượng ·
**tự phát bài tương tự khi hết danh sách** · **điều khiển màn hình khoá (MediaSession)** ·
phím tắt (Space, ←/→, n, p) · hiện RSSI / heap / client_id.

### Vì sao chưa nghe liên tục trên board này

Board đang ở rìa vùng phủ sóng: **RSSI −88 dBm** (khoẻ là −50…−65). Đo trên board:

- Tải về từ CDN: **52 KB/s** (đủ, cần ~20 KB/s cho 160 kbps).
- Gửi ra Wi-Fi cho máy khách: **8–15 KB/s** ⇒ chậm hơn tốc độ cần để phát realtime.

Mọi thứ đúng logic nhưng không đủ băng thông. **Cách xử lý: đặt board gần router hơn
(RSSI > −70)**, hoặc cho điện thoại bắt thẳng Wi-Fi nhà rồi mở `http://<ip-board>/`
(đường điện thoại→router khi đó tốt hơn). Firmware đã tự chuyển sang `aac_96k` khi
RSSI < −75 để giảm một nửa băng thông cần thiết.

## Cài đặt

```powershell
.\build.ps1 compile     # chỉ build
.\build.ps1 all         # build + nạp qua COM15 + boot lại app
.\build.ps1 monitor     # xem log serial
```

Board: **ESP32-S3FH4R2** (4 MB flash + 2 MB PSRAM), FQBN cấu hình trong `build.ps1`.

Sửa Wi-Fi / AP trong `firmware/SCPlayer/config.h`:

```c
#define STA_SSID "TEN-WIFI-NHA"
#define STA_PASS "mat-khau"
#define AP_SSID  "SoundCloud-ESP32"
#define AP_PASS  "soundcloud"
```

Trang web nằm ở `firmware/SCPlayer/page/index.html`; sau khi sửa phải chạy
`python tools/gen_page.py` để nhúng lại vào `webpage.h` rồi build.

## Cách firmware tự dò `client_id`

SoundCloud không cấp `client_id` cố định cho client ngoài, nhưng web player công khai
của họ nhúng sẵn một `client_id` trong các bundle JS. Firmware khai thác điều đó:

1. `GET https://soundcloud.com/` → quét HTML tìm các asset **`.js`** dưới tiền tố
   `a-v2.sndcdn.com/assets/` (bỏ ảnh/css/icon — chúng dùng chung tiền tố này).
2. Quét **ngược từ bundle cuối** (nơi thường chứa cấu hình `client_id`).
3. Tải bundle bằng **HTTP Range `bytes=0-32767`** — `client_id` nằm ở đầu bundle
   (~offset 975), nên chỉ cần 32 KB thay vì cả bundle ~3 MB, tránh timeout trên sóng yếu.
4. Quét luồng byte tìm mẫu `client_id:"<20+ ký tự alnum>"`, lưu vào NVS.
5. Khi API trả **401** (hết hạn) → tự dò lại ở task riêng, không chặn UI.

> Vì sao phải lọc `.js`: trang chủ SoundCloud nhúng hơn 20 asset dùng chung tiền tố
> `a-v2.sndcdn.com/assets/`, trong đó 12 cái đầu là ảnh unfurl, icon, css. Nếu giữ tất
> cả, danh sách bị lấp đầy bởi ảnh và các bundle JS (chứa `client_id`) bị đẩy ra
> ngoài → dò thất bại.

## Giao thức SoundCloud (đã dịch ngược)

Không dùng MP3/Opus nữa — SoundCloud đã bỏ từ 31/12/2025; chỉ còn **HLS AAC**.

| Bước | Request | Ghi chú |
|---|---|---|
| 1. client_id | `GET https://soundcloud.com/` → lấy `src=".../assets/*.js"` → quét bundle **cuối** tìm `client_id:"…"` | chỉ tải 32 KB đầu bằng Range |
| 2. tìm kiếm | `GET /search/tracks?q=&limit=&client_id=` | trả JSON lớn → parse streaming, không giữ cả body |
| 3. resolve | `GET /tracks/{id}?client_id=` | `media.transcodings[]`, **`protocol` nằm trong `format`** |
| 4. lấy playlist | `GET <transcoding.url>?client_id=` → `{"url": …m3u8}` | transcoding URL **không** tự kèm client_id, thiếu là 401 |
| 5. playlist | `GET …/playlist.m3u8` | VOD fMP4: `init.mp4` + 22–25 × `dataNNN.m4s`, ~120 KB/đoạn, 10 s |
| 6. phát | proxy từng đoạn về trình duyệt | CDN **không có CORS** ⇒ bắt buộc proxy |

Mẹo tiết kiệm RAM: mọi đoạn dùng chung một query chữ ký, nên chỉ cần nhớ **1 URL**
rồi thay `data000` → `dataNNN` (đã kiểm chứng bằng request thật).

### Những cạm bẫy đã gặp (đừng lặp lại)

- `connect(host, port, timeout)` của `NetworkClientSecure` nhận **mili giây**
  (truyền 15 thay vì 15000 ⇒ handshake fail tức thì, "Generic error" trong 18 ms).
- Phải connect bằng **tên miền** (SNI), không phải IP — CloudFront từ chối.
- Đọc thiếu body ⇒ request sau trên cùng socket keep-alive đọc rác và báo 401 oan.
  Luôn `drain()` phần còn lại; socket cũ đã chết thì thử lại 1 lần trên socket mới.
- Playlist ~20 KB (mỗi URI ~800 ký tự) ⇒ parse theo dòng, đừng buffer cả playlist.
- Task riêng cho TLS cần stack ≥ 20 KB (12 KB làm board reset liên tục).
- WebServer của ESP32 **đơn luồng**: một request chậm là cả UI đứng.
- ID track đã vượt 2^31 → `String::toInt()` cắt thành LONG_MAX và 404; phải dùng
  `int64` + `strtoll`.
- Track policy **SNIP** (preview 30 giây) chỉ còn MP3 → phải phát thẳng file MP3.
- `server.header()` chỉ trả header đã đăng ký bằng `server.collectHeaders()`.
- Tên bài có dấu: **đừng** lọc byte > 0x7F, để UTF-8 đi thẳng vào JSON (`charset=utf-8`).

## Cấu trúc

```
firmware/SCPlayer/
  SCPlayer.ino     AP/STA, HTTP server, route /api/*, /hls/*, /img, captive portal
  config.h         SSID, mật khẩu AP, hằng số
  netsc.h/.cpp     HTTPS client: GET, header, body (Content-Length & chunked),
                   keep-alive, session retry, bodyLine() cho playlist
  jsonsc.h/.cpp    JSON tokenizer chạy trên stream (không giữ cả response trong RAM)
  scapi.h/.cpp     client_id, search, resolve, slot HLS, chọn 160k/96k theo RSSI
  webpage.h        trang player đã nhúng (sinh tự động, đừng sửa tay)
  page/index.html  nguồn của trang player
firmware/TlsProbe/ sketch đo TLS riêng (dùng khi nghi board lỗi mạng)
tools/
  probe_server.py  prototype server trên PC, cùng hợp đồng API với firmware
  board_test.py    tự tìm board trên LAN rồi test status→search→resolve→m3u8→segment
  e2e_test.py      điều khiển Edge headless, kiểm tra audio clock có chạy
  cdp.py           client Chrome DevTools Protocol (chỉ stdlib)
  run_edge.ps1     mở Edge headless :9222
  sniff.py         xem player thật của SoundCloud gọi API gì
  gen_page.py      index.html → webpage.h
```

## Kiểm tra nhanh

```powershell
python tools/board_test.py              # tự tìm board, chạy cả chuỗi
curl http://192.168.1.18/api/status     # rssi, heap, cid_state
python tools/run_edge.ps1               # rồi: python tools/e2e_test.py "daft punk" http://192.168.1.18 mse
```

## Ghi chú khi nạp firmware

Sau khi `esptool` reset bằng RTS, board hay **nằm lại ở chế độ download**; `build.ps1`
đã tự gửi thêm một "watchdog reset" để boot app. Nếu vẫn im lặng: rút cắm USB.
Khi xem serial, nhớ **đóng Serial Monitor** trước khi nạp — cổng COM không chia sẻ được.

## Lưu ý

Đây là client không chính thức, chạy trên thiết bị cá nhân, dùng `client_id` công khai
của web player. Không dùng để phát lại/tải nhạc thương mại quy mô lớn; tôn trọng
điều khoản của SoundCloud và quyền của nghệ sĩ.
