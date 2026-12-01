#pragma once

#include "CoreMinimal.h"
#include "Resources/FGBuildingDescriptor.h"
#include "Resources/FGItemDescriptor.h"   // TSubclassOf<UFGItemDescriptor>（配方成本/产物）
#include "FGBuildCategory.h"
#include "FGBuildSubCategory.h"          // UFGBuildSubCategory（建造枪子分栏，没有它菜单是空的）
#include "FGRecipe.h"
#include "Styling/SlateBrush.h"         // FSlateBrush（分类图标 mCategoryIcon 的类型）
#include "Resources/FGResourceNode.h"   // EResourcePurity
#include "SEPLocalize.h"                // SEPSepLocalize（分类名/条目名按语言切换）
#include "SEPNodeBuildData.generated.h"

class AFGBuildable;

/**
 * 建造枪里的一条资源节点条目（资源 x 纯度 一一对应）。
 *
 * 为什么要有这张表：条目数量 = 15 资源 x 3 纯度 = 45 条，
 * 每条需要一个 descriptor 类 + 一个 recipe 类（类的 CDO 承载数据），
 * 类由 gen_sep_build_entries.py 生成，数据全部集中在这张表里，改数值只改这里。
 *
 * 成本规则（ 定，按纯度递增）：
 * * 普通矿石：100 / 500 / 1500 个**对应矿石**
 * * 间歇泉 ：1 / 5 / 10 个**能量碎片**
 * * 石油/氮气：100 / 500 / 1500 **桶**（桶装石油 / 桶装氮气）
 */
USTRUCT(BlueprintType)
struct FSEPNodeBuildEntry
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category = "SEP|Build")
    FName ResourceKey;

    UPROPERTY(BlueprintReadOnly, Category = "SEP|Build")
    TEnumAsByte<EResourcePurity> Purity = EResourcePurity::RP_Normal;

    /** 计价物（完整对象路径）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Build")
    FString CostItemPath;

    /** 造价数量。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Build")
    int32 CostAmount = 100;

    /** 建造枪里显示的名字，例如石灰石节点（不纯）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Build")
    FString DisplayName;

    UPROPERTY(BlueprintReadOnly, Category = "SEP|Build")
    FString Description;

    /** 菜单排序。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Build")
    float SortPriority = 0.f;
};

/** 全部条目（顺序 = 建造枪里的顺序）。 */
const TArray<FSEPNodeBuildEntry>& SEPSepNodeBuildEntries();

/** 资源 key 的英文名（由生成器写在 SEPNodeBuildEntries.cpp 里）；找不到返回 nullptr。 */
const TCHAR* SEPSepResourceNameEn(FName Key);

/** 精确查一条。 */
const FSEPNodeBuildEntry* SEPFindNodeBuildEntry(FName Key, EResourcePurity Purity);

/** 建造物类（所有条目共用一个建造物类，纯度/资源由建造时用的配方反查出来）。 */
TSubclassOf<AFGBuildable> SEPSepNodeBuildableClass();

/**
 * 把表里的数据写进 90 个 CDO（descriptor + recipe）。构造期调用一次，幂等。
 * @return 成功配置的条目数
 */
int32 SEPSepConfigureNodeBuildEntries();

/**
 * 解锁一批资源对应的建造条目 —— 等价于把它们加进原版配方管理器的可用列表，
 * 也就会出现在建造枪菜单里。
 * @return 成功加入配方的条数
 */
int32 SEPSepUnlockNodeBuildEntries(UWorld* World, const TArray<FName>& Keys);

/**
 * 诊断：打印配方是否真的进了可用列表。
 * 时用 SEP.BuildDiag 就能看到到底卡在哪一步。
 */
void SEPSepDumpNodeBuildDiag(UWorld* World);

// 定：把 MOD 中隐藏的全部开放，玩家要能看得见、可以建造，且跟随里程碑解锁。
// 原先这里有个 SEPSepHideVanillaWellBuildings()，会把原版油泵 / 地热发电机 / 资源井从建造枪菜单踢掉，
// 导致买完里程碑也在菜单里找不到油井。已整段删除，不再隐藏任何原版建筑。

/**
 * 补丁：把已购买里程碑里声明要解锁、但可用列表里没有的配方补回去。
 *
 * 为什么需要：`AFGRecipeManager::mAvailableRecipes` 是 **SaveGame 字段**。
 * 之前那段隐藏代码把油泵/资源井从可用列表里摘掉后，**这个删除被存进存档**了；
 * 现在把隐藏代码删掉也没用 —— 老存档里它们依然是已被移除的状态，
 * 于是全解锁的玩家在建造枪里仍然看不到油井/资源井。
 *
 * 做法：遍历所有已购买 schematic 的 recipe 解锁项，凡是不在可用列表的就 AddAvailableRecipes 补回，
 * 这样只补玩家本来就有权解锁的配方，不会白送未解锁的东西。
 *
 * @return 补回的配方数量；管理器还没就绪（返回 -1，调用方可以稍后重试）
 */
int32 SEPSepRestoreUnlockedRecipes(UWorld* World);

/**
 * 按资源 key + 纯度反查节点建造配方类（找不到返回空）。
 * 中键 sample 复制节点用（AFGSEPNodeBuildable::GetSampledRecipe）。
 */
TSubclassOf<UFGRecipe> SEPSepFindNodeRecipeClass(FName Key, EResourcePurity Purity);

// --------------------------------------------------------------------------- //
// 建造枪菜单里的SEP分栏
// --------------------------------------------------------------------------- //
/**
 * 建造枪菜单分栏（原版 UFGBuildCategory 子类）。
 * 自建一个分栏，45 个节点条目全归到这里 —— 不污染原版的生产/物流等分类。
 */
UCLASS()
class USEPSepBuildCategory : public UFGBuildCategory
{
    GENERATED_BODY()

public:
    USEPSepBuildCategory();

    /**
 * 修左侧总类『资源节点』是白方块、没有图标。
 * `UFGCategory::mCategoryIcon` 是 `FSlateBrush`（不是 Texture 指针），原版分类资产的图标
 * 都是 cook 时写进去的；我们运行时自建的类 CDO 里它是空的 ⇒ 白方块。
 * 这里照 SEPShop.cpp（USEPSepShopCategory::SEPSetIcon）已验证的写法填：
 * 强引用持有贴图（防 GC）+ ImageType 显式 FullColor（运行时必须显式给，否则刷不出来）。
 */
    void SEPSetIcon(class UTexture2D* Icon);

private:
    /** 强引用持有分类图标，防止 GC 回收后 Slate 绘制解引用野指针。 */
    UPROPERTY()
    TObjectPtr<class UTexture2D> SEPCategoryIcon;
};

/**
 * 建造枪菜单**子分栏**（原版 UFGBuildSubCategory 子类）。
 *
 * 官方文档明写（docs.ficsit.app → BeginnersGuide/SimpleMod/buildable）：
 * Make sure to select valid Categories and Sub Categories for your buildings!
 * Without this data selected, your building will either **not appear in the build gun**
 * unless searched for by name, or crash the game when the build gun is opened.
 * 也就是**光设 mCategory 不够**，`mSubcategories` 也必须有一条，否则分栏出来了、里面是空的。
 * 同项目 WirelessPower 也踩过同一个坑。
 */
UCLASS()
class USEPSepBuildSubCategory : public UFGBuildSubCategory
{
    GENERATED_BODY()

public:
    USEPSepBuildSubCategory();
};

// --------------------------------------------------------------------------- //
// 条目类的公共基类（子类只携带 key/purity）
// --------------------------------------------------------------------------- //
UCLASS(Abstract)
class USEPSepNodeDescriptorBase : public UFGBuildingDescriptor
{
    GENERATED_BODY()

public:
    USEPSepNodeDescriptorBase();

    /**
 * 把表里的数据写进本 CDO。
 * 必须是成员函数：`mBuildableClass` 是 UFGBuildingDescriptor 的 protected 成员，
 * 在自由函数里通过指针访问会编译失败。
 */
    void SEPApplyDescriptorEntry(const FSEPNodeBuildEntry& Entry,
                                 TSubclassOf<AFGBuildable> BuildableClass);

    /**
 * 建造枪画得出这一格、放得下去的关键（ 根因）。
 *
 * 原版 `UFGBuildDescriptor::GetHologramClassInternal()` 默认返回**空**，
 * 而原版每个 `Desc_XXX` 都是蓝图资产、在自己的 BP 里指定了全息图。
 * 我们的描述符是纯 C++ 类，不重写这个虚函数就永远是空全息图 ——
 * 表现就是建造枪分栏里出现**空白格子**（有框没内容）、也放不下去。
 * 同项目 WirelessPower 的 `UWirelessPowerDescriptor` 用同样写法，可用。
 */
    virtual TSubclassOf<class AFGHologram> GetHologramClassInternal() const override;

    /**
 * 名字/说明必须重写这两个（官方文档：建筑描述符自身的名字字段对建筑是灰的——
 * 游戏是从 buildable 资产上取的；我们 45 个条目共用一个 buildable 类，
 * 所以只能自己交出名字，否则建造枪里那一格是**没有标题**的空白块）。
 * `diag desc ... buildable=EMPTY-NAME` 就是这个原因。
 */
    virtual FText GetItemNameInternal() const override;
    virtual FText GetItemDescriptionInternal() const override;

    /** 诊断用：把（protected 的）`GetHologramClassInternal()` 结果公开读出来。 */
    TSubclassOf<class AFGHologram> SEPGetHologramClass() const { return GetHologramClassInternal(); }

protected:
    /** 供 GetItemNameInternal / GetItemDescriptionInternal 读。 */
    FText SEPDisplayName;
    FText SEPDescription;

public:
    UPROPERTY()
    FName SEPResourceKey;

    UPROPERTY()
    TEnumAsByte<EResourcePurity> SEPPurity = EResourcePurity::RP_Normal;
};

UCLASS(Abstract)
class USEPSepNodeRecipeBase : public UFGRecipe
{
    GENERATED_BODY()

public:
    USEPSepNodeRecipeBase();

    /**
 * N/A 兜底：没被 configure 覆盖的配方 CDO（如生物质未使用的纯度档、
 * 六矿新加配方未跑 configure 前）名字为空，HUB 奖励区/配方菜单会显示 N/A。
 * PostInitProperties 在子类构造（key/purity 已赋值）之后跑，这里按资源+纯度组兜底名。
 */
    virtual void PostInitProperties() override;

    /**
 * 把表里的数据写进本 CDO。
 * 必须是成员函数：`mIngredients` / `mProduct` / `mProducedIn` / `mManufactoringDuration`
 * 全是 UFGRecipe 的 protected 成员，自由函数访问会编译失败。
 */
    void SEPApplyRecipeEntry(const FSEPNodeBuildEntry& Entry,
                             TSubclassOf<UFGItemDescriptor> CostItem,
                             TSubclassOf<UFGItemDescriptor> Product,
                             const FString& ProducerClassPath);

    UPROPERTY()
    FName SEPResourceKey;

    UPROPERTY()
    TEnumAsByte<EResourcePurity> SEPPurity = EResourcePurity::RP_Normal;
};
