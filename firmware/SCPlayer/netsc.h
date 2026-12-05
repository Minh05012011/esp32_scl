// HTTPS client nho gon: GET + doc header + stream body (content-length hoac chunked),
// giu ket noi keep-alive giua cac request cung host (rat quan trong cho HLS).
#pragma once
#include <Arduino.h>
#include <WiFiClientSecure.h>
#include "config.h"

typedef bool (*SinkFn)(const uint8_t *data, size_t len, void *ctx);

class Https {
public:
  Https();
  ~Https();

  bool get(const char *url, const char *range = nullptr);

  int  status() const { return _status; }
  long length() const { return _len; }
  bool chunked() const { return _chunked; }
  const String &contentType() const { return _ctype; }
  const String &location() const { return _loc; }
  const String &contentRange() const { return _crange; }

  int  readBody(uint8_t *buf, size_t max);
  bool pump(SinkFn sink, void *ctx, size_t chunk = 1460);
  bool bodyString(String &out, size_t cap = 65536);
  void drain();
  bool bodyLine(String &out, uint32_t timeoutMs = 5000);

  void close();
  bool connected() { return _c.connected(); }
  const String &host() const { return _host; }
  const String &err() const { return _err; }

private:
  bool  ensureHost(const String &host, uint16_t port);
  bool  sendRequest(const String &host, const String &path, const char *range);
  bool  readHeaders(uint32_t timeoutMs = NET_IO_TIMEOUT);
  int   fill();
  bool  readLine(String &out, uint32_t timeoutMs);
  static bool parseUrl(const char *url, String &host, uint16_t &port, String &path);

  WiFiClientSecure _c;
  String   _host;
  uint16_t _port = 443;
  bool     _open = false;

  int    _status = 0;
  long   _len = -1;
  bool   _chunked = false;
  long   _chunkLeft = 0;
  bool   _eof = false;
  bool   _keepAlive = false;
  String _ctype, _loc, _crange;
  String _err;

  uint8_t *_rx = nullptr;
  size_t   _rxLen = 0, _rxPos = 0;
};
