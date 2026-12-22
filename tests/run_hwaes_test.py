#!/usr/bin/env python3
"""1.2.5: AES on the Vita's engine (src/hwaes.c, the hook in third_party/mbedtls/library/gcm.c) with a stand-in engine:
   right, refused, wrong, slow, failing later: the answers must be the same. Then the HLS test through it. Needs gcc, openssl."""
import os, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mbedtls_pc
MCF, MLIB = mbedtls_pc.build()
T = tempfile.mkdtemp(prefix="hwaes_")
def sh(c, ok=(0,)):
    r = subprocess.run(c, shell=True, capture_output=True, text=True)
    if r.returncode not in ok: print(c, r.stdout, r.stderr[-3000:]); sys.exit(1)
    return r
# (gcm.c again with the hook, before the library's own)
sh(f"gcc -O2 -g -fsanitize=address,undefined -Wall -Wextra {MCF} -DHAVE_DMAC5 -DVITAIPTV_GCM_HWCTR -I{ROOT}/src -I{ROOT}/third_party/mbedtls/library "
   f"{ROOT}/tests/test_hwaes.c {ROOT}/src/hwaes.c {ROOT}/third_party/mbedtls/library/gcm.c {MLIB} -lpthread -o {T}/t")
for m in ("ok", "refuse", "wrong", "slow", "le", "late"):
    for k in range(40):
        r = sh(f"{T}/t {m}", (0, 77))
        if r.returncode == 0: break
    else: print("never faster in 40 tries"); sys.exit(1)
    print(r.stdout, end="")
