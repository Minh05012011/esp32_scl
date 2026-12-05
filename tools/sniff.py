"""Sniff what the real SoundCloud player does, from a real (headless) Edge.

Run:  python tools/sniff.py [track_url]
Needs headless Edge already listening on :9222 (see tools/run_edge_probe.ps1).
"""
import json
import sys
import time

sys.path.insert(0, __file__.rsplit("\\", 1)[0])
from cdp import CDP

TRACK = sys.argv[1] if len(sys.argv) > 1 else "https://soundcloud.com/forss/flickermood"

JS_RES = """
JSON.stringify(performance.getEntriesByType('resource')
  .map(e => e.name)
  .filter(u => u.includes('api-v2.soundcloud.com') || u.includes('sndcdn.com')
            || u.includes('media-streaming') || u.includes('cf-media') || u.includes('.m3u8')))
"""

JS_CLICK = """
(async () => {
  const b = document.querySelector('.playControl, button[title="Play"], .sc-button-play');
  if (!b) return 'no play button';
  b.click();
  return 'clicked';
})()
"""

c = CDP(9222)
print("target:", c.target.get("url"))

c.navigate(TRACK, wait=2)
for _ in range(30):
    rs = c.evaluate("document.readyState")
    if rs == "complete":
        break
    time.sleep(1)
time.sleep(6)

urls = json.loads(c.evaluate(JS_RES) or "[]")
print(f"\n=== {len(urls)} resource URL(s) after load ===")
for u in urls:
    print(" -", u[:160])

print("\n=== click play ===")
try:
    print(c.evaluate(JS_CLICK, user_gesture=True))
except Exception as e:
    print("click failed:", e)
time.sleep(10)

urls2 = json.loads(c.evaluate(JS_RES) or "[]")
new = [u for u in urls2 if u not in urls]
print(f"\n=== {len(new)} NEW url(s) after play ===")
for u in new:
    print(" -", u[:200])

# key facts for the firmware
info = c.evaluate("""
(async () => {
  const out = {};
  const api = performance.getEntriesByType('resource').map(e=>e.name)
    .filter(u=>u.includes('api-v2.soundcloud.com') && u.includes('client_id='));
  out.client_ids = [...new Set(api.map(u=>new URL(u).searchParams.get('client_id')))];
  out.app_versions = [...new Set(api.map(u=>new URL(u).searchParams.get('app_version')))].slice(0,3);
  out.origin = location.origin;
  const pl = performance.getEntriesByType('resource').map(e=>e.name).filter(u=>u.includes('.m3u8'));
  out.playlists = pl.slice(0,3);
  if (pl.length) {
    try {
      const r = await fetch(pl[0], {mode:'cors'});
      out.cors_fetch = r.status + ' ' + (r.headers.get('content-type')||'');
      const t = await r.text();
      out.playlist_head = t.split('\\n').slice(0,10).join('\\n');
      out.encrypted = t.includes('#EXT-X-KEY');
      out.segments = t.split('\\n').filter(l=>l && !l.startsWith('#')).length;
    } catch(e) { out.cors_fetch = 'ERR ' + e.message; }
  }
  const a = document.querySelector('audio, .playbackSoundCheck, .sc-media') ;
  out.audio_tag = !!document.querySelector('audio');
  out.hasMSE = typeof MediaSource !== 'undefined';
  out.mse_types = (() => { try { return MediaSource.isTypeSupported('audio/mp4; codecs="mp4a.40.2"'); } catch(e){ return 'err'; } })();
  out.native_hls = (() => { const el=document.createElement('audio'); return el.canPlayType('application/vnd.apple.mpegurl'); })();
  return JSON.stringify(out, null, 1);
})()
""", await_promise=True)
print("\n=== facts ===")
print(info)
c.close()
