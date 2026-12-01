# -*- coding: utf-8 -*-
"""重建 SEPFactoryGame 的 IoStore 容器（SEPFactoryGame-Windows.utoc / .ucas）。

原理（照抄已验证可用的 SEPWeather 路线）：
  UnrealPak.exe -CreateGlobalContainer=<out.utoc> -Commands=<cmdfile>
                  -CookedDirectory=<.../Saved/Cooked/Windows>
                  -PackageStoreManifest=<.../Metadata/packagestore.manifest>
                  -ScriptObjects=<.../Metadata/scriptobjects.bin>

  cmd 文件内容：Output=<utoc> ContainerName=<name> ResponseFile=<响应文件>
  响应文件每行："<绝对路径>" "<mount>/<容器内相对路径>" [-compress]
  IoStore 只需列 .uasset/.umap，uexp/ubulk 自动带上。

资产清单来源：旧 utoc 的 -List 结果（保证与线上一致）+ 新增 T_SeaIcon（修图标加载失败）。
不包含 SEPWeather / SEP_CycleMPC 的资产（那两个容器已有，重复会撞车）。
"""
import os, re, subprocess, sys

PAKTOOL = r"E:/Unreal Engine - CSS/Engine/Binaries/Win64/UnrealPak.exe"
LOCAL_PAKS = r"C:/Users/Administrator/AppData/Local/FactoryGame/Mods/SEP/Content/Paks/Windows"
OLD_UTOC = LOCAL_PAKS + "/SEPFactoryGame-Windows.utoc"

COOKED = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/Saved/Cooked/Windows"
CONTENT = COOKED + "/FactoryGame/Mods/SEP/Content"
META = COOKED + "/FactoryGame/Mods/SEP/Metadata"
MOUNT = "../../../FactoryGame/Mods/SEP/Content"

OUTDIR = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/_stage_utoc"
OUT_UTOC = OUTDIR + "/SEPFactoryGame-Windows.utoc"
CONTAINER = "SEPFactoryGame-Windows"

# 新增资产（旧容器里没有，但运行时要加载）
EXTRA = ["UI/T_SeaIcon.uasset"]

# 排除：由其他容器提供的资产
SKIP_PREFIX = (
    "Collections/SEP_CycleMPC",
    "Materials/M_SEP_MoonPhase",
    "Materials/M_SEP_LightningPP",
    "Materials/M_SEP_RainfallPP",
    "Materials/M_SEP_SnowfallPP",
    "Materials/M_SEP_Starfield",
)


def list_old_assets():
    """用 UnrealPak -List 读旧 utoc，取 .uasset/.umap 相对 mount 的路径。"""
    out = subprocess.run([PAKTOOL, OLD_UTOC, "-List"],
                         capture_output=True, text=True, encoding="utf-8", errors="ignore").stdout
    assets = []
    for line in out.splitlines():
        m = re.search(r'"\.\./\.\./\.\./FactoryGame/Mods/SEP/Content/([^"]+)"', line)
        if m:
            rel = m.group(1).replace("\\", "/")
            if rel.endswith(".uasset") or rel.endswith(".umap"):
                assets.append(rel)
    return sorted(set(assets))


def main():
    old = list_old_assets()
    if not old:
        sys.exit("FAILED: could not parse old utoc listing")

    wanted = list(old)
    for e in EXTRA:
        if e not in wanted:
            wanted.append(e)
    wanted = [w for w in wanted if not w.startswith(SKIP_PREFIX)]

    os.makedirs(OUTDIR, exist_ok=True)
    resp = OUTDIR + "/ResponseFile_SEPFactoryGame.txt"
    cmdfile = OUTDIR + "/IoStoreCommands_SEPFactoryGame.txt"

    lines, missing, ok = [], [], []
    for rel in wanted:
        abs_path = os.path.join(CONTENT, rel.replace("/", os.sep)).replace("\\", "/")
        if not os.path.isfile(abs_path):
            missing.append(rel)
            continue
        lines.append('"%s" "%s/%s" -compress' % (abs_path, MOUNT, rel))
        ok.append(rel)

    # shader 库四件套（无压缩，与旧容器一致）
    for tag in ("PCD3D_SM5-PCD3D_SM5", "PCD3D_SM6-PCD3D_SM6",
                "SF_VULKAN_SM5-VULKAN_SM5", "SF_VULKAN_SM6-VULKAN_SM6"):
        fn = "ShaderArchive-SEP-%s.ushaderbytecode" % tag
        abs_path = CONTENT + "/" + fn
        if not os.path.isfile(abs_path):
            missing.append(fn)
            continue
        lines.append('"%s" "%s/%s"' % (abs_path, MOUNT, fn))
        ok.append(fn)

    if missing:
        print("!! MISSING %d:" % len(missing))
        for m in missing:
            print("   ", m)

    with open(resp, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")

    with open(cmdfile, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("Output=%s ContainerName=%s ResponseFile=%s\n" % (OUT_UTOC, CONTAINER, resp))

    print("assets=%d missing=%d total_lines=%d" % (len(ok) - 4, len(missing), len(lines)))
    print("resp  ->", resp)
    print("cmd   ->", cmdfile)
    print("utoc  ->", OUT_UTOC)


if __name__ == "__main__":
    main()
