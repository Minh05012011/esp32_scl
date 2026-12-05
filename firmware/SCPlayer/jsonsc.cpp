#include "jsonsc.h"
#include "config.h"

JsonTok::~JsonTok() { if (_buf) { free(_buf); _buf = nullptr; } }

bool JsonTok::open() {
  _buf = (uint8_t *)ps_malloc(_bufSize);
  if (!_buf) _buf = (uint8_t *)malloc(_bufSize);
  if (!_buf) return false;
  _len = _pos = 0; _eof = false; _pending = -1; _depth = 0; _t = TJ_NONE; _s = "";
  return true;
}

int JsonTok::gc() {
  if (_pos < _len) return _buf[_pos++];
  if (_eof) return -1;
  int n = _h->readBody(_buf, _bufSize);
  if (n <= 0) { _eof = true; return -1; }
  _len = n; _pos = 0;
  return _buf[_pos++];
}

int JsonTok::peek() {
  if (_pending >= 0) return _pending;
  _pending = gc();
  return _pending;
}

bool JsonTok::readString(String &out) {
  out = "";
  out.reserve(64);
  int c, guard = 0;
  while ((c = gc()) >= 0) {
    if (c == '"') return true;
    if (c == '\\') {
      int e = gc();
      if (e < 0) return false;
      switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case '/': out += '/'; break;
        case '\\': out += '\\'; break;
        case '"': out += '"'; break;
        case 'u': {
          // \uXXXX -> UTF-8
          uint32_t cp = 0;
          for (int i = 0; i < 4; i++) {
            int h = gc();
            if (h < 0) return false;
            cp <<= 4;
            if (h >= '0' && h <= '9') cp |= (h - '0');
            else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
          }
          if (out.length() < JSON_STR_MAX) {
            if (cp < 0x80) out += (char)cp;
            else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
            else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
          }
          break;
        }
        default: break;
      }
      continue;
    }
    if (out.length() < JSON_STR_MAX) out += (char)c;
    if (++guard > 65536) return true;
  }
  return false;
}

TokType JsonTok::next() {
  _s = "";
  int c;
  while ((c = peek()) >= 0) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' || c == ':') { _pending = -1; continue; }
    break;
  }
  if (c < 0) { _t = TJ_EOF; return _t; }

  _pending = -1;
  switch (c) {
    case '{': _depth++; _t = TJ_OBJ; return _t;
    case '}': _depth--; _t = TJ_OBJ_END; return _t;
    case '[': _depth++; _t = TJ_ARR; return _t;
    case ']': _depth--; _t = TJ_ARR_END; return _t;
    case '"': {
      if (!readString(_s)) { _t = TJ_ERR; return _t; }
      _t = TJ_STR;
      int n = peek();
      if (n == ':') { _pending = -1; _t = TJ_KEY; }
      else if (n < 0) { _t = TJ_STR; }
      return _t;
    }
    case 't': case 'f': case 'n': {
      char lit[8]; int i = 0; lit[i++] = (char)c;
      while (i < 7) {
        int d = peek();
        if (d < 0 || !isalpha(d)) break;
        _pending = -1; lit[i++] = (char)d;
      }
      lit[i] = 0;
      if (!strcmp(lit, "true")) _t = TJ_TRUE;
      else if (!strcmp(lit, "false")) _t = TJ_FALSE;
      else if (!strcmp(lit, "null")) _t = TJ_NULL;
      else _t = TJ_ERR;
      return _t;
    }
    default: {
      char nb[40]; int i = 0; nb[i++] = (char)c;
      while (i < 39) {
        int d = peek();
        if (d < 0) break;
        if ((d >= '0' && d <= '9') || d == '.' || d == 'e' || d == 'E' || d == '+' || d == '-') {
          _pending = -1; nb[i++] = (char)d;
        } else break;
      }
      nb[i] = 0;
      _s = nb;
      _t = TJ_NUM;
      return _t;
    }
  }
}

void JsonTok::skipValue() {
  if (_t == TJ_KEY) { if (next() != TJ_OBJ && _t == TJ_EOF) return; }
  if (_t == TJ_OBJ || _t == TJ_ARR) {
    int d = _depth;
    while (next() != TJ_EOF) {
      if ((_t == TJ_OBJ_END || _t == TJ_ARR_END) && _depth < d) return;
      if (_t == TJ_ERR) return;
    }
  }
}

bool JsonTok::enterKey(const char *key) {
  while (true) {
    TokType t = next();
    if (t == TJ_EOF || t == TJ_ERR) return false;
    if (t == TJ_OBJ_END || t == TJ_ARR_END) return false;
    if (t == TJ_KEY) {
      if (_s == key) return true;
      skipValue();
    }
  }
}
