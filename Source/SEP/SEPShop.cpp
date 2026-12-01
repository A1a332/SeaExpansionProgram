#include "SEPShop.h"

#include "FGUnlockSubsystem.h"            // AFGUnlockSubsystem（Unlock 参数 / GetWorld）
#include "FGCharacterPlayer.h"             // AFGCharacterPlayer::GetInventory（解锁发物品）
#include "Kismet/GameplayStatics.h"        // UGameplayStatics::GetPlayerCharacter
#include "SEPResourceNodes.h"        // SEPLoadItemClass（蓝图类必须补 _C）

#include "UObject/UObjectGlobals.h"        // LoadClass
#include "UObject/UnrealType.h"             // FArrayProperty（反射清 mItemsToGive，同进程换图崩溃修复）
#include "UObject/Class.h"                  // UClass::GetDerivedClasses（运行时按名字搜原版描述符）
#include "UObject/SoftObjectPath.h"
#include "Resources/FGItemDescriptor.h"    // UFGItemDescriptor
#include "FGResourceSinkSettings.h"        // UFGResourceSinkSettings::GetCouponClass()
#include "FGSchematicManager.h"            // AFGSchematicManager（诊断：查条目在管理器里的真实状态）
#include "Unlocks/FGUnlockGiveItem.h"       // UFGUnlockGiveItem::GetItemsToGive()
#include "Styling/SlateBrush.h"             // FSlateBrush / ESlateBrushImageType（给商店条目/分栏设图标）
#include "Engine/Texture2D.h"                // UTexture2D（分栏图标：LoadObject 加载已 cook 的 /SEP/UI/T_SeaIcon）

DEFINE_LOG_CATEGORY_STATIC(LogSEPShop, Log, All);

// ★2026-11-24 同进程换图崩溃根治：
// SML 的 AutoRegisterUnlockReferences 每次注册都遍历 give-unlock 的 mItemsToGive。
// CDO 跨世界存活，第二次换图时这里残留着上一次 configure 填的引用（部分已失效）
// ⇒ SML 读到野指针崩 -1（日志：Attempt to add a Reference to an invalid object from
// /Script/SEP.SEPSepShop_*）。修法：每次 configure 开头反射清空 mItemsToGive，
// 再由 configure 用当次 LoadClass 的有效类重新填。文件级 static，不改 .h。
static void SEPResetGiveItems(UFGUnlockGiveItem* Unlock)
{
    if (!Unlock)
    {
        return;
    }
    if (FArrayProperty* ArrProp = FindFProperty<FArrayProperty>(Unlock->GetClass(), TEXT("mItemsToGive")))
    {
        FScriptArrayHelper_InContainer Helper(ArrProp, Unlock);
        const int32 Before = Helper.Num();
        Helper.EmptyValues();
        if (Before > 0)
        {
            UE_LOG(LogSEPShop, Warning, TEXT("[SEPShop] reset mItemsToGive: %d stale item ref(s) cleared"), Before);
        }
    }
}

// --------------------------------------------------------------------------- //
// 一次性诊断定位（有分栏、没物品、没图标）：把 SEP 商店条目在 schematic manager
// 里的真实状态打出来 —— 注册到 mAllSchematics 了没有 / 可见了没有 / 分类指向谁 /
// 价格条数 / 发放条目条数 / give-item 条数。改完诊直接定位断在哪一环。
// --------------------------------------------------------------------------- //
void SEPSepDiagnoseShop(UWorld* World)
{
    if (!World)
    {
        return;
    }
    AFGSchematicManager* SM = AFGSchematicManager::Get(World);
    if (!SM)
    {
        UE_LOG(LogSEPShop, Warning, TEXT("[SEPShop] diagnose: schematic manager not found"));
        return;
    }

    TArray<TSubclassOf<UFGSchematic>> AllRS;
    TArray<TSubclassOf<UFGSchematic>> VisRS;
    SM->GetAllSchematicsOfType(ESchematicType::EST_ResourceSink, AllRS);
    SM->GetAllVisibleSchematicsOfType(ESchematicType::EST_ResourceSink, VisRS);

    const TArray<TSubclassOf<UFGSchematic>>& Classes = SEPSepShopSchematicClasses();
    int32 InAll = 0;
    int32 InVis = 0;
    for (const TSubclassOf<UFGSchematic>& Cls : Classes)
    {
        const bool bAll = Cls && AllRS.Contains(Cls);
        const bool bVis = Cls && VisRS.Contains(Cls);
        if (bAll) { ++InAll; }
        if (bVis) { ++InVis; }
        const ESchematicState St = UFGSchematic::GetSchematicState(Cls, World);
        const bool bPurchased = Cls && SM->IsSchematicPurchased(Cls);
        const bool bRepeat = Cls && UFGSchematic::IsRepeatPurchasesAllowed(Cls);
        UE_LOG(LogSEPShop, Warning,
            TEXT("[SEPShop] diag '%s': inAll=%d inVis=%d state=%d purchased=%d repeat=%d"),
            Cls ? *Cls->GetName() : TEXT("NULL"),
            bAll ? 1 : 0, bVis ? 1 : 0, (int32)St, bPurchased ? 1 : 0, bRepeat ? 1 : 0);
        // 分类 / 价格 / 发放 这些字段在 UFGSchematic 里是 protected，只能由派生类成员读，
        // 所以交给 CDO 自己的 SEPDiagnoseSelf() 打印。
        if (Cls)
        {
            if (const USEPSepShopSchematicBase* CDO = Cast<USEPSepShopSchematicBase>(Cls->GetDefaultObject()))
            {
                CDO->SEPDiagnoseSelf();
            }
        }
    }

    // 原版 ResourceSink 商品对照：取一个非 SEP的 ResourceSink 商品，看它的 state/purchased/repeat。
    // 原版正常应是 state=2(Available)/purchased=0；若原版如此而我们 state=1/purchased=1，
    // 即坐实被当成已购买 → GetAvailableNonPurchasedSchematicsOfTypes 过滤掉这条根因。
    for (const TSubclassOf<UFGSchematic>& Cls : AllRS)
    {
        if (!Cls) { continue; }
        if (Cast<USEPSepShopSchematicBase>(Cls->GetDefaultObject())) { continue; } // 跳过 SEP 自己的
        const ESchematicState St = UFGSchematic::GetSchematicState(Cls, World);
        const bool bPurchased = SM->IsSchematicPurchased(Cls);
        const bool bRepeat = UFGSchematic::IsRepeatPurchasesAllowed(Cls);
        UE_LOG(LogSEPShop, Warning,
            TEXT("[SEPShop] diag VANILLA-REF '%s': state=%d purchased=%d repeat=%d"),
            *Cls->GetName(), (int32)St, bPurchased ? 1 : 0, bRepeat ? 1 : 0);
        break; // 只看一个就够
    }

    UE_LOG(LogSEPShop, Warning,
        TEXT("[SEPShop] diag summary: our=%d inAll=%d inVis=%d (mgr allRS=%d visRS=%d)"),
        Classes.Num(), InAll, InVis, AllRS.Num(), VisRS.Num());

    // 对照：管理器里到底有哪些 ResourceSink 分类（看 SEP 分类在不在、里面几条）
    // 同时把子分类桶打出来：商店的 FSchematicCategoryData = 分栏 → 子分类桶 → 商品。
    // 如果分栏在、但没有任何子分类桶（或桶里没我们的商品），就说明是没挂进子分类被丢掉了。
    TArray<FSchematicCategoryData> Cats;
    SM->GetVisibleSchematicCategoryData(ESchematicType::EST_ResourceSink, Cats);
    int32 OurFoundInBuckets = 0;
    for (const FSchematicCategoryData& C : Cats)
    {
        int32 Total = 0;
        for (const FSchematicSubCategoryData& SC : C.SchematicSubCategoryData)
        {
            Total += SC.Schematics.Num();
            for (const TSubclassOf<UFGSchematic>& S : SC.Schematics)
            {
                if (S && Cast<USEPSepShopSchematicBase>(S->GetDefaultObject()))
                {
                    ++OurFoundInBuckets;
                }
            }
        }
        UE_LOG(LogSEPShop, Warning,
            TEXT("[SEPShop] diag category: %s  buckets=%d totalSchematics=%d"),
            C.SchematicCategory ? *C.SchematicCategory->GetName() : TEXT("NULL"),
            C.SchematicSubCategoryData.Num(), Total);

        // 每条分栏只打前 4 个桶（防止刷屏），带桶名 + 该桶商品数。
        int32 Shown = 0;
        for (const FSchematicSubCategoryData& SC : C.SchematicSubCategoryData)
        {
            if (Shown++ >= 4) { break; }
            UE_LOG(LogSEPShop, Warning,
                TEXT("[SEPShop]   bucket: %s  n=%d"),
                SC.SchematicSubCategory ? *SC.SchematicSubCategory->GetName() : TEXT("NULL"),
                SC.Schematics.Num());
        }
    }
    UE_LOG(LogSEPShop, Warning,
        TEXT("[SEPShop] diag buckets: our schematics found in category buckets = %d / %d"),
        OurFoundInBuckets, Classes.Num());
}


namespace
{
    /**
 * 优惠券（商店唯一货币）。
 * 一手：原版商店条目 mCost 里放的就是它（probe_shop3.log:
 * Desc_ResourceSinkCoupon x N）。优先问设置类要，拿不到再退回硬编码路径。
 */
    const TCHAR* GSEPCouponPath =
        TEXT("/Game/FactoryGame/Resource/Parts/ResourceSinkCoupon/Desc_ResourceSinkCoupon.Desc_ResourceSinkCoupon");

    UClass* ResolveCouponClass()
    {
        if (UClass* FromSettings = UFGResourceSinkSettings::GetCouponClass())
        {
            return FromSettings;
        }
        UClass* Fallback = SEPLoadItemClass(GSEPCouponPath);
        if (!Fallback)
        {
            UE_LOG(LogSEPShop, Error, TEXT("[SEPShop] coupon class unresolved (%s)"), GSEPCouponPath);
        }
        return Fallback;
    }
}

// --------------------------------------------------------------------------- //
// 商品表（价格 = 设计草案单价 x 数量，全部折成整 10 券，单价严格对齐）
// --------------------------------------------------------------------------- //
const TArray<FSEPShopProduct>& SEPSepShopProducts()
{
    static const TArray<FSEPShopProduct> Table = []()
    {
        TArray<FSEPShopProduct> T;

        auto Add = [&T](const TCHAR* Key, const TCHAR* Name, const TCHAR* Desc,
                        const TCHAR* ItemPath, int32 Amount, int32 Price, float Priority)
        {
            FSEPShopProduct& P = T.AddDefaulted_GetRef();
            P.Key = FName(Key);
            P.DisplayName = Name;
            P.Description = Desc;
            P.ItemClassPath = ItemPath;
            P.Amount = Amount;
            P.Price = Price;
            P.MenuPriority = Priority;
        };

        // 物品路径全部是 在编辑器里按显示名反查出来的真路径
        // （probe_items3.log），不是凭印象写的。注意原版命名和中文叫法不一致：
        // 蓝蛞蝓 = Desc_Crystal / 黄蛞蝓 = Desc_Crystal_mk2 / 紫蛞蝓 = Desc_Crystal_mk3
        // 能量碎片 = Desc_CrystalShard
        // 索莫晶体 = Desc_WAT1 / 梅瑟尔球 = Desc_WAT2
        // 绿石果 = Desc_Nut（Beryl Nut）/ 古莓 = Desc_Berry（Paleberry）
        // 培根伞菌 = Desc_Shroom（Bacon Agaric，在 DesertShroom 目录下）
        // 硬盘 = Desc_HardDrive（在 CrashSites 目录下）

        // 名称 / 数量 / 券价（ ，照原版零件栏写法，给了原版截图）：
        // - 名称：**只写物品名**，不带×N 个 · N 券后缀。
        // 原版零件栏卡片就是铁板 / 铁棒 / 螺丝…，券数由卡片下方的券 × N自动渲染
        // （来自 mCost），名称里再写一遍会和券标重复。
        // - 数量：每份一律 **1 个**（原版基础零件就是 1 券换 1 个；明确数量都是1个）。
        // - 券价：蓝 1 / 黄 5 / 紫 10 / 索莫 5 / 梅瑟尔 5 / 绿石果 1 / 古莓 1 / 培根伞菌 1 /
        // 硬盘 5 / 能量碎片 1（ 修正：紫/黄放反，紫=10 黄=5，按原版碎片数 黄2/紫5 定贵贱）
        Add(TEXT("Shard"), TEXT("能量碎片"),
            TEXT("研究资源节点用的能量碎片。"),
            TEXT("/Game/FactoryGame/Resource/Environment/Crystal/Desc_CrystalShard.Desc_CrystalShard"),
            1, 1, 0.f);

        Add(TEXT("SlugBlue"), TEXT("蓝蛞蝓"),
            TEXT("蓝色能量蛞蝓，可在工作台合成能量碎片。"),
            TEXT("/Game/FactoryGame/Resource/Environment/Crystal/Desc_Crystal.Desc_Crystal"),
            1, 1, 1.f);

        Add(TEXT("SlugPurple"), TEXT("紫蛞蝓"),
            TEXT("紫色能量蛞蝓，最稀有，可合成最多能量碎片（5个）。"),
            TEXT("/Game/FactoryGame/Resource/Environment/Crystal/Desc_Crystal_mk3.Desc_Crystal_mk3"),
            1, 10, 2.f);

        Add(TEXT("SlugYellow"), TEXT("黄蛞蝓"),
            TEXT("黄色能量蛞蝓，可合成能量碎片（2个）。"),
            TEXT("/Game/FactoryGame/Resource/Environment/Crystal/Desc_Crystal_mk2.Desc_Crystal_mk2"),
            1, 5, 3.f);

        Add(TEXT("Somersloop"), TEXT("索莫晶体"),
            TEXT("索莫晶体，可给建筑增幅。"),
            TEXT("/Game/FactoryGame/Prototype/WAT/Desc_WAT1.Desc_WAT1"),
            1, 5, 4.f);

        Add(TEXT("MercerSphere"), TEXT("梅瑟尔球"),
            TEXT("梅瑟尔球，可用于研究。"),
            TEXT("/Game/FactoryGame/Prototype/WAT/Desc_WAT2.Desc_WAT2"),
            1, 5, 5.f);

        Add(TEXT("BerylNut"), TEXT("绿石果"),
            TEXT("绿石果，可食用。"),
            TEXT("/Game/FactoryGame/Resource/Environment/Nut/Desc_Nut.Desc_Nut"),
            1, 1, 6.f);

        Add(TEXT("Paleberry"), TEXT("古莓"),
            TEXT("古莓，可食用。"),
            TEXT("/Game/FactoryGame/Resource/Environment/Berry/Desc_Berry.Desc_Berry"),
            1, 1, 7.f);

        Add(TEXT("BaconAgaric"), TEXT("培根伞菌"),
            TEXT("培根伞菌，可食用。"),
            TEXT("/Game/FactoryGame/Resource/Environment/DesertShroom/Desc_Shroom.Desc_Shroom"),
            1, 1, 8.f);

        Add(TEXT("HardDrive"), TEXT("硬盘"),
            TEXT("硬盘，可在 MAM 里兑换替代配方。"),
            TEXT("/Game/FactoryGame/Resource/Environment/CrashSites/Desc_HardDrive.Desc_HardDrive"),
            1, 5, 9.f);

        // 外星生物群 4 种巨兽残骸，按稀有度 1/2/3/5 券。类路径由编辑器按显示名反查。
        Add(TEXT("HogParts"), TEXT("野猪残骸"),
            TEXT("外星巨兽野猪的残骸，MAM 外星生物研究材料。"),
            TEXT("/Game/FactoryGame/Resource/Parts/AnimalParts/Desc_HogParts.Desc_HogParts"),
            1, 1, 10.f);

        Add(TEXT("HatcherParts"), TEXT("孵化者残骸"),
            TEXT("外星巨兽孵化者的残骸，MAM 外星生物研究材料。"),
            TEXT("/Game/FactoryGame/Resource/Parts/AnimalParts/Desc_HatcherParts.Desc_HatcherParts"),
            1, 2, 11.f);

        Add(TEXT("StingerParts"), TEXT("刺螫残骸"),
            TEXT("外星巨兽刺螫的残骸，MAM 外星生物研究材料。"),
            TEXT("/Game/FactoryGame/Resource/Parts/AnimalParts/Desc_StingerParts.Desc_StingerParts"),
            1, 3, 12.f);

        Add(TEXT("SpitterParts"), TEXT("喷射者残骸"),
            TEXT("外星巨兽喷射者的残骸，MAM 外星生物研究材料。"),
            TEXT("/Game/FactoryGame/Resource/Parts/AnimalParts/Desc_SpitterParts.Desc_SpitterParts"),
            1, 5, 13.f);

        return T;
    }();

    return Table;
}

static const FSEPShopProduct* FindShopProduct(FName Key)
{
    for (const FSEPShopProduct& P : SEPSepShopProducts())
    {
        if (P.Key == Key)
        {
            return &P;
        }
    }
    return nullptr;
}

// --------------------------------------------------------------------------- //
// 分栏（tab）
// --------------------------------------------------------------------------- //
USEPSepShopCategory::USEPSepShopCategory()
{
    // 商店分栏显示名。在 明确商店的 SEP 栏。
    mDisplayName = FText::FromString(TEXT("SEP"));
    // 排到最后（原版 Equipment 是 8，给足空间不插队）。
    mMenuPriority = 1000.f;
    // 图标在 SEPConfigureProduct() 里统一由商品图标补上（构造函数期不能 LoadClass）。
}

void USEPSepShopCategory::SEPSetIcon(UTexture2D* Icon)
{
    if (!Icon)
    {
        return;
    }
    SEPIconTexture = Icon;   // 强引用持有，防止 GC 回收后 Slate 绘制解引用野指针（崩溃根因）
    FSlateBrush B;
    B.SetResourceObject(Icon);
    B.ImageType = ESlateBrushImageType::FullColor;   // 运行时必须显式 FullColor，否则刷不出来
    mCategoryIcon = B;
}

// --------------------------------------------------------------------------- //
// 给物品的 unlock
// --------------------------------------------------------------------------- //
USEPSepUnlockGiveItem::USEPSepUnlockGiveItem()
{
    // mItemsToGive 在 SEPConfigureProduct() 里填（构造期不能 LoadClass）。
}

// 可重复购买（ 需要重复买的那种）。
// UFGSchematic::IsRepeatPurchasesAllowed schematic 里**每个** unlock 都允许重复购买；
// UFGUnlock 的默认实现返回 false ⇒ `repeat=0` ⇒ 商店买一次就变已购买点不动。
// 原版商店条目（probe_shop3.log：ResourceSink_AdvancedAmmoPack / _AmmoPack / _CoffeeCup…）
// unlocks 用的都是 BP_UnlockGiveItem_C，可无限次买；这里用 C++ 覆写达到同样效果。
bool USEPSepUnlockGiveItem::IsRepeatPurchasesAllowed_Implementation() const
{
    return true;
}

// 解锁时真正给物品（没发放生物质，无法发电）。
// 原版 UFGUnlockGiveItem::Unlock 是空桩（AddItemsToGive 也是 {}），
// HUB 里程碑解锁后物品不会自动到账（商店流程有蓝图处理，里程碑没有）。
// ⇒ C++ 覆写 Unlock()，把 mItemsToGive 直接给当前玩家。
void USEPSepUnlockGiveItem::Unlock(class AFGUnlockSubsystem* unlockSubsystem)
{
    Super::Unlock(unlockSubsystem);

    // 修复商店买1给2：商店商品 bGiveOnUnlock=false（原版商店购买链路
    // BP_UnlockGiveItem_C 会给一次货，这里再给就双发）；里程碑 bGiveOnUnlock=true 保持 C++ 给货。
    if (!bGiveOnUnlock)
    {
        return;
    }

    const TArray<FItemAmount> Items = GetItemsToGive();
    if (Items.Num() == 0)
    {
        return;
    }

    // 拿当前玩家（角色背包给物品；FGPlayerController::GiveItemSingle 是 protected 不可外部调）
    UWorld* World = unlockSubsystem ? unlockSubsystem->GetWorld() : nullptr;
    if (!World)
    {
        return;
    }
    if (AFGCharacterPlayer* Player = Cast<AFGCharacterPlayer>(
            UGameplayStatics::GetPlayerCharacter(World, 0)))
    {
        UFGInventoryComponent* Inv = Player->GetInventory();
        if (!Inv)
        {
            UE_LOG(LogSEPShop, Error, TEXT("[SEPUnlockGiveItem] player inventory is null"));
            return;
        }
        for (const FItemAmount& Item : Items)
        {
            if (!Item.ItemClass)
            {
                continue;
            }
            Inv->AddStack(FInventoryStack(Item.Amount, Item.ItemClass));
            UE_LOG(LogSEPShop, Warning,
                TEXT("[SEPUnlockGiveItem] unlock gave %d x %s"),
                Item.Amount, *Item.ItemClass->GetName());
        }
    }
}

// --------------------------------------------------------------------------- //
// 商店商品基类
// --------------------------------------------------------------------------- //
USEPSepShopSchematicBase::USEPSepShopSchematicBase()
{
    // 只是兜底默认值；真正数据在 SEPConfigureProduct() 里盖上去。
    mType = ESchematicType::EST_ResourceSink;
    mTechTier = 1;
    mMenuPriority = 0.f;
    // 必须 false（ ，一手实证）：probe_shop3.log 里原版 ResourceSink 商店商品
    // 三种全为 mIsPlayerSpecific=False（会话级），Smart_Factory 能正常上架的商店条目也是 false。
    // 之前误设 true（per-player）→ GetVisibleSchematicCategoryData 在无具体玩家上下文下构建商店
    // 分类，对 per-player 商品无法判定归属玩家 → 视为 Locked/不可用 → 从分栏过滤 →
    // totalSchematics=0（空栏）。改回 false 才与原版一致、商店才显示。
    mIsPlayerSpecific = false;
    mTimeToComplete = 0.f;

    // 购买后给物品必须是 CDO 的默认子对象（构造函数里建），
    // 运行时 NewObject 再塞进 mUnlocks 会让商店/HUB 渲染与读档构造崩溃。
    if (!USEPSepUnlockGiveItem::StaticClass()->HasAnyClassFlags(CLASS_Abstract))
    {
        SEPBuyUnlock = CreateDefaultSubobject<USEPSepUnlockGiveItem>(TEXT("SEPBuyUnlock"));
        if (SEPBuyUnlock)
        {
            mUnlocks.Add(SEPBuyUnlock);
        }
    }
}

void USEPSepShopSchematicBase::SEPDiagnoseSelf() const
{
    int32 GiveItems = 0;
    if (mUnlocks.Num() > 0)
    {
        if (const UFGUnlockGiveItem* G = Cast<UFGUnlockGiveItem>(mUnlocks[0]))
        {
            GiveItems = G->GetItemsToGive().Num();
        }
    }
    FString SubCatNames;
    for (const TSubclassOf<UFGSchematicCategory>& SC : mSubCategories)
    {
        SubCatNames += SC ? SC->GetName() : TEXT("NULL");
        SubCatNames += TEXT("|");
    }
    UE_LOG(LogSEPShop, Warning,
        TEXT("[SEPShop] self '%s': category=%s subcats=%d [%s] playerSpecific=%d cost=%d unlocks=%d giveItems=%d"),
        *GetName(),
        mSchematicCategory ? *mSchematicCategory->GetName() : TEXT("NULL"),
        mSubCategories.Num(),
        *SubCatNames,
        mIsPlayerSpecific ? 1 : 0,
        mCost.Num(),
        mUnlocks.Num(),
        GiveItems);
}

// 兜底：运行时按名字搜原版平台建筑描述符图标（无海水；仅当 /SEP/UI/T_SeaIcon 加载失败时退回）。
static UTexture2D* SEPFindOceanPlatformIcon()
{
    TArray<UClass*> Derived;
    GetDerivedClasses(UFGItemDescriptor::StaticClass(), Derived);
    for (UClass* C : Derived)
    {
        if (!C)
        {
            continue;
        }
        const FString Name = C->GetName();
        if (Name.Contains(TEXT("Platform")) && !Name.Contains(TEXT("Train")))
        {
            TSubclassOf<UFGItemDescriptor> DescClass(C);
            if (UTexture2D* Tex = UFGItemDescriptor::GetSmallIcon(DescClass))
            {
                UE_LOG(LogSEPShop, Warning, TEXT("[SEPShop] ocean-platform icon resolved (fallback) -> %s"), *Name);
                return Tex;
            }
        }
    }
    UE_LOG(LogSEPShop, Warning, TEXT("[SEPShop] ocean-platform icon NOT found (SEP tab falls back to last product icon)"));
    return nullptr;
}

// 分栏图标：直接加载 mod 自带、已 cook 打包的贴图 /SEP/UI/T_SeaIcon
// （源文件 Content/UI/T_SeaIcon.uasset，随 SEP 的 pak 一起发布，已在游戏侧 utoc 里查到）。
// 不再运行时程序化生成纹理（ 定，一手崩溃栈实证）：
// UTexture2D::CreateTransient 出来的是瞬态对象，被 FSlateBrush 持有后
// 一旦被 GC 回收 / 标记销毁，Slate 绘制时
// SImage::OnPaint → FSlateDrawElement::MakeBox → ShouldCull → IsResourceObjectValid
// → FName::ToString 就会读已失效的名字/资源
// ⇒ EXCEPTION_ACCESS_VIOLATION（读 0x38 / 0x1fffe，两次崩溃都是这个形状）。
// 加载已 cook 的资产与游戏自带图标同类，不会悬空。
// 兜底：资产加载失败时退回原版平台建筑图标（无海水，但不会崩）。
static UTexture2D* SEPResolveCategoryIcon()
{
    if (UTexture2D* AssetTex = LoadObject<UTexture2D>(nullptr, TEXT("/SEP/UI/T_SeaIcon.T_SeaIcon")))
    {
        UE_LOG(LogSEPShop, Warning, TEXT("[SEPShop] category icon = /SEP/UI/T_SeaIcon (cooked asset)"));
        return AssetTex;
    }
    UE_LOG(LogSEPShop, Warning,
        TEXT("[SEPShop] category icon /SEP/UI/T_SeaIcon load FAILED -> fallback vanilla platform icon"));
    return SEPFindOceanPlatformIcon();
}

bool USEPSepShopSchematicBase::SEPConfigureProduct()
{
    const FSEPShopProduct* P = FindShopProduct(SEPProductKey);
    if (!P)
    {
        UE_LOG(LogSEPShop, Error,
            TEXT("[SEPShop] product key '%s' not found in table (%s)"),
            *SEPProductKey.ToString(), *GetName());
        return false;
    }

    // ★2026-11-24 去掉 early-return guard：同进程换图时 CDO 跨世界存活，
    // mItemsToGive 里残留上次引用会导致 SML 第二次注册崩 -1。
    // 现在每次都刷新——先清空 give items，再用当次 LoadClass 的类重填。
    // 本函数其余都是 Reset+Add 幂等赋值，重复执行安全。
    SEPResetGiveItems(SEPBuyUnlock);

    UClass* ItemClass = SEPLoadItemClass(P->ItemClassPath);
    if (!ItemClass)
    {
        UE_LOG(LogSEPShop, Error,
            TEXT("[SEPShop] '%s': could not load item class %s"),
            *P->Key.ToString(), *P->ItemClassPath);
        return false;
    }

    // 铁律：TSubclassOf 构造只判类非空、不做 IsChildOf 校验；
    // 外部来源的类（LoadClass<UObject> 加载的原版蓝图类）若是裸包装成
    // TSubclassOf<UFGItemDescriptor>，读 CDO 字段（GetSmallIcon/GetItemName 等）
    // 会踩错偏移 → 加载即 AV 崩。必须先确认是 UFGItemDescriptor 子类再继续，
    // 否则跳过该条目并报错（不能崩游戏）。
    if (!ItemClass->IsChildOf(UFGItemDescriptor::StaticClass()))
    {
        UE_LOG(LogSEPShop, Error,
            TEXT("[SEPShop] '%s': item class %s is NOT a UFGItemDescriptor (parent=%s) -> SKIPPED (would crash GetSmallIcon/AddStack)"),
            *P->Key.ToString(), *ItemClass->GetName(),
            *ItemClass->GetSuperClass()->GetName());
        return false;
    }
    // 通过校验后建一次类型正确的TSubclassOf（此后全函数只用这个，不再裸包装裸 UClass*）。
    // TSubclassOf 构造在类类型正确时是安全的（不触发校验）；Get() 才是运行期类型校验点。
    // 用同一变量喂 GetSmallIcon / FItemAmount，杜绝裸 UClass* 混进 TSubclassOf 上下文。
    const TSubclassOf<UFGItemDescriptor> SafeItemClass(ItemClass);
    if (!SafeItemClass.Get())
    {
        UE_LOG(LogSEPShop, Error,
            TEXT("[SEPShop] '%s': item class %s failed TSubclassOf type-check after IsChildOf -> SKIPPED"),
            *P->Key.ToString(), *ItemClass->GetName());
        return false;
    }

    UClass* CouponClass = ResolveCouponClass();
    if (!CouponClass)
    {
        return false;
    }

    // ---- 与原版商店条目一字不差的结构（probe_shop3.log 对照）----
    mType = ESchematicType::EST_ResourceSink;
    mTechTier = 1;                                   // 原版商店条目一致
    mMenuPriority = P->MenuPriority;
    mDisplayName = FText::FromString(P->DisplayName);
    mDescription = FText::FromString(P->Description);
    mSchematicCategory = USEPSepShopCategory::StaticClass();   // → 商店里的SEP分栏
    // 关键（ 二次定位，一手）：商店分栏数据 FSchematicCategoryData 是
    // 分栏(SchematicCategory) → 子分类桶(FSchematicSubCategoryData) → 商品清单两层结构，
    // GetVisibleSchematicCategoryData 只把挂进子分类桶的商品算进 totalSchematics。
    // 我们的商品之前 mSubCategories 留空（ subcats=0）→ 分栏名出来了但里面 0 件商品
    // （ diag category: SEPSepShopCategory totalSchematics=0，肉眼就是空栏）。
    // 原版每条 ResourceSink 商品都填了 mSubCategories，这里补上（用同一个分栏类当子分类桶）。
    mSubCategories.Reset();
    mSubCategories.Add(USEPSepShopCategory::StaticClass());
    // 必须 false（ 一手实证）：原版 ResourceSink 商店商品全为 mIsPlayerSpecific=False
    // （probe_shop3.log），Smart_Factory 正常上架的条目同样 false。
    // 之前这里被写成 true（per-player）→ GetVisibleSchematicCategoryData 无玩家上下文下无法判定
    // 归属玩家 → 视为不可用被过滤 → 商店 SEP 分栏 totalSchematics=0（空栏）。
    // 这就是SEP 栏没有内容的真正根因。
    mIsPlayerSpecific = false;
    mTimeToComplete = 0.f;

    // 价格 = 优惠券
    mCost.Reset();
    mCost.Add(FItemAmount(CouponClass, P->Price));

    // 购买后给的物品：填进构造函数里建好的默认子对象（不要 Reset mUnlocks，否则会把它丢掉）。
    if (SEPBuyUnlock)
    {
        SEPBuyUnlock->AddItemsToGive({ FItemAmount(SafeItemClass, P->Amount) });
        // 修购买后不给货 / MAM 无法研究：之前设 bGiveOnUnlock=false
        // 依赖原版商店链路 BP_UnlockGiveItem_C 会给一次货——但本条目 mUnlocks 挂的是
        // 我们自己的 C++ 子类（USEPSepUnlockGiveItem），不是原版蓝图 unlock，原版链路
        // 不会给它发货 ⇒ 买了背包没货 ⇒ MAM 外星生物研究缺材料无法解锁。
        // SF 商店（Remote_FactoryUpgradeRegistry.cpp:1342）就是 C++ unlock 直接给货且正常，
        // 这里对齐：bGiveOnUnlock=true 由 C++ Unlock() 发货（原版 UFGUnlockGiveItem::Unlock
        // 是空桩，我们的覆写才真正 AddStack）。
        SEPBuyUnlock->bGiveOnUnlock = true;
    }
    else
    {
        UE_LOG(LogSEPShop, Error,
            TEXT("[SEPShop] '%s': SEPBuyUnlock missing (abstract?) -> buying gives nothing"),
            *P->Key.ToString());
    }

    // 商品图标：仍用所售物品的图标（与原版商店一致——每个条目显示它卖的东西的图）。
    // 没有图标会导致商店条目渲染异常（原版已知 bug：缺图标显示不正常），所以必须补。
    // SafeItemClass 已通过 IsChildOf + Get() 双重校验，GetSmallIcon 读 CDO 偏移安全。
    if (UTexture2D* IconTex = UFGItemDescriptor::GetSmallIcon(SafeItemClass))
    {
        FSlateBrush Brush;
        Brush.SetResourceObject(IconTex);
        Brush.ImageType = ESlateBrushImageType::FullColor;
        mSchematicIcon = Brush;
        mSmallSchematicIcon = IconTex;
    }
    else
    {
        UE_LOG(LogSEPShop, Warning,
            TEXT("[SEPShop] '%s': item %s has no small icon -> shop entry may show without icon"),
            *P->Key.ToString(), *ItemClass->GetName());
    }

    // SEP 分栏图标：海洋平台（平台地基 + 海水）观感。
    // 用 mod 自带已 cook 的贴图 /SEP/UI/T_SeaIcon（见 SEPResolveCategoryIcon）；
    // 加载失败才退回原版平台图标。每个商品都设一遍（幂等，同一张资产不重复加载）。
    if (USEPSepShopCategory* CatCDO = Cast<USEPSepShopCategory>(USEPSepShopCategory::StaticClass()->GetDefaultObject()))
    {
        if (UTexture2D* Icon = SEPResolveCategoryIcon())
        {
            CatCDO->SEPSetIcon(Icon);
        }
    }

    UE_LOG(LogSEPShop, Warning,
        TEXT("[SEPShop] configured '%s' -> %s x%d for %d coupon(s), tab=SEP"),
        *P->DisplayName, *ItemClass->GetName(), P->Amount, P->Price);
    return true;
}

// --------------------------------------------------------------------------- //
// 商品类列表 + 统一配置
// --------------------------------------------------------------------------- //
const TArray<TSubclassOf<UFGSchematic>>& SEPSepShopSchematicClasses()
{
    static const TArray<TSubclassOf<UFGSchematic>> Classes = []()
    {
        TArray<TSubclassOf<UFGSchematic>> T;
        T.Add(USEPSepShop_Shard::StaticClass());
        T.Add(USEPSepShop_SlugBlue::StaticClass());
        T.Add(USEPSepShop_SlugPurple::StaticClass());
        T.Add(USEPSepShop_SlugYellow::StaticClass());
        T.Add(USEPSepShop_Somersloop::StaticClass());
        T.Add(USEPSepShop_MercerSphere::StaticClass());
        T.Add(USEPSepShop_BerylNut::StaticClass());
        T.Add(USEPSepShop_Paleberry::StaticClass());
        T.Add(USEPSepShop_BaconAgaric::StaticClass());
        T.Add(USEPSepShop_HardDrive::StaticClass());
        T.Add(USEPSepShop_HogParts::StaticClass());
        T.Add(USEPSepShop_HatcherParts::StaticClass());
        T.Add(USEPSepShop_StingerParts::StaticClass());
        T.Add(USEPSepShop_SpitterParts::StaticClass());
        return T;
    }();
    return Classes;
}

int32 SEPSepConfigureShopSchematics()
{
    int32 Ok = 0;
    for (const TSubclassOf<UFGSchematic>& Cls : SEPSepShopSchematicClasses())
    {
        if (!Cls)
        {
            continue;
        }
        USEPSepShopSchematicBase* CDO = Cast<USEPSepShopSchematicBase>(Cls->GetDefaultObject());
        if (CDO && CDO->SEPConfigureProduct())
        {
            ++Ok;
        }
    }

    UE_LOG(LogSEPShop, Warning,
        TEXT("[SEPShop] shop schematics configured: %d / %d"),
        Ok, SEPSepShopSchematicClasses().Num());
    return Ok;
}

// --------------------------------------------------------------------------- //
// 各商品类的构造：只记 key（数据在 SEPConfigureProduct 里填）
// --------------------------------------------------------------------------- //
USEPSepShop_Shard::USEPSepShop_Shard()             { SEPProductKey = FName(TEXT("Shard")); }
USEPSepShop_SlugBlue::USEPSepShop_SlugBlue()       { SEPProductKey = FName(TEXT("SlugBlue")); }
USEPSepShop_SlugPurple::USEPSepShop_SlugPurple()   { SEPProductKey = FName(TEXT("SlugPurple")); }
USEPSepShop_SlugYellow::USEPSepShop_SlugYellow()   { SEPProductKey = FName(TEXT("SlugYellow")); }
USEPSepShop_Somersloop::USEPSepShop_Somersloop()   { SEPProductKey = FName(TEXT("Somersloop")); }
USEPSepShop_MercerSphere::USEPSepShop_MercerSphere() { SEPProductKey = FName(TEXT("MercerSphere")); }
USEPSepShop_BerylNut::USEPSepShop_BerylNut()       { SEPProductKey = FName(TEXT("BerylNut")); }
USEPSepShop_Paleberry::USEPSepShop_Paleberry()     { SEPProductKey = FName(TEXT("Paleberry")); }
USEPSepShop_BaconAgaric::USEPSepShop_BaconAgaric() { SEPProductKey = FName(TEXT("BaconAgaric")); }
USEPSepShop_HardDrive::USEPSepShop_HardDrive()     { SEPProductKey = FName(TEXT("HardDrive")); }
USEPSepShop_HogParts::USEPSepShop_HogParts()       { SEPProductKey = FName(TEXT("HogParts")); }
USEPSepShop_HatcherParts::USEPSepShop_HatcherParts() { SEPProductKey = FName(TEXT("HatcherParts")); }
USEPSepShop_StingerParts::USEPSepShop_StingerParts() { SEPProductKey = FName(TEXT("StingerParts")); }
USEPSepShop_SpitterParts::USEPSepShop_SpitterParts() { SEPProductKey = FName(TEXT("SpitterParts")); }
