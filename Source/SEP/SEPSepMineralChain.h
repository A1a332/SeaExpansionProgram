#pragma once

// SEP 六矿加工链（ 指令：配方全完善，材料/名字唯一，无硬盘/替代配方）。
//
// 设计依据：SEP开发总览表.xlsx『六矿加工链与配方』『配方明细表』，落地时按以下调整：
// ① 全部走原版机器 + SEP 新增配方，不新增建筑（规则#12）。
// 粒子加速器量子编码站在游戏 1.0 均不存在 ⇒ 统一映射为制造商(Manufacturer)。
// ② 流体降级：氢氧化镁浆液 / 水洗氢氧化镁浆 / 菌丝防护涂层按**固体粉末**实现
// （避免管线流体大坑）；水的输入保留原版 Desc_Water 流体（精炼厂/搅拌机走管线供水）。
// ③ 表内缺失/矛盾修正：
// - 镁链补镁锭冶炼配方（表遗漏：镁铝合金板/镁制外壳需要镁锭）。
// - 铜管原版不存在 ⇒ 用铜板(Desc_CopperSheet)。
// - 硝酸原版 1.0 不存在 ⇒ 用硫酸(Desc_SulfuricAcid)。
// - 钢筋混凝土梁原版不存在 ⇒ 用混凝土(Desc_Cement)。
// - 镭废料原版不存在 ⇒ 用 SEP 镭矿石。
// - 镄 / F金三角不存在 ⇒ 封装镭棒配方去掉这两项（镭矿 + 暗物质残渣）。
// - 菌丝体正向配方（石灰石→菌丝体）已废（ ：逆向 生物质→菌丝体，
// 见 SEPBiomassRecipes），本表不再实现。
// ④ 解锁：只走里程碑（无硬盘/替代配方）。配方清单 SEPSepMineralRecipeDefs() 带
// 里程碑 key，六矿里程碑恢复注册后自动挂奖励区。
// ⑤ 物品全部 C++ 描述符（同 SEPSixMinerals 模式：借原版图标 + mCachedStackSize 写死），
// 注册进 SEPSepAllNativeItemClasses() 通用表自动接传送带/原版系统。

#include "CoreMinimal.h"
#include "Resources/FGItemDescriptor.h"
#include "FGRecipe.h"
#include "SEPSepMineralChain.generated.h"

// --------------------------------------------------------------------------- //
// 物品基类
// --------------------------------------------------------------------------- //
UCLASS(Abstract)
class USEPSepMineralPartBase : public UFGItemDescriptor
{
    GENERATED_BODY()
protected:
    /** 统一初始化（构造期可 LoadClass 原版描述符——生物质链实证可行）。 */
    void SEPInitPart(const TCHAR* Zh, const TCHAR* En,
                     const TCHAR* DescZh, const TCHAR* DescEn,
                     const TCHAR* IconDescPath, const TCHAR* IconDescClsName);
};

// ---- 锌链（10）----
UCLASS() class USEPSepP_WashedZincOre : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_WashedZincOre(); };
UCLASS() class USEPSepP_ZincIngot : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_ZincIngot(); };
UCLASS() class USEPSepP_ZincRod : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_ZincRod(); };
UCLASS() class USEPSepP_ZincPlate : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_ZincPlate(); };
UCLASS() class USEPSepP_ZincPowder : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_ZincPowder(); };
UCLASS() class USEPSepP_ZincWire : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_ZincWire(); };
UCLASS() class USEPSepP_ZincScrew : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_ZincScrew(); };
UCLASS() class USEPSepP_GalvanizedIronPlate : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_GalvanizedIronPlate(); };
UCLASS() class USEPSepP_GalvanizedSteelPlate : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_GalvanizedSteelPlate(); };
UCLASS() class USEPSepP_ZincComponent : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_ZincComponent(); };

// ---- 钛链（9）----
UCLASS() class USEPSepP_WashedTitaniumOre : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_WashedTitaniumOre(); };
UCLASS() class USEPSepP_TitaniumSlag : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_TitaniumSlag(); };
UCLASS() class USEPSepP_TitaniumIngot : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_TitaniumIngot(); };
UCLASS() class USEPSepP_TitaniumRod : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_TitaniumRod(); };
UCLASS() class USEPSepP_TitaniumPlate : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_TitaniumPlate(); };
UCLASS() class USEPSepP_TitaniumScrew : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_TitaniumScrew(); };
UCLASS() class USEPSepP_TitaniumAlloyPlate : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_TitaniumAlloyPlate(); };
UCLASS() class USEPSepP_TitaniumPipe : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_TitaniumPipe(); };
UCLASS() class USEPSepP_TitaniumComponent : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_TitaniumComponent(); };

// ---- 镁链（8）----
UCLASS() class USEPSepP_MgSlurry : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_MgSlurry(); };
UCLASS() class USEPSepP_WashedMgSlurry : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_WashedMgSlurry(); };
UCLASS() class USEPSepP_MagnesiumOxidePowder : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_MagnesiumOxidePowder(); };
UCLASS() class USEPSepP_MagnesiumIngot : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_MagnesiumIngot(); };
UCLASS() class USEPSepP_MagnesiumAlloyPlate : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_MagnesiumAlloyPlate(); };
UCLASS() class USEPSepP_MagnesiumHousing : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_MagnesiumHousing(); };
UCLASS() class USEPSepP_GalvanizedMagnesiumPlate : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_GalvanizedMagnesiumPlate(); };
UCLASS() class USEPSepP_MagnesiumComponent : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_MagnesiumComponent(); };

// ---- 镭链（5）----
UCLASS() class USEPSepP_YttriumCore : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_YttriumCore(); };
UCLASS() class USEPSepP_RadiumFuelRod : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_RadiumFuelRod(); };
UCLASS() class USEPSepP_AlienPowerMatrix : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_AlienPowerMatrix(); };
UCLASS() class USEPSepP_EncasedRadiumRod : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_EncasedRadiumRod(); };
UCLASS() class USEPSepP_RadiumComponent : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_RadiumComponent(); };

// ---- 深钇（2）/ 星尘（1）/ 防护涂层（1）----
UCLASS() class USEPSepP_DeepYttriumCrystal : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_DeepYttriumCrystal(); };
UCLASS() class USEPSepP_DeepYttriumComponent : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_DeepYttriumComponent(); };
UCLASS() class USEPSepP_StardustComponent : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_StardustComponent(); };
UCLASS() class USEPSepP_MyceliaCoating : public USEPSepMineralPartBase { GENERATED_BODY() public: USEPSepP_MyceliaCoating(); };

// --------------------------------------------------------------------------- //
// 配方基类
// --------------------------------------------------------------------------- //
UCLASS(Abstract)
class USEPSepMineralRecipeBase : public UFGRecipe
{
    GENERATED_BODY()
protected:
    /**
 * 统一初始化：名字/时长/机器/最多3输入1输出。
 * 原料或产物类加载失败时打 Error 并跳过该槽位（配方不崩、可从定位）。
 */
    void SEPInitRecipe(const TCHAR* Zh, const TCHAR* En, float Seconds, const TCHAR* ProducerPath,
                       UClass* In1, int32 N1,
                       UClass* In2 = nullptr, int32 N2 = 0,
                       UClass* In3 = nullptr, int32 N3 = 0,
                       UClass* Out = nullptr, int32 NOut = 1);
};

// ---- 锌链（10）----
UCLASS() class USEPSepR_WashedZincOre : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_WashedZincOre(); };        // 精炼厂：锌矿1+水20 → 水洗锌矿1，8s（T1）
UCLASS() class USEPSepR_ZincIngot : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_ZincIngot(); };            // 冶炼站：锌矿1 → 锌锭1，2s（T1）
UCLASS() class USEPSepR_ZincRod : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_ZincRod(); };              // 构筑站：锌锭2 → 锌棒1，4s
UCLASS() class USEPSepR_ZincPlate : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_ZincPlate(); };            // 构筑站：锌锭4 → 锌板2，6s（T1）
UCLASS() class USEPSepR_ZincPowder : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_ZincPowder(); };           // 构筑站：锌锭1 → 锌粉2，4s（T1）
UCLASS() class USEPSepR_ZincWire : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_ZincWire(); };             // 构筑站：锌锭1 → 锌电线2，4s（T1）
UCLASS() class USEPSepR_ZincScrew : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_ZincScrew(); };            // 构筑站：锌棒1 → 锌螺丝4，4s（T2）
UCLASS() class USEPSepR_GalvanizedIronPlate : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_GalvanizedIronPlate(); };  // 装配站：锌板4+铁板2 → 镀锌铁板2，15s（T1）
UCLASS() class USEPSepR_GalvanizedSteelPlate : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_GalvanizedSteelPlate(); }; // 装配站：锌板4+强化钢板2 → 镀锌钢板2，15s（T1）
UCLASS() class USEPSepR_ZincComponent : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_ZincComponent(); };        // 装配站：锌板30+锌电线15 → 锌综合零件1，90s（P1）

// ---- 钛链（9）----
UCLASS() class USEPSepR_WashedTitaniumOre : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_WashedTitaniumOre(); };    // 精炼厂：钛矿1+水25 → 水洗钛矿4，8s（T3）
UCLASS() class USEPSepR_TitaniumSlag : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_TitaniumSlag(); };         // 搅拌机：水洗钛矿5+硫酸40 → 钛渣10+钛矿1，16s（T4）
UCLASS() class USEPSepR_TitaniumIngot : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_TitaniumIngot(); };        // 冶炼站：钛渣5 → 钛锭1，2s（T4）
UCLASS() class USEPSepR_TitaniumRod : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_TitaniumRod(); };          // 构筑站：钛锭3 → 钛棒2，4s（T4）
UCLASS() class USEPSepR_TitaniumPlate : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_TitaniumPlate(); };        // 构筑站：钛锭4 → 钛板2，6s（T3）
UCLASS() class USEPSepR_TitaniumScrew : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_TitaniumScrew(); };        // 构筑站：钛棒1 → 钛螺丝4，4s（T4）
UCLASS() class USEPSepR_TitaniumAlloyPlate : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_TitaniumAlloyPlate(); };   // 构筑站：钛锭5+镀锌铁板5 → 钛合金板2，15s（T3）
UCLASS() class USEPSepR_TitaniumPipe : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_TitaniumPipe(); };         // 构筑站：钛板2+铜板1 → 钛管2，10s（T3）
UCLASS() class USEPSepR_TitaniumComponent : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_TitaniumComponent(); };    // 制造商：镀锌镁板30+锌螺丝50 → 钛综合零件1，120s（P2）

// ---- 镁链（9）----
UCLASS() class USEPSepR_MgSlurry : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_MgSlurry(); };             // 精炼厂：镁矿15+水30 → 氢氧化镁浆液10，16s（T5）
UCLASS() class USEPSepR_WashedMgSlurry : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_WashedMgSlurry(); };       // 搅拌机：浆液30+水30 → 水洗氢氧化镁浆1，8s（T4）
UCLASS() class USEPSepR_MagnesiumOxidePowder : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_MagnesiumOxidePowder(); }; // 精炼厂：水洗氢氧化镁浆10 → 氧化镁粉1，4s（T4）
UCLASS() class USEPSepR_MagnesiumIngot : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_MagnesiumIngot(); };       // 冶炼站：镁矿1 → 镁锭1，2s（表遗漏，补）
UCLASS() class USEPSepR_MagnesiumAlloyPlate : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_MagnesiumAlloyPlate(); };  // 构筑站：镁锭4 → 镁铝合金板2，15s（T4）
UCLASS() class USEPSepR_MagnesiumHousing : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_MagnesiumHousing(); };     // 构筑站：镁锭4 → 镁制外壳2，15s（T4）
UCLASS() class USEPSepR_GalvanizedMgPlate : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_GalvanizedMgPlate(); };    // 装配站：镁铝合金板2+锌板4 → 镀锌镁板2，15s（T4）
UCLASS() class USEPSepR_MagnesiumComponent : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_MagnesiumComponent(); };   // 制造商：镀锌镁板15+镁制外壳10+锌螺丝30 → 镁综合零件1，120s（P3）

// ---- 镭链（5）----
UCLASS() class USEPSepR_YttriumCore : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_YttriumCore(); };          // 搅拌机：镭矿5+硫酸40+混凝土5 → 深钇稳定核心1，16s（T9）
UCLASS() class USEPSepR_EncasedRadiumRod : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_EncasedRadiumRod(); };     // 制造商：镭矿1+暗物质残渣50 → 封装镭棒1，120s（T8）
UCLASS() class USEPSepR_RadiumFuelRod : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_RadiumFuelRod(); };        // 制造商：深钇稳定核心2+封装镭棒1+暗物质残渣40 → 镭燃料棒1，120s（T9）
UCLASS() class USEPSepR_AlienPowerMatrix : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_AlienPowerMatrix(); };     // 制造商：镭矿4+深钇稳定核心2 → 外星强化能源矩阵1，180s（T9）
UCLASS() class USEPSepR_RadiumComponent : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_RadiumComponent(); };      // 制造商：镭矿25+镁铝合金板16+镁制外壳24 → 镭综合零件1，180s（P4）

// ---- 深钇（2）/ 星尘（1）/ 防护（1）----
UCLASS() class USEPSepR_DeepYttriumCrystal : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_DeepYttriumCrystal(); };   // 构筑站：深钇矿1 → 深钇结晶1，30s（T10）
UCLASS() class USEPSepR_DeepYttriumComponent : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_DeepYttriumComponent(); }; // 制造商：深钇结晶30+钛板10+星尘5+菌丝防护涂层30 → 深钇综合零件1，240s（P5）
UCLASS() class USEPSepR_StardustComponent : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_StardustComponent(); };    // 制造商：星尘10+深钇结晶5+外星强化能源矩阵2+菌丝防护涂层30 → 星尘综合零件1，240s（P5）
UCLASS() class USEPSepR_MyceliaCoating : public USEPSepMineralRecipeBase { GENERATED_BODY() public: USEPSepR_MyceliaCoating(); };       // 精炼厂：菌丝体4 → 菌丝防护涂层30，12s（T3）

// --------------------------------------------------------------------------- //
// 清单（注册 / 里程碑挂载用）
// --------------------------------------------------------------------------- //
struct FSEPSepMineralRecipeDef
{
    TSubclassOf<UFGRecipe> Class;
    /** 挂到哪个 SEP 里程碑（六矿里程碑恢复注册后自动挂奖励区）。 */
    FName MilestoneKey;
    /** 里程碑档位（只做参考）。 */
    int32 Tier;
};

/** 全部加工配方类 + 挂载里程碑。 */
const TArray<FSEPSepMineralRecipeDef>& SEPSepMineralRecipeDefs();

/** 加工链物品借原版图标/传送带网格（WorldModule CONSTRUCTION 阶段调用）。 */
void SEPSepApplyMineralPartIcons();
