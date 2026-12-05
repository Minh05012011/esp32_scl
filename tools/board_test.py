"""Tim board tren LAN va test tron goi: status -> search -> resolve -> m3u8 -> segment.

    python tools/board_test.py            # tu tim IP
    python tools/board_test.py 192.168.1.18
"""
import concurrent.futures
import json
import socket
import sys
import time
import urllib.error
import urllib.request


def lan_base():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.connect(("8.8.8.8", 80))
    ip = s.getsockname()[0]
    s.close()
    return ".".join(ip.split(".")[:3])


def find_board():
    base = lan_base()

    def probe(n):
        host = f"{base}.{n}"
        try:
            with urllib.request.urlopen(f"http://{host}/api/status", timeout=2) as r:
                if '"ap_ip"' in r.read(400).decode("utf-8", "replace"):
                    return host
        except Exception:
            return None

    with concurrent.futures.ThreadPoolExecutor(max_workers=128) as ex:
        for hit in ex.map(probe, range(1, 255)):
            if hit:
                return hit
    return None


def get(base, path, timeout=120):
    try:
        with urllib.request.urlopen(base + path, timeout=timeout) as r:
            return r.status, r.read(), dict(r.headers)
    except urllib.error.HTTPError as e:
        return e.code, e.read(), {}
    except Exception as e:
        return -1, str(e).encode(), {}


def main():
    base = "http://" + sys.argv[1] if len(sys.argv) > 1 else None
    if not base:
        host = find_board()
        if not host:
            print("khong tim thay board tren LAN")
            return 1
        base = "http://" + host
    print("board:", base)

    st, b, _ = get(base, "/api/status")
    print("status:", st, b[:300].decode("utf-8", "replace"))
    if st != 200:
        return 1

    t0 = time.time()
    st, b, _ = get(base, "/api/search?q=daft%20punk")
    print(f"search: {st} {time.time()-t0:.1f}s {len(b)}b")
    if st != 200:
        print(b[:300].decode("utf-8", "replace"))
        return 1
    tracks = json.loads(b).get("tracks", [])
    print(f"  {len(tracks)} tracks, first: {tracks[0]['title'][:40] if tracks else '-'}")
    if not tracks:
        return 1

    tid = tracks[0]["id"]
    t0 = time.time()
    st, b, _ = get(base, f"/api/resolve?id={tid}")
    print(f"resolve: {st} {time.time()-t0:.1f}s {b[:200].decode('utf-8','replace')}")
    if st != 200:
        return 1

    st, b, _ = get(base, "/hls/0/dl.m3u8")
    txt = b.decode("utf-8", "replace")
    print(f"m3u8: {st}, {txt.count(chr(10))} lines")
    print("  " + "\n  ".join(txt.split("\n")[:6]))

    ok = True
    for name in ("init.mp4", "data000.m4s", "data005.m4s", "data999.m4s"):
        t0 = time.time()
        st, b, h = get(base, "/hls/0/" + name)
        kb = len(b) / 1024
        print(f"  {name:14} {st} {kb:7.1f}K {time.time()-t0:5.1f}s "
              f"{h.get('Content-Type','')} {b[:4].hex()}")
        if name.startswith("data9") and st != 404:
            print("    !! gui so sai phai tra 404")
            ok = False
    print("KET QUA:", "PASS" if ok else "FAIL")
    return 0


if __name__ == "__main__":
    sys.exit(main())
