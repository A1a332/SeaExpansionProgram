# -*- coding: utf-8 -*-
"""把分发包 zip 里的 SEPFactoryGame 三件套替换成新版（Lit 海面材质）。"""
import os, shutil, zipfile

ZIP = r"F:/Workbuddy/SMLDev/SMLStarterProject/Saved/ArchivedPlugins/SEP/SEP-Windows.zip"
NEW = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/_deploy_new"
PREFIX = "Content/Paks/Windows/"
FILES = ["SEPFactoryGame-Windows.pak",
         "SEPFactoryGame-Windows.ucas",
         "SEPFactoryGame-Windows.utoc"]
DROP = {PREFIX + f for f in FILES}

tmp = ZIP + ".tmp"
with zipfile.ZipFile(ZIP, "r") as zin, zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as zout:
    for item in zin.infolist():
        if item.filename in DROP:
            continue
        zout.writestr(item, zin.read(item.filename))
    for f in FILES:
        src = os.path.join(NEW, f)
        if not os.path.isfile(src):
            raise SystemExit("missing: " + src)
        zout.write(src, PREFIX + f)

shutil.move(tmp, ZIP)

with zipfile.ZipFile(ZIP) as z:
    print("条目数:", len(z.namelist()))
    for n in z.namelist():
        if "Paks" in n:
            print("  %-55s %d" % (n, z.getinfo(n).file_size))
