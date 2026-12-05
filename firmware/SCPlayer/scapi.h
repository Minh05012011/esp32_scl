// Tang SoundCloud: do client_id, search, resolve, chuan bi slot HLS.
#pragma once
#include <Arduino.h>
#include "config.h"
#include "netsc.h"

struct Track {
  long long id = 0;
  long   dur = 0;
  String title, user, art;
};

struct Slot {
  String   initUrl, segUrl;
  uint16_t nseg = 0;
  uint32_t fetchedAt = 0;
  long     totalMs = 0;
};

extern Https g_api;
extern Https g_cdn;

extern volatile int      g_cidState;
extern volatile int      g_cidProgress;
extern volatile uint32_t g_cidBytes;

String cidGet();
bool   cidLoadNVS();
void   cidSaveNVS(const String &c);
void   cidSet(const String &c);
void   utf8Sanitize(String &s);
bool   cidIsValid(const String &c);
bool   cidRefreshBlocking();
typedef void (*RefreshFn)();
void   scSetRefreshHook(RefreshFn fn);

bool scSearch(const String &q, Track *out, int maxN, int &n, String &err);
bool scResolve(const String &idOrUrl, Track &t, String &err);
bool scRelated(long long id, Track *out, int maxN, int &n, String &err);
bool scCharts(Track *out, int maxN, int &n, String &err);
bool hlsPrepare(int slot, const Track &t, String &err);
void  hlsPrepareAsync(int slot, const Track &t);
bool  hlsReady(int slot);
const String &hlsError();
Slot &slotGet(int i);
bool  slotFresh(int i, uint32_t maxAgeMs);
String hlsSegmentUrl(int slot, int idx);
const String &scLastMp3();
long long scLastMp3Track();
String hlsInitUrl(int slot);
