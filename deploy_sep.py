#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
SEP (Sea Expansion Program) -- headless package + deploy helper.

Two modes:
  package : run Alpakit's PackagePlugin via RunUAT (no editor UI needed)
  deploy  : take the produced Windows zip, extract to game Mods dir(s),
            inject mod.json, and normalise the .modules BuildId to "SML".

Usage:
  python deploy_sep.py package
  python deploy_sep.py deploy
  python deploy_sep.py all
"""
import os
import sys
import shutil
import zipfile
import subprocess
import json
import hashlib

# ---- paths ----
PROJECT       = r"F:/Workbuddy/SMLDev/SMLStarterProject/FactoryGame.uproject"
ENGINE_PATH   = r"E:/Unreal Engine - CSS/Engine/Build/BatchFiles/RunUAT.bat"
MOD_SRC       = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP"
ARCHIVED      = r"F:/Workbuddy/SMLDev/SMLStarterProject/Saved/ArchivedPlugins/SEP"
LOCALAPP_MODS = os.path.join(os.environ.get("LOCALAPPDATA", ""), "FactoryGame", "Mods")
STEAM_MODS    = r"C:/Program Files (x86)/Steam/steamapps/common/Satisfactory/FactoryGame/Mods"
STEAM_CANDIDATES = [
    STEAM_MODS,
    r"D:/Steam/steamapps/common/Satisfactory/FactoryGame/Mods",
    r"E:/SteamLibrary/steamapps/common/Satisfactory/FactoryGame/Mods",
    r"E:/Steam/steamapps/common/Satisfactory/FactoryGame/Mods",
    r"F:/Steam/steamapps/common/Satisfactory/FactoryGame/Mods",
]
# Alpakit/UE gate module discovery on BuildId. "SML" is the build-independent allowance
# Coffee Stain ships; every published mod's .modules uses it. See deploy_wirelesspower.py
# for the full rationale.
BUILD_ID = "SML"

MOD_NAME = "SEP"

QUARANTINE = r"F:/Workbuddy/SMLDev/_bak_sep/mods_quarantine"


def quarantine_stale_backups(mods_root):
    if not os.path.isdir(mods_root):
        return
    for entry in sorted(os.listdir(mods_root)):
        if entry.startswith(MOD_NAME + ".bak_"):
            src = os.path.join(mods_root, entry)
            os.makedirs(QUARANTINE, exist_ok=True)
            dst = os.path.join(QUARANTINE, os.path.basename(os.path.normpath(mods_root)) + "_" + entry)
            print(f"[deploy] quarantining stale backup: {src} -> {dst}")
            try:
                shutil.move(src, dst)
            except Exception as e:
                print(f"[deploy] WARN: could not move {src}: {e}")


def find_windows_zip():
    if not os.path.isdir(ARCHIVED):
        return None
    # 优先取客户端 Windows 包（绝不取 *Server* 包），并取 mtime 最新的，
    # 避免旧构建残留的 zip 被误部署。
    candidates = []
    for f in os.listdir(ARCHIVED):
        low = f.lower()
        if low.endswith(".zip") and "windows" in low and "server" not in low:
            candidates.append(os.path.join(ARCHIVED, f))
    if not candidates:
        for f in os.listdir(ARCHIVED):
            low = f.lower()
            if low.endswith(".zip") and "windows" in low:
                candidates.append(os.path.join(ARCHIVED, f))
    if not candidates:
        return None
    candidates.sort(key=lambda p: os.path.getmtime(p), reverse=True)
    return candidates[0]


def package():
    if not os.path.exists(ENGINE_PATH):
        print(f"[deploy] ERROR: RunUAT not found at {ENGINE_PATH}")
        sys.exit(1)
    cmd = [
        ENGINE_PATH,
        f'-ScriptsForProject="{PROJECT}"',
        "PackagePlugin",
        f'-project="{PROJECT}"',
        "-clientconfig=Shipping",
        "-serverconfig=Shipping",
        "-utf8output",
        f"-DLCName={MOD_NAME}",
        "-build",
        "-platform=Win64",
        "-server",
        "-serverplatform=Win64",
        # NOTE: 不要加 -nocompileeditor —— 否则 SEP 的编辑器模块(UnrealEditor-SEP.dll)
        # 不会被编译，Cook 阶段 UnrealEditor-Cmd 加载 SEP 会报「无法找到模块SEP」而失败。
        # 保留编辑器编译（Shipping 已增量，只会补编 SEP 编辑器模块 + Cook）。
        "-installed",
        # ★2026-11-09 修正：本机 UBA(UnrealBuildAccelerator) 损坏，会把编译分发到远端代理，
        #   导致本地 UHT 生成的 *.generated.h 对代理不可见 -> C1083 找不到 FGChainsaw.generated.h ->
        #   OtherCompilationError / ExitCode=6。SF 的构建脚本正是因此强制 -NoUBA。
        #   这里同样禁用 UBA，回落本地 ParallelExecutor，生成头文件可见、编译正常。
        "-NoUBA",
    ]
    print("[deploy] Running Alpakit PackagePlugin (headless)...")
    print(" ".join(cmd))
    cmd_quoted = ['"{}"'.format(cmd[0])] + cmd[1:]
    rc = subprocess.call(" ".join(cmd_quoted), shell=True)
    if rc != 0:
        print(f"[deploy] PackagePlugin exited with code {rc}")
        sys.exit(rc)
    z = find_windows_zip()
    print(f"[deploy] PackagePlugin done. Windows zip: {z}")
    patch_zip_modules(z)
    return z


def patch_zip_modules(zip_path):
    """★2026-12-02 修：发布包的 .modules 必须写 BuildId="SML"。

    Alpakit 生成的是构建号（如 520140），而 SML 的 ModuleManager 严格比较
    `Manifest.BuildId == 当前引擎 BuildId`（该值随每次游戏更新变化）。
    写死数字 ⇒ 玩家游戏一更新就报「无法找到模块 SEP」（0.0.2 实测踩中：
    包内 520140，玩家游戏 523335）。
    """
    import zipfile as _zf
    import shutil as _sh
    import os as _os
    if not _os.path.exists(zip_path):
        return
    bak = zip_path + ".bak_buildid"
    _sh.copy2(zip_path, bak)
    with _zf.ZipFile(bak) as z:
        items = [(i, z.read(i.filename)) for i in z.infolist()]
    changed = []
    with _zf.ZipFile(zip_path, "w", _zf.ZIP_DEFLATED, compresslevel=6) as z:
        for info, data in items:
            if info.filename.endswith(".modules"):
                try:
                    d = json.loads(data.decode("utf-8-sig"))
                    if d.get("BuildId") != BUILD_ID:
                        changed.append(f"{_os.path.basename(info.filename)}:{d.get('BuildId')}")
                        d["BuildId"] = BUILD_ID
                        data = json.dumps(d, indent=1, ensure_ascii=False).encode("utf-8")
                except Exception as e:
                    print(f"[deploy] WARN .modules parse failed {info.filename}: {e}")
            zi = _zf.ZipInfo(info.filename, date_time=info.date_time)
            zi.compress_type = _zf.ZIP_DEFLATED
            zi.external_attr = info.external_attr
            z.writestr(zi, data)
    _os.remove(bak)
    if changed:
        print(f"[deploy] patched {len(changed)} .modules -> BuildId={BUILD_ID}: {changed}")
    else:
        print(f"[deploy] .modules already BuildId={BUILD_ID}")


def patch_modules(target_dir):
    for root, _dirs, files in os.walk(target_dir):
        for fn in files:
            if fn.lower().endswith(".modules"):
                p = os.path.join(root, fn)
                try:
                    # 用 utf-8-sig 容错 BOM（部分 .modules 带 BOM 头，纯 utf-8 会让 json.load 直接抛异常）。
                    with open(p, "r", encoding="utf-8-sig") as fh:
                        data = json.load(fh)
                    if data.get("BuildId") == BUILD_ID:
                        print(f"[deploy] .modules BuildId already {BUILD_ID} (left as-is): {p}")
                        continue
                    data["BuildId"] = BUILD_ID
                    with open(p, "w", encoding="utf-8") as fh:
                        json.dump(data, fh, indent=2)
                    print(f"[deploy] patched .modules BuildId -> {BUILD_ID}: {p}")
                except Exception as e:
                    print(f"[deploy] WARN: could not patch {p}: {e}")


def game_running():
    try:
        r = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True)
        s = r.stdout.decode("gbk", errors="replace").lower()
    except Exception:
        return False
    return any(n in s for n in (
        "factorygamesteam-win64-shipping.exe",
        "factorygameegs-win64-shipping.exe",
        "factorygame-win64-shipping.exe",
    ))


def deploy_one(zip_path, mods_root):
    if not os.path.isdir(mods_root):
        print(f"[deploy] skip (dir missing): {mods_root}")
        return True
    quarantine_stale_backups(mods_root)
    dest = os.path.join(mods_root, MOD_NAME)
    if os.path.isdir(dest) and game_running():
        print(f"[deploy] NOTE: the game is RUNNING -- overwriting in place, not clearing {dest}")
    elif os.path.isdir(dest):
        try:
            shutil.rmtree(dest)
        except Exception as e:
            print(f"[deploy] WARN: could not clear {dest} ({e}); overwriting in place")
    os.makedirs(dest, exist_ok=True)

    locked = []
    with zipfile.ZipFile(zip_path, "r") as zf:
        for info in zf.infolist():
            out = os.path.join(dest, info.filename)
            if info.is_dir():
                os.makedirs(out, exist_ok=True)
                continue
            try:
                os.makedirs(os.path.dirname(out), exist_ok=True)
                with zf.open(info) as src, open(out, "wb") as dst:
                    shutil.copyfileobj(src, dst)
            except Exception as e:
                locked.append(info.filename)
                print(f"[deploy] LOCKED {info.filename}: {e}")

    entries = [e for e in os.listdir(dest) if os.path.isdir(os.path.join(dest, e))]
    if len(entries) == 1 and os.path.isdir(os.path.join(dest, entries[0], "Binaries")):
        wrapper = os.path.join(dest, entries[0])
        for item in os.listdir(wrapper):
            shutil.move(os.path.join(wrapper, item), os.path.join(dest, item))
        os.rmdir(wrapper)

    src_json = os.path.join(MOD_SRC, "mod.json")
    if os.path.exists(src_json):
        try:
            shutil.copy(src_json, os.path.join(dest, "mod.json"))
            print(f"[deploy] copied mod.json -> {dest}")
        except Exception as e:
            print(f"[deploy] LOCKED mod.json: {e}")
            locked.append("mod.json")
    else:
        print(f"[deploy] WARN: mod.json not found at {src_json}")
    patch_modules(dest)

    if locked:
        print(f"[deploy] INCOMPLETE ({len(locked)} locked): {locked}")
        print(f"[deploy] -> close the game and re-run 'deploy' to finish {dest}")
        return False
    print(f"[deploy] deployed -> {dest}")
    return True


def deploy():
    # ★硬闸门：游戏运行时禁止部署（避免覆盖被锁定的 dll / 写半截文件）。
    # 违反铁律「游戏进程须已关闭，否则中止部署并提示用户先关游戏」。
    if game_running():
        print("[deploy] ERROR: Satisfactory 正在运行。请先关闭游戏，再重新执行 'deploy'。")
        sys.exit(1)
    z = find_windows_zip()
    if not z or not os.path.exists(z):
        print(f"[deploy] ERROR: Windows zip not found under {ARCHIVED}. Run 'package' first.")
        sys.exit(1)
    print(f"[deploy] using zip: {z}")
    ok = deploy_one(z, LOCALAPP_MODS)
    for c in STEAM_CANDIDATES:
        if os.path.isdir(c):
            ok = deploy_one(z, c) and ok
            break
    else:
        print("[deploy] no Steam Satisfactory install found; deployed only to %LOCALAPPDATA%.")
    if not ok:
        print("[deploy] RESULT: at least one target is INCOMPLETE -- re-run after closing the game.")
        return 2
    # ★12-02 00:4x 节点数量倍率配置：<Steam>/FactoryGame/Configs/SEP_NodeMultiplier.cfg，
    #   和 SML.cfg 等 mod 配置放一起。首次不存在时创建默认
    #   （SP=1 本机 / MP=1 联机，可改 1/5/10）；已存在不覆盖玩家设置。
    try:
        created = False
        for mods_dir in [LOCALAPP_MODS] + STEAM_CANDIDATES:
            if not os.path.isdir(mods_dir):
                continue
            factory_dir = os.path.dirname(mods_dir)   # <...>/FactoryGame
            cfg_dir = os.path.join(factory_dir, "Configs")
            cfg = os.path.join(cfg_dir, "SEP_NodeMultiplier.cfg")
            if os.path.isdir(cfg_dir) and not os.path.exists(cfg):
                cfg_default = (
                    "# Sea Expansion Program - Node Count Multiplier\r\n"
                    "# Edit and restart the game. SP = single-player, MP = server/multiplayer\r\n"
                    "# SP max 20; MP max 10 (server perf, all players use the same).\r\n"
                    "# Decimals take integer part (1.5 -> 1, 2.9 -> 2, 0.5 -> 0 = default 1).\r\n"
                    "# Out of range = 1.\r\n"
                    "#\r\n"
                    "# The SP/MP number MULTIPLIES every count listed below:\r\n"
                    "#   SP=1 -> as listed (Iron 6); SP=2 -> x2 (Iron 12); SP=20 -> x20 (Iron 120).\r\n"
                    "#\r\n"
                    "# Base counts (multiplier 1, purity-independent):\r\n"
                    "#   Iron 6   Copper 4   Limestone 3   Leaves 2\r\n"
                    "#   SAM 2    Quartz 3   Caterium 2     Coal 4\r\n"
                    "#   Sulfur 2 Oil 4     Geyser 3       Bauxite 2\r\n"
                    "#   Uranium 1 Nitrogen 1\r\n"
                    "#\r\n"
                    "# Over-limit old saves: nodes kept, no new ones until count drops.\r\n"
                    "\r\nSP=1\r\nMP=1\r\n"
                )
                with open(cfg, "w", encoding="utf-8", newline="\r\n") as f:
                    f.write(cfg_default)
                print(f"[deploy] created default node-multiplier config: {cfg}")
                created = True
        if not created:
            print("[deploy] NOTE: node-multiplier cfg not created (no Configs dir found)")
    except Exception as e:
        print(f"[deploy] WARN: could not create node-multiplier config: {e}")
    print("[deploy] RESULT: all targets up to date.")
    return 0


def _md5_bytes(b):
    return hashlib.md5(b).hexdigest()


def _md5_file(path):
    h = hashlib.md5()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _dest_path(dest, name):
    p = os.path.join(dest, *name.split("/"))
    if os.path.exists(p):
        return p
    parts = name.split("/", 1)
    if len(parts) == 2:
        p2 = os.path.join(dest, *parts[1].split("/"))
        if os.path.exists(p2):
            return p2
    return p


def verify():
    z = find_windows_zip()
    if not z or not os.path.exists(z):
        print("[verify] ERROR: no Windows zip found; run 'package' first")
        return 1
    print(f"[verify] zip: {z}")
    with zipfile.ZipFile(z) as zf:
        wanted = {}
        for info in zf.infolist():
            if info.is_dir():
                continue
            raw = zf.read(info)
            parsed = None
            if info.filename.lower().endswith(".modules"):
                try:
                    parsed = json.loads(raw.decode("utf-8-sig"))
                except Exception:
                    parsed = None
            wanted[info.filename] = (_md5_bytes(raw), parsed)

    targets = [LOCALAPP_MODS]
    steam = [c for c in STEAM_CANDIDATES if os.path.isdir(c)]
    if steam:
        targets.append(steam[0])
    else:
        print("[verify] WARN: no Steam install found; checking %LOCALAPPDATA% only")

    ok = True
    for root in dict.fromkeys(targets):
        dest = os.path.join(root, MOD_NAME)
        print(f"\n[verify] ---- {dest}")
        if not os.path.isdir(dest):
            print("[verify]   MISSING folder")
            ok = False
            continue

        missing, differ = [], []
        for name, (want_md5, want_json) in wanted.items():
            p = _dest_path(dest, name)
            if not os.path.exists(p):
                missing.append(name)
                continue
            if name.lower().endswith(".modules") and want_json is not None:
                try:
                    got = json.load(open(p, encoding="utf-8-sig"))
                except Exception as exc:
                    differ.append(f"{name} (unreadable: {exc})")
                    continue
                # .modules 的 BuildId 在部署时被故意改成 BUILD_ID，故整文件比对必不一致；
                # 只校验 BuildId 是否等于预期值即可（下方 BuildId 专检块也会再确认一次）。
                if got.get("BuildId") != BUILD_ID:
                    differ.append(f"{name} (BuildId {got.get('BuildId')!r} != {BUILD_ID!r})")
            elif _md5_file(p) != want_md5:
                differ.append(name)
        if missing:
            print(f"[verify]   MISSING {len(missing)} file(s): {missing}")
            ok = False
        if differ:
            print(f"[verify]   DIFFERS from zip ({len(differ)}): {differ}")
            ok = False
        if not missing and not differ:
            print(f"[verify]   content OK -- {len(wanted)} files match the zip")

        for chain, _dirs, files in os.walk(dest):
            for fn in files:
                if fn.lower().endswith(".modules"):
                    p = os.path.join(chain, fn)
                    got = json.load(open(p, encoding="utf-8-sig")).get("BuildId")
                    flag = "OK" if got == BUILD_ID else "BAD"
                    print(f"[verify]   BuildId {got!r} ({flag}) in {os.path.relpath(p, dest)}")
                    if got != BUILD_ID:
                        ok = False

        up = os.path.join(dest, MOD_NAME + ".uplugin")
        if os.path.exists(up):
            doc = json.load(open(up, encoding="utf-8-sig"))
            dep = [p.get("SemVersion") for p in doc.get("Plugins", []) if p.get("Name") == "SML"]
            print(f"[verify]   uplugin SemVersion={doc.get('SemVersion')!r} "
                  f"GameVersion={doc.get('GameVersion')!r} SML-dep={dep}")
            if not doc.get("SemVersion") or not doc.get("GameVersion") or not (dep and dep[0]):
                print("[verify]   BAD: a required metadata field is missing")
                ok = False
        else:
            print("[verify]   MISSING .uplugin")
            ok = False

    print("\n[verify] RESULT:", "ALL TARGETS OK" if ok else "PROBLEMS FOUND")
    return 0 if ok else 3


if __name__ == "__main__":
    mode = sys.argv[1].lower() if len(sys.argv) > 1 else "all"
    if mode == "package":
        package()
    elif mode == "deploy":
        sys.exit(deploy())
    elif mode == "verify":
        sys.exit(verify())
    elif mode == "all":
        package()
        sys.exit(deploy())
    else:
        print("usage: deploy_sep.py [package|deploy|verify|all]")
        sys.exit(1)
