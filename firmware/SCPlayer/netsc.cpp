#include "netsc.h"
#include "config.h"
#include <WiFi.h>

Https::Https() {
  _rx = (uint8_t *)ps_malloc(NET_RX_BUF);
  if (!_rx) _rx = (uint8_t *)malloc(NET_RX_BUF);
  _c.setInsecure();
  _c.setTimeout(NET_IO_TIMEOUT);
}

Https::~Https() {
  close();
  if (_rx) { free(_rx); _rx = nullptr; }
}

void Https::close() {
  _c.stop();
  _open = false;
  _rxLen = _rxPos = 0;
  _eof = false;
  _chunkLeft = 0;
}

bool Https::parseUrl(const char *url, String &host, uint16_t &port, String &path) {
  String u(url);
  u.trim();
  int p = u.indexOf("://");
  if (p < 0) return false;
  bool tls = u.startsWith("https://");
  host = u.substring(p + 3);
  int slash = host.indexOf('/');
  if (slash < 0) { path = "/"; }
  else { path = host.substring(slash); host = host.substring(0, slash); }
  port = tls ? 443 : 80;
  int colon = host.indexOf(':');
  if (colon > 0) { port = host.substring(colon + 1).toInt(); host = host.substring(0, colon); }
  return host.length() > 0;
}

bool Https::ensureHost(const String &host, uint16_t port) {
  if (_open && _c.connected() && _host == host && _port == port && !_eof) return true;
  close();
  _host = host;
  _port = port;
  _err = "";
  IPAddress ip;
  if (!WiFi.hostByName(host.c_str(), ip)) {
    _err = "DNS loi: " + host;
    return false;
  }
  if (!_c.connect(host.c_str(), port, NET_IO_TIMEOUT)) {
    char eb[160] = {0};
    _c.lastError(eb, sizeof(eb) - 1);
    _err = String("TLS fail ") + ip.toString() + " (" + host + "): " + eb;
    return false;
  }
  _c.setNoDelay(true);
  _open = true;
  return true;
}

bool Https::readLine(String &out, uint32_t timeoutMs) {
  out = "";
  uint32_t t0 = millis();
  while (millis() - t0 < timeoutMs) {
    if (_rxPos >= _rxLen) {
      int n = fill();
      if (n <= 0) return false;
    }
    while (_rxPos < _rxLen) {
      char ch = (char)_rx[_rxPos++];
      if (ch == '\n') {
        if (out.endsWith("\r")) out.remove(out.length() - 1);
        return true;
      }
      if (out.length() < 1024) out += ch;
    }
  }
  return false;
}

int Https::fill() {
  uint32_t t0 = millis();
  while (millis() - t0 < NET_IO_TIMEOUT) {
    int a = _c.available();
    if (a > 0) {
      int n = _c.read(_rx, a > (int)NET_RX_BUF ? NET_RX_BUF : (size_t)a);
      if (n > 0) { _rxLen = n; _rxPos = 0; return n; }
    }
    if (!_c.connected()) return -1;
    delay(1);
  }
  return 0;
}

bool Https::readHeaders(uint32_t timeoutMs) {
  String line;
  _status = 0; _len = -1; _chunked = false; _ctype = ""; _loc = ""; _crange = "";
  _chunkLeft = 0; _eof = false;

  if (!readLine(line, timeoutMs)) return false;
  int sp = line.indexOf(' ');
  if (sp < 0) return false;
  _status = line.substring(sp + 1).toInt();

  int guard = 0;
  while (readLine(line, timeoutMs)) {
    if (line.length() == 0) break;
    if (++guard > 80) break;
    int c = line.indexOf(':');
    if (c < 0) continue;
    String k = line.substring(0, c); k.toLowerCase();
    String v = line.substring(c + 1); v.trim();
    if (k == "content-length") _len = v.toInt();
    else if (k == "transfer-encoding") { v.toLowerCase(); if (v.indexOf("chunked") >= 0) _chunked = true; }
    else if (k == "content-type") _ctype = v;
    else if (k == "location") _loc = v;
    else if (k == "content-range") _crange = v;
    else if (k == "connection") { v.toLowerCase(); _keepAlive = (v.indexOf("close") < 0); }
  }
  return _status > 0;
}

bool Https::sendRequest(const String &host, const String &path, const char *range) {
  String req;
  req.reserve(320);
  req += "GET "; req += path; req += " HTTP/1.1\r\nHost: "; req += host; req += "\r\n";
  req += "User-Agent: "; req += SC_UA; req += "\r\n";
  req += "Accept: */*\r\nAccept-Encoding: identity\r\n";
  req += "Connection: keep-alive\r\n";
  if (range) { req += "Range: "; req += range; req += "\r\n"; }
  req += "\r\n";
  return _c.write((const uint8_t *)req.c_str(), req.length()) == req.length();
}

bool Https::get(const char *url, const char *range) {
  String host = _host, path;
  uint16_t port = _port;
  if (strstr(url, "://")) {
    if (!parseUrl(url, host, port, path)) return false;
  } else {
    path = url;
  }

  // Server dong ket noi keep-alive khi roi -> thu lai 1 lan tren socket moi.
  for (int attempt = 0; attempt < 2; attempt++) {
    _status = 0; _len = -1; _err = "";
    bool reused = (_open && _host == host && _port == port && _c.connected());
    if (!ensureHost(host, port)) return false;
    if (sendRequest(host, path, range) && readHeaders(reused ? 6000 : NET_IO_TIMEOUT)) return true;
    close();
    _err = "timeout doc header";
    if (!reused) return false;
  }
  return false;
}

int Https::readBody(uint8_t *buf, size_t max) {
  if (_eof || max == 0) return 0;

  if (!_chunked) {
    size_t got = 0;
    while (got < max) {
      if (_rxPos >= _rxLen) {
        int n = fill();
        if (n <= 0) { _eof = true; break; }
      }
      size_t avail = _rxLen - _rxPos;
      size_t take = (max - got < avail) ? (max - got) : avail;
      memcpy(buf + got, _rx + _rxPos, take);
      _rxPos += take;
      got += take;
      if (_len > 0) {
        _len -= take;
        if (_len <= 0) { _eof = true; break; }
      }
    }
    return (int)got;
  }

  size_t got = 0;
  while (got < max) {
    if (_chunkLeft <= 0) {
      String line;
      if (!readLine(line, NET_IO_TIMEOUT)) { _eof = true; break; }
      if (line.length() == 0) continue;
      long sz = strtol(line.c_str(), nullptr, 16);
      if (sz <= 0) {
        while (readLine(line, 2000) && line.length() > 0) {}
        _eof = true;
        break;
      }
      _chunkLeft = sz;
    }
    if (_rxPos >= _rxLen) {
      int n = fill();
      if (n <= 0) { _eof = true; break; }
    }
    size_t avail = _rxLen - _rxPos;
    size_t want = (max - got < avail) ? (max - got) : avail;
    if ((long)want > _chunkLeft) want = (size_t)_chunkLeft;
    memcpy(buf + got, _rx + _rxPos, want);
    _rxPos += want;
    got += want;
    _chunkLeft -= want;
  }
  return (int)got;
}

bool Https::pump(SinkFn sink, void *ctx, size_t chunk) {
  uint8_t *buf = (uint8_t *)ps_malloc(chunk);
  if (!buf) buf = (uint8_t *)malloc(chunk);
  if (!buf) return false;
  bool ok = true;
  int n;
  while (ok && (n = readBody(buf, chunk)) > 0) {
    ok = sink(buf, (size_t)n, ctx);
  }
  if (n < 0) ok = false;
  free(buf);
  return ok;
}

bool Https::bodyString(String &out, size_t cap) {
  out = "";
  out.reserve(cap < 8192 ? cap : 8192);
  uint8_t *buf = (uint8_t *)ps_malloc(2048);
  if (!buf) buf = (uint8_t *)malloc(2048);
  if (!buf) return false;
  int n;
  bool ok = true;
  while ((n = readBody(buf, 2048)) > 0) {
    if (out.length() + n > cap) { ok = false; break; }
    out.concat((const char *)buf, n);
  }
  if (n < 0) ok = false;
  free(buf);
  return ok;
}

// Bo qua phan body con lai: bytes thua se lam hong request ke tiep tren ket noi keep-alive.
void Https::drain() {
  if (!_rx) return;
  uint8_t tmp[64];
  int guard = 0;
  while (readBody(tmp, sizeof(tmp)) > 0) {
    if (++guard > 60000) break;
  }
}

bool Https::bodyLine(String &out, uint32_t timeoutMs) {
  out = "";
  uint32_t t0 = millis();
  uint8_t ch;
  while (millis() - t0 < timeoutMs) {
    int n = readBody(&ch, 1);
    if (n <= 0) return out.length() > 0;
    if (ch == '\n') {
      if (out.endsWith("\r")) out.remove(out.length() - 1);
      return true;
    }
    if (out.length() < 2048) out += (char)ch;
  }
  return out.length() > 0;
}
