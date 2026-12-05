// JSON tokenizer doc truc tiep tu stream HTTPS, khong giu ca response trong RAM.
#pragma once
#include <Arduino.h>
#include "netsc.h"

enum TokType : int {
  TJ_NONE = 0, TJ_OBJ, TJ_ARR, TJ_KEY, TJ_STR, TJ_NUM,
  TJ_TRUE, TJ_FALSE, TJ_NULL, TJ_OBJ_END, TJ_ARR_END, TJ_EOF, TJ_ERR
};

class JsonTok {
public:
  JsonTok(Https *h, size_t bufSize = 1024) : _h(h), _bufSize(bufSize) {}
  ~JsonTok();

  bool    open();
  TokType next();
  TokType cur() const { return _t; }
  const String &str() const { return _s; }
  long    num() const { return _s.toInt(); }
  int     depth() const { return _depth; }
  bool    ok() const { return _t != TJ_ERR; }

  void skipValue();
  bool enterKey(const char *key);
  bool matches(const char *s) const { return _s == s; }

private:
  int  gc();
  int  peek();
  bool readString(String &out);
  void pushDepth();

  Https  *_h;
  uint8_t *_buf = nullptr;
  size_t  _bufSize, _len = 0, _pos = 0;
  bool    _eof = false;
  TokType _t = TJ_NONE;
  int     _depth = 0;
  String  _s;
  int     _pending = -1;
};
