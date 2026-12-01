# -*- coding: utf-8 -*-
"""
生成 SEP 资源节点建造条目类（descriptor + recipe + 每个资源一个建造子分栏）。

数据源：SEPResourceNodes.cpp 里 GetTable() 的 Add(...) 顺序（单一数据源，避免两处不一致）。
产出：SEPNodeBuildEntries.h / .cpp
  * 每个 (资源 x 纯度) 一个 descriptor 类 + 一个 recipe 类
  * 每个资源一个 `USEPSepSubCat_<Key>` 建造子分栏类（建造枪左侧分类用）

为什么要生成类：原版建造枪菜单的条目是按 UClass 组织的
（UFGBuildingDescriptor / UFGRecipe / UFGBuildSubCategory 的 CDO 承载数据），
运行时无法新建 UClass，所以只能编译期把类写出来。
"""
import io
import os
import re

SRC_DIR = r"F:/Workbuddy/SMLDev/SMLStarterProject/Mods/SEP/Source/SEP"
TABLE_CPP = os.path.join(SRC_DIR, "SEPResourceNodes.cpp")
OUT_H = os.path.join(SRC_DIR, "SEPNodeBuildEntries.h")
OUT_CPP = os.path.join(SRC_DIR, "SEPNodeBuildEntries.cpp")

# 三档纯度：枚举值 / 类名后缀 / 中文
PURITIES = [
    ("RP_Inpure", "Impure", "不纯"),
    ("RP_Normal", "Normal", "普通"),
    ("RP_Pure",   "Pure",   "纯净"),
]

# 资源 key -> 英文显示名（游戏语言是英文时用；中文名从 GetTable() 里读）
EN_NAMES = {
    "Limestone": "Limestone",
    "Iron":      "Iron Ore",
    "Copper":    "Copper Ore",
    "Biomass":   "Biomass",
    "SAM":       "SAM",
    "Mycelia":   "Mycelia",
    "Quartz":    "Quartz",
    "Caterium":  "Caterium Ore",
    "Coal":      "Coal",
    "Sulfur":    "Sulfur",
    "Oil":       "Crude Oil",
    "Geyser":    "Geyser",
    "Bauxite":   "Bauxite",
    "Uranium":   "Uranium",
    "Nitrogen":  "Nitrogen Gas",
}


def read_resources():
    """从 GetTable() 里按出现顺序抽出 (key, 中文名)。注释掉的 Add 不算。

    表里写法固定：Add(TEXT("Key"), TEXT("中文名"), Tier, TEXT("路径"), Cost, bThree, ...)
    第二个参数就是建造枪分类里要显示的名字。
    """
    with io.open(TABLE_CPP, encoding="utf-8") as f:
        text = f.read()

    start = text.index("const TArray<FSEPResourceNodeDef>& USEPResourceNodeSubsystem::GetTable()")
    end = text.index("return Table;", start)
    body = text[start:end]

    # 去掉整行注释，避免被注释掉的资源混进来
    lines = []
    for raw in body.splitlines():
        s = raw.strip()
        if s.startswith("//"):
            continue
        lines.append(re.sub(r"//.*$", "", raw))
    code = "\n".join(lines)

    # Add(...) 可能跨行：用 DOTALL 抓前两个 TEXT 字面量
    pattern = re.compile(
        r'Add\(\s*TEXT\(\s*"([A-Za-z0-9_]+)"\s*\)\s*,\s*TEXT\(\s*"([^"]*)"\s*\)',
        re.DOTALL)

    out = []
    for m in pattern.finditer(code):
        out.append((m.group(1), m.group(2)))

    if not out:
        raise SystemExit("FAIL: no resource parsed from GetTable()")
    return out


def main():
    resources = read_resources()
    keys = [k for k, _ in resources]
    if len(set(keys)) != len(keys):
        raise SystemExit("FAIL: duplicate resource key in table: %s" % keys)

    missing = [k for k in keys if k not in EN_NAMES]
    if missing:
        raise SystemExit("FAIL: resource(s) without English name in EN_NAMES: %s" % missing)

    pairs = [(k, cn, e, s) for (k, cn) in resources for (e, s, _pcn) in PURITIES]
    print("resources: %d -> entries: %d" % (len(resources), len(pairs)))
    for k, cn in resources:
        print("    %-10s %s" % (k, cn))

    # ---------------- header ----------------
    h = []
    h.append("#pragma once")
    h.append("")
    h.append("// ★本文件由 gen_sep_build_entries.py 生成，不要手改。")
    h.append("//   数据源：SEPResourceNodes.cpp 的 GetTable()（资源清单）。")
    h.append("//   改资源 -> 重跑脚本；改数值 -> 改 SEPNodeBuildData.cpp 的表。")
    h.append("")
    h.append('#include "CoreMinimal.h"')
    h.append('#include "SEPNodeBuildData.h"')
    h.append('#include "SEPNodeBuildEntries.generated.h"')
    h.append("")

    # —— 每个资源一个建造子分栏类（建造枪左侧的 tab / 分组）——
    h.append("// --------------------------------------------------------------------------- //")
    h.append("// 每个资源一个建造子分栏（建造枪里按资源分组，而不是全挤在「所有」下面）")
    h.append("// --------------------------------------------------------------------------- //")
    for key, cn in resources:
        h.append("/** 「%s」的子分栏。 */" % cn)
        h.append("UCLASS()")
        h.append("class USEPSepSubCat_%s : public UFGBuildSubCategory" % key)
        h.append("{")
        h.append("\tGENERATED_BODY()")
        h.append("public:")
        h.append("\tUSEPSepSubCat_%s();" % key)
        h.append("};")
        h.append("")

    h.append("/** 按资源 key 取它的建造子分栏类；找不到返回 nullptr。 */")
    h.append("UClass* SEPSepBuildSubCategoryClass(FName Key);")
    h.append("")

    for key, cn, enum_val, suffix in pairs:
        cls_d = "USEPSepNodeDesc_%s_%s" % (key, suffix)
        h.append("UCLASS()")
        h.append("class %s : public USEPSepNodeDescriptorBase" % cls_d)
        h.append("{")
        h.append("\tGENERATED_BODY()")
        h.append("public:")
        h.append("\t%s();" % cls_d)
        h.append("};")
        h.append("")

    for key, cn, enum_val, suffix in pairs:
        cls_r = "USEPSepNodeRecipe_%s_%s" % (key, suffix)
        h.append("UCLASS()")
        h.append("class %s : public USEPSepNodeRecipeBase" % cls_r)
        h.append("{")
        h.append("\tGENERATED_BODY()")
        h.append("public:")
        h.append("\t%s();" % cls_r)
        h.append("};")
        h.append("")

    h.append("/** %d 个建造描述符类（顺序与 SEPSepNodeBuildEntries() 一致）。 */" % len(pairs))
    h.append("const TArray<TSubclassOf<UFGBuildingDescriptor>>& SEPSepNodeDescriptorClasses();")
    h.append("")
    h.append("/** %d 个配方类（顺序与描述符一一对应）。 */" % len(pairs))
    h.append("const TArray<TSubclassOf<UFGRecipe>>& SEPSepNodeRecipeClasses();")
    h.append("")

    with io.open(OUT_H, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(h))

    # ---------------- cpp ----------------
    c = []
    c.append('#include "SEPNodeBuildEntries.h"')
    c.append("")
    c.append("// ★由 gen_sep_build_entries.py 生成，不要手改。")
    c.append("")

    for idx, (key, cn) in enumerate(resources):
        c.append("USEPSepSubCat_%s::USEPSepSubCat_%s()" % (key, key))
        c.append("{")
        c.append("\t// 文案跟随游戏语言（英文环境显示英文名）。")
        c.append('\tmDisplayName = SEPSepLocalize(TEXT("%s"), TEXT("%s"));' % (cn, EN_NAMES[key]))
        c.append("\tmMenuPriority = %.1ff;" % (100.0 + idx * 100.0))
        c.append("}")
        c.append("")

    # 资源 key -> 英文名（供建造条目/描述文案做语言切换用）
    c.append("const TCHAR* SEPSepResourceNameEn(FName Key)")
    c.append("{")
    c.append("\tstatic const TMap<FName, const TCHAR*> Map = []()")
    c.append("\t{")
    c.append("\t\tTMap<FName, const TCHAR*> M;")
    for key, cn in resources:
        c.append('\t\tM.Add(FName(TEXT("%s")), TEXT("%s"));' % (key, EN_NAMES[key]))
    c.append("\t\treturn M;")
    c.append("\t}();")
    c.append("\tconst TCHAR* const* Found = Map.Find(Key);")
    c.append("\treturn Found ? *Found : nullptr;")
    c.append("}")
    c.append("")

    c.append("UClass* SEPSepBuildSubCategoryClass(FName Key)")
    c.append("{")
    c.append("\tstatic const TMap<FName, UClass*> Map = []()")
    c.append("\t{")
    c.append("\t\tTMap<FName, UClass*> M;")
    for key, cn in resources:
        c.append('\t\tM.Add(FName(TEXT("%s")), USEPSepSubCat_%s::StaticClass());' % (key, key))
    c.append("\t\treturn M;")
    c.append("\t}();")
    c.append("\tUClass* const* Found = Map.Find(Key);")
    c.append("\treturn Found ? *Found : nullptr;")
    c.append("}")
    c.append("")

    for key, cn, enum_val, suffix in pairs:
        cls_d = "USEPSepNodeDesc_%s_%s" % (key, suffix)
        c.append("%s::%s()" % (cls_d, cls_d))
        c.append("{")
        c.append('\tSEPResourceKey = FName(TEXT("%s"));' % key)
        c.append("\tSEPPurity = EResourcePurity::%s;" % enum_val)
        c.append("}")
        c.append("")

    for key, cn, enum_val, suffix in pairs:
        cls_r = "USEPSepNodeRecipe_%s_%s" % (key, suffix)
        c.append("%s::%s()" % (cls_r, cls_r))
        c.append("{")
        c.append('\tSEPResourceKey = FName(TEXT("%s"));' % key)
        c.append("\tSEPPurity = EResourcePurity::%s;" % enum_val)
        c.append("}")
        c.append("")

    c.append("// --------------------------------------------------------------------------- //")
    c.append("// 清单")
    c.append("// --------------------------------------------------------------------------- //")
    c.append("const TArray<TSubclassOf<UFGBuildingDescriptor>>& SEPSepNodeDescriptorClasses()")
    c.append("{")
    c.append("\tstatic const TArray<TSubclassOf<UFGBuildingDescriptor>> List = []()")
    c.append("\t{")
    c.append("\t\tTArray<TSubclassOf<UFGBuildingDescriptor>> T;")
    for key, cn, enum_val, suffix in pairs:
        c.append("\t\tT.Add(USEPSepNodeDesc_%s_%s::StaticClass());" % (key, suffix))
    c.append("\t\treturn T;")
    c.append("\t}();")
    c.append("\treturn List;")
    c.append("}")
    c.append("")
    c.append("const TArray<TSubclassOf<UFGRecipe>>& SEPSepNodeRecipeClasses()")
    c.append("{")
    c.append("\tstatic const TArray<TSubclassOf<UFGRecipe>> List = []()")
    c.append("\t{")
    c.append("\t\tTArray<TSubclassOf<UFGRecipe>> T;")
    for key, cn, enum_val, suffix in pairs:
        c.append("\t\tT.Add(USEPSepNodeRecipe_%s_%s::StaticClass());" % (key, suffix))
    c.append("\t\treturn T;")
    c.append("\t}();")
    c.append("\treturn List;")
    c.append("}")
    c.append("")

    with io.open(OUT_CPP, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(c))

    # 自检：数量对得上（每个资源 3 条纯度 + 1 个子分栏）
    assert len(pairs) == len(resources) * len(PURITIES), "pair count mismatch"
    n_sub = sum(1 for line in c if "SubCat_" in line and line.strip().endswith("::StaticClass());"))
    assert n_sub == len(resources), "subcategory class count mismatch: %d != %d" % (n_sub, len(resources))
    print("generated: %d subcategory classes, %d descriptor classes, %d recipe classes"
          % (len(resources), len(pairs), len(pairs)))
    print("wrote: %s" % OUT_H)
    print("wrote: %s" % OUT_CPP)


if __name__ == "__main__":
    main()
