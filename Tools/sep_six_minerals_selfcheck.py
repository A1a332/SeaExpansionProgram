#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""sep_six_minerals_selfcheck.py — 六矿落地的 3+3 自检中可程序化的部分。
纯函数判据 + 反例自证；任何一项 FAIL 都不进入构建。"""
import re, os, sys

SRC = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/Source/SEP"
SIX_KEYS = ["Zinc", "Titanium", "Magnesium", "Radium", "DeepYttrium", "Stardust"]
FILES = [
    "SEPSixMinerals.h", "SEPSixMinerals.cpp",
    "SEPNodeResourceDescriptors.cpp", "SEPResourceNodes.cpp",
    "SEPMilestones.h", "SEPMilestones.cpp", "SEPNodeVisuals.cpp",
    "SEPNodeBuildEntries.h", "SEPNodeBuildEntries.cpp",
]

def read(name):
    with open(os.path.join(SRC, name), "rb") as f:
        return f.read()

def balance_ok(raw):
    """注释/字符串外的 {}()[] 净深度 0、无提前负深度（自证：喂坏例必须 False）。"""
    text = raw.decode("utf-8")
    depth = {"{":0,"(":0,"[":0}; pairs={"}":"{",")":"(","]":"["}
    i,n=0,len(text)
    while i<n:
        c=text[i]; nxt=text[i+1] if i+1<n else ""
        if c=="/" and nxt=="/":
            j=text.find("\n",i); i=n if j<0 else j; continue
        if c=="/" and nxt=="*":
            j=text.find("*/",i+2)
            if j<0: return False
            i=j+2; continue
        if c in ('"',"'"):
            j=i+1
            while j<n:
                if text[j]=="\\": j+=2; continue
                if text[j]==c: break
                j+=1
            i=j+1; continue
        if c in depth: depth[c]+=1
        elif c in pairs:
            depth[pairs[c]]-=1
            if depth[pairs[c]]<0: return False
        i+=1
    return all(v==0 for v in depth.values())
assert balance_ok(b"int main(){return 0;}") and not balance_ok(b"void f({}")

results = []
def check(label, ok, detail=""):
    results.append((label, ok, detail))

# ---------- 快速① 结构配平 ----------
for f in FILES:
    raw = read(f)
    check("快① 配平 %s" % f, balance_ok(raw))

# ---------- 快速② 编码与基线 ----------
for f in FILES:
    raw = read(f)
    try:
        raw.decode("utf-8"); dec = True
    except UnicodeDecodeError:
        dec = False
    bom = raw.startswith(b"\xef\xbb\xbf")
    crlf = b"\r\n" in raw
    check("快② UTF-8 %s" % f, dec, "BOM=%s CRLF=%s" % (bom, crlf))

# ---------- 快速③ 声明-定义-使用一致性 ----------
hdr = read("SEPSixMinerals.h").decode("utf-8")
cpp = read("SEPSixMinerals.cpp").decode("utf-8")
other = (read("SEPNodeResourceDescriptors.cpp").decode("utf-8") +
         read("SEPResourceNodes.cpp").decode("utf-8"))
for k in SIX_KEYS:
    cls = "USEPSep%sResource" % k
    decl = re.search(r"class\s+%s\s*:\s*public\s+UFGResourceDescriptor" % cls, hdr) is not None
    ctor = ("%s::%s()" % (cls, cls)) in cpp
    icon = ("%s::SEPApplyIcon" % cls) in cpp
    reg = ("%s::StaticClass()" % cls) in other
    check("快③ %s 声明/定义/注册" % cls, decl and ctor and icon and reg,
          "decl=%d ctor=%d icon=%d reg=%d" % (decl, ctor, icon, reg))

mh = read("SEPMilestones.h").decode("utf-8")
mc = read("SEPMilestones.cpp").decode("utf-8")
for k in SIX_KEYS:
    cls = "USEPSepMilestone_%s" % k
    decl = ("class %s : public USEPSepMilestoneSchematic" % cls) in mh
    ctor = ("%s::%s()" % (cls, cls)) in mc
    reg = ("%s::StaticClass()" % cls) in mc
    key = ('FName(TEXT("%s"))' % k) in mc
    check("快③ %s" % cls, decl and ctor and reg and key,
          "decl=%d ctor=%d reg=%d key=%d" % (decl, ctor, reg, key))

bh = read("SEPNodeBuildEntries.h").decode("utf-8")
bc = read("SEPNodeBuildEntries.cpp").decode("utf-8")
n_desc_h = len(re.findall(r"class USEPSepNodeDesc_\w+ : public USEPSepNodeDescriptorBase", bh))
n_rec_h = len(re.findall(r"class USEPSepNodeRecipe_\w+ : public USEPSepNodeRecipeBase", bh))
n_sub_h = len(re.findall(r"class USEPSepSubCat_\w+ : public UFGBuildSubCategory", bh))
check("快③ 生成类数量 63/63/21", n_desc_h==63 and n_rec_h==63 and n_sub_h==21,
      "desc=%d rec=%d sub=%d" % (n_desc_h, n_rec_h, n_sub_h))
n_desc_c = len(re.findall(r"T\.Add\(USEPSepNodeDesc_\w+::StaticClass\(\)\)", bc))
n_rec_c = len(re.findall(r"T\.Add\(USEPSepNodeRecipe_\w+::StaticClass\(\)\)", bc))
check("快③ Classes() 清单 63/63", n_desc_c==63 and n_rec_c==63, "desc=%d rec=%d" % (n_desc_c, n_rec_c))
for k in SIX_KEYS:
    in_sub = ('M.Add(FName(TEXT("%s")), USEPSepSubCat_%s::StaticClass())' % (k, k)) in bc
    en_needle = 'M.Add(FName(TEXT("%s")), TEXT("' % k
    in_en = en_needle in bc
    in_h = ("USEPSepSubCat_%s" % k) in bh
    check("快③ 子分栏/英文名 %s" % k, in_sub and in_en and in_h)

# ---------- 深度① 行为推演：key 集合全链交叉核对 ----------
rc = read("SEPResourceNodes.cpp").decode("utf-8")
add_re = re.compile(r'Add\(\s*TEXT\("([A-Za-z0-9_]+)"\)\s*,\s*TEXT\("([^"]*)"\)\s*,\s*(\d+)\s*,\s*'
                    r'TEXT\("([^"]+)"\)\s*,\s*(\d+)\s*,\s*(true|false)\s*\)', re.S)
table = add_re.findall(rc)
table_keys = [t[0] for t in table]
check("深① 表 21 条", len(table_keys)==21, str(len(table_keys)))
check("深① 表含六矿", all(k in table_keys for k in SIX_KEYS))
check("深① key 无重复", len(set(table_keys))==len(table_keys))

# 里程碑覆盖：每个「非六矿」表 key 恰好出现在一个里程碑 NodeKeys 里
# ★★ 2026-11-13 用户实测：六矿里程碑 HUB 不显示（问题4）→ 用户决定先移除六矿里程碑
#   （SEPMilestones.cpp 表条目 + SEPSepMilestoneClasses 注册均已注释，代码保留待恢复）。
#   ⇒ 判据改为：六矿不在里程碑表；其余 15 资源各恰一个里程碑。
# 先归一化 C++ 相邻字符串字面量拼接（"a"\n "b" → "a"），否则跨行描述匹配不上（反例：Oil/Nitrogen）
mc_norm = re.sub(r'"\s*\n\s*"', '', mc)
ms_re = re.compile(r'Add\(\s*TEXT\("([A-Za-z0-9_]+)"\)\s*,\s*(\d+)\s*,\s*TEXT\("([^"]*)"\)\s*,'
                   r'\s*TEXT\("([^"]*)"\)\s*,\s*\{([^}]*)\}\s*,\s*(\d+)\s*,\s*([0-9.]+)f?\s*\)', re.S)
milestones = ms_re.findall(mc_norm)
cov = {}
tiers = {}
ok_ms = True
for key_m, tier, name, desc, keys_s, cost, prio in milestones:
    for kk in re.findall(r'TEXT\("([A-Za-z0-9_]+)"\)', keys_s):
        cov.setdefault(kk, []).append(key_m)
    tiers[key_m] = int(tier)
for tk in table_keys:
    if tk in SIX_KEYS:
        # 六矿里程碑已移除：要求「不在任何里程碑 NodeKeys 里」
        if len(cov.get(tk, [])) != 0:
            ok_ms = False
    else:
        if len(cov.get(tk, [])) != 1:
            ok_ms = False
check("深① 每资源恰一个里程碑（六矿除外）", ok_ms,
      str({k: cov.get(k, []) for k in table_keys if (k in SIX_KEYS and len(cov.get(k, [])) != 0) or (k not in SIX_KEYS and len(cov.get(k, [])) != 1)}))
check("深① 里程碑 12 个（六矿已移除）", len(milestones)==12, str(len(milestones)))
check("深① 档位全部 ≤9（HUB 上限）", all(v <= 9 for v in tiers.values()), str(tiers))
check("深① 六矿里程碑不在表（已移除）",
      all(k not in tiers for k in SIX_KEYS), str({k: tiers.get(k) for k in SIX_KEYS}))

# 生成类：每 key × 3 纯度 恰好一次构造函数定义（Cls::Cls 形式；裸 "Cls::" 会把作用域前缀也计入）
for k in SIX_KEYS:
    cnt = len(re.findall(r"USEPSepNodeDesc_%s_(Impure|Normal|Pure)::USEPSepNodeDesc_%s_(Impure|Normal|Pure)\(" % (k, k), bc))
    rcnt = len(re.findall(r"USEPSepNodeRecipe_%s_(Impure|Normal|Pure)::USEPSepNodeRecipe_%s_(Impure|Normal|Pure)\(" % (k, k), bc))
    check("深① %s 生成 3+3" % k, cnt==3 and rcnt==3, "desc=%d rec=%d" % (cnt, rcnt))

# 外观映射：六矿 mesh=IronNodeData + 材质映射齐全
vis = read("SEPNodeVisuals.cpp").decode("utf-8")
for k in SIX_KEYS:
    m = re.search(r'M\.Add\(FName\(TEXT\("%s"\)\),\s*TEXT\("(\w+NodeData)"\)\)' % k, vis)
    check("深① 外观 mesh %s" % k, m is not None and m.group(1)=="IronNodeData",
          m.group(1) if m else "missing")
mats = dict(re.findall(r'M\.Add\(FName\(TEXT\("(\w+)"\)\),\s*TEXT\("(\w+NodeData)"\)\)\s*;', vis))
# MaterialNodeDataFor 的 6 条（第二段 Map）——从文本中截取 MaterialNodeDataFor 之后的部分
idx = vis.find("MaterialNodeDataFor(FName Key)")
mat_part = vis[idx:] if idx >= 0 else ""
mat_map = dict(re.findall(r'M\.Add\(FName\(TEXT\("([A-Za-z]+)"\)\),\s*TEXT\("(\w+NodeData)"\)', mat_part))
check("深① 材质映射 6 矿齐全", all(k in mat_map for k in SIX_KEYS), str(mat_map))
check("深① 材质 6 矿互不重复", len(set(mat_map.values()))==6, str(set(mat_map.values())))

fails = [r for r in results if not r[1]]
for label, ok, detail in results:
    print(("PASS " if ok else "FAIL ") + label + (("  [" + detail + "]") if detail else ""))
print("----")
print("TOTAL: %d checks, %d FAIL" % (len(results), len(fails)))
sys.exit(1 if fails else 0)
