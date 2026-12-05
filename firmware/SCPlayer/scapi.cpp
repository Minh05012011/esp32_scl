#include "scapi.h"
#include "jsonsc.h"
#include <Preferences.h>
#include <WiFi.h>

Https g_api;
Https g_cdn;

volatile int      g_cidState = CID_IDLE;
volatile int      g_cidProgress = 0;
volatile uint32_t g_cidBytes = 0;

static String s_cid;
static Slot   s_slots[SC_SLOTS];
static String s_plUrl;
static String s_mp3Url;
static long long s_mp3Track = 0;
static long long s_plTrackId = 0;

static Https          s_scan;
static volatile bool  s_scanBusy = false;
static RefreshFn      s_refreshHook = nullptr;

// ---------------------------------------------------------------- helpers
static String urlEnc(const String &s) {
  static const char *hex = "0123456789ABCDEF";
  String o; o.reserve(s.length() * 3);
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = (uint8_t)s[i];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
    else { o += '%'; o += hex[c >> 4]; o += hex[c & 0xF]; }
  }
  return o;
}

static String unescapeSlashes(String s) { s.replace("\\/", "/"); return s; }

static bool jsonField(const String &body, const char *key, String &out, int from = 0) {
  String pat = String("\"") + key + "\":";
  int p = body.indexOf(pat, from);
  if (p < 0) return false;
  p += pat.length();
  while (p < (int)body.length() && (body[p] == ' ' || body[p] == '\t')) p++;
  if (p >= (int)body.length()) return false;
  if (body[p] == '"') {
    int e = body.indexOf('"', p + 1);
    if (e < 0) return false;
    out = body.substring(p + 1, e);
  } else {
    int e = p;
    while (e < (int)body.length() && strchr("0123456789-+.", body[e])) e++;
    out = body.substring(p, e);
  }
  return true;
}

Slot &slotGet(int i) { return s_slots[((i % SC_SLOTS) + SC_SLOTS) % SC_SLOTS]; }

void utf8Sanitize(String &s) {
  String o; o.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if ((uint8_t)c >= 0x80) continue;
    if ((uint8_t)c < 0x20 && c != '\t') continue;
    o += c;
  }
  s = o;
}

bool slotFresh(int i, uint32_t maxAgeMs) {
  Slot &s = slotGet(i);
  return s.nseg > 0 && (millis() - s.fetchedAt) < maxAgeMs;
}

String hlsInitUrl(int slot) { return slotGet(slot).initUrl; }

// data000.m4s -> data0NN.m4s (giu do rong so va query da ky)
String hlsSegmentUrl(int slot, int idx) {
  Slot &s = slotGet(slot);
  if (!s.nseg || idx < 0 || idx >= s.nseg) return "";
  int q = s.segUrl.indexOf('?');
  String pathPart = (q > 0) ? s.segUrl.substring(0, q) : s.segUrl;
  int slash = pathPart.lastIndexOf('/');
  int d0 = -1, d1 = -1;
  for (int k = slash + 1; k < (int)pathPart.length(); k++) {
    char c = pathPart[k];
    if (c >= '0' && c <= '9') { if (d0 < 0) d0 = k; d1 = k; }
    else if (d0 >= 0) break;
  }
  if (d0 < 0) return s.segUrl;
  int width = d1 - d0 + 1;
  char num[16];
  snprintf(num, sizeof(num), "%0*d", width, idx);
  String out = pathPart.substring(0, d0) + num + pathPart.substring(d1 + 1);
  if (q > 0) out += s.segUrl.substring(q);
  return out;
}

// ---------------------------------------------------------------- client_id
String cidGet() { return s_cid; }
void cidSet(const String &c) {
  s_cid = c;
  g_cidState = (c.length() >= 20) ? CID_OK : CID_IDLE;
}

bool cidLoadNVS() {
  Preferences p;
  if (!p.begin("sc", true)) return false;
  String c = p.getString("cid", "");
  p.end();
  if (c.length() >= 20) { cidSet(c); return true; }
  return false;
}

void cidSaveNVS(const String &c) {
  Preferences p;
  if (!p.begin("sc", false)) return;
  p.putString("cid", c);
  p.end();
}

bool cidIsValid(const String &c) {
  if (c.length() < 20) return false;
  String path = String("https://") + SC_API_HOST + "/tracks/293?client_id=" + c;
  if (!s_scan.get(path.c_str())) return false;
  if (s_scan.status() != 200) return false;
  String body;
  s_scan.bodyString(body, 2048);
  return body.indexOf("\"id\"") > 0;
}

// --- quet HTML: gom URL asset ---
struct AssetScan {
  const char *pat;
  size_t patLen, patPos;
  bool   capturing;
  String cap;
  String *out;
  int    maxN, n;
};

static bool assetSink(const uint8_t *d, size_t len, void *ctx) {
  AssetScan *a = (AssetScan *)ctx;
  for (size_t i = 0; i < len; i++) {
    char c = (char)d[i];
    if (!a->capturing) {
      if (c == a->pat[a->patPos]) {
        if (a->patPos == 0) a->cap = "https://";
        a->cap += c;
        a->patPos++;
        if (a->patPos == a->patLen) a->capturing = true;
      } else {
        a->patPos = (c == a->pat[0]) ? 1 : 0;
        a->cap = (a->patPos == 1) ? (String("https://") + c) : String("");
      }
    } else {
      if (c == '"' || c == '\'' || c == ' ' || c == '>' || c == '\n' || c == '\r' || c == ')') {
        a->capturing = false;
        a->patPos = 0;
        // Trang chu SoundCloud chen nhieu asset khong phai JS (anh unfurl, icon, css)
        // dung chung tien to "a-v2.sndcdn.com/assets/". Neu giu het thi 12 slot day
        // toan anh/css va cac bundle .js (chua client_id) bi day ra ngoai -> CID_FAIL.
        // Chi nhan file .js moi co the chua client_id.
        bool isJs = (a->cap.length() > 7) && a->cap.endsWith(".js");
        if (isJs && a->cap.length() > 40) {
          bool dup = false;
          for (int k = 0; k < a->n; k++) if (a->out[k] == a->cap) { dup = true; break; }
          if (!dup && a->n < a->maxN) a->out[a->n++] = a->cap;
        }
        a->cap = "";
      } else if (a->cap.length() < 220) {
        a->cap += c;
      }
    }
  }
  return true;
}

struct CidScan {
  size_t patPos;
  int    state, wait, run;
  String val;
  bool   found;
};

static bool cidSink(const uint8_t *d, size_t len, void *ctx) {
  static const char *PAT = "client_id";
  const size_t PATLEN = 9;
  CidScan *c = (CidScan *)ctx;
  for (size_t i = 0; i < len; i++) {
    char ch = (char)d[i];
    g_cidBytes++;
    if (c->state == 0) {
      if (ch == PAT[c->patPos]) {
        c->patPos++;
        if (c->patPos == PATLEN) { c->state = 1; c->wait = 0; c->patPos = 0; }
      } else {
        c->patPos = (ch == PAT[0]) ? 1 : 0;
      }
    } else if (c->state == 1) {
      if (ch == ':' || ch == '=') { c->state = 2; c->val = ""; c->run = 0; }
      else if (++c->wait > 12) { c->state = 0; c->wait = 0; }
    } else if (c->state == 2) {
      // sau dau ':'/'=' thuong la dau nhay hoac khoang trang roi moi den gia tri
      if (ch == '"' || ch == '\'' || ch == ' ') { continue; }
      c->state = 3;
      if (c->val.length() < 64) c->val += (char)ch;
      c->run = 1;
    } else {
      bool alnum = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
      if (alnum) {
        if (c->val.length() < 64) c->val += ch;
        c->run++;
      } else {
        if (c->run >= 20) { c->found = true; return false; }
        c->state = 0; c->val = ""; c->run = 0;
      }
    }
  }
  return true;
}

static bool scanAssetsOut(String *urls, int maxN, int &n) {
  n = 0;
  AssetScan a;
  a.pat = "a-v2.sndcdn.com/assets/";
  a.patLen = strlen(a.pat); a.patPos = 0;
  a.capturing = false; a.out = urls; a.maxN = maxN; a.n = 0;
  uint32_t t0 = millis();
  if (!s_scan.get("https://soundcloud.com/")) {
    Serial.printf("[cid] home GET fail (%dms) err=%s\n", (int)(millis() - t0), s_scan.err().c_str());
    return false;
  }
  Serial.printf("[cid] home status=%d len=%ld (%dms)\n", s_scan.status(),
                s_scan.length(), (int)(millis() - t0));
  if (s_scan.status() != 200) return false;
  uint32_t b0 = g_cidBytes;
  s_scan.pump(assetSink, &a, 1460);
  n = a.n;
  Serial.printf("[cid] home scanned %u bytes -> %d asset(s)\n", (unsigned)(g_cidBytes - b0), n);
  return n > 0;
}

static bool scanJsForCid(const String &jsUrl, String &cidOut) {
  CidScan c;
  c.patPos = 0; c.state = 0; c.wait = 0; c.run = 0; c.found = false;
  // client_id nam o dau bundle (~offset 975) -> chi can 32KB dau, khoi tai ca bundle
  // ~2.9MB tren song yeu (RSSI -88) de tranh timeout. Server tra 206 cuc phan nay.
  uint32_t t0 = millis();
  if (!s_scan.get(jsUrl.c_str(), "bytes=0-32767")) {
    Serial.printf("[cid]   js GET fail err=%s\n", s_scan.err().c_str());
    return false;
  }
  Serial.printf("[cid]   js %s status=%d (%dms)\n", jsUrl.substring(jsUrl.lastIndexOf('/') + 1).c_str(),
                s_scan.status(), (int)(millis() - t0));
  if (s_scan.status() != 200 && s_scan.status() != 206) return false;
  uint32_t b0 = g_cidBytes;
  s_scan.pump(cidSink, &c, 2048);
  Serial.printf("[cid]   scanned %u bytes -> found=%d\n", (unsigned)(g_cidBytes - b0), (int)c.found);
  if (c.found && c.val.length() >= 20) { cidOut = c.val; return true; }
  return false;
}

bool cidRefreshBlocking() {
  if (s_scanBusy) return false;
  s_scanBusy = true;
  g_cidState = CID_SCAN;
  g_cidProgress = 0;
  g_cidBytes = 0;

  const int MAXA = 20;
  String *assets = new String[MAXA];
  int n = 0;
  bool ok = false;

  if (scanAssetsOut(assets, MAXA, n)) {
    // bundle chua client_id thuong o cuoi -> quet nguoc
    for (int i = n - 1; i >= 0 && !ok; i--) {
      g_cidProgress = (int)(100L * (n - i) / n);
      String cid;
      if (scanJsForCid(assets[i], cid)) {
        cidSet(cid);
        cidSaveNVS(cid);
        ok = true;
      } else {
        s_scan.close();
      }
    }
  }
  delete[] assets;

  g_cidProgress = ok ? 100 : 0;
  g_cidState = ok ? CID_OK : CID_FAIL;
  s_scanBusy = false;
  return ok;
}

// ---------------------------------------------------------------- parse
static void parseUserObj(JsonTok &tok, Track &t) {
  int d = tok.depth();
  while (true) {
    TokType u = tok.next();
    if (u == TJ_EOF || u == TJ_ERR) return;
    if (u == TJ_OBJ_END && tok.depth() < d) return;
    if (u == TJ_KEY) {
      if (tok.str() == "username") { tok.next(); t.user = tok.str(); }
      else tok.skipValue();
    }
  }
}

static void parseTrackObj(JsonTok &tok, Track &t) {
  int d = tok.depth();
  while (true) {
    TokType u = tok.next();
    if (u == TJ_EOF || u == TJ_ERR) return;
    if (u == TJ_OBJ_END && tok.depth() < d) return;
    if (u != TJ_KEY) continue;
    const String &k = tok.str();
    if (k == "id")               { tok.next(); t.id = toI64(tok.str()); }
    else if (k == "title")       { tok.next(); t.title = tok.str();
                                   if (t.title.length() > TITLE_MAX) t.title = t.title.substring(0, TITLE_MAX); }
    else if (k == "duration")    { tok.next(); t.dur = tok.str().toInt(); }
    else if (k == "artwork_url") { tok.next(); t.art = tok.str(); }
    else if (k == "user")        { if (tok.next() == TJ_OBJ) parseUserObj(tok, t); else tok.skipValue(); }
    else tok.skipValue();
  }
}

// ---------------------------------------------------------------- API
void scSetRefreshHook(RefreshFn fn) { s_refreshHook = fn; }
static bool apiGetSmall(const String &url, String &body, size_t cap, String &err) {
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!g_api.get(url.c_str())) { err = "không kết nối được SoundCloud"; return false; }
    if (g_api.status() == 401 && attempt == 0) {
      g_api.drain();
      if (s_refreshHook) s_refreshHook();
      err = "client_id hết hạn, đang làm mới — thử lại sau ~20s";
      return false;
    }
    if (g_api.status() != 200) { err = "HTTP " + String(g_api.status()); return false; }
    if (!g_api.bodyString(body, cap)) { err = "đọc dữ liệu lỗi"; return false; }
    return true;
  }
  err = "401";
  return false;
}

bool scSearch(const String &q, Track *out, int maxN, int &n, String &err) {
  n = 0;
  if (s_cid.length() < 20) { err = "chưa có client_id"; return false; }

  for (int attempt = 0; attempt < 2; attempt++) {
    String url = String("https://") + SC_API_HOST + "/search/tracks?q=" + urlEnc(q) +
                 "&limit=" + String(maxN) + "&offset=0&app_version=" + SC_APP_VER +
                 "&app_locale=en&client_id=" + s_cid;
    if (!g_api.get(url.c_str())) { err = "không kết nối được SoundCloud"; return false; }
    if (g_api.status() == 401 && attempt == 0) {
      g_api.drain();
      if (s_refreshHook) s_refreshHook();
      err = "client_id hết hạn, đang làm mới — thử lại sau ~20s";
      return false;
    }
    if (g_api.status() != 200) { err = "HTTP " + String(g_api.status()); return false; }

    JsonTok tok(&g_api, 1024);
    if (!tok.open()) { err = "hết RAM"; return false; }
    if (tok.next() != TJ_OBJ) { err = "JSON lạ"; return false; }
    while (true) {
      TokType t = tok.next();
      if (t == TJ_EOF || t == TJ_ERR) break;
      if (t == TJ_KEY && tok.str() == "collection") {
        if (tok.next() != TJ_ARR) { tok.skipValue(); break; }
        while (true) {
          TokType e = tok.next();
          if (e == TJ_EOF || e == TJ_ERR || e == TJ_ARR_END) break;
          if (e == TJ_OBJ) {
            Track t2;
            parseTrackObj(tok, t2);
            if (t2.id && n < maxN) out[n++] = t2;
          }
        }
        break;
      } else if (t == TJ_KEY) {
        tok.skipValue();
      }
    }
    g_api.drain();   // doc not body: byte thua lam hong request ke tiep
    return true;
  }
  err = "401";
  return false;
}

struct StreamPick {
  String best, alt, other, prog;
  bool   has = false;
};

bool scResolve(const String &idOrUrl, Track &t, String &err) {
  if (s_cid.length() < 20) { err = "chưa có client_id"; return false; }

  String url;
  if (idOrUrl.startsWith("http")) {
    url = String("https://") + SC_API_HOST + "/resolve?url=" + urlEnc(idOrUrl) + "&client_id=" + s_cid;
  } else if (idOrUrl.length() && isdigit((unsigned char)idOrUrl[0])) {
    url = String("https://") + SC_API_HOST + "/tracks/" + idOrUrl + "?client_id=" + s_cid;
  } else {
    url = String("https://") + SC_API_HOST + "/resolve?url=" +
          urlEnc("https://soundcloud.com/" + idOrUrl) + "&client_id=" + s_cid;
  }

  for (int attempt = 0; attempt < 2; attempt++) {
    if (!g_api.get(url.c_str())) { err = "không kết nối được SoundCloud"; return false; }
    if (g_api.status() == 401 && attempt == 0) {
      g_api.drain();
      if (s_refreshHook) s_refreshHook();
      err = "client_id hết hạn, đang làm mới — thử lại sau ~20s";
      return false;
    }
    if (g_api.status() != 200) { err = "HTTP " + String(g_api.status()); return false; }

    t = Track();
    StreamPick pick;
    JsonTok tok(&g_api, 1024);
    if (!tok.open()) { err = "hết RAM"; return false; }
    if (tok.next() != TJ_OBJ) { err = "JSON lạ"; return false; }

    while (true) {
      TokType u = tok.next();
      if (u == TJ_EOF || u == TJ_ERR) break;
      if (u != TJ_KEY) continue;
      const String &k = tok.str();
      if (k == "id")               { tok.next(); t.id = toI64(tok.str()); }
      else if (k == "title")       { tok.next(); t.title = tok.str(); }
      else if (k == "duration")    { tok.next(); t.dur = tok.str().toInt(); }
      else if (k == "artwork_url") { tok.next(); t.art = tok.str(); }
      else if (k == "user")        { if (tok.next() == TJ_OBJ) parseUserObj(tok, t); else tok.skipValue(); }
      else if (k == "media") {
        if (tok.next() != TJ_OBJ) { tok.skipValue(); continue; }
        int md = tok.depth();
        while (true) {
          TokType m = tok.next();
          if (m == TJ_EOF || m == TJ_ERR) break;
          if (m == TJ_OBJ_END && tok.depth() < md) break;
          if (m != TJ_KEY) continue;
          if (tok.str() != "transcodings") { tok.skipValue(); continue; }
          if (tok.next() != TJ_ARR) { tok.skipValue(); continue; }
          while (true) {
            TokType e = tok.next();
            if (e == TJ_EOF || e == TJ_ERR || e == TJ_ARR_END) break;
            if (e != TJ_OBJ) continue;
            int od = tok.depth();
            String preset, protocol, turl;
            while (true) {
              TokType f = tok.next();
              if (f == TJ_EOF || f == TJ_ERR) break;
              if (f == TJ_OBJ_END && tok.depth() < od) break;
              if (f != TJ_KEY) continue;
              if (tok.str() == "preset")        { tok.next(); preset = tok.str(); }
              else if (tok.str() == "protocol") { tok.next(); protocol = tok.str(); }
              else if (tok.str() == "url")      { tok.next(); turl = tok.str(); }
              else if (tok.str() == "format") {
                // protocol nam BEN TRONG "format": {"protocol":"hls","mime_type":...}
                if (tok.next() == TJ_OBJ) {
                  int fd = tok.depth();
                  while (true) {
                    TokType g = tok.next();
                    if (g == TJ_EOF || g == TJ_ERR) break;
                    if (g == TJ_OBJ_END && tok.depth() < fd) break;
                    if (g != TJ_KEY) continue;
                    if (tok.str() == "protocol") { tok.next(); protocol = tok.str(); }
                    else tok.skipValue();
                  }
                } else tok.skipValue();
              }
              else tok.skipValue();
            }
            if (protocol == "hls" && preset == "aac_160k") { pick.best = unescapeSlashes(turl); pick.has = true; }
            else if (protocol == "hls" && preset == "aac_96k" && pick.alt.length() == 0) { pick.alt = unescapeSlashes(turl); }
            else if (protocol == "hls" && pick.other.length() == 0) { pick.other = unescapeSlashes(turl); }
            else if (protocol == "progressive" && pick.prog.length() == 0) { pick.prog = unescapeSlashes(turl); }
          }
        }
      } else tok.skipValue();
    }

    if (!t.id) { err = "không tìm thấy bài"; return false; }
    // Song yeu (RSSI < -75dBm) thi 96k de kip thoi gian thuc, con lai dung 160k.
    bool weak = (WiFi.status() == WL_CONNECTED) && (WiFi.RSSI() < -75);
    String tcUrl;
    bool haveAac = false;
    if (weak && pick.alt.length())       { tcUrl = pick.alt;  haveAac = true; }
    else if (pick.best.length())         { tcUrl = pick.best; haveAac = true; }
    else if (pick.alt.length())          { tcUrl = pick.alt;  haveAac = true; }

    if (!haveAac) {
      // Khong co AAC: track preview (policy SNIP) chi con MP3. Uu tien file MP3
      // progressive (mot file, trinh duyet phat thang); HLS-MP3 can ghep doan.
      if (pick.prog.length()) {
        String pfull = pick.prog;
        pfull += (pfull.indexOf('?') >= 0) ? "&client_id=" : "?client_id=";
        pfull += s_cid;
        String b2;
        if (!apiGetSmall(pfull, b2, 4096, err)) return false;
        String mu;
        if (!jsonField(b2, "url", mu)) { err = "khong lay duoc link preview"; return false; }
        s_mp3Url = unescapeSlashes(mu);
        s_mp3Track = t.id;
        s_plUrl = "";
        return true;
      }
      err = "bai nay chi co preview, khong phat duoc";
      return false;
    }

    // URL transcoding KHONG tu kem client_id -> phai noi them, neu khong se 401
    String tcFull = tcUrl;
    tcFull += (tcFull.indexOf('?') >= 0) ? "&client_id=" : "?client_id=";
    tcFull += s_cid;

    String body;
    if (!apiGetSmall(tcFull, body, 4096, err)) return false;
    String pl;
    if (!jsonField(body, "url", pl)) { err = "không lấy được link stream"; return false; }
    s_plUrl = unescapeSlashes(pl);
    s_plTrackId = t.id;
    s_mp3Url = "";
    s_mp3Track = 0;
    return true;
  }
  err = "401";
  return false;
}

const String &scLastMp3() { return s_mp3Url; }
long long scLastMp3Track() { return s_mp3Track; }

bool hlsPrepare(int slot, const Track &t, String &err) {
  if (s_plTrackId != t.id || s_plUrl.length() == 0) {
    Track tmp;
    if (!scResolve(i64s(t.id), tmp, err)) return false;
  }
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!g_api.get(s_plUrl.c_str())) { err = "không tải được playlist"; return false; }
    if (g_api.status() == 401 && attempt == 0) {
      g_api.drain();
      if (s_refreshHook) s_refreshHook();
      err = "client_id hết hạn, đang làm mới — thử lại sau ~20s";
      return false;
    }
    if (g_api.status() != 200) { err = "playlist HTTP " + String(g_api.status()); return false; }

    Slot s;
    s.fetchedAt = millis();
    s.nseg = 0;
    s.totalMs = 0;
    float dur = 0;
    String line;
    while (g_api.bodyLine(line, 6000)) {
      line.trim();
      if (!line.length()) continue;
      if (line.startsWith("#EXT-X-MAP")) {
        int a = line.indexOf("URI=\"");
        if (a >= 0) { int b = line.indexOf('"', a + 5); s.initUrl = line.substring(a + 5, b); }
      } else if (line.startsWith("#EXTINF:")) {
        dur = line.substring(8).toFloat();
        s.totalMs += (long)(dur * 1000.0f);
      } else if (line[0] != '#') {
        if (s.segUrl.length() == 0) s.segUrl = line;
        s.nseg++;
      }
    }
    if (!s.nseg || !s.initUrl.length() || !s.segUrl.length()) { err = "playlist không hợp lệ"; return false; }
    s_slots[((slot % SC_SLOTS) + SC_SLOTS) % SC_SLOTS] = s;
    return true;
  }
  return false;
}

// ---------------------------------------------------------------- related / charts
static bool scCollection(const String &path, Track *out, int maxN, int &n, bool unwrap, String &err) {
  n = 0;
  if (s_cid.length() < 20) { err = "chưa có client_id"; return false; }
  for (int attempt = 0; attempt < 2; attempt++) {
    String url = String("https://") + SC_API_HOST + path + "&client_id=" + s_cid;
    if (!g_api.get(url.c_str())) { err = "không kết nối được SoundCloud"; return false; }
    if (g_api.status() == 401 && attempt == 0) {
      g_api.drain();
      if (s_refreshHook) s_refreshHook();
      err = "client_id hết hạn, đang làm mới — thử lại sau ~20s";
      return false;
    }
    if (g_api.status() != 200) { err = "HTTP " + String(g_api.status()); return false; }

    JsonTok tok(&g_api, 1024);
    if (!tok.open()) { err = "hết RAM"; return false; }
    if (tok.next() != TJ_OBJ) { err = "JSON lạ"; return false; }
    while (true) {
      TokType t = tok.next();
      if (t == TJ_EOF || t == TJ_ERR) break;
      if (t == TJ_KEY && tok.str() == "collection") {
        if (tok.next() != TJ_ARR) { tok.skipValue(); break; }
        while (true) {
          TokType e = tok.next();
          if (e == TJ_EOF || e == TJ_ERR || e == TJ_ARR_END) break;
          if (e != TJ_OBJ) continue;
          if (unwrap) {
            int od = tok.depth();
            while (true) {
              TokType u = tok.next();
              if (u == TJ_EOF || u == TJ_ERR) break;
              if (u == TJ_OBJ_END && tok.depth() < od) break;
              if (u != TJ_KEY) continue;
              if (tok.str() == "track" && tok.next() == TJ_OBJ) {
                Track t2;
                parseTrackObj(tok, t2);
                if (t2.id && n < maxN) out[n++] = t2;
              } else tok.skipValue();
            }
          } else {
            Track t2;
            parseTrackObj(tok, t2);
            if (t2.id && n < maxN) out[n++] = t2;
          }
        }
        break;
      } else if (t == TJ_KEY) {
        tok.skipValue();
      }
    }
    g_api.drain();
    return true;
  }
  err = "401";
  return false;
}

bool scRelated(long long id, Track *out, int maxN, int &n, String &err) {
  String path = String("/tracks/") + i64s(id) + "/related?limit=" + String(maxN) +
                "&offset=0&app_version=" + SC_APP_VER;
  return scCollection(path, out, maxN, n, false, err);
}

bool scCharts(Track *out, int maxN, int &n, String &err) {
  String path = String("/charts?kind=trending&genre=soundcloud:genres:all-music&limit=") +
                String(maxN) + "&offset=0&app_version=" + SC_APP_VER;
  return scCollection(path, out, maxN, n, true, err);
}
