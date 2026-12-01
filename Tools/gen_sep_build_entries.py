#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_sep_build_entries.py — 从 SEPResourceNodes.cpp 的 GetTable()（资源清单单一数据源）
生成 SEPNodeBuildEntries.h / SEPNodeBuildEntries.cpp（建造枪条目类：每资源一个子分栏 +
3 纯度 × {建造描述符, 建造配方}）。

旧生成器丢失（2026-11-13 发现），本版重建；判据全部写成纯函数并自带反例自证（--selftest），
符合预检铁律：FAIL 就一个字节都不写出。

用法：
    python gen_sep_build_entries.py            # 生成/覆盖 SEPNodeBuildEntries.h/.cpp
    python gen_sep_build_entries.py --selftest # 只跑自检，不写文件
"""

import re
import sys
import os

HERE = os.path.dirname(os.path.abspath(__file__))
SRC_DIR = os.path.normpath(os.path.join(HERE, "..", "Source", "SEP"))
RESOURCE_CPP = os.path.join(SRC_DIR, "SEPResourceNodes.cpp")
OUT_H = os.path.join(SRC_DIR, "SEPNodeBuildEntries.h")
OUT_CPP = os.path.join(SRC_DIR, "SEPNodeBuildEntries.cpp")

# ---------------------------------------------------------------------------
# 英文名（生成 SEPSepResourceNameEn / 英文子分栏名）。缺一个就 FAIL——
# 不允许资源没有英文名（英文环境下建造菜单会漏名字）。
# ---------------------------------------------------------------------------
EN_NAMES = {
    "Limestone": "Limestone",
    "Iron": "Iron Ore",
    "Copper": "Copper Ore",
    "Leaves": "Leaves",
    "SAM": "SAM",
    "Mycelia": "Mycelia",
    "Quartz": "Quartz",
    "Caterium": "Caterium Ore",
    "Coal": "Coal",
    "Sulfur": "Sulfur",
    "Oil": "Crude Oil",
    "Geyser": "Geyser",
    "Bauxite": "Bauxite",
    "Uranium": "Uranium",
    "Nitrogen": "Nitrogen Gas",
    # ★六矿（2026-11-13 设计总览表定案）
    "Zinc": "Zinc Ore",
    "Titanium": "Titanium Ore",
    "Magnesium": "Magnesium Ore",
    "Radium": "Radium Ore",
    "DeepYttrium": "Deep Yttrium",
    "Stardust": "Stardust",
}

# 期望的资源清单（顺序即 GetTable() 顺序；selftest 用于正例校验）
# ⚠️ 只列资源表当前实际注册的 key（七矿注册已整体移除；草叶已替换生物质）。
# Biomass 条目仍在 GetTable（旧存档兼容 Find），但不生成建造条目 ⇒ 不在本清单。
EXPECTED_KEYS = [
    "Limestone", "Leaves", "Iron", "Copper",
    "SAM", "Quartz", "Caterium", "Coal", "Sulfur",
    "Oil", "Geyser", "Bauxite", "Uranium", "Nitrogen",
]

# 表里有但不生成建造条目的 key（旧存档兼容条目）。
IGNORED_KEYS = {"Biomass"}

ADD_RE = re.compile(
    r'Add\(\s*TEXT\("([A-Za-z0-9_]+)"\)\s*,\s*TEXT\("([^"]*)"\)\s*,\s*(\d+)\s*,\s*'
    r'TEXT\("([^"]+)"\)\s*,\s*(\d+)\s*,\s*(true|false)\s*\)',
    re.S,
)


class CheckError(Exception):
    pass


# ---------------------------------------------------------------------------
# 纯函数：解析 + 校验 + 生成（无 IO，供 --selftest 反例喂食）
# ---------------------------------------------------------------------------
def parse_resources(src_text):
    """从 GetTable() 源码解析 Add() 条目 -> [{key,name,tier,path,cost,three}]。
    只认真正的 Add( 调用；解析不到任何一条视为源码损坏。
    IGNORED_KEYS（旧存档兼容条目）解析出来但被过滤，不参与生成。"""
    entries = []
    for m in ADD_RE.finditer(src_text):
        key = m.group(1)
        if key in IGNORED_KEYS:
            continue
        entries.append({
            "key": key,
            "name": m.group(2),
            "tier": int(m.group(3)),
            "path": m.group(4),
            "cost": int(m.group(5)),
            "three": m.group(6) == "true",
        })
    if not entries:
        raise CheckError("NO-ENTRIES: Add() 解析结果为空（源码可能被改坏）")
    return entries


def validate_entries(entries):
    """校验：key 唯一 / key 合法标识符 / 有英文名 / 路径非空。
    判据写成结构关系（集合、前缀匹配），不靠「某串存在」。"""
    seen = set()
    for e in entries:
        k = e["key"]
        if k in seen:
            raise CheckError("DUP-KEY: %s 出现两次" % k)
        seen.add(k)
        if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", k):
            raise CheckError("BAD-KEY: %s 不是合法 C++ 标识符" % k)
        if k not in EN_NAMES:
            raise CheckError("NO-EN-NAME: %s 缺英文名（EN_NAMES 没有这一条）" % k)
        if not e["path"]:
            raise CheckError("EMPTY-PATH: %s 资源路径为空" % k)
        if e["name"]:
            # 中文名必须是 CJK 或 ASCII 混合，至少非空——这里只拦纯空白
            if e["name"].strip() == "":
                raise CheckError("EMPTY-NAME: %s 显示名纯空白" % k)
        else:
            raise CheckError("EMPTY-NAME: %s 显示名为空" % k)
    return True


def check_balance(text):
    """结构配平：{} () [] 在注释/字符串外的净深度为 0，且不出现提前负深度。
    简化 tokenizer：跳过 // 行注释、/* */ 块注释、"..." 与 '...' 字符串（含转义）。"""
    depth = {"{": 0, "(": 0, "[": 0}
    pairs = {"}": "{", ")": "(", "]": "["}
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if c == "/" and nxt == "/":
            i = text.find("\n", i)
            i = n if i < 0 else i
            continue
        if c == "/" and nxt == "*":
            j = text.find("*/", i + 2)
            if j < 0:
                raise CheckError("BALANCE: 块注释未闭合")
            i = j + 2
            continue
        if c in ('"', "'"):
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == c:
                    break
                j += 1
            i = j + 1
            continue
        if c in depth:
            depth[c] += 1
        elif c in pairs:
            depth[pairs[c]] -= 1
            if depth[pairs[c]] < 0:
                raise CheckError("BALANCE: 提前出现负深度 (%s)" % c)
        i += 1
    for k, v in depth.items():
        if v != 0:
            raise CheckError("BALANCE: %s 净深度 %d != 0" % (k, v))
    return True


def gen_subcat_name(key):
    return "USEPSepSubCat_" + key


def gen_desc_name(key, purity):
    return "USEPSepNodeDesc_%s_%s" % (key, purity)


def gen_recipe_name(key, purity):
    return "USEPSepNodeRecipe_%s_%s" % (key, purity)


PURITIES = [("Impure", "RP_Inpure"), ("Normal", "RP_Normal"), ("Pure", "RP_Pure")]


def gen_header(entries):
    L = []
    L.append("#pragma once")
    L.append("")
    L.append('// ★本文件由 gen_sep_build_entries.py 生成，不要手改。')
    L.append('//   数据源：SEPResourceNodes.cpp 的 GetTable()（资源清单）。')
    L.append('//   改资源 -> 重跑脚本；改数值 -> 改 SEPNodeBuildData.cpp 的表。')
    L.append("")
    L.append('#include "CoreMinimal.h"')
    L.append('#include "SEPNodeBuildData.h"')
    L.append('#include "SEPNodeBuildEntries.generated.h"')
    L.append("")
    L.append('// --------------------------------------------------------------------------- //')
    L.append('// 每个资源一个建造子分栏（建造枪里按资源分组，而不是全挤在「所有」下面）')
    L.append('// --------------------------------------------------------------------------- //')
    for e in entries:
        L.append('/** 「%s」的子分栏。 */' % e["name"])
        L.append("UCLASS()")
        L.append("class %s : public UFGBuildSubCategory" % gen_subcat_name(e["key"]))
        L.append("{")
        L.append("\tGENERATED_BODY()")
        L.append("public:")
        L.append("\t%s();" % gen_subcat_name(e["key"]))
        L.append("};")
        L.append("")
    L.append("/** 按资源 key 取它的建造子分栏类；找不到返回 nullptr。 */")
    L.append("UClass* SEPSepBuildSubCategoryClass(FName Key);")
    L.append("")
    for e in entries:
        for pname, _ in PURITIES:
            L.append("UCLASS()")
            L.append("class %s : public USEPSepNodeDescriptorBase" % gen_desc_name(e["key"], pname))
            L.append("{")
            L.append("\tGENERATED_BODY()")
            L.append("public:")
            L.append("\t%s();" % gen_desc_name(e["key"], pname))
            L.append("};")
            L.append("")
    for e in entries:
        for pname, _ in PURITIES:
            L.append("UCLASS()")
            L.append("class %s : public USEPSepNodeRecipeBase" % gen_recipe_name(e["key"], pname))
            L.append("{")
            L.append("\tGENERATED_BODY()")
            L.append("public:")
            L.append("\t%s();" % gen_recipe_name(e["key"], pname))
            L.append("};")
            L.append("")
    L.append("/** %d 个建造描述符类（顺序与 SEPSepNodeBuildEntries() 一致）。 */"
             % (len(entries) * 3))
    L.append("const TArray<TSubclassOf<UFGBuildingDescriptor>>& SEPSepNodeDescriptorClasses();")
    L.append("")
    L.append("/** %d 个配方类（顺序与描述符一一对应）。 */" % (len(entries) * 3))
    L.append("const TArray<TSubclassOf<UFGRecipe>>& SEPSepNodeRecipeClasses();")
    return "\n".join(L) + "\n"


def gen_cpp(entries):
    L = []
    L.append('#include "SEPNodeBuildEntries.h"')
    L.append("")
    L.append("// ★由 gen_sep_build_entries.py 生成，不要手改。")
    L.append("")
    for idx, e in enumerate(entries):
        L.append("%s::%s()" % (gen_subcat_name(e["key"]), gen_subcat_name(e["key"])))
        L.append("{")
        L.append("\t// 文案跟随游戏语言（英文环境显示英文名）。")
        L.append('\tmDisplayName = SEPSepLocalize(TEXT("%s"), TEXT("%s"));'
                 % (e["name"], EN_NAMES[e["key"]]))
        L.append("\tmMenuPriority = %.1ff;" % ((idx + 1) * 100.0))
        L.append("}")
        L.append("")
    L.append("const TCHAR* SEPSepResourceNameEn(FName Key)")
    L.append("{")
    L.append("\tstatic const TMap<FName, const TCHAR*> Map = []()")
    L.append("\t{")
    L.append("\t\tTMap<FName, const TCHAR*> M;")
    for e in entries:
        L.append('\t\tM.Add(FName(TEXT("%s")), TEXT("%s"));' % (e["key"], EN_NAMES[e["key"]]))
    L.append("\t\treturn M;")
    L.append("\t}();")
    L.append("\tconst TCHAR* const* Found = Map.Find(Key);")
    L.append("\treturn Found ? *Found : nullptr;")
    L.append("}")
    L.append("")
    L.append("UClass* SEPSepBuildSubCategoryClass(FName Key)")
    L.append("{")
    L.append("\tstatic const TMap<FName, UClass*> Map = []()")
    L.append("\t{")
    L.append("\t\tTMap<FName, UClass*> M;")
    for e in entries:
        L.append('\t\tM.Add(FName(TEXT("%s")), %s::StaticClass());'
                 % (e["key"], gen_subcat_name(e["key"])))
    L.append("\t\treturn M;")
    L.append("\t}();")
    L.append("\tUClass* const* Found = Map.Find(Key);")
    L.append("\treturn Found ? *Found : nullptr;")
    L.append("}")
    L.append("")
    for e in entries:
        for pname, eval_ in PURITIES:
            L.append("%s::%s()" % (gen_desc_name(e["key"], pname), gen_desc_name(e["key"], pname)))
            L.append("{")
            L.append('\tSEPResourceKey = FName(TEXT("%s"));' % e["key"])
            L.append("\tSEPPurity = EResourcePurity::%s;" % eval_)
            L.append("}")
            L.append("")
    for e in entries:
        for pname, eval_ in PURITIES:
            L.append("%s::%s()" % (gen_recipe_name(e["key"], pname), gen_recipe_name(e["key"], pname)))
            L.append("{")
            L.append('\tSEPResourceKey = FName(TEXT("%s"));' % e["key"])
            L.append("\tSEPPurity = EResourcePurity::%s;" % eval_)
            L.append("}")
            L.append("")
    L.append("const TArray<TSubclassOf<UFGBuildingDescriptor>>& SEPSepNodeDescriptorClasses()")
    L.append("{")
    L.append("\tstatic const TArray<TSubclassOf<UFGBuildingDescriptor>> List = []()")
    L.append("\t{")
    L.append("\t\tTArray<TSubclassOf<UFGBuildingDescriptor>> T;")
    for e in entries:
        for pname, _ in PURITIES:
            L.append("\t\tT.Add(%s::StaticClass());" % gen_desc_name(e["key"], pname))
    L.append("\t\treturn T;")
    L.append("\t}();")
    L.append("\treturn List;")
    L.append("}")
    L.append("")
    L.append("const TArray<TSubclassOf<UFGRecipe>>& SEPSepNodeRecipeClasses()")
    L.append("{")
    L.append("\tstatic const TArray<TSubclassOf<UFGRecipe>> List = []()")
    L.append("\t{")
    L.append("\t\tTArray<TSubclassOf<UFGRecipe>> T;")
    for e in entries:
        for pname, _ in PURITIES:
            L.append("\t\tT.Add(%s::StaticClass());" % gen_recipe_name(e["key"], pname))
    L.append("\t\treturn T;")
    L.append("\t}();")
    L.append("\treturn List;")
    L.append("}")
    return "\n".join(L) + "\n"


def run_pipeline(src_text):
    """解析 -> 校验 -> 生成（纯函数主链，selftest 与正常路径共用）。"""
    entries = parse_resources(src_text)
    validate_entries(entries)
    header = gen_header(entries)
    cpp = gen_cpp(entries)
    check_balance(header)
    check_balance(cpp)
    return entries, header, cpp


# ---------------------------------------------------------------------------
# --selftest：正例 + 反例（每类判据至少 1 正例 + 反例），证明判据真拦得住
# ---------------------------------------------------------------------------
def selftest():
    failures = []

    def expect_fail(label, fn):
        try:
            fn()
            failures.append("%s: 预期 FAIL 却 PASS（判据拦不住反例）" % label)
        except CheckError:
            pass

    def expect_ok(label, fn):
        try:
            fn()
        except CheckError as e:
            failures.append("%s: 预期 PASS 却 FAIL：%s" % (label, e))

    # ---- 正例 1：真实资源文件解析出的 key 序列与预期一致 ----
    # （资源数动态 = EN_NAMES 条数；草叶 Leaves 是单纯度，不强制三纯度）
    with open(RESOURCE_CPP, "r", encoding="utf-8") as f:
        real_src = f.read()
    def _real():
        entries, _, _ = run_pipeline(real_src)
        got = [e["key"] for e in entries]
        # 集合比较（不要求与 EN_NAMES 同序——资源表顺序由 GetTable 决定）。
        if set(got) != set(EXPECTED_KEYS):
            raise CheckError("KEYS-MISMATCH: got=%r" % got)
        if len(entries) != len(EXPECTED_KEYS):
            raise CheckError("COUNT: 期望 %d 条，实得 %d" % (len(EXPECTED_KEYS), len(entries)))
        for e in entries:
            # 单纯度资源（草叶）允许 bThree=false，其余必须三纯度。
            if not e["three"] and e["key"] != "Leaves":
                raise CheckError("THREE: %s 不是三纯度" % e["key"])
    expect_ok("正例·真实源文件 %d 条" % len(EXPECTED_KEYS), _real)

    # ---- 反例 A：缺英文名 ----
    def _no_en():
        bad = real_src.replace('TEXT("/Script/SEP.USEPSepZincResource")',
                               'TEXT("/Script/SEP.USEPSepZincResource")', 1)
        bad += '\nAdd(TEXT("Foo"), TEXT("氟矿"), 1, TEXT("/Script/SEP.X"), 100, true);\n'
        run_pipeline(bad)
    expect_fail("反例A·缺英文名", _no_en)

    # ---- 反例 B：重复 key（用表内真实 key Leaves）----
    def _dup():
        dup_add = ('Add(TEXT("Leaves"), TEXT("草叶"), 0, '
                   'TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_Leaves.Desc_Leaves"), 0, false);')
        run_pipeline(real_src + dup_add)
    expect_fail("反例B·重复 key", _dup)

    # ---- 反例 C：Add 写坏（少参数，正则不匹配）→ 若整体条目数仍对则不触发；
    #      这里单独喂一个只有坏条目的文本 ----
    def _malformed():
        run_pipeline('void T(){ Foo(TEXT("Bar"), 1); }')
    expect_fail("反例C·无任何 Add 条目", _malformed)

    # ---- 反例 D：key 非法标识符（用表内真实 key Iron）----
    def _bad_key():
        run_pipeline(real_src.replace('TEXT("Iron")', 'TEXT("9Iron")', 1))
    expect_fail("反例D·key 非法标识符", _bad_key)

    # ---- 反例 E：生成物被塞进一个多余 { ，配平检查必须拦住 ----
    def _unbalanced():
        entries, header, cpp = run_pipeline(real_src)
        check_balance(cpp + "\n{ // injected")
    expect_fail("反例E·括号不配平", _unbalanced)

    # ---- 正例 2：正常生成物配平 PASS ----
    expect_ok("正例·生成物配平", lambda: (
        lambda r: (check_balance(r[1]), check_balance(r[2])))(run_pipeline(real_src)))

    if failures:
        print("SELFTEST FAIL:")
        for f in failures:
            print("  - " + f)
        return 1
    entries, _, _ = run_pipeline(real_src)
    print("SELFTEST PASS（正例 2 + 反例 5；资源 %d 条 -> 生成 %d 描述符 + %d 配方 + %d 子分栏）"
          % (len(entries), len(entries) * 3, len(entries) * 3, len(entries)))
    return 0


def main():
    if "--selftest" in sys.argv:
        return selftest()

    with open(RESOURCE_CPP, "r", encoding="utf-8") as f:
        src = f.read()
    entries, header, cpp = run_pipeline(src)

    with open(OUT_H, "w", encoding="utf-8", newline="\n") as f:
        f.write(header)
    with open(OUT_CPP, "w", encoding="utf-8", newline="\n") as f:
        f.write(cpp)

    print("OK: %d resources -> %s / %s" % (len(entries), OUT_H, OUT_CPP))
    for e in entries:
        print("  T%d %-12s %-8s -> %s" % (e["tier"], e["key"], e["name"], e["path"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
