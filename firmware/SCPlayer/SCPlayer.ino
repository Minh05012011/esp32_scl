/* ============================================================================
   SoundCloud player tren ESP32-S3 SuperMini
   ----------------------------------------------------------------------------
   - APSTA: ESP32 phat Wi-Fi "SoundCloud-ESP32" va dong thoi vao mang nha
     (NAM MINH) de lay nhac. Dien thoai chi can bat AP cua ESP32, khong can mang.
   - ESP32 tu do client_id SoundCloud, search, resolve roi proxy HLS AAC-160k
     cho trinh duyet (trinh duyet tu giai ma bang MSE / native HLS).
   - Khong phu thuoc may tinh, khong can server nao khac.
   ========================================================================== */
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <DNSServer.h>
#include "config.h"
#include "netsc.h"
#include "scapi.h"
#include "webpage.h"

WebServer server(80);
DNSServer dnsServer;

static bool     s_staWasUp = false;
static volatile bool s_cidTaskAlive = false;

static String jsonEsc(const String &s) {
  String o; o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    switch (c) {
      case '"':  o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n";  break;
      case '\r': o += "\\r";  break;
      case '\t': o += "\\t";  break;
      default:
        if ((uint8_t)c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", (uint8_t)c); o += b; }
        else o += c;
    }
  }
  return o;
}

static void sendJson(int code, const String &body) {
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(code, "application/json; charset=utf-8", body);
}

static const char *cidStateName() {
  switch (g_cidState) {
    case CID_OK:   return "ok";
    case CID_SCAN: return "scan";
    case CID_FAIL: return "fail";
    default:       return "idle";
  }
}

static int b64urlDecode(const String &in, uint8_t *out, size_t maxOut) {
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-' || c == '+') return 62;
    if (c == '_' || c == '/') return 63;
    return -1;
  };
  uint32_t acc = 0;
  int bits = 0;
  size_t n = 0;
  for (size_t i = 0; i < in.length(); i++) {
    int v = val(in[i]);
    if (v < 0) continue;
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (n < maxOut) out[n++] = (uint8_t)((acc >> bits) & 0xFF);
    }
  }
  return (int)n;
}

// ------------------------------------------------------------------ proxy
// Chuyen tiep 1 URL upstream ve trinh duyet, stream tung khoi (khong giu ca bai).
static void proxyUpstream(const String &url, const char *fallbackType, const char *cacheHdr = "no-store") {
  String range;
  if (server.hasHeader("Range")) range = server.header("Range");

  if (!g_cdn.get(url.c_str(), range.length() ? range.c_str() : nullptr)) {
    server.send(502, "text/plain; charset=utf-8", "khong ket noi duoc CDN");
    return;
  }
  int st = g_cdn.status();
  if (st != 200 && st != 206) {
    server.send(st, "text/plain; charset=utf-8", "upstream " + String(st));
    return;
  }
  String ct = g_cdn.contentType();
  if (!ct.length()) ct = fallbackType;

  // Tai tron doan vao PSRAM roi moi gui: tach han chieu doc (CDN) khoi chieu ghi
  // (trinh duyet). Tren song yeu, doc/ghi xen ke lam socket bi treo giua chung.
  const size_t MAXBUF = 384 * 1024;
  uint8_t *buf = (uint8_t *)ps_malloc(MAXBUF);
  bool ps = buf != nullptr;
  if (!buf) buf = (uint8_t *)malloc(MAXBUF);
  if (!buf) { server.send(500, "text/plain", "het ram"); return; }

  // Tai tron doan vao PSRAM roi moi gui: tach han chieu doc (CDN) khoi chieu ghi
  // (trinh duyet). Tren song yeu doc/ghi xen ke lam socket bi treo giua chung.
  uint32_t t0 = millis();
  size_t got = 0;
  int n;
  bool overflow = false;
  while ((n = g_cdn.readBody(buf + got, MAXBUF - got)) > 0) {
    got += n;
    if (got >= MAXBUF) { overflow = true; break; }
  }
  uint32_t dlms = millis() - t0;

  if (overflow) {
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.sendHeader("Content-Type", ct);
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(st, ct.c_str(), "");
    server.client().setNoDelay(true);
    server.sendContent((const char *)buf, got);
    while ((n = g_cdn.readBody(buf, MAXBUF)) > 0) server.sendContent((const char *)buf, n);
    server.sendContent("");
    if (ps) free(buf); else free(buf);
    return;
  }

  server.setContentLength(got);
  server.sendHeader("Content-Type", ct);
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Cache-Control", cacheHdr);
  if (st == 206 && g_cdn.contentRange().length())
    server.sendHeader("Content-Range", g_cdn.contentRange());
  server.send(st, ct.c_str(), "");
  server.client().setNoDelay(true);

  uint32_t t1 = millis();
  size_t sent = 0;
  while (sent < got) {
    size_t k = (got - sent > 8192) ? 8192 : (got - sent);
    server.sendContent((const char *)buf + sent, k);
    sent += k;
  }
  uint32_t t2 = millis() - t1;
  Serial.printf("[proxy] %u bytes: dl %ums (%.0f KB/s), tx %ums (%.0f KB/s)\n",
                (unsigned)got, dlms, dlms ? (got / 1024.0f) * 1000.0f / dlms : 0.0f,
                t2, t2 ? (got / 1024.0f) * 1000.0f / t2 : 0.0f);
  free(buf);
}

static void handleRoot() {
  server.sendHeader("Cache-Control", "max-age=600");
  if (server.header("Accept-Encoding").indexOf("gzip") >= 0) {
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "text/html; charset=utf-8", (PGM_P)PAGE_GZ, PAGE_GZ_LEN);
  } else {
    server.send_P(200, "text/html; charset=utf-8", PAGE_HTML);
  }
}

static void handleStatus() {
  String j = "{";
  bool up = (WiFi.status() == WL_CONNECTED);
  j += "\"sta\":";        j += up ? "true" : "false";
  j += ",\"sta_ip\":\"";  j += up ? WiFi.localIP().toString() : String(""); j += "\"";
  j += ",\"ap_ip\":\"";   j += WiFi.softAPIP().toString(); j += "\"";
  j += ",\"cid_state\":\""; j += cidStateName(); j += "\"";
  j += ",\"cid_progress\":"; j += String(g_cidProgress);
  j += ",\"cid_bytes\":";    j += String(g_cidBytes);
  j += ",\"heap\":";      j += String(ESP.getFreeHeap());
  j += ",\"psram\":";     j += String(ESP.getFreePsram());
  j += ",\"hls_seg\":";   j += String(slotGet(0).nseg);
  j += ",\"hls_ms\":";    j += String(slotGet(0).totalMs);
  j += ",\"up_ms\":";     j += String(millis());
  j += ",\"rssi\":";      j += String(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0);
  j += ",\"chan\":";      j += String(WiFi.channel());
  j += "}";
  sendJson(200, j);
}

static void handleClientId() {
  if (server.hasArg("set")) {
    String c = server.arg("set");
    c.trim();
    if (c.length() >= 20) { cidSet(c); cidSaveNVS(c); }
  }
  String j = "{\"cid\":\"" + jsonEsc(cidGet()) + "\",\"state\":\"" + String(cidStateName()) + "\"}";
  sendJson(200, j);
}

static void cidTask(void *) {
  for (int i = 0; i < 60 && WiFi.status() != WL_CONNECTED; i++) vTaskDelay(500 / portTICK_PERIOD_MS);
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[cid] khong co internet");
    g_cidState = CID_FAIL;
    s_cidTaskAlive = false;
    vTaskDelete(nullptr);
    return;
  }
  if (cidLoadNVS() && cidIsValid(cidGet())) {
    Serial.printf("[cid] NVS ok: %s\n", cidGet().c_str());
  } else {
    cidSet(SC_SEED_CID);
    if (cidIsValid(cidGet())) {
      cidSaveNVS(cidGet());
      Serial.println("[cid] seed dung");
    } else {
      Serial.println("[cid] dang do lai tu soundcloud.com ...");
      cidRefreshBlocking();
      Serial.printf("[cid] ket qua: %d (%s)\n", (int)g_cidState, cidGet().c_str());
    }
  }
  s_cidTaskAlive = false;
  vTaskDelete(nullptr);
}

static void startCidTask() {
  if (s_cidTaskAlive) return;
  s_cidTaskAlive = true;
  // TLS handshake + JSON/String can an ~10-16KB stack: 12KB tung lam board reset.
  xTaskCreatePinnedToCore(cidTask, "cid", 20480, nullptr, 1, nullptr, 1);
}

static void handleRefresh() {
  startCidTask();
  sendJson(200, "{\"ok\":true,\"state\":\"scan\"}");
}

static void handleSearch() {
  String q = server.arg("q");
  q.trim();
  if (!q.length()) { sendJson(200, "{\"tracks\":[]}"); return; }
  if (cidGet().length() < 20) { sendJson(503, "{\"error\":\"chưa có client_id, thử lại sau\"}"); return; }
  if (g_cidState == CID_SCAN) { sendJson(503, "{\"error\":\"đang dò client_id, thử lại sau\"}"); return; }

  Track *tr = new Track[SEARCH_LIMIT];
  if (!tr) { sendJson(500, "{\"error\":\"hết RAM\"}"); return; }
  int n = 0;
  String err;
  bool ok = scSearch(q, tr, SEARCH_LIMIT, n, err);
  if (!ok) {
    delete[] tr;
    sendJson(500, "{\"error\":\"" + jsonEsc(err) + "\"}");
    return;
  }
  String j = "{\"tracks\":[";
  for (int i = 0; i < n; i++) {
    if (i) j += ',';
    j += "{\"id\":" + i64s(tr[i].id);
    j += ",\"title\":\"" + jsonEsc(tr[i].title) + "\"";
    j += ",\"user\":\"" + jsonEsc(tr[i].user) + "\"";
    j += ",\"dur\":" + String(tr[i].dur);
    j += ",\"art\":\"" + jsonEsc(tr[i].art) + "\"}";
  }
  j += "]}";
  delete[] tr;
  sendJson(200, j);
}

static void sendTracks(Track *tr, int n) {
  String j = "{\"tracks\":[";
  for (int i = 0; i < n; i++) {
    if (i) j += ',';
    j += "{\"id\":" + i64s(tr[i].id);
    j += ",\"title\":\"" + jsonEsc(tr[i].title) + "\"";
    j += ",\"user\":\"" + jsonEsc(tr[i].user) + "\"";
    j += ",\"dur\":" + String(tr[i].dur);
    j += ",\"art\":\"" + jsonEsc(tr[i].art) + "\"}";
  }
  j += "]}";
  sendJson(200, j);
}

static void handleRelated() {
  long long id = toI64(server.arg("id"));
  if (!id) { sendJson(400, "{\"error\":\"thieu id\"}"); return; }
  if (g_cidState == CID_SCAN) { sendJson(503, "{\"error\":\"dang do client_id\"}"); return; }
  Track *tr = new Track[12];
  if (!tr) { sendJson(500, "{\"error\":\"het RAM\"}"); return; }
  int n = 0; String err;
  bool ok = scRelated(id, tr, 12, n, err);
  if (!ok) { delete[] tr; sendJson(500, "{\"error\":\"" + jsonEsc(err) + "\"}"); return; }
  sendTracks(tr, n);
  delete[] tr;
}

static void handleCharts() {
  if (g_cidState == CID_SCAN) { sendJson(503, "{\"error\":\"dang do client_id\"}"); return; }
  Track *tr = new Track[20];
  if (!tr) { sendJson(500, "{\"error\":\"het RAM\"}"); return; }
  int n = 0; String err;
  bool ok = scCharts(tr, 20, n, err);
  if (!ok) { delete[] tr; sendJson(500, "{\"error\":\"" + jsonEsc(err) + "\"}"); return; }
  sendTracks(tr, n);
  delete[] tr;
}

static void handleResolve() {
  String key = server.hasArg("id") ? server.arg("id") : server.arg("url");
  key.trim();
  if (!key.length()) { sendJson(400, "{\"error\":\"thiếu id\"}"); return; }
  if (cidGet().length() < 20) { sendJson(503, "{\"error\":\"chưa có client_id\"}"); return; }
  if (g_cidState == CID_SCAN) { sendJson(503, "{\"error\":\"đang dò client_id, thử lại sau\"}"); return; }

  Track t;
  String err, hls;
  if (!scResolve(key, t, err)) {
    err += " [api st=" + String(g_api.status()) + " " + g_api.err() + "]";
    sendJson(500, "{\"error\":\"" + jsonEsc(err) + "\"}");
    return;
  }
  // track preview (policy SNIP) -> file MP3 truc tiep, khong can HLS
  bool isMp3 = scLastMp3().length() && scLastMp3Track() == t.id;
  if (!isMp3 && !hlsPrepare(0, t, err))  {
    err += " [api st=" + String(g_api.status()) + " " + g_api.err() + "]";
    sendJson(500, "{\"error\":\"" + jsonEsc(err) + "\"}");
    return;
  }

  String j = "{\"id\":" + i64s(t.id);
  j += ",\"title\":\"" + jsonEsc(t.title) + "\"";
  j += ",\"user\":\"" + jsonEsc(t.user) + "\"";
  j += ",\"dur\":" + i64s(t.dur);
  j += ",\"art\":\"" + jsonEsc(t.art) + "\"";
  j += isMp3 ? ",\"mp3\":\"/hls/0/stream.mp3\"}" : ",\"hls\":\"/hls/0/dl.m3u8\"}";
  sendJson(200, j);
}

static void handlePlaylist() {
  if (!slotFresh(0, 3600000UL)) {
    sendJson(503, "{\"error\":\"chưa có bài nào được chọn\"}");
    return;
  }
  Slot &s = slotGet(0);
  long avg = s.nseg ? (s.totalMs / s.nseg) : 10000;
  String out;
  out.reserve(64 + s.nseg * 24);
  out += "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-TARGETDURATION:11\n#EXT-X-MEDIA-SEQUENCE:0\n";
  out += "#EXT-X-PLAYLIST-TYPE:VOD\n#EXT-X-MAP:URI=\"init.mp4\"\n";
  for (int i = 0; i < s.nseg; i++) {
    long d = avg;
    if (i == s.nseg - 1 && s.totalMs > avg * (s.nseg - 1)) d = s.totalMs - avg * (s.nseg - 1);
    char line[64];
    snprintf(line, sizeof(line), "#EXTINF:%ld.%03ld,\ndata%03d.m4s\n", d / 1000, d % 1000, i);
    out += line;
  }
  out += "#EXT-X-ENDLIST\n";
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/vnd.apple.mpegurl", out);
}

static void handleHls(const String &uri) {
  int a = uri.indexOf('/', 5);
  if (a < 0) { server.send(400, "text/plain", "bad hls path"); return; }
  String slotS = uri.substring(5, a);
  String name = uri.substring(a + 1);
  int slot = slotS.toInt();

  if (name == "dl.m3u8") { handlePlaylist(); return; }
  if (name == "stream.mp3") {
    String u = scLastMp3();
    if (!u.length()) { server.send(404, "text/plain", "khong co preview"); return; }
    proxyUpstream(u, "audio/mpeg");
    return;
  }
  if (!slotFresh(slot, 3600000UL)) { server.send(404, "text/plain", "slot rong"); return; }

  if (name == "init.mp4") {
    String u = hlsInitUrl(slot);
    if (!u.length()) { server.send(404, "text/plain", "no init"); return; }
    proxyUpstream(u, "audio/mp4");
    return;
  }
  if (name.startsWith("data")) {
    int idx = 0;
    for (int i = 4; i < (int)name.length() && name[i] >= '0' && name[i] <= '9'; i++) idx = idx * 10 + (name[i] - '0');
    // idempotency: so gui len phai dung ten file firmware tu sinh; sai (vd 'data1234.m4s') -> 404
    char want[32];
    snprintf(want, sizeof(want), "data%03d.m4s", idx);
    if (strcmp(want, name.c_str()) != 0) { server.send(404, "text/plain", "no seg"); return; }
    String u = hlsSegmentUrl(slot, idx);
    if (!u.length()) { server.send(404, "text/plain", "no seg"); return; }
    proxyUpstream(u, "audio/mp4");
    return;
  }
  server.send(404, "text/plain", "not found");
}

static void handleDiag() {
  if (server.hasArg("big")) {
    int kb = server.arg("big").toInt();
    if (kb <= 0) kb = 120;
    uint8_t *blk = (uint8_t *)malloc(8192);
    if (!blk) { sendJson(500, "{\"error\":\"ram\"}"); return; }
    memset(blk, 'x', 8192);
    server.setContentLength((size_t)kb * 1024);
    server.sendHeader("Content-Type", "application/octet-stream");
    server.send(200, "application/octet-stream", "");
    server.client().setNoDelay(true);
    uint32_t t0 = millis();
    uint32_t left = (uint32_t)kb * 1024;
    while (left) {
      size_t n = left > 8192 ? 8192 : left;
      server.sendContent((const char *)blk, n);
      left -= n;
    }
    uint32_t ms = millis() - t0;
    free(blk);
    Serial.printf("[tx] %d KB in %ums = %.1f KB/s\n", kb, ms, (kb * 1000.0f) / (ms ? ms : 1));
    return;
  }

  String raw = server.arg("u");
  if (!raw.length() && !server.hasArg("seg")) { sendJson(400, "{\"error\":\"thieu u\"}"); return; }
  uint8_t url[URL_MAX];
  int n = b64urlDecode(raw, url, URL_MAX - 1);
  url[n > 0 ? n : 0] = 0;
  String u((const char *)url);
  if (server.hasArg("seg")) {
    int sl = server.arg("seg").toInt();
    int ix = server.hasArg("i") ? server.arg("i").toInt() : 0;
    String su = hlsSegmentUrl(sl, ix);
    if (!su.length()) { sendJson(404, "{\"error\":\"slot rong\"}"); return; }
    u = su;
  }
  if (server.hasArg("xcid")) {
    u += (u.indexOf('?') >= 0) ? "&client_id=" : "?client_id=";
    u += cidGet();
  }

  String host = u;
  int p = host.indexOf("://");
  if (p > 0) host = host.substring(p + 3);
  int sl = host.indexOf('/');
  if (sl > 0) host = host.substring(0, sl);
  IPAddress ip;
  bool dnsOk = WiFi.hostByName(host.c_str(), ip);

  uint32_t t0 = millis();
  bool ok = g_api.get(u.c_str());
  uint32_t ms = millis() - t0;

  String j = "{";
  j += "\"host\":\"" + jsonEsc(host) + "\"";
  j += ",\"dns\":\"" + (dnsOk ? ip.toString() : String("fail")) + "\"";
  j += ",\"ok\":"; j += ok ? "true" : "false";
  j += ",\"status\":" + String(g_api.status());
  j += ",\"len\":" + String(g_api.length());
  j += ",\"ctype\":\"" + jsonEsc(g_api.contentType()) + "\"";
  j += ",\"loc\":\"" + jsonEsc(g_api.location()) + "\"";
  j += ",\"ms\":" + String(ms);
  j += ",\"err\":\"" + jsonEsc(g_api.err()) + "\"";
  if (ok || g_api.status() >= 400) {
    String head;
    g_api.bodyString(head, 300);
    j += ",\"head\":\"" + jsonEsc(head) + "\"";
  }
  if (server.hasArg("dl")) {
    // do toc do tai that (bo qua proxy) de biet nghen o dau
    uint32_t d0 = millis();
    uint32_t total = 0;
    uint8_t *buf = (uint8_t *)malloc(4096);
    int n;
    while (buf && (n = g_api.readBody(buf, 4096)) > 0) total += n;
    free(buf);
    uint32_t dms = millis() - d0;
    j += ",\"dl_bytes\":" + String(total) + ",\"dl_ms\":" + String(dms);
    j += ",\"dl_kbs\":" + String(dms ? (total / 1024.0f) * 1000.0f / dms : 0.0f, 1);
  }
  j += "}";
  sendJson(200, j);
}

static void handleImg() {
  String raw = server.arg("u");
  if (!raw.length()) { server.send(400, "text/plain", "thieu u"); return; }
  uint8_t url[URL_MAX];
  int n = b64urlDecode(raw, url, URL_MAX - 1);
  if (n <= 0) { server.send(400, "text/plain", "u loi"); return; }
  url[n] = 0;
  proxyUpstream(String((const char *)url), "image/jpeg", "public, max-age=86400");
}

static void handleNotFound() {
  String uri = server.uri();
  if (uri.startsWith("/hls/")) { handleHls(uri); return; }
  // captive portal: moi URL la -> ve trang player
  if (uri == "/generate_204" || uri == "/hotspot-detect.html" || uri == "/ncsi.txt" ||
      uri == "/connecttest.txt" || uri == "/canonical.html") {
    server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
    server.send(302, "text/plain", "");
    return;
  }
  server.send(404, "text/plain; charset=utf-8", "khong tim thay");
}

// ------------------------------------------------------------------ wifi
static void wifiBegin() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);
  WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL, 0, AP_MAX_CONN);
  Serial.printf("[wifi] AP '%s' -> %s\n", AP_SSID, WiFi.softAPIP().toString().c_str());
  WiFi.setTxPower(WIFI_POWER_19_5dBm);
  WiFi.begin(STA_SSID, STA_PASS);
  Serial.printf("[wifi] joining '%s' ...\n", STA_SSID);
}

static void wifiMaintain() {
  bool up = (WiFi.status() == WL_CONNECTED);
  static uint32_t lastTry = 0;

  if (up && !s_staWasUp) {
    s_staWasUp = true;
    Serial.printf("[wifi] STA ok: %s (channel %d)\n",
                  WiFi.localIP().toString().c_str(), WiFi.channel());
    // AP phai cung kenh voi STA, neu khong dien thoai se rat chap chon
    WiFi.softAP(AP_SSID, AP_PASS, WiFi.channel(), 0, AP_MAX_CONN);
    MDNS.begin("soundcloud");
    MDNS.addService("http", "tcp", 80);
    startCidTask();
  } else if (!up) {
    if (s_staWasUp) { s_staWasUp = false; Serial.println("[wifi] mat STA, ket noi lai..."); }
    if (millis() - lastTry > 20000) { lastTry = millis(); WiFi.reconnect(); }
  }
}

// ------------------------------------------------------------------ setup
void setup() {
  Serial.begin(115200);
  delay(800);
  Serial.println();
  Serial.println("=== SoundCloud ESP32-S3 ===");
  Serial.printf("PSRAM: %u bytes\n", (unsigned)ESP.getPsramSize());

  wifiBegin();

  server.on("/",                 HTTP_GET, handleRoot);
  server.on("/api/status",       HTTP_GET, handleStatus);
  server.on("/api/clientid",     HTTP_GET, handleClientId);
  server.on("/api/refresh",      HTTP_GET, handleRefresh);
  server.on("/api/search",       HTTP_GET, handleSearch);
  server.on("/api/resolve",      HTTP_GET, handleResolve);
  server.on("/api/related",      HTTP_GET, handleRelated);
  server.on("/api/charts",       HTTP_GET, handleCharts);
  server.on("/img",              HTTP_GET, handleImg);
  server.on("/api/diag",         HTTP_GET, handleDiag);
  scSetRefreshHook(startCidTask);   // 401 -> do lai client_id o task rieng
  server.onNotFound(handleNotFound);
  server.begin();
  // WebServer chi tra ve nhung header da dang ky -> phai khai bao Accept-Encoding
  // de biet client co nhan gzip (trang 29KB -> 10KB, tren song yeu rat dang ke).
  static const char *hk[] = {"Accept-Encoding"};
  server.collectHeaders(hk, 1);
  Serial.println("[http] :80 ready");

  dnsServer.start(53, "*", WiFi.softAPIP());
}

void loop() {
  dnsServer.processNextRequest();
  server.handleClient();
  wifiMaintain();
}
