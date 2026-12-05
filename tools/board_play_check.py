"""Kiem tra tren board that: bam 1 bai, doi du lau, xem dong ho audio co chay khong.

    python tools/board_play_check.py [base_url] [giay_cho]
"""
import json
import sys
import time

sys.path.insert(0, __file__.rsplit("\\", 1)[0])
from cdp import CDP

BASE = sys.argv[1] if len(sys.argv) > 1 else "http://192.168.1.18"
WAIT = int(sys.argv[2]) if len(sys.argv) > 2 else 45

c = CDP(9222)
c.navigate(BASE + "/", wait=2)
for _ in range(40):
    if c.evaluate("document.readyState") == "complete":
        break
    time.sleep(0.4)

c.evaluate("document.querySelector('[data-tab=charts]').click(); 1")
for _ in range(60):
    time.sleep(1)
    n = c.evaluate("(typeof S!=='undefined' && S.list.length) || 0")
    if n:
        break
print("charts:", n, "bai")

print("bam 3 lan that nhanh vao 3 bai khac nhau ...")
c.evaluate("""(() => {
  const r = [...document.querySelectorAll('.row')];
  r[0].click(); r[1].click(); r[2].click();
  return 3;
})()""", user_gesture=True)

st = {}
for i in range(WAIT):
    time.sleep(1)
    st = json.loads(c.evaluate("""JSON.stringify({
      gen:S.gen, engine:S.engine, ac:(window.__ac||0),
      t:S.audio?+S.audio.currentTime.toFixed(2):-1,
      paused:S.audio?S.audio.paused:null, segs:S.segs.length,
      nextSeg:S.nextSeg, err:S.audio&&S.audio.error?S.audio.error.code:0,
      title:S.cur?S.cur.title.slice(0,32):null})"""))
    if i % 5 == 0:
        print(f"  {i:2d}s t={st['t']} engine={st['engine']} seg={st['nextSeg']}/{st['segs']}")
    if st["t"] > 2:
        break

c.evaluate("S.audio && S.audio.pause(); 1")
c.navigate("about:blank", wait=0.5)
print("\nKET QUA:", "PASS" if st.get("t", 0) > 1 else "CHUA_PHAT",
      "| bai:", st.get("title"), "| t =", st.get("t"), "| engine:", st.get("engine"))
c.close()
