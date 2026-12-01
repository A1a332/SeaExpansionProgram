# -*- coding: utf-8 -*-
"""按 11-14 验证成功的 CreateDLCContainer 流程重打 SEP 容器。

与 gen_iostore_sepfg.py 的区别：
  - 旧脚本：CreateGlobalContainer + cmd 里 Output=（11:33 崩版用的，怀疑此路径有问题）
  - 本脚本：CreateDLCContainer=SEP.uplugin + -Commands（11-14 成功路径）
资产直接取 11:05 cook 的 loose 文件，不重 cook。
"""
import os, subprocess, sys

UPROJECT = r"F:/Workbuddy/SMLDev/SMLStarterProject/FactoryGame.uproject"
UPLUGIN  = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/SEP.uplugin"
PAKTOOL  = r"E:/Unreal Engine - CSS/Engine/Binaries/Win64/UnrealPak.exe"
COOKED   = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/Saved/Cooked/Windows"
CONTENT  = COOKED + "/FactoryGame/Mods/SEP/Content"
META     = COOKED + "/FactoryGame/Mods/SEP/Metadata"
CRYPTO   = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/Saved/Cooked/WindowsServer/FactoryGame/Mods/SEP/Metadata/Crypto.json"
FAKEBASE = r"F:/Workbuddy/SMLDev/SMLStarterProject/Releases/SMLNonExistentBasedOnReleaseVersion/Windows"
STAGE    = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/_stage_dlc_1126"
MOUNT    = "../../../FactoryGame/Mods/SEP/Content"

os.makedirs(STAGE, exist_ok=True)

# 复用 11:33 那版验证过的资产清单（44 资产 + 4 shader 库），它来自旧 utoc -List
with open(r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/_stage_utoc/ResponseFile_SEPFactoryGame.txt",
          encoding="utf-8") as fh:
    lines = [ln.strip() for ln in fh if ln.strip()]

# 校验所有源文件存在
missing = []
for ln in lines:
    p = ln.split('"')[1]
    if not os.path.isfile(p):
        missing.append(p)
if missing:
    print("!! MISSING %d:" % len(missing))
    for m in missing[:10]:
        print("  ", m)
    sys.exit(1)

resp = STAGE + "/PakListIoStore.txt"
with open(resp, "w", encoding="utf-8", newline="\n") as fh:
    fh.write("\n".join(lines) + "\n")

# IoStoreCommands：11-14 成功格式（-Output=... 在 cmd 文件里，不是 -CreateGlobalContainer）
cmdfile = STAGE + "/IoStoreCommands.txt"
with open(cmdfile, "w", encoding="utf-8", newline="\n") as fh:
    fh.write('-Output="%s/SEPFactoryGame-Windows.utoc" -ContainerName=SEPFactoryGame-Windows -ResponseFile="%s"\n'
             % (STAGE, resp))

args = [
    PAKTOOL, UPROJECT,
    "-CreateDLCContainer=" + UPLUGIN,
    "-PackageStoreManifest=" + META + "/packagestore.manifest",
    "-CookedDirectory=" + COOKED,
    "-Commands=" + cmdfile,
    "-ScriptObjects=" + META + "/scriptobjects.bin",
    "-BasedOnReleaseVersionPath=" + FAKEBASE,
    "-compressionformat=Oodle",
    "-nopak",
]
# ★2026-11-30 16:5x 本次只 cook 了 Windows（清缓存全量重烤），WindowsServer 的
#   Metadata/Crypto.json 不存在 ⇒ UnrealPak 直接 Error 退出。cook 没生成 Crypto.json
#   就说明该平台**未启用加密**，此时不能传 -cryptokeys（传了必失败），按存在性动态加。
if os.path.isfile(CRYPTO):
    args.append("-cryptokeys=" + CRYPTO)
else:
    print("[repack] no Crypto.json -> cook 未加密，跳过 -cryptokeys")
print("CMD:", " ".join(args))
with open(STAGE + "/pack.log", "w", encoding="utf-8") as log:
    rc = subprocess.call(args, stdout=log, stderr=subprocess.STDOUT)
print("PACK_EXIT=", rc)
print(open(STAGE + "/pack.log", encoding="utf-8", errors="ignore").read()[-1500:])
if rc == 0:
    for f in ("SEPFactoryGame-Windows.utoc", "SEPFactoryGame-Windows.ucas"):
        p = STAGE + "/" + f
        print(f, os.path.getsize(p) if os.path.exists(p) else "MISSING")
sys.exit(rc)
