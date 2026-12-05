"""PC prototype of the ESP32 firmware HTTP contract.

Same routes, same JSON, same rewritten m3u8 as firmware/SCPlayer.
Lets us test the player page in a real browser before flashing.

    python tools/probe_server.py            # http://127.0.0.1:8080
    python tools/probe_server.py 9000
"""
import base64
import json
import os
import re
import sys
import threading
import time
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

UA = ("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
      "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36 Edg/131.0.0.0")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAGE = os.path.join(ROOT, "firmware", "SCPlayer", "page", "index.html")
CID_CACHE = os.path.join(ROOT, ".cid.json")

_lock = threading.Lock()
CID = None
SLOTS = {}          # slot -> dict(init, seg0, nseg, durs, fetched, title)
STAT = {"cid_state": "idle", "cid_progress": 0, "sta": True, "sta_ip": "127.0.0.1"}


def http_get(url, timeout=30, headers=None):
    h = {"User-Agent": UA}
    if headers:
        h.update(headers)
    req = urllib.request.Request(url, headers=h)
    with urllib.request.urlopen(req, timeout=timeout) as f:
        return f.read(), dict(f.headers)


def discover_cid(force=False):
    """Same algorithm the firmware uses: home HTML -> asset list -> scan the last
    bundle for client_id, with early exit."""
    global CID
    if CID and not force:
        return CID
    if not force and os.path.exists(CID_CACHE):
        try:
            j = json.load(open(CID_CACHE))
            if time.time() - j.get("t", 0) < 86400 * 7:
                CID = j["cid"]
                STAT["cid_state"] = "ok"
                return CID
        except Exception:
            pass
    STAT["cid_state"] = "scan"
    STAT["cid_progress"] = 0
    home, _ = http_get("https://soundcloud.com/")
    html = home.decode("utf-8", "replace")
    srcs = re.findall(r'src="(https://a-v2\.sndcdn\.com/assets/[^"]+\.js)"', html)
    for i, src in enumerate(reversed(srcs)):
        STAT["cid_progress"] = int(100 * i / max(1, len(srcs)))
        try:
            js, _ = http_get(src, timeout=60)
        except Exception:
            continue
        m = re.search(rb'client_id\s*[:=]\s*"([A-Za-z0-9]{20,})"', js)
        if m:
            CID = m.group(1).decode()
            json.dump({"cid": CID, "t": time.time()}, open(CID_CACHE, "w"))
            STAT["cid_state"] = "ok"
            STAT["cid_progress"] = 100
            print("client_id:", CID, "from", src.rsplit("/", 1)[-1])
            return CID
    STAT["cid_state"] = "fail"
    raise RuntimeError("client_id not found")


def api(path, **params):
    cid = discover_cid()
    q = urllib.parse.urlencode({**params, "client_id": cid})
    body, _ = http_get("https://api-v2.soundcloud.com" + path + ("&" if "?" in path else "?") + q)
    return json.loads(body.decode("utf-8", "replace"))


def slim(t):
    art = t.get("artwork_url") or (t.get("user") or {}).get("avatar_url") or ""
    # playlists have a different shape; only tracks are handled here
    if t.get("kind") == "playlist" and t.get("tracks"):
        t = t["tracks"][0]
        art = t.get("artwork_url") or art
    return {
        "id": t.get("id"),
        "title": t.get("title") or "?",
        "user": (t.get("user") or {}).get("username") or "?",
        "dur": t.get("duration") or t.get("full_duration") or 0,
        "art": art,
    }


def prepare(slot, track):
    """Resolve a track to a rewritten-HLS slot."""
    tc = [x for x in (track.get("media") or {}).get("transcodings", [])
          if x["format"].get("protocol") == "hls"]
    pick = None
    for want in ("aac_160k", "aac_96k"):
        for x in tc:
            if x.get("preset") == want:
                pick = x
    if pick is None:
        raise RuntimeError("không có stream AAC cho track này")
    cid = discover_cid()
    body, _ = http_get(pick["url"] + "?client_id=" + cid)
    playlist_url = json.loads(body.decode())["url"]
    pl, _ = http_get(playlist_url)
    text = pl.decode("utf-8", "replace")
    init = re.search(r'#EXT-X-MAP:URI="([^"]+)"', text)
    segs, durs, dur = [], [], 0
    for ln in text.splitlines():
        if ln.startswith("#EXTINF:"):
            dur = float(ln[8:].split(",")[0] or 10)
        elif ln and not ln.startswith("#"):
            segs.append(ln)
            durs.append(dur)
    if not init or not segs:
        raise RuntimeError("playlist không hợp lệ")
    with _lock:
        SLOTS[slot] = {"init": init.group(1), "seg0": segs[0], "segs": segs,
                       "durs": durs, "n": len(segs), "t": time.time(),
                       "title": track.get("title")}
    print("slot", slot, track.get("title"), len(segs), "segments")
    return SLOTS[slot]


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "SCProbe/1.0"

    def log_message(self, fmt, *a):
        sys.stderr.write("%s %s\n" % (self.address_string(), fmt % a))

    # ---------- plumbing ----------
    def send_bytes(self, code, body, ctype, extra=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        try:
            self.wfile.write(body)
        except Exception:
            pass

    def send_json(self, obj, code=200):
        self.send_bytes(code, json.dumps(obj, ensure_ascii=False).encode(), "application/json; charset=utf-8")

    def doc(self, path):
        with open(path, "rb") as f:
            return f.read()

    # ---------- routes ----------
    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        path = u.path
        qs = urllib.parse.parse_qs(u.query)
        try:
            if path in ("/", "/index.html"):
                return self.send_bytes(200, self.doc(PAGE), "text/html; charset=utf-8")
            if path == "/api/status":
                return self.send_json({**STAT, "heap": 200000, "psram": 2000000, "slots": len(SLOTS)})
            if path == "/api/clientid":
                if "set" in qs:
                    global CID
                    CID = qs["set"][0]
                    STAT["cid_state"] = "ok"
                    json.dump({"cid": CID, "t": time.time()}, open(CID_CACHE, "w"))
                return self.send_json({"cid": CID or "", "state": STAT["cid_state"]})
            if path == "/api/refresh":
                CID2 = discover_cid(force=True)
                return self.send_json({"ok": True, "cid": CID2})
            if path == "/api/search":
                q = (qs.get("q") or [""])[0]
                if not q:
                    return self.send_json({"tracks": []})
                j = api("/search/tracks", q=q, limit=15, offset=0)
                return self.send_json({"tracks": [slim(t) for t in j.get("collection", [])
                                                 if t.get("kind") == "track"]})
            if path == "/api/charts":
                j = api("/charts", kind="trending", genre="soundcloud:genres:all-music", limit=20)
                tr = [slim(x["track"]) for x in j.get("collection", []) if x.get("track")]
                return self.send_json({"tracks": tr})
            if path == "/api/related":
                tid = qs.get("id", ["0"])[0]
                j = api("/tracks/" + tid + "/related", limit=12)
                tr = [slim(t) for t in j.get("collection", []) if t.get("kind") == "track"]
                return self.send_json({"tracks": tr})
            if path == "/api/resolve":
                if "url" in qs:
                    t = api("/resolve", url=qs["url"][0])
                else:
                    t = api("/tracks/" + qs.get("id", ["0"])[0])
                if t.get("kind") == "track" and not (t.get("media") or {}).get("transcodings"):
                    t = api("/tracks/" + str(t["id"]))
                prepare(0, t)
                s = slim(t)
                s["hls"] = "/hls/0/dl.m3u8"
                return self.send_json(s)
            if path.startswith("/hls/"):
                return self.hls(path)
            if path == "/img":
                raw = qs.get("u", [""])[0]
                url = base64.urlsafe_b64decode(raw + "=" * (-len(raw) % 4)).decode()
                body, hdr = http_get(url, timeout=20)
                return self.send_bytes(200, body, hdr.get("Content-Type", "image/jpeg"))
            return self.send_json({"error": "not found"}, 404)
        except Exception as e:
            return self.send_json({"error": str(e)}, 500)

    def hls(self, path):
        parts = path.strip("/").split("/")            # hls / slot / file
        slot = int(parts[1]) if len(parts) > 1 and parts[1].isdigit() else 0
        name = parts[2] if len(parts) > 2 else ""
        with _lock:
            s = SLOTS.get(slot)
        if not s:
            return self.send_json({"error": "slot rỗng"}, 404)
        if name == "dl.m3u8":
            out = ["#EXTM3U", "#EXT-X-VERSION:7", "#EXT-X-TARGETDURATION:10",
                   "#EXT-X-MEDIA-SEQUENCE:0", "#EXT-X-PLAYLIST-TYPE:VOD",
                   '#EXT-X-MAP:URI="init.mp4"']
            for i, d in enumerate(s["durs"]):
                out.append("#EXTINF:%.3f," % d)
                out.append("data%03d.m4s" % i)
            out.append("#EXT-X-ENDLIST")
            return self.send_bytes(200, ("\n".join(out) + "\n").encode(),
                                   "application/vnd.apple.mpegurl")
        idx = int(re.search(r"(\d+)", name).group(1)) if re.search(r"\d", name) else 0
        url = s["init"] if name == "init.mp4" else s["segs"][idx]
        body, hdr = http_get(url, timeout=60)
        self.send_response(200)
        self.send_header("Content-Type", hdr.get("Content-Type", "audio/mp4"))
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        self.wfile.write(body)


def main():
    for s in (sys.stdout, sys.stderr):
        try: s.reconfigure(encoding="utf-8", errors="replace")
        except Exception: pass
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8080
    threading.Thread(target=lambda: discover_cid(), daemon=True).start()
    srv = ThreadingHTTPServer(("127.0.0.1", port), H)
    print(f"probe server on http://127.0.0.1:{port}  (page: {PAGE})")
    srv.serve_forever()


if __name__ == "__main__":
    main()
