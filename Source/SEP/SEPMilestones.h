#pragma once

#include "CoreMinimal.h"
#include "FGSchematic.h"
#include "Unlocks/FGUnlockRecipe.h"   // UFGUnlockRecipe（HUB 卡片的解锁区就渲染它的配方）
#include "SEPMilestones.generated.h"

class UFGItemDescriptor;
class UFGRecipe;
class USEPSepUnlockGiveItem;

/**
 * 解锁这些配方的 unlock（HUB 里程碑卡片中间的解锁区显示的就是它）。
 *
 * 为什么要自建子类：
 * 原版 `UFGUnlockRecipe` 是 `UCLASS(..., abstract, DefaultToInstanced)`，且填数据用的
 * `AddRecipe` / `Init` 都包在 `#if WITH_EDITORONLY_DATA` 里 —— **运行期没法用**。
 * 只有 `mRecipes` 是 protected，子类能直接访问 ⇒ 用这个子类在运行期填。
 *
 * 为什么要从 `UFGUnlockGiveItem` 换成这个：
 * 原版注释写得很清楚 —— `UFGUnlockGiveItem`Doesn't actually do anything on unlock.
 * More used as a container，所以 HUB 里程碑面板**不会**把它渲染成解锁条目，
 * 卡片中间那块一直是空的（ 截图）。
 */
UCLASS()
class USEPSepUnlockRecipe : public UFGUnlockRecipe
{
    GENERATED_BODY()

public:
    USEPSepUnlockRecipe();

    /** 填本里程碑解锁哪些建造配方。 */
    void SEPAddRecipes(const TArray<TSubclassOf<UFGRecipe>>& InRecipes);
};

/**
 * SEP 的资源节点解锁里程碑。
 *
 * 一手对照（probe_milestone2.log）：原版 HUB 里程碑就是
 * /Game/FactoryGame/Schematics/Progression/Schematic_<T>-<N>
 * mType = EST_Milestone, mTechTier = 1..9, mSchematicCategory = **空**
 * 我们照这个形状用原生 C++ 类自建，所以 HUB 里程碑面板不用改一行。
 *
 * 规则：
 * * T1~T8 **每个矿一个里程碑**；
 * * **T0 的四个矿合并成一个里程碑**（石灰石 / 铁矿石 / 铜矿石 / 生物质）；
 * * 费用统一用**能量碎片**，数量故意定低（别整的玩家买不了）。
 *
 * ⚠ 明确：MAM 研究 / 太空电梯 / 机器配方 / 硬盘替代配方**全部走原版**，
 * 这里只加 HUB 里程碑，绝不碰那四样。
 */
USTRUCT(BlueprintType)
struct FSEPMilestoneDef
{
    GENERATED_BODY()

    /** 稳定 key（ / 存档用）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Milestone")
    FName Key;

    /** SEP 档位（0..8）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Milestone")
    int32 Tier = 0;

    /** HUB 里显示的里程碑名。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Milestone")
    FString DisplayName;

    /** 说明。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Milestone")
    FString Description;

    /** 这个里程碑解锁哪些资源 key（**T0 是四个 = 合并成一个里程碑**）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Milestone")
    TArray<FName> NodeKeys;

    /** 要交付多少能量碎片（T0 = 0，免费）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Milestone")
    int32 ShardCost = 0;

    /** ：菌丝体逆向里程碑费用 = 200 生物质（不走碎片）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Milestone")
    int32 BiomassCost = 0;

    /** HUB 解锁倒计时（秒；0 = 即时解锁）。原版分档：T0=0 / T1~T2=2~6分 / T3~T4=5~15分 / T5~T8=10~20分。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Milestone")
    float TimeToComplete = 0.f;

    /** HUB 里的排序。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Milestone")
    float MenuPriority = 0.f;
};

/** 全部资源节点里程碑（顺序即 HUB 里的顺序）。 */
const TArray<FSEPMilestoneDef>& SEPSepMilestones();

/** 按 key 查里程碑（找不到返回 nullptr）。 */
const FSEPMilestoneDef* SEPFindMilestone(FName Key);

/** 这些里程碑类（与 SEPSepMilestones() 一一对应）。 */
const TArray<TSubclassOf<UFGSchematic>>& SEPSepMilestoneClasses();

/** 按类反查里程碑定义（不是我们的里程碑返回 nullptr）。 */
const FSEPMilestoneDef* SEPFindMilestoneByClass(TSubclassOf<UFGSchematic> SchematicClass);

/** 把所有里程碑类的 CDO 配置好（幂等）。 */
int32 SEPSepConfigureMilestones();

/** 里程碑 CDO 的基类（数据由 SEPSepMilestones() 表驱动）。 */
UCLASS(Abstract)
class USEPSepMilestoneSchematic : public UFGSchematic
{
    GENERATED_BODY()

public:
    USEPSepMilestoneSchematic();

    /** 对应 SEPSepMilestones() 的 key（子类构造期填）。 */
    UPROPERTY()
    FName SEPMilestoneKey;

    bool SEPConfigureMilestone();

private:
    /**
 * CDO 的购买后给物品默认子对象（HUB 卡片的奖励区图标就来自它）。
 *
 * 必须在**构造函数**里用 CreateDefaultSubobject 建，绝不能在 ConfigureMilestone()
 * 里 NewObject 再塞进 mUnlocks —— 那样 `mUnlocks`(Instanced) 里装的是运行时对象，
 * HUB 渲染 / 读档构造时会对它调虚函数，直接崩：
 * `EXCEPTION_ACCESS_VIOLATION reading 0x8` 栈顶 `FGUnlockGiveItem.cpp:45`。
 * 而且连带卡片上的费用区一起渲染成空（ ：奖励区图标依旧没有，
 * 这次连带费用区也没了）。
 */
    UPROPERTY()
    TObjectPtr<USEPSepUnlockGiveItem> SEPGiveUnlock;

    /** 解锁这些建造配方—— HUB 卡片解锁区渲染的就是它。 */
    UPROPERTY()
    TObjectPtr<USEPSepUnlockRecipe> SEPUnlockRecipes;
};

/**
 * 每个里程碑一个独立 UClass（注册给 SML 的是类，数据挂在类 CDO 上）。
 * 刻意不用宏生成：UHT 对宏里套 UCLASS支持不稳。
 */
UCLASS()
class USEPSepMilestone_T0 : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_T0();
};

UCLASS()
class USEPSepMilestone_SAM : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_SAM();
};

UCLASS()
class USEPSepMilestone_Quartz : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Quartz();
};

/** 菌丝体逆向配方专属里程碑（不挂石英，单独做一个里程碑）。
 * 解锁生物质→菌丝体逆向配方（菌丝体供 MAM 研究与六矿防护涂层配方）。
 * 无节点解锁，纯配方奖励。 */
UCLASS()
class USEPSepMilestone_Mycelia : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Mycelia();
};

UCLASS()
class USEPSepMilestone_Caterium : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Caterium();
};

UCLASS()
class USEPSepMilestone_Coal : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Coal();
};

UCLASS()
class USEPSepMilestone_Sulfur : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Sulfur();
};

UCLASS()
class USEPSepMilestone_Oil : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Oil();
};

UCLASS()
class USEPSepMilestone_Geyser : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Geyser();
};

UCLASS()
class USEPSepMilestone_Bauxite : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Bauxite();
};

UCLASS()
class USEPSepMilestone_Uranium : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Uranium();
};

UCLASS()
class USEPSepMilestone_Nitrogen : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Nitrogen();
};

/**
 * 高纯节点解锁里程碑（T6 高纯节点需要玩家自己花费材料解锁）。
 * HUB T6 档，花费能量碎片购买；购买后解锁全部资源的高纯（纯净）节点配方
 * （生物质除外——生物质只有中纯一档）。玩家买了后由 SEPNodeRepairSubsystem
 * 按该资源普通纯度已解锁逐个补发高纯配方。
 */
UCLASS()
class USEPSepMilestone_PureNodes : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_PureNodes();
};

// ---------------------------------------------------------------------------
// 六矿里程碑（ 设计表：锌T1/钛T3/镁T4/镭T8/深钇·星尘T10→HUB T9）
// 深钇/星尘写 T10 是设计表笔误——原版 HUB 只有 0~9 档（probe_milestone2.log 实证），
// 按终局意图落到 HUB T9。
// ---------------------------------------------------------------------------
UCLASS()
class USEPSepMilestone_Zinc : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Zinc();
};

/** 新建：T2 锌线成型（装配站 T2 机器解锁的锌零件：锌螺丝/镀锌铁板/镀锌钢板/锌综合零件）。 */
UCLASS()
class USEPSepMilestone_ZincT2 : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_ZincT2();
};

UCLASS()
class USEPSepMilestone_Titanium : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Titanium();
};

UCLASS()
class USEPSepMilestone_Magnesium : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Magnesium();
};

UCLASS()
class USEPSepMilestone_Radium : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Radium();
};

UCLASS()
class USEPSepMilestone_DeepYttrium : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_DeepYttrium();
};

UCLASS()
class USEPSepMilestone_Stardust : public USEPSepMilestoneSchematic
{
    GENERATED_BODY()
public:
    USEPSepMilestone_Stardust();
};
