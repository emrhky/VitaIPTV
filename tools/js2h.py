#!/usr/bin/env python3
"""src/js/browser.js -> src/js/browser_js.h (the text as C bytes; comments and indents left out).
   python3 tools/js2h.py            writes it        python3 tools/js2h.py --check    exit 1 when it is not up to date"""
import os, re, sys
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = open(f"{R}/src/js/browser.js", encoding="utf-8").read()
src = re.sub(r"^[ \t]*/\*(?:(?!\*/).)*\*/[ \t]*\n", "", src, flags=re.S | re.M)       # (whole-line comments only)
src = "\n".join(l.strip() for l in src.split("\n") if l.strip()) + "\n"
b = src.encode("utf-8")
out = ["/* made by tools/js2h.py from src/js/browser.js: change that one, not this */",
       f"#define BROWSER_JS_LEN {len(b)}", "static const unsigned char BROWSER_JS[] = {"]
b0 = b + b"\0"
out += [",".join(str(x) for x in b0[i:i + 40]) + "," for i in range(0, len(b0), 40)]
out = "\n".join(out) + "\n};\n"
p = f"{R}/src/js/browser_js.h"
if "--check" in sys.argv:
    ok = os.path.exists(p) and open(p).read() == out
    print("browser_js.h is up to date" if ok else "browser_js.h is old: run python3 tools/js2h.py")
    sys.exit(0 if ok else 1)
open(p, "w").write(out)
print(f"{len(b)} bytes")
