#pragma once

#include "CoreMinimal.h"
#include "FGSchematic.h"               // UFGSchematic / ESchematicType / FItemAmount
#include "FGSchematicCategory.h"       // UFGSchematicCategory（商店分栏 = 这个类的子类）
#include "Unlocks/FGUnlockGiveItem.h"  // UFGUnlockGiveItem
#include "SEPShop.generated.h"

class UFGItemDescriptor;

/**
 * 商店（AWESOME 商店）一件商品的定义。
 *
 * 一手对照（probe_shop3.log，原版商品 CDO 的真实字段）：
 * mType = EST_ResourceSink
 * mTechTier = 1
 * mSchematicCategory = /Game/FactoryGame/Schematics/ResourceSinkShopCategories/SC_RSS_*_C
 * mCost = { Desc_ResourceSinkCoupon x N } ← 价格就是优惠券数量
 * mUnlocks = { BP_UnlockGiveItem_C } 内含 mItemsToGive = { 物品 x 数量 }
 * 我们照这套结构自建，所以商店 UI 不用改一行。
 */
USTRUCT(BlueprintType)
struct FSEPShopProduct
{
    GENERATED_BODY()

    /** 稳定 key（ / 存档 / 蓝图都用它）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Shop")
    FName Key;

    /** 商店里显示的名字（把数量写进名字，玩家一眼知道买到多少）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Shop")
    FString DisplayName;

    /** 商品说明。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Shop")
    FString Description;

    /** 给的物品（完整对象路径）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Shop")
    FString ItemClassPath;

    /** 一次给几个。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Shop")
    int32 Amount = 1;

    /** 一次花多少优惠券（= 单价 x Amount，按设计草案的单价换算）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Shop")
    int32 Price = 10;

    /** 排序，小的在前。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|Shop")
    float MenuPriority = 0.f;
};

/** 商店 SEP 分栏的全部商品（顺序即商店里的顺序）。 */
const TArray<FSEPShopProduct>& SEPSepShopProducts();

/**
 * 商店里的SEP分栏（tab）。
 * 一手：原版分栏就是 UFGSchematicCategory 的子类资产（SC_RSS_*），
 * 名字取 mDisplayName、排序取 mMenuPriority，所以原生 C++ 子类表现一致。
 */
UCLASS()
class USEPSepShopCategory : public UFGSchematicCategory
{
    GENERATED_BODY()

public:
    USEPSepShopCategory();

    /** 给分栏设图标（SEPShop.cpp 在配置商品时统一调；构造函数期不能 LoadClass）。 */
    void SEPSetIcon(UTexture2D* Icon);

    /**
 * 分栏图标（强引用持有）。
 *
 * 图标来源 = mod 自带已 cook 的贴图 /SEP/UI/T_SeaIcon（Content/UI/T_SeaIcon.uasset）。
 * 为什么必须单独存一份 UPROPERTY：
 * FSlateBrush::ResourceObject 只是弱引用语义的绘制数据，Slate 绘制那一刻若对象已被
 * GC 回收，SImage::OnPaint → MakeBox → ShouldCull → IsResourceObjectValid → FName::ToString
 * 会读失效的名字/资源 ⇒ EXCEPTION_ACCESS_VIOLATION。
 * 这里用 UPROPERTY 强引用把图标钉在分栏 CDO 上，CDO 是 root，图标就不会被回收。
 * 绝不用 UTexture2D::CreateTransient 的瞬态纹理做分栏图标（ 崩溃实证）。
 */
    UPROPERTY()
    TObjectPtr<UTexture2D> SEPIconTexture;
};

/**
 * 购买后给物品的 unlock。
 * 一手：原版用 BP_UnlockGiveItem_C（UFGUnlockGiveItem 的蓝图子类）；
 * UFGUnlockGiveItem 本身是 abstract，所以这里自己开一个**具体**的 C++ 子类，
 * 逻辑与蓝图子类完全等价（商店 / 购买流程只认 UFGUnlockGiveItem 这个基类）。
 */
UCLASS()
class USEPSepUnlockGiveItem : public UFGUnlockGiveItem
{
    GENERATED_BODY()

public:
    USEPSepUnlockGiveItem();

    /**
 * 允许重复购买（ 需要重复买的那种）。
 *
 * 一手依据：
 * - UFGSchematic::IsRepeatPurchasesAllowed() 的注释：Returns true if this schematic
 * only contains unlocks that can be purchased more than once（每个 unlock 都为 true）。
 * - 原版商店条目（probe_shop3.log：ResourceSink_AdvancedAmmoPack / ResourceSink_AmmoPack /
 * ResourceSink_CoffeeCup …）的 unlocks 全是 **BP_UnlockGiveItem_C**（蓝图子类），
 * 买完可以继续买；原版零件就是这么买的：券 → 给一包物品，可无限次。
 * - 我们之前用纯 C++ 子类且没重写，UFGUnlock 默认实现返回 false
 * ⇒ `repeat=0` ⇒ 商店买一次就锁死。
 *
 * BlueprintNativeEvent 的 C++ 覆写点是 `_Implementation`。
 */
    virtual bool IsRepeatPurchasesAllowed_Implementation() const override;

    /**
 * 解锁时真正给物品（原版 UFGUnlockGiveItem::Unlock 是空桩，填了不发）。
 * 原版商店流程有蓝图处理给物品，但 HUB 里程碑解锁不经过那套 ⇒ 这里 C++ 直接给。
 *
 * 修复商店买1给2：商店购买走原版商店蓝图链路（BP_UnlockGiveItem_C
 * 会给一次货），商店商品**不能**再用 C++ 给货，否则双发。⇒ 商店商品 bGiveOnUnlock=false
 * （靠原版链路给一次），里程碑 bGiveOnUnlock=true（C++ 给货，HUB 解锁没蓝图链路）。
 */
    virtual void Unlock(class AFGUnlockSubsystem* unlockSubsystem) override;

    /** 是否在 Unlock() 里 C++ 给货：商店=false（靠原版链路），里程碑=true。 */
    UPROPERTY()
    bool bGiveOnUnlock = true;
};

/**
 * SEP 商店商品的基类。
 * ⚠ CDO 构造期不能 LoadClass（模块加载时资源库还没就绪），
 * 所以构造期只记 key，真正的数据在 USPWorldModule 的 CONSTRUCTION 阶段由
 * SEPConfigureProduct() 填进 CDO。
 */
UCLASS(Abstract)
class USEPSepShopSchematicBase : public UFGSchematic
{
    GENERATED_BODY()

public:
    USEPSepShopSchematicBase();

    /** 对应 SEPSepShopProducts() 里的 key（子类构造期填）。 */
    UPROPERTY()
    FName SEPProductKey;

    /**
 * 把本类 CDO 配置成真正的商店条目（幂等：已经有价格就直接返回）。
 * @return 配置成功 true
 */
    bool SEPConfigureProduct();

    /** 诊断：把本 CDO 的分类 / 价格条数 / 发放条目 / give-item 条数打出来（定位商店空栏）。 */
    void SEPDiagnoseSelf() const;

private:
    /**
 * CDO 的购买后给物品默认子对象。
 *
 * 必须在构造函数里 CreateDefaultSubobject，不能在 ConfigureProduct() 里
 * NewObject 塞进 mUnlocks（Instanced 数组里装运行时对象 ⇒ HUB/商店渲染、
 * 读档构造时崩； `EXCEPTION_ACCESS_VIOLATION reading 0x8`，
 * 栈顶 FGUnlockGiveItem.cpp:45）。
 */
    UPROPERTY()
    TObjectPtr<USEPSepUnlockGiveItem> SEPBuyUnlock;
};

/**
 * 每个商品一个独立 UClass —— 注册给 SML 的是类，数据挂在类的 CDO 上。
 * （这里刻意不用宏生成：UHT 对宏里套 UCLASS支持不稳，宁可写开。）
 */
UCLASS()
class USEPSepShop_Shard : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_Shard();
};

UCLASS()
class USEPSepShop_SlugBlue : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_SlugBlue();
};

UCLASS()
class USEPSepShop_SlugPurple : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_SlugPurple();
};

UCLASS()
class USEPSepShop_SlugYellow : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_SlugYellow();
};

UCLASS()
class USEPSepShop_Somersloop : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_Somersloop();
};

UCLASS()
class USEPSepShop_MercerSphere : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_MercerSphere();
};

UCLASS()
class USEPSepShop_BerylNut : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_BerylNut();
};

UCLASS()
class USEPSepShop_Paleberry : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_Paleberry();
};

UCLASS()
class USEPSepShop_BaconAgaric : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_BaconAgaric();
};

UCLASS()
class USEPSepShop_HardDrive : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_HardDrive();
};

// 外星生物群 4 种巨兽残骸商品类。
UCLASS()
class USEPSepShop_HogParts : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_HogParts();
};

UCLASS()
class USEPSepShop_HatcherParts : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_HatcherParts();
};

UCLASS()
class USEPSepShop_StingerParts : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_StingerParts();
};

UCLASS()
class USEPSepShop_SpitterParts : public USEPSepShopSchematicBase
{
    GENERATED_BODY()
public:
    USEPSepShop_SpitterParts();
};

/** 全部商店商品类（顺序与表一致，商店按 mMenuPriority 排）。 */
const TArray<TSubclassOf<UFGSchematic>>& SEPSepShopSchematicClasses();

/**
 * 把所有商品类的 CDO 配置好（可重复调用，内部按需跳过已完成项）。
 * @return 成功配置的条目数
 */
int32 SEPSepConfigureShopSchematics();

/**
 * 一次性诊断（定位有分栏、没物品、没图标）：把 SEP 商店条目在 schematic manager
 * 里的真实状态（注册 / 可见 / 分类 / 价格 / 发放）打出来。仅调试用。
 */
void SEPSepDiagnoseShop(UWorld* World);
