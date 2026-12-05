"""Sinh firmware/SCPlayer/webpage.h tu page/index.html.

Nhung ca hai dang:
  - PAGE_GZ  : gzip (~10KB) -> gui cho trinh duyet, tiet kiem ~3 lan bang thong
  - PAGE_HTML: ban goc, de phong client khong gui Accept-Encoding: gzip

    python tools/gen_page.py
"""
import gzip
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "firmware", "SCPlayer", "page", "index.html")
DST = os.path.join(ROOT, "firmware", "SCPlayer", "webpage.h")

html = open(SRC, "r", encoding="utf-8").read()
if ")SCPAGE" in html:
    raise SystemExit("index.html chua chuoi ket thuc raw literal )SCPAGE")
raw = html.encode("utf-8")
gz = gzip.compress(raw, 9)

out = []
out.append("// AUTO-GENERATED tu firmware/SCPlayer/page/index.html - dung sua tay.")
out.append("// Chay: python tools/gen_page.py")
out.append("#pragma once")
out.append("#include <Arduino.h>")
out.append("")
out.append("// %d bytes HTML, gzip con %d bytes (%.0f%%)"
           % (len(raw), len(gz), 100.0 * len(gz) / len(raw)))
out.append("static const uint8_t PAGE_GZ[] PROGMEM = {")
for i in range(0, len(gz), 24):
    out.append("  " + ",".join("0x%02x" % b for b in gz[i:i + 24]) + ",")
out.append("};")
out.append("static const unsigned int PAGE_GZ_LEN = %d;" % len(gz))
out.append("")
out.append("static const char PAGE_HTML[] PROGMEM = R\"SCPAGE(" + html + ")SCPAGE\";")
out.append("")

open(DST, "w", encoding="utf-8", newline="\n").write("\n".join(out))
print("webpage.h: %d bytes html -> %d gzip -> file %d bytes"
      % (len(raw), len(gz), os.path.getsize(DST)))
