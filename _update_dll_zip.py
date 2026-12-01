# -*- coding: utf-8 -*-
"""把分发包 zip 里的 SEP Shipping dll / pdb 替换成本地刚编译出来的版本。

用法： python _update_dll_zip.py
（只动 Binaries/Win64 下这两个条目，容器三件套/其它条目原样保留）
"""
import os, shutil, zipfile

ZIP   = r"F:/Workbuddy/SMLDev/SMLStarterProject/Saved/ArchivedPlugins/SEP/SEP-Windows.zip"
BIN   = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/Binaries/Win64"
PAIRS = [
    ("Binaries/Win64/FactoryGameSteam-SEP-Win64-Shipping.dll",
     os.path.join(BIN, "FactoryGameSteam-SEP-Win64-Shipping.dll")),
    ("Binaries/Win64/FactoryGameSteam-SEP-Win64-Shipping.pdb",
     os.path.join(BIN, "FactoryGameSteam-SEP-Win64-Shipping.pdb")),
]
DROP = {n for n, _ in PAIRS}

for n, src in PAIRS:
    if not os.path.isfile(src):
        raise SystemExit("missing src: " + src)

tmp = ZIP + ".tmp"
with zipfile.ZipFile(ZIP, "r") as zin, zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as zout:
    for item in zin.infolist():
        if item.filename in DROP:
            continue
        zout.writestr(item, zin.read(item.filename))
    for name, src in PAIRS:
        zout.write(src, name)
shutil.move(tmp, ZIP)

import hashlib
def md5(p):
    h = hashlib.md5()
    with open(p, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()

with zipfile.ZipFile(ZIP) as z:
    print("条目数:", len(z.namelist()))
    for i in z.infolist():
        print("  %-58s %10d" % (i.filename, i.file_size))
    inzip = hashlib.md5(z.read(PAIRS[0][0])).hexdigest()
print("zip 内 dll md5 :", inzip)
print("本地 dll md5   :", md5(PAIRS[0][1]))
print("一致" if inzip == md5(PAIRS[0][1]) else "★不一致★")
