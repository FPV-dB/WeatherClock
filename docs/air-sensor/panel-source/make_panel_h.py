import gzip, sys
src, dst = sys.argv[1], sys.argv[2]
data = gzip.compress(open(src, 'rb').read(), 9, mtime=0)
out = ["// Generated from panel.html (gzip). Edit panel.html, then run make_panel_h.py",
       "#pragma once", "#include <Arduino.h>",
       f"const size_t PANEL_GZ_LEN = {len(data)};", "const uint8_t PANEL_GZ[] PROGMEM = {"]
for i in range(0, len(data), 20):
    out.append("  " + ",".join(f"0x{b:02x}" for b in data[i:i + 20]) + ",")
out.append("};")
open(dst, 'w').write("\n".join(out) + "\n")
print(len(data), "bytes gz")
