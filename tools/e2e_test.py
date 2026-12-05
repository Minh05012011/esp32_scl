"""End-to-end browser test of the player page against tools/probe_server.py.

Drives headless Edge through CDP, plays one track and checks the audio clock
really advances (segments decode). Modes:
    python tools/e2e_test.py [query] [base_url] [auto|native|mse]
"""
import json
import sys
import time

sys.path.insert(0, __file__.rsplit("\\", 1)[0])
from cdp import CDP

QUERY = sys.argv[1] if len(sys.argv) > 1 else "daft punk"
BASE = sys.argv[2] if len(sys.argv) > 2 else "http://127.0.0.1:8080"
MODE = sys.argv[3] if len(sys.argv) > 3 else "auto"


def a(o):  # ascii-safe print
    print(json.dumps(o, ensure_ascii=True))


c = CDP(9222)
c.navigate(BASE + "/", wait=1.5)
for _ in range(40):
    if c.evaluate("document.readyState") == "complete":
        break
    time.sleep(0.5)
print("page:", c.evaluate("location.href"), "mode:", MODE)

if MODE == "mse":
    c.evaluate("HTMLMediaElement.prototype.canPlayType=function(){return ''}; 'mse forced'")
c.evaluate("window.__errs=[];window.addEventListener('error',e=>window.__errs.push(String(e.message||e)))")

c.evaluate("""(() => { document.getElementById('q').value = %s;
  document.getElementById('sf').dispatchEvent(new Event('submit')); return 1; })()"""
           % json.dumps(QUERY))
for _ in range(60):
    time.sleep(0.5)
    if c.evaluate("(typeof S!=='undefined'&&S.queue.length)||0"):
        break
print("results:", c.evaluate("S.queue.length"))
a(json.loads(c.evaluate("JSON.stringify(S.queue.slice(0,3).map(t=>[t.id,t.title,t.user,t.dur]))")))

print("play:", c.evaluate("S.idx=-1; playAt(0); 'started'", user_gesture=True))
best = 0.0
s = {}
for i in range(25):
    time.sleep(1)
    s = json.loads(c.evaluate("""JSON.stringify({engine:S.engine,
      t:S.audio?+S.audio.currentTime.toFixed(2):-1, paused:S.audio?S.audio.paused:null,
      rs:S.audio?S.audio.readyState:null, dur:S.audio?+(S.audio.duration||0).toFixed(1):null,
      segIdx:S.segIdx, segs:S.segs.length,
      ahead:(()=>{try{return +bufferedAhead().toFixed(1)}catch(e){return -1}})(),
      err:S.audio&&S.audio.error?S.audio.error.code:0,
      notice:document.getElementById('notice').textContent})"""))
    a(s)
    best = max(best, s["t"])
    if s["t"] > 8:
        break

print("js errors:", c.evaluate("JSON.stringify(window.__errs||[])"))
print("VERDICT:", "PASS" if best > 1.5 else "FAIL", "| engine:", s.get("engine"), "| max t:", best)
c.close()
