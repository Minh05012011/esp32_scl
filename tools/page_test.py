"""Test trang player trong Edge headless: tieng Viet, bam lien tuc khong chong nhac, tab.

    python tools/page_test.py [base_url] [tu_khoa]
"""
import json
import sys
import time

sys.path.insert(0, __file__.rsplit("\\", 1)[0])
from cdp import CDP

BASE = sys.argv[1] if len(sys.argv) > 1 else "http://127.0.0.1:8080"
QUERY = sys.argv[2] if len(sys.argv) > 2 else "sơn tùng"
MODE = sys.argv[3] if len(sys.argv) > 3 else "auto"

c = CDP(9222)
c.navigate(BASE + "/", wait=1.5)
for _ in range(40):
    if c.evaluate("document.readyState") == "complete":
        break
    time.sleep(0.4)

if MODE == "mse":
    c.evaluate("HTMLMediaElement.prototype.canPlayType = function(){return ''}; 1")
    print("(gia lap Android: ep dung MediaSource)")

# đếm số thẻ Audio được tạo: 1 = không chồng nhạc
c.evaluate("""(() => {
  window.__ac = 0;
  const Orig = window.Audio;
  window.Audio = function (...a) { window.__ac++; return new Orig(...a); };
  window.__errs = [];
  window.addEventListener('error', e => window.__errs.push(String(e.message || e)));
  return 1;
})()""")

# --- tìm kiếm tiếng Việt ---
c.evaluate("""(() => {
  document.getElementById('q').value = %s;
  document.getElementById('sf').dispatchEvent(new Event('submit'));
  return 1;
})()""" % json.dumps(QUERY))
for _ in range(80):
    time.sleep(0.5)
    if c.evaluate("(typeof S!=='undefined' && S.list.length) || 0"):
        break
titles = json.loads(c.evaluate("JSON.stringify(S.list.slice(0,4).map(t=>[t.title,t.user]))") or "[]")
print("tim kiem:", QUERY, "->", len(titles), "bai")
for t in titles:
    print("   ", t)

# --- bấm phát 4 lần liên tiếp (test chồng nhạc) ---
c.evaluate("""(() => {
  const rows = [...document.querySelectorAll('.row')];
  const n = Math.min(4, rows.length);
  for (let i = 0; i < n; i++) rows[i].click();     // bam cang nhanh cang tot
  return n;
})()""", user_gesture=True)
print("da bam 4 lan lien tiep, doi 12s ...")
best = 0.0
st = {}
for i in range(14):
    time.sleep(1)
    st = json.loads(c.evaluate("""JSON.stringify({
      gen: S.gen, ac: window.__ac, engine: S.engine,
      t: S.audio ? +S.audio.currentTime.toFixed(2) : -1,
      paused: S.audio ? S.audio.paused : null,
      cur: S.cur ? S.cur.id : null, idx: S.i,
      segs: S.segs.length, nextSeg: S.nextSeg,
      err: S.audio && S.audio.error ? S.audio.error.code : 0
    })"""))
    best = max(best, st["t"])
    if i % 3 == 0:
        print("  ", st)

# --- tab Khám phá ---
c.evaluate("document.querySelector('[data-tab=charts]').click(); 1")
for _ in range(40):
    time.sleep(0.5)
    if c.evaluate("(typeof S!=='undefined' && S.tab==='charts' && S.list.length) || 0"):
        break
charts = c.evaluate("S.list.length")
print("tab Khanh pha:", charts, "bai")

# --- Yêu thích ---
c.evaluate("document.querySelector('[data-tab=fav]').click(); 1")
time.sleep(0.6)
print("tab Yeu thich:", c.evaluate("S.list.length"), "bai")

print("toast cuoi:", c.evaluate("document.getElementById('toast').textContent"))
print("loi JS:", c.evaluate("JSON.stringify(window.__errs || [])"))
ok_overlap = st.get("ac", 99) <= 1 and st.get("gen", 0) >= 4
print("\nKET QUA:",
      "PASS" if best > 1 else "FAIL",
      "| nghe duoc:", round(best, 1), "s",
      "| so Audio tao:", st.get("ac"),
      "| gen:", st.get("gen"),
      "| chong nhac:", "KHONG" if ok_overlap else "CO")
c.close()
