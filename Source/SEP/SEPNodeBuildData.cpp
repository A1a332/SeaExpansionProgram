#include "SEPNodeBuildData.h"

#include "SEPResourceNodes.h"            // 资源表（名称 / 资源路径）
#include "SEPNodeBuildable.h"            // AFGSEPNodeBuildable
#include "SEPNodeHologram.h"             // ASEPSepNodeHologram（建造枪放置全息图）
#include "SEPNodeBuildEntries.h"         // 90 个生成的类
#include "SEPBiomassRecipes.h"           // 已废正向配方类（老存档清理用）
#include "SEPSepMineralChain.h"          // 矿物链配方注册（AddAvailableRecipe，绕开 HUB 奖励区 UI Cast 崩）
#include "FGRecipeManager.h"             // AFGRecipeManager::AddAvailableRecipe
#include "FGSchematicManager.h"          // AFGSchematicManager::GetAllPurchasedSchematics
#include "FGSchematic.h"                 // UFGSchematic::GetUnlocks
#include "Unlocks/FGUnlockRecipe.h"      // UFGUnlockRecipe::GetRecipesToUnlock
#include "Resources/FGItemDescriptor.h"
#include "Engine/Texture2D.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"          // FindFProperty（反射设 mBuildCategory）
#include "UObject/TextProperty.h"        // FTextProperty（诊断读 mDisplayName）
#include "Engine/World.h"
#include "Equipment/FGBuildGun.h"        // AFGBuildGun（建造枪生产者，实现 IFGRecipeProducerInterface）
#include "Internationalization/Internationalization.h"   // 按语言选文案
#include "Internationalization/Culture.h"               // FCulture（GetName 需要完整类型）
#include "SEPLocalize.h"                                // SEPSepLocalize / SEPSepIsChinese

DEFINE_LOG_CATEGORY_STATIC(LogSEPBuild, Log, All);

namespace
{
    /** 建造条目唯一的生成器：建造枪（原版）。一手：/Game/FactoryGame/Equipment/BuildGun/BP_BuildGun。 */
    const TCHAR* GSEPBuildGunPath =
        TEXT("/Game/FactoryGame/Equipment/BuildGun/BP_BuildGun.BP_BuildGun_C");

    /** 间歇泉的特殊计价物：能量碎片。 */
    const TCHAR* GSEPShardPath =
        TEXT("/Game/FactoryGame/Resource/Environment/Crystal/Desc_CrystalShard.Desc_CrystalShard");

    /** 三档造价（对应 不纯 / 普通 / 纯净）。 */
    const int32 GSEPOreCost[3]    = { 100, 500, 1500 };  // 矿石类
    const int32 GSEPShardCost[3]  = { 1, 5, 10 };        // 间歇泉（能量碎片）
    const int32 GSEPBarrelCost[3] = { 100, 500, 1500 };  // 石油 / 氮气（桶装）

    const EResourcePurity GSEPPurities[3] = {
        EResourcePurity::RP_Inpure, EResourcePurity::RP_Normal, EResourcePurity::RP_Pure };

    const TCHAR* GSEPPuritySuffix[3] = { TEXT("不纯"), TEXT("普通"), TEXT("纯净") };
    const TCHAR* GSEPPuritySuffixEn[3] = { TEXT("Impure"), TEXT("Normal"), TEXT("Pure") };

    bool IsBarrelResource(FName Key)
    {
        return Key == FName(TEXT("Oil")) || Key == FName(TEXT("Nitrogen"));
    }

    /**
 * 定：氮气、间歇泉、石油统一建造费用为能量碎片。
 * 这三个资源已经改回原版资源类（液体石油/氮气/间歇泉），再拿它们本身当建造费
 * 既不合理（液体/gas 不能当建材），也和能量碎片的设定不统一。
 */
    bool IsShardCostResource(FName Key)
    {
        return Key == FName(TEXT("Geyser"))
            || Key == FName(TEXT("Oil"))
            || Key == FName(TEXT("Nitrogen"));
    }

    int32 CostFor(FName Key, int32 PurityIndex)
    {
        const int32 P = FMath::Clamp(PurityIndex, 0, 2);
        if (IsShardCostResource(Key)) { return GSEPShardCost[P]; }
        if (IsBarrelResource(Key))    { return GSEPBarrelCost[P]; }   // 已全部走碎片，此处仅作后备
        // 定：草叶中纯节点费用 100（T0 发 200：100 造节点 + 100 留作启动库存）。
        if (Key == FName(TEXT("Leaves")) && P == 1) { return GSEPOreCost[0]; }
        return GSEPOreCost[P];
    }

    FString CostItemPathFor(FName Key)
    {
        // 氮气 / 间歇泉 / 石油：建造费统一为能量碎片（ 定）。
        if (IsShardCostResource(Key))
        {
            return GSEPShardPath;
        }
        if (const FSEPResourceNodeDef* D = USEPResourceNodeSubsystem::Find(Key))
        {
            return D->ResourceClassPath;
        }
        return FString();
    }

    /** 按 key + 纯度反查描述符类（不依赖数组下标，表顺序变了也不会错配）。 */
    TSubclassOf<UFGBuildingDescriptor> FindDescriptorClass(FName Key, EResourcePurity Purity)
    {
        for (const TSubclassOf<UFGBuildingDescriptor>& C : SEPSepNodeDescriptorClasses())
        {
            const USEPSepNodeDescriptorBase* CDO = C ? Cast<USEPSepNodeDescriptorBase>(C->GetDefaultObject()) : nullptr;
            if (CDO && CDO->SEPResourceKey == Key && CDO->SEPPurity == Purity)
            {
                return C;
            }
        }
        return nullptr;
    }

    /** 按 key + 纯度反查配方类。 */
    TSubclassOf<UFGRecipe> FindRecipeClass(FName Key, EResourcePurity Purity)
    {
        for (const TSubclassOf<UFGRecipe>& C : SEPSepNodeRecipeClasses())
        {
            const USEPSepNodeRecipeBase* CDO = C ? Cast<USEPSepNodeRecipeBase>(C->GetDefaultObject()) : nullptr;
            if (CDO && CDO->SEPResourceKey == Key && CDO->SEPPurity == Purity)
            {
                return C;
            }
        }
        return nullptr;
    }

    /**
 * 在继承链上找建造分栏属性。
 *
 * 真名是 `mCategory`（`TSubclassOf<UFGCategory>`），挂在 `UFGItemDescriptor` 上 ——
 * 这是 运行时诊断打出来的，不是猜的：
 * `candidate on FGItemDescriptor: mCategory (TSubclassOf<UFGCategory>)`。
 * 之前按 `mBuildCategory` 找永远找不到（该名字在这个版本不存在），所以
 * 45 个描述符全是 `category 0`，建造枪里就没有SEP 资源节点分栏。
 *
 * 查找顺序：
 * ① 按名 `mBuildCategory`（旧版/其他分支可能叫这个）逐层向上；
 * ② 按名 `mCategory` 逐层向上；
 * ③ 按类型兜底：第一个 `TSubclassOf<UFGCategory>` 的 FClassProperty（MetaClass 为
 * UFGCategory 或其子类）。不依赖名字。
 */
    FObjectPropertyBase* FindBuildCategoryProperty(UClass* DescClass)
    {
        if (!DescClass)
        {
            return nullptr;
        }

        // ① / ② 按名逐层
        static const TCHAR* const Names[] = { TEXT("mBuildCategory"), TEXT("mCategory") };
        for (const TCHAR* PropName : Names)
        {
            for (UClass* C = DescClass; C; C = C->GetSuperClass())
            {
                if (FProperty* Prop = FindFProperty<FProperty>(C, PropName))
                {
                    if (FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop))
                    {
                        UE_LOG(LogSEPBuild, Warning,
                            TEXT("[SEPBuild] build category property '%s' found on %s"),
                            PropName, *C->GetName());
                        return ObjProp;
                    }
                }
            }
        }

        // ③ 按类型：TSubclassOf<UFGCategory>（UFGBuildCategory 是它的子类）
        UClass* const CategoryBase = UFGCategory::StaticClass();
        for (UClass* C = DescClass; C; C = C->GetSuperClass())
        {
            for (TFieldIterator<FProperty> It(C, EFieldIteratorFlags::ExcludeSuper); It; ++It)
            {
                FClassProperty* ClassProp = CastField<FClassProperty>(*It);
                if (!ClassProp)
                {
                    continue;
                }
                UClass* Meta = ClassProp->MetaClass;
                if (Meta && (Meta == CategoryBase || Meta->IsChildOf(CategoryBase)))
                {
                    UE_LOG(LogSEPBuild, Warning,
                        TEXT("[SEPBuild] build category property found by type on %s: %s"),
                        *C->GetName(), *ClassProp->GetName());
                    return ClassProp;
                }
            }
        }
        return nullptr;
    }

    /**
 * 用反射给描述符 CDO 设**子分栏**（`mSubcategories` 数组）。
 *
 * 官方文档（BeginnersGuide/SimpleMod/buildable）：
 * Make sure to select valid Categories and Sub Categories for your buildings!
 * Without this data selected, your building will either not appear in the build gun
 * unless searched for by name, or crash the game when the build gun is opened.
 * ⇒ 只设 mCategory 不够，子分栏也必须有一条，否则就是分栏出来了、里面一个条目都没有。
 * BuildableResourceNodes（Robb 那个 mod）就是每个资源都挂了一个 `BRN_BC_2_*` 子分栏。
 *
 * 注意属性名首字母 C 是小写：真名是 `mSubcategories`（不是 mSubCategories）。
 * 这里两种拼法都试，命中哪个算哪个。
 */
    bool SetSubCategoriesByReflection(UClass* DescClass, UClass* SubCategoryClass)
    {
        if (!DescClass || !SubCategoryClass)
        {
            return false;
        }

        static const TCHAR* const Names[] = { TEXT("mSubcategories"), TEXT("mSubCategories") };
        for (const TCHAR* PropName : Names)
        {
            FArrayProperty* ArrProp = FindFProperty<FArrayProperty>(DescClass, PropName);
            if (!ArrProp)
            {
                continue;
            }

            void* ArrayPtr = ArrProp->ContainerPtrToValuePtr<void>(DescClass->GetDefaultObject());
            FScriptArrayHelper Helper(ArrProp, ArrayPtr);
            if (Helper.Num() == 0)
            {
                Helper.AddValue();
            }
            const FString Path = SubCategoryClass->GetPathName();
            const TCHAR* Imported = ArrProp->Inner->ImportText_Direct(
                *Path, Helper.GetRawPtr(0), DescClass->GetDefaultObject(), 0, nullptr);
            if (Imported)
            {
                return true;
            }
            UE_LOG(LogSEPBuild, Error,
                TEXT("[SEPBuild] %s: setting %s[0] = %s failed"),
                *DescClass->GetName(), PropName, *Path);
        }

        // 找不到就打印候选，别再靠猜
        for (UClass* C = DescClass; C; C = C->GetSuperClass())
        {
            for (TFieldIterator<FProperty> It(C, EFieldIteratorFlags::ExcludeSuper); It; ++It)
            {
                const FString PropName = It->GetName();
                if (PropName.Contains(TEXT("ubcategor")) || PropName.Contains(TEXT("ubCategor")))
                {
                    UE_LOG(LogSEPBuild, Warning,
                        TEXT("[SEPBuild]   subcategory candidate on %s: %s (%s)"),
                        *C->GetName(), *PropName, *It->GetCPPType());
                }
            }
        }
        UE_LOG(LogSEPBuild, Error,
            TEXT("[SEPBuild] no mSubcategories property on %s -> build gun grid stays empty"),
            *DescClass->GetName());
        return false;
    }

    /** 用反射给描述符 CDO 设建造分栏。 */
    bool SetBuildCategoryByReflection(UClass* DescClass, UClass* CategoryClass)
    {
        if (!DescClass || !CategoryClass)
        {
            return false;
        }

        FObjectPropertyBase* ObjProp = FindBuildCategoryProperty(DescClass);
        if (!ObjProp)
        {
            // 诊断：把继承链上所有名字带 "ategory" 的属性打出来，一眼能看出真名。
            for (UClass* C = DescClass; C; C = C->GetSuperClass())
            {
                for (TFieldIterator<FProperty> It(C, EFieldIteratorFlags::ExcludeSuper); It; ++It)
                {
                    const FString PropName = It->GetName();
                    if (PropName.Contains(TEXT("ategory")))
                    {
                        UE_LOG(LogSEPBuild, Warning,
                            TEXT("[SEPBuild]   candidate on %s: %s (%s)"),
                            *C->GetName(), *PropName, *It->GetCPPType());
                    }
                }
            }
            UE_LOG(LogSEPBuild, Error,
                TEXT("[SEPBuild] no build-category property on %s -> build menu category unset"),
                *DescClass->GetName());
            return false;
        }

        ObjProp->SetObjectPropertyValue_InContainer(DescClass->GetDefaultObject(), CategoryClass);
        return true;
    }

    /**
 * 强制图标（原版贴图）， 明确指定：
 * 间歇泉图标使用间歇泉氮气图标使用氮气—— 借它们自己那套原版图，
 * 不要桶装氮气的包装盒图标、也不要能量碎片的图标。
 * 优先级高于借成本物品图标，所以这两个资源永远显示原版图标。
 */
    const TCHAR* SEPForcedIconTexturePath(FName Key)
    {
        if (Key == FName(TEXT("Geyser")))
        {
            return TEXT("/Game/FactoryGame/World/Environment/HotSpring/UI/IconDesc_Geyser_256.IconDesc_Geyser_256");
        }
        if (Key == FName(TEXT("Nitrogen")))
        {
            return TEXT("/Game/FactoryGame/Resource/Parts/PackagedNitrogen/UI/IconDesc_NitrogenGas_256.IconDesc_NitrogenGas_256");
        }
        // 石油（ 石油里程碑奖励区的图不对，当前显示的是能量碎片）：
        // 石油/氮气/间歇泉的建造费用统一改成了能量碎片，于是图标回退逻辑
        // 借成本物品图标把石油条目画成了**能量碎片**。这里直接钉死原油自己的贴图。
        if (Key == FName(TEXT("Oil")))
        {
            return TEXT("/Game/FactoryGame/Resource/RawResources/CrudeOil/UI/LiquidOil_Pipe_256.LiquidOil_Pipe_256");
        }
        // 崩溃修复：锌节点描述符图标**直接指向自创贴图**（T_Icon_ZincOre）。
        // 不再走借资源物品图标——那条链路读 USEPSepZincResource 的 GetSmallIcon，
        // 而资源图标由 SEPApplyIcon 在 CONSTRUCTION 才补，SML 注册/配置时序更早 ⇒ null ⇒
        // HUB 渲染 null 图标 SetTextureParameterValue 崩（0x1000000011 / 0xffffffffffffffff 实证）。
        // 自创贴图在 cook 期就进包，任何时候 LoadObject 都成功，无时序问题。
        if (Key == FName(TEXT("Zinc")))
        {
            return TEXT("/SEP/UI/Icons/T_Icon_ZincOre.T_Icon_ZincOre");
        }
        return nullptr;
    }

    /** 直接把一张贴图设成描述符的大/小图标。 */
    bool CopyIconFromTexture(const TCHAR* TexturePath, UClass* DstDescriptor)
    {
        if (!TexturePath || !DstDescriptor)
        {
            return false;
        }
        UTexture2D* Tex = LoadObject<UTexture2D>(nullptr, TexturePath);
        if (!Tex)
        {
            return false;
        }
        UFGItemDescriptor::SetSmallIcon(DstDescriptor, Tex);
        UFGItemDescriptor::SetBigIcon(DstDescriptor, Tex);
        return true;
    }

    /** 把资源物品的图标拷到我们的建造条目上（建造枪菜单里显示的就是它）。 */
    bool CopyIconFrom(UClass* SrcDescriptor, UClass* DstDescriptor)
    {
        if (!SrcDescriptor || !DstDescriptor)
        {
            return false;
        }
        UTexture2D* Small = UFGItemDescriptor::GetSmallIcon(SrcDescriptor);
        UTexture2D* Big = UFGItemDescriptor::GetBigIcon(SrcDescriptor);
        // 读回验证：GetSmallIcon 直接读 CDO 的 mSmallIcon（TObjectPtr）。
        // 若来源物品图标是 null（如 SEPApplyIcon 反射写没生效），这里就是崩源头。
        if (!Small)
        {
            UE_LOG(LogSEPBuild, Error,
                TEXT("[SEPBuild] CopyIconFrom: source %s has NULL small icon (GetSmallIcon)"),
                *SrcDescriptor->GetName());
        }
        if (Small)
        {
            UFGItemDescriptor::SetSmallIcon(DstDescriptor, Small);
        }
        if (Big)
        {
            UFGItemDescriptor::SetBigIcon(DstDescriptor, Big);
        }
        return Small != nullptr;
    }

    /**
 * 图标兜底：有些资源的主描述符本身没图标（ ：间歇泉 / 氮气 丢图标）。
 * 这里给它们指一个同族但一定有图标的描述符。
 */
    const TCHAR* SEPIconFallbackPath(FName Key)
    {
        // 间歇泉产出能量碎片 -> 借能量碎片的图标（路径已在本文件顶部定义且可用）
        if (Key == FName(TEXT("Geyser")))
        {
            return GSEPShardPath;
        }
        // 氮气：桶装氮气描述符可能没有图标，退到原版氮气（流体）描述符
        if (Key == FName(TEXT("Nitrogen")))
        {
            return TEXT("/Game/FactoryGame/Resource/RawResources/NitrogenGas/Desc_NitrogenGas.Desc_NitrogenGas");
        }
        return nullptr;
    }
}

// --------------------------------------------------------------------------- //
// SEP 建造分栏
// --------------------------------------------------------------------------- //
USEPSepBuildCategory::USEPSepBuildCategory()
{
    // 建造枪最外层的分类名（ ：建造枪那个外层做一个分类，叫资源节点就行）。
    // 文案跟随游戏语言。
    mDisplayName = SEPSepLocalize(TEXT("资源节点"), TEXT("Resource Nodes"));
    mMenuPriority = 1000.f;
    // 图标在 SEPSepConfigureNodeBuildEntries() 里补（构造期不能 LoadObject）。
}

void USEPSepBuildCategory::SEPSetIcon(UTexture2D* Icon)
{
    if (!Icon)
    {
        return;
    }
    // 强引用持有：Slate 画分类图标时只拿 brush 里的裸指针，GC 一收就成野指针。
    SEPCategoryIcon = Icon;

    // ：走**反射**写 `mCategoryIcon`，不直接点成员。
    // 理由：`mCategoryIcon` 是由（probe_shop3.log）在 `UFGSchematicCategory` 的 CDO 上
    // 确认存在的，但本机没有 FactoryGame 头文件可比对 `UFGBuildCategory` 的继承链
    // （两者是否共用同一个 `UFGCategory` 基类）—— 直接点成员万一不在这个类上就是**编译错**。
    // 反射写的好处：属性存在就写进去，不存在只打一行 Error，绝不连累编译。
    UObject* CDO = GetClass()->GetDefaultObject();
    FStructProperty* Prop = CDO
        ? FindFProperty<FStructProperty>(CDO->GetClass(), TEXT("mCategoryIcon"))
        : nullptr;
    if (!Prop || Prop->Struct != FSlateBrush::StaticStruct())
    {
        UE_LOG(LogSEPBuild, Error,
            TEXT("[SEPBuild] build category has no mCategoryIcon(FSlateBrush) -> tab icon stays blank"));
        return;
    }

    FSlateBrush B;
    B.SetResourceObject(Icon);
    // 运行时构造的 brush 必须显式 FullColor，默认 NoImage 会让图标刷不出来（本项目踩过）。
    B.ImageType = ESlateBrushImageType::FullColor;
    B.DrawAs = ESlateBrushDrawType::Image;
    B.ImageSize = FVector2D(64.f, 64.f);

    // 取容器内地址后直接赋值（与 SEPNodeResourceDescriptors.cpp 处理 mInventoryStacks 同源做法，
    // 不依赖 `SetValue_InContainer` 在不同 UE 版本上的签名差异）。
    if (void* ValuePtr = Prop->ContainerPtrToValuePtr<void>(CDO))
    {
        *static_cast<FSlateBrush*>(ValuePtr) = B;
    }

    UE_LOG(LogSEPBuild, Warning,
        TEXT("[SEPBuild] build category icon set from %s (via reflection)"), *Icon->GetName());
}

USEPSepBuildSubCategory::USEPSepBuildSubCategory()
{
    // 兜底用的通用子分栏（正常情况每个资源有自己的子分栏，见 SEPSepBuildSubCategoryClass）。
    mDisplayName = SEPSepLocalize(TEXT("资源节点"), TEXT("Resource Nodes"));
    mMenuPriority = 1000.f;
}

// --------------------------------------------------------------------------- //
// 表
// --------------------------------------------------------------------------- //
const TArray<FSEPNodeBuildEntry>& SEPSepNodeBuildEntries()
{
    static TArray<FSEPNodeBuildEntry> Table = []()
    {
        TArray<FSEPNodeBuildEntry> T;

        float Priority = 0.f;
        const bool bZh = SEPSepIsChinese();
        for (const FSEPResourceNodeDef& D : USEPResourceNodeSubsystem::GetTable())
        {
            const FString CostPath = CostItemPathFor(D.Key);
            if (CostPath.IsEmpty())
            {
                UE_LOG(LogSEPBuild, Error,
                    TEXT("[SEPBuild] '%s' has no cost item path -> entry skipped"), *D.Key.ToString());
                continue;
            }

            // 资源显示名按语言选（英文名由生成器给出，见 SEPSepResourceNameEn）。
            const TCHAR* EnName = SEPSepResourceNameEn(D.Key);
            const FString ResName = bZh
                ? D.DisplayName
                : ((EnName && *EnName) ? FString(EnName) : D.DisplayName);

            // 生物质只有中纯一档（生物质节点T0解锁中纯，且只有中纯
            // 一个节点，无低纯+高纯）—— bThreePurities=false ⇒ 只生成中纯（下标1）条目。
            const int32 NumPurities = D.bThreePurities ? 3 : 1;
            for (int32 PIdx = 0; PIdx < NumPurities; ++PIdx)
            {
                const int32 P = D.bThreePurities ? PIdx : 1;   // 单纯度 ⇒ 普通纯度
                const FString PurityName = bZh ? GSEPPuritySuffix[P] : GSEPPuritySuffixEn[P];

                FSEPNodeBuildEntry& E = T.AddDefaulted_GetRef();
                E.ResourceKey = D.Key;
                E.Purity = GSEPPurities[P];
                E.CostItemPath = CostPath;
                E.CostAmount = CostFor(D.Key, P);
                E.DisplayName = bZh
                    ? FString::Printf(TEXT("%s节点（%s）"), *ResName, *PurityName)
                    : FString::Printf(TEXT("%s Node (%s)"), *ResName, *PurityName);
                E.Description = bZh
                    ? FString::Printf(
                        TEXT("在平整地基上建造一个%s资源节点（%s）。可放置 MK1~MK3 采矿机。"),
                        *ResName, *PurityName)
                    : FString::Printf(
                        TEXT("Places a %s resource node (%s) on a flat foundation. "
                             "Supports MK1-MK3 miners."),
                        *ResName, *PurityName);
                E.SortPriority = Priority;
                ++Priority;
            }
        }
        return T;
    }();

    return Table;
}

const FSEPNodeBuildEntry* SEPFindNodeBuildEntry(FName Key, EResourcePurity Purity)
{
    for (const FSEPNodeBuildEntry& E : SEPSepNodeBuildEntries())
    {
        if (E.ResourceKey == Key && E.Purity == Purity)
        {
            return &E;
        }
    }
    return nullptr;
}

TSubclassOf<AFGBuildable> SEPSepNodeBuildableClass()
{
    return AFGSEPNodeBuildable::StaticClass();
}

// --------------------------------------------------------------------------- //
// 基类构造
// --------------------------------------------------------------------------- //
USEPSepNodeDescriptorBase::USEPSepNodeDescriptorBase()
{
    mBuildableClass = AFGSEPNodeBuildable::StaticClass();
    // 官方 buildable 文档：建筑的名字/说明字段默认是灰的，因为这个开关是关的。
    // 我们的条目共用一个 buildable 类，名字只能由描述符自己交出来（见下面两个 override）。
    mUseDisplayNameAndDescription = true;
}

FText USEPSepNodeDescriptorBase::GetItemNameInternal() const
{
    return SEPDisplayName.IsEmpty() ? Super::GetItemNameInternal() : SEPDisplayName;
}

FText USEPSepNodeDescriptorBase::GetItemDescriptionInternal() const
{
    return SEPDescription.IsEmpty() ? Super::GetItemDescriptionInternal() : SEPDescription;
}

TSubclassOf<AFGHologram> USEPSepNodeDescriptorBase::GetHologramClassInternal() const
{
    // 必须交出非空全息图，否则建造枪里是空格子（详见头文件注释）。
    return ASEPSepNodeHologram::StaticClass();
}

USEPSepNodeRecipeBase::USEPSepNodeRecipeBase()
{
    // 数据在 SEPSepConfigureNodeBuildEntries() 里填（构造期不能 LoadClass）。
    mManufactoringDuration = 0.f;
    mManualManufacturingMultiplier = 1.f;
    mDisplayNameOverride = true;
}

// N/A 兜底：configure 没覆盖的配方 CDO（生物质未使用的纯度档、
// 新增资源配方未跑 configure 等）mDisplayName 为空 → HUB/配方菜单显示 N/A。
// PostInitProperties 在子类构造（key/purity 已赋值）之后跑，按资源+纯度组兜底名。
void USEPSepNodeRecipeBase::PostInitProperties()
{
    Super::PostInitProperties();
    if (!mDisplayName.IsEmpty() || SEPResourceKey.IsNone())
    {
        return;
    }

    const FSEPResourceNodeDef* RD = nullptr;
    for (const FSEPResourceNodeDef& RT : USEPResourceNodeSubsystem::GetTable())
    {
        if (RT.Key == SEPResourceKey)
        {
            RD = &RT;
            break;
        }
    }

    const bool bZh = SEPSepIsChinese();
    FString ResName;
    if (RD)
    {
        const TCHAR* EnName = SEPSepResourceNameEn(RD->Key);
        ResName = bZh ? RD->DisplayName : ((EnName && *EnName) ? FString(EnName) : RD->DisplayName);
    }
    else
    {
        ResName = SEPResourceKey.ToString();
    }

    int32 PIdx = 1;
    if (SEPPurity == EResourcePurity::RP_Inpure)
    {
        PIdx = 0;
    }
    else if (SEPPurity == EResourcePurity::RP_Pure)
    {
        PIdx = 2;
    }
    const FString PurityName = bZh ? GSEPPuritySuffix[PIdx] : GSEPPuritySuffixEn[PIdx];

    mDisplayName = FText::FromString(FString::Printf(TEXT("%s节点（%s）"), *ResName, *PurityName));
    UE_LOG(LogSEPBuild, Warning,
        TEXT("[SEPBuild] recipe CDO fallback name set: '%s' (configure did not cover it)"),
        *mDisplayName.ToString());
}

void USEPSepNodeDescriptorBase::SEPApplyDescriptorEntry(
    const FSEPNodeBuildEntry& Entry, TSubclassOf<AFGBuildable> BuildableClass)
{
    mBuildableClass = BuildableClass;
    mDisplayName = FText::FromString(Entry.DisplayName);
    mDescription = FText::FromString(Entry.Description);
    // 真正被 UI 读的是这两个（GetItemNameInternal / GetItemDescriptionInternal 直接返回它们）。
    SEPDisplayName = mDisplayName;
    SEPDescription = mDescription;

    // 菜单里的排列顺序：表里的 SortPriority 按资源 -> 不纯/普通/纯净递增，
    // 所以同一个资源的三种纯度永远相邻，且顺序恒为 低纯 -> 中纯 -> 高纯。
    mMenuPriority = Entry.SortPriority;
}

void USEPSepNodeRecipeBase::SEPApplyRecipeEntry(
    const FSEPNodeBuildEntry& Entry,
    TSubclassOf<UFGItemDescriptor> CostItem,
    TSubclassOf<UFGItemDescriptor> Product,
    const FString& ProducerClassPath)
{
    mIngredients.Reset();
    if (CostItem)
    {
        mIngredients.Add(FItemAmount(CostItem, Entry.CostAmount));
    }

    mProduct.Reset();
    if (Product)
    {
        mProduct.Add(FItemAmount(Product, 1));
    }

    // 建造枪认不认这条配方全靠这里。两条都填，避免任一路径失效导致
    // 菜单里出现空分栏（分栏出现了、条目一个都没有）。
    // ① 原版建造枪蓝图类（UI 用具体类比较时命中）
    // ② C++ 基类 AFGBuildGun（不依赖资产路径；IsProducedIn 用父类比较时命中）
    mProducedIn.Reset();
    mProducedIn.Add(TSoftClassPtr<UObject>(FSoftObjectPath(ProducerClassPath)));
    if (UClass* GunClass = AFGBuildGun::StaticClass())
    {
        mProducedIn.Add(TSoftClassPtr<UObject>(FSoftObjectPath(GunClass)));
    }

    mDisplayNameOverride = true;
    mDisplayName = FText::FromString(Entry.DisplayName);
    mManufactoringDuration = 0.f;
    mManualManufacturingMultiplier = 1.f;
}

// --------------------------------------------------------------------------- //
// 把表数据写进 CDO
// --------------------------------------------------------------------------- //
int32 SEPSepConfigureNodeBuildEntries()
{
    const TArray<FSEPNodeBuildEntry>& Table = SEPSepNodeBuildEntries();
    UClass* CategoryClass = USEPSepBuildCategory::StaticClass();

    // 修建造枪左侧『资源节点』总类显示白方块：
    // 分类的 `mCategoryIcon` 是 cook 期写进原版分类资产里的，我们运行时自建的 CDO 里是空的。
    // 这里在能安全 LoadObject 的阶段（CONSTRUCTION，原版本函数就在这里跑）补一次。
    // 贴图用 mod 自带已 cook 的 /SEP/UI/T_SeaIcon（与商店分栏同一张，观感统一）；
    // 加载不到就退回第一个节点条目的资源图标，最差也不会是白方块。
    if (USEPSepBuildCategory* CatCDO = Cast<USEPSepBuildCategory>(CategoryClass->GetDefaultObject()))
    {
        UTexture2D* CatIcon = LoadObject<UTexture2D>(nullptr,
            TEXT("/SEP/UI/T_SeaIcon.T_SeaIcon"));
        if (!CatIcon && SEPSepNodeDescriptorClasses().Num() > 0)
        {
            // 兜底：拿第一个可用条目的图标（此时描述符的图标还没设，得走资源物品）。
            for (const FSEPNodeBuildEntry& E : Table)
            {
                if (UClass* CostItem = SEPLoadItemClass(E.CostItemPath))
                {
                    if (UTexture2D* T = UFGItemDescriptor::GetSmallIcon(CostItem))
                    {
                        CatIcon = T;
                        break;
                    }
                }
            }
        }
        if (CatIcon)
        {
            CatCDO->SEPSetIcon(CatIcon);
        }
        else
        {
            UE_LOG(LogSEPBuild, Error,
                TEXT("[SEPBuild] build category icon NOT resolved -> category tab will show a blank tile"));
        }
    }

    // 1) 描述符：名字/说明/图标/可建造类/建造分栏
    int32 OkDesc = 0;
    int32 IconOk = 0;
    int32 CatOk = 0;
    int32 SubCatOk = 0;
    int32 SubCatFallback = 0;
    TSet<UClass*> UsedSubCats;

    for (const TSubclassOf<UFGBuildingDescriptor>& Cls : SEPSepNodeDescriptorClasses())
    {
        USEPSepNodeDescriptorBase* CDO = Cls ? Cast<USEPSepNodeDescriptorBase>(Cls->GetDefaultObject()) : nullptr;
        if (!CDO)
        {
            continue;
        }
        const FSEPNodeBuildEntry* E = SEPFindNodeBuildEntry(CDO->SEPResourceKey, CDO->SEPPurity);
        if (!E)
        {
            UE_LOG(LogSEPBuild, Error, TEXT("[SEPBuild] descriptor %s: no table entry"), *Cls->GetName());
            continue;
        }

        CDO->SEPApplyDescriptorEntry(*E, AFGSEPNodeBuildable::StaticClass());

        // 图标：① 指定的原版贴图优先（间歇泉/氮气）② 否则借成本物品的图标。
        bool bGot = false;
        if (const TCHAR* Forced = SEPForcedIconTexturePath(E->ResourceKey))
        {
            bGot = CopyIconFromTexture(Forced, Cls);
            UE_LOG(LogSEPBuild, Warning,
                TEXT("[SEPBuild] icon for '%s': forced vanilla texture %s = %s"),
                *E->ResourceKey.ToString(), Forced, bGot ? TEXT("ok") : TEXT("LOAD-FAILED"));
        }

        if (!bGot)
        {
            if (UClass* CostItem = SEPLoadItemClass(E->CostItemPath))
            {
                bGot = CopyIconFrom(CostItem, Cls);

                // 兜底：主描述符没有图标时，换同族描述符再试。
                if (!bGot)
                {
                    if (const TCHAR* AltPath = SEPIconFallbackPath(E->ResourceKey))
                    {
                        if (UClass* AltCls = SEPLoadItemClass(AltPath))
                        {
                            bGot = CopyIconFrom(AltCls, Cls);
                            UE_LOG(LogSEPBuild, Warning,
                                TEXT("[SEPBuild] icon for '%s': primary had none -> fallback %s = %s"),
                                *E->ResourceKey.ToString(), AltPath, bGot ? TEXT("ok") : TEXT("STILL-MISSING"));
                        }
                    }
                }
            }
        }

        if (bGot)
        {
            ++IconOk;
        }
        else
        {
            UE_LOG(LogSEPBuild, Error,
                TEXT("[SEPBuild] icon MISSING for '%s' (source %s)"),
                *E->ResourceKey.ToString(), *E->CostItemPath);
        }

        if (SetBuildCategoryByReflection(Cls, CategoryClass))
        {
            ++CatOk;
        }

        // 子分栏：**每个资源一个**（ 这里也要做一个分类）。
        // 45 个条目如果全挂同一个子分栏，建造枪里就只有一坨所有；
        // 按资源分组后左侧才会是 石灰石 / 铁矿石 / 铜矿石 … 这样的分组。
        // 类由 gen_sep_build_entries.py 生成，查表走 SEPSepBuildSubCategoryClass。
        UClass* SubCategoryClass = SEPSepBuildSubCategoryClass(CDO->SEPResourceKey);
        if (!SubCategoryClass)
        {
            // 兜底：资源没对应的子分栏类时退回通用那个，至少不会让条目消失。
            SubCategoryClass = USEPSepBuildSubCategory::StaticClass();
            ++SubCatFallback;
            UE_LOG(LogSEPBuild, Warning,
                TEXT("[SEPBuild] no subcategory for '%s' -> fallback to generic"),
                *CDO->SEPResourceKey.ToString());
        }

        if (SetSubCategoriesByReflection(Cls, SubCategoryClass))
        {
            ++SubCatOk;
            UsedSubCats.Add(SubCategoryClass);
        }

        ++OkDesc;
    }

    // 2) 配方：成本 + 产物 + 生产者（建造枪）
    int32 OkRecipe = 0;
    for (const TSubclassOf<UFGRecipe>& Cls : SEPSepNodeRecipeClasses())
    {
        USEPSepNodeRecipeBase* CDO = Cls ? Cast<USEPSepNodeRecipeBase>(Cls->GetDefaultObject()) : nullptr;
        if (!CDO)
        {
            continue;
        }
        const FSEPNodeBuildEntry* E = SEPFindNodeBuildEntry(CDO->SEPResourceKey, CDO->SEPPurity);
        if (!E)
        {
            UE_LOG(LogSEPBuild, Error, TEXT("[SEPBuild] recipe %s: no table entry"), *Cls->GetName());
            continue;
        }

        UClass* CostItem = SEPLoadItemClass(E->CostItemPath);
        if (!CostItem)
        {
            UE_LOG(LogSEPBuild, Error,
                TEXT("[SEPBuild] recipe %s: cost item missing %s"), *Cls->GetName(), *E->CostItemPath);
            continue;
        }

        // 产物 = 同 key + 同纯度的描述符
        const TSubclassOf<UFGBuildingDescriptor> DescCls = FindDescriptorClass(E->ResourceKey, E->Purity);
        if (!DescCls)
        {
            UE_LOG(LogSEPBuild, Error,
                TEXT("[SEPBuild] recipe %s: no matching descriptor"), *Cls->GetName());
            continue;
        }

        CDO->SEPApplyRecipeEntry(*E, CostItem, DescCls, GSEPBuildGunPath);
        ++OkRecipe;
    }

    UE_LOG(LogSEPBuild, Warning,
        TEXT("[SEPBuild] configured descriptors %d (icon %d, category %d, subcategory %d / unique %d, fallback %d) "
             "/ recipes %d (table %d entries)"),
        OkDesc, IconOk, CatOk, SubCatOk, UsedSubCats.Num(), SubCatFallback, OkRecipe, Table.Num());

    // 链路诊断：建造枪菜单要显示一条配方，这 4 个环节必须全部有值。
    // 哪一环空，一眼就能看出来（上一轮就是分栏出现、条目为空）。
    if (SEPSepNodeRecipeClasses().Num() > 0 && SEPSepNodeDescriptorClasses().Num() > 0)
    {
        const TSubclassOf<UFGRecipe> SampleRecipe = SEPSepNodeRecipeClasses()[0];
        // 注意：元素本身就是 TSubclassOf<UFGBuildingDescriptor>，直接取，不要对类做 Cast（那是实例转换）。
        const TSubclassOf<UFGBuildingDescriptor> SampleDesc = SEPSepNodeDescriptorClasses()[0];

        const TArray<TSubclassOf<UObject>> Producers = UFGRecipe::GetProducedIn(SampleRecipe);
        UE_LOG(LogSEPBuild, Warning,
            TEXT("[SEPBuild] diag recipe %s: producedIn=%d [%s] products=%d"),
            *SampleRecipe->GetName(), Producers.Num(),
            Producers.Num() > 0 && Producers[0] ? *Producers[0]->GetName() : TEXT("none"),
            UFGRecipe::GetProducts(SampleRecipe).Num());

        if (SampleDesc)
        {
            UE_LOG(LogSEPBuild, Warning,
                TEXT("[SEPBuild] diag desc %s: buildable=%s hologram=%s category=%s"),
                *SampleDesc->GetName(),
                UFGItemDescriptor::GetItemName(SampleDesc).ToString().Len() > 0 ? TEXT("ok") : TEXT("EMPTY-NAME"),
                UFGBuildDescriptor::GetHologramClass(SampleDesc)
                    ? *UFGBuildDescriptor::GetHologramClass(SampleDesc)->GetName() : TEXT("NULL"),
                UFGBuildDescriptor::GetBuildCategory(SampleDesc)
                    ? *UFGBuildDescriptor::GetBuildCategory(SampleDesc)->GetName() : TEXT("NULL"));
            // 直接问 CDO 的虚函数，确认我们的 override 真的被调用（引擎那个静态函数各版本实现不一）。
            const USEPSepNodeDescriptorBase* SampleCDO =
                Cast<USEPSepNodeDescriptorBase>(SampleDesc->GetDefaultObject());
            const TSubclassOf<AFGHologram> OwnHolo = SampleCDO ? SampleCDO->SEPGetHologramClass() : nullptr;
            UE_LOG(LogSEPBuild, Warning,
                TEXT("[SEPBuild] diag desc internalHologram=%s"),
                OwnHolo ? *OwnHolo->GetName() : TEXT("NULL"));
            UE_LOG(LogSEPBuild, Warning,
                TEXT("[SEPBuild] diag desc buildableClass=%s"),
                UFGBuildingDescriptor::GetBuildableClass(SampleDesc)
                    ? *UFGBuildingDescriptor::GetBuildableClass(SampleDesc)->GetName() : TEXT("NULL"));
        }
    }

    // 3) 建造物 CDO 的默认预览网格（hologram 预览用）。到这里已经能安全 LoadObject。
    if (AFGSEPNodeBuildable* BuildableCDO =
            Cast<AFGSEPNodeBuildable>(AFGSEPNodeBuildable::StaticClass()->GetDefaultObject()))
    {
        BuildableCDO->SEPSetDefaultPreviewMesh();
    }

    return FMath::Min(OkDesc, OkRecipe);
}

// --------------------------------------------------------------------------- //
// 解锁（= 加进原版可用列表 -> 建造枪菜单可见）
// --------------------------------------------------------------------------- //
int32 SEPSepUnlockNodeBuildEntries(UWorld* World, const TArray<FName>& Keys)
{
    AFGRecipeManager* Manager = AFGRecipeManager::Get(World);
    if (!Manager)
    {
        UE_LOG(LogSEPBuild, Warning, TEXT("[SEPBuild] unlock deferred: recipe manager not ready"));
        return 0;
    }

    int32 Added = 0;
    int32 Attempted = 0;
    for (const FName& Key : Keys)
    {
        // 纯度规则（定）：
        // T6 及以后解锁的资源（间歇泉/铝土/铀/氮气）里程碑**一次开放三种纯度**；
        // T5 及以下的只开放 不纯+普通（纯净走 T6 PureNodes 购买）；
        // 单纯度资源（生物质）只有中纯一档。
        // 新增 7 矿只有一种纯度，即低纯：
        // 七矿（锌/钛/镁/镭/深钇/星尘/铬）**只解锁低纯（Impure）一档**，
        // Normal/Pure 不注册不解锁（SEPSepNodeRecipeClasses 已只含 Impure）。
        // 把新 7 大矿先从代码中移除：七矿已从资源表/注册清单
        // 注释，此分支不会再被触发（GetTable 里没有七矿 key），保留逻辑无害。
        const FSEPResourceNodeDef* RD = nullptr;
        for (const FSEPResourceNodeDef& RT : USEPResourceNodeSubsystem::GetTable())
        {
            if (RT.Key == Key)
            {
                RD = &RT;
                break;
            }
        }
        const bool bAllPurities = RD && RD->MilestoneTier >= 6;
        const bool bSinglePurity = RD && !RD->bThreePurities;
        // 七矿低纯单档：资源表里带 SEPNewMine 标记的（新增 7 矿）只发低纯。
        const bool bNewMineSingleImpure = RD && RD->bSEPNewMine;

        for (int32 P = 0; P < 3; ++P)
        {
            if (bNewMineSingleImpure && P != 0)
            {
                continue;   // 新增 7 矿只有低纯
            }
            if (bSinglePurity && P != 1)
            {
                continue;   // 生物质只有中纯
            }
            if (!bAllPurities && P == 2)
            {
                continue;   // 高纯走 T6 购买（PureNodes）
            }
            ++Attempted;

            const EResourcePurity Purity = GSEPPurities[P];

            const TSubclassOf<UFGBuildingDescriptor> DescCls = FindDescriptorClass(Key, Purity);
            const TSubclassOf<UFGRecipe> RecipeCls = FindRecipeClass(Key, Purity);

            if (!DescCls || !RecipeCls)
            {
                UE_LOG(LogSEPBuild, Error,
                    TEXT("[SEPBuild] unlock: missing class for %s purity %s"),
                    *Key.ToString(), GSEPPuritySuffix[P]);
                continue;
            }

            Manager->AddAvailableItemDescriptor(DescCls);
            Manager->AddAvailableRecipe(RecipeCls);

            const bool bAvail = Manager->IsRecipeAvailable(RecipeCls);
            UE_LOG(LogSEPBuild, Warning,
                TEXT("[SEPBuild] unlock %s purity=%s -> recipe available=%s"),
                *Key.ToString(), GSEPPuritySuffix[P], bAvail ? TEXT("YES") : TEXT("NO"));
            if (bAvail)
            {
                ++Added;
            }
        }
    }

    UE_LOG(LogSEPBuild, Warning,
        TEXT("[SEPBuild] unlock done: %d / %d recipe(s) available"), Added, Keys.Num() * 3);

    // 决定性诊断：建造枪那一栏是有分栏、里面空的。
    // 这里直接问引擎自己按生产者为建造枪能取出几条配方，把答案打出来：
    // * 引擎能取到 => 问题在 UI 侧（菜单刷新时机 / 图标 / 名字）
    // * 引擎取不到 => 问题在数据侧（mProducedIn / 可用列表）
    {
        UClass* GunByPath = SEPLoadItemClass(
            TEXT("/Game/FactoryGame/Equipment/BuildGun/BP_BuildGun.BP_BuildGun_C"));
        UClass* GunByName = AFGBuildGun::StaticClass();

        auto QueryAndLog = [Manager](UClass* Producer, const TCHAR* Label)
        {
            if (!Producer)
            {
                UE_LOG(LogSEPBuild, Warning, TEXT("[SEPBuild] engine query %s: producer NULL"), Label);
                return;
            }
            TArray<TSubclassOf<UFGRecipe>> Out;
            Manager->GetAvailableRecipesForProducer(Producer, Out);
            UE_LOG(LogSEPBuild, Warning,
                TEXT("[SEPBuild] engine query %s (%s) -> %d available recipe(s)"),
                Label, *Producer->GetName(), Out.Num());

            // 我们自己那 45 条里有几条被引擎认领了
            int32 Ours = 0;
            for (const TSubclassOf<UFGRecipe>& R : Out)
            {
                const USEPSepNodeRecipeBase* CDO = R ? Cast<USEPSepNodeRecipeBase>(R->GetDefaultObject()) : nullptr;
                if (CDO) { ++Ours; }
            }
            UE_LOG(LogSEPBuild, Warning, TEXT("[SEPBuild] engine query %s -> %d of them are SEP nodes"), Label, Ours);
        };

        QueryAndLog(GunByPath, TEXT("BP_BuildGun_C"));
        QueryAndLog(GunByName, TEXT("AFGBuildGun"));

        // 逐条比一次 IsProducedIn，确认软指针真的解析成功（软指针没加载时会 false）
        if (SEPSepNodeRecipeClasses().Num() > 0)
        {
            const TSubclassOf<UFGRecipe> R0 = SEPSepNodeRecipeClasses()[0];
            UE_LOG(LogSEPBuild, Warning,
                TEXT("[SEPBuild] IsProducedIn(%s, BP_BuildGun_C)=%d / (AFGBuildGun)=%d"),
                *R0->GetName(),
                UFGRecipe::IsProducedIn(R0, GunByPath) ? 1 : 0,
                UFGRecipe::IsProducedIn(R0, GunByName) ? 1 : 0);
        }

        // 名字到底有没有写进去（UI 用 mDisplayName 渲染标题；上一轮显示 EMPTY-NAME）
        if (SEPSepNodeDescriptorClasses().Num() > 0)
        {
            UClass* D0 = SEPSepNodeDescriptorClasses()[0];
            UObject* D0CDO = D0 ? D0->GetDefaultObject() : nullptr;
            FTextProperty* NameProp = D0 ? FindFProperty<FTextProperty>(D0, TEXT("mDisplayName")) : nullptr;
            const FString PropText = (NameProp && D0CDO)
                ? NameProp->GetPropertyValue_InContainer(D0CDO).ToString() : TEXT("<no prop>");
            UE_LOG(LogSEPBuild, Warning,
                TEXT("[SEPBuild] name check %s: GetItemName='%s' mDisplayName='%s'"),
                D0 ? *D0->GetName() : TEXT("NULL"),
                *UFGItemDescriptor::GetItemName(D0).ToString(), *PropText);
        }
    }
    return Added;
}

// --------------------------------------------------------------------------- //
// 诊断
// --------------------------------------------------------------------------- //
void SEPSepDumpNodeBuildDiag(UWorld* World)
{
    AFGRecipeManager* Manager = AFGRecipeManager::Get(World);
    UE_LOG(LogSEPBuild, Warning, TEXT("[SEPBuild] ===== BUILD ENTRY DIAG ====="));
    if (!Manager)
    {
        UE_LOG(LogSEPBuild, Warning, TEXT("[SEPBuild] recipe manager = NULL"));
        return;
    }

    TArray<TSubclassOf<UFGRecipe>> All;
    Manager->GetAllAvailableRecipes(All);
    UE_LOG(LogSEPBuild, Warning,
        TEXT("[SEPBuild] available recipes=%d, all recipes=%d, table=%d, desc=%d, recipes=%d"),
        All.Num(), Manager->GetAllRecipes().Num(), SEPSepNodeBuildEntries().Num(),
        SEPSepNodeDescriptorClasses().Num(), SEPSepNodeRecipeClasses().Num());

    int32 Avail = 0;
    for (const TSubclassOf<UFGRecipe>& C : SEPSepNodeRecipeClasses())
    {
        if (Manager->IsRecipeAvailable(C))
        {
            ++Avail;
        }
    }
    UE_LOG(LogSEPBuild, Warning, TEXT("[SEPBuild] our recipes available: %d / %d"), Avail,
        SEPSepNodeRecipeClasses().Num());

    // 建造分栏是否真的写进去了
    bool bCatOk = false;
    if (SEPSepNodeDescriptorClasses().Num() > 0)
    {
        UClass* First = SEPSepNodeDescriptorClasses()[0];
        FProperty* Prop = FindFProperty<FProperty>(First, TEXT("mBuildCategory"));
        FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Prop);
        UObject* Value = ObjProp ? ObjProp->GetObjectPropertyValue_InContainer(First->GetDefaultObject()) : nullptr;
        bCatOk = (Value != nullptr);
        UE_LOG(LogSEPBuild, Warning,
            TEXT("[SEPBuild] sample descriptor %s buildCategory=%s"),
            *First->GetName(), Value ? *Value->GetName() : TEXT("NULL"));
    }
    UE_LOG(LogSEPBuild, Warning, TEXT("[SEPBuild] build category set = %s"), bCatOk ? TEXT("YES") : TEXT("NO"));

    for (const FSEPNodeBuildEntry& E : SEPSepNodeBuildEntries())
    {
        UE_LOG(LogSEPBuild, Warning,
            TEXT("[SEPBuild]   %-28s cost %s x%d"),
            *E.DisplayName, *E.CostItemPath, E.CostAmount);
    }
}


// --------------------------------------------------------------------------- //
// 反查资源+纯度对应的节点建造配方（中键 sample 复制节点用，）
// --------------------------------------------------------------------------- //
TSubclassOf<UFGRecipe> SEPSepFindNodeRecipeClass(FName Key, EResourcePurity Purity)
{
    return FindRecipeClass(Key, Purity);
}

// --------------------------------------------------------------------------- //
// 补回已购买里程碑里声明解锁、但可用列表里没有的配方
// --------------------------------------------------------------------------- //
int32 SEPSepRestoreUnlockedRecipes(UWorld* World)
{
    if (!World)
    {
        return -1;
    }

    AFGRecipeManager* Manager = AFGRecipeManager::Get(World);
    AFGSchematicManager* Schematics = AFGSchematicManager::Get(World);
    if (!Manager || !Schematics)
    {
        UE_LOG(LogSEPBuild, Warning,
            TEXT("[SEPRepair] deferred: recipe/schematic manager not ready"));
        return -1;
    }

    TArray<TSubclassOf<UFGSchematic>> Purchased;
    Schematics->GetAllPurchasedSchematics(Purchased);
    if (Purchased.Num() == 0)
    {
        // 还没买任何里程碑（新档）—— 没东西可补，也算成功。
        UE_LOG(LogSEPBuild, Warning, TEXT("[SEPRepair] no purchased schematic yet -> nothing to do"));
        return 0;
    }

    TArray<TSubclassOf<UFGRecipe>> Missing;
    int32 UnlockEntries = 0;
    for (const TSubclassOf<UFGSchematic>& Schematic : Purchased)
    {
        if (!Schematic)
        {
            continue;
        }
        for (UFGUnlock* Unlock : UFGSchematic::GetUnlocks(Schematic))
        {
            UFGUnlockRecipe* RecipeUnlock = Cast<UFGUnlockRecipe>(Unlock);
            if (!RecipeUnlock)
            {
                continue;
            }
            ++UnlockEntries;
            for (const TSubclassOf<UFGRecipe>& R : RecipeUnlock->GetRecipesToUnlock())
            {
                if (R && !Manager->IsRecipeAvailable(R))
                {
                    Missing.AddUnique(R);
                }
            }
        }
    }

    UE_LOG(LogSEPBuild, Warning,
        TEXT("[SEPRepair] purchased=%d, recipe-unlock entries=%d, missing-from-available=%d"),
        Purchased.Num(), UnlockEntries, Missing.Num());

    for (const TSubclassOf<UFGRecipe>& R : Missing)
    {
        UE_LOG(LogSEPBuild, Warning, TEXT("[SEPRepair]   restoring %s"), *R->GetName());
    }

    if (Missing.Num() > 0)
    {
        // AddAvailableRecipes 内部会重建可用建筑索引（建造枪菜单就是读那份）。
        Manager->AddAvailableRecipes(Missing);

        // 老存档补齐：配方恢复了，但对应的节点**配装描述符**（建造枪
        // 菜单条目本体）也要补 —— 老存档里 T0 只解锁过石灰石+生物质，铁/铜的
        // 描述符不在存档的 mAvailableItemDescriptors 里，光补配方菜单不会出条目。
        int32 DescAdded = 0;
        for (const TSubclassOf<UFGRecipe>& R : Missing)
        {
            const USEPSepNodeRecipeBase* CDO =
                R ? Cast<USEPSepNodeRecipeBase>(R->GetDefaultObject()) : nullptr;
            if (!CDO)
            {
                continue;
            }
            const TSubclassOf<UFGBuildingDescriptor> DescCls =
                FindDescriptorClass(CDO->SEPResourceKey, CDO->SEPPurity);
            if (DescCls)
            {
                Manager->AddAvailableItemDescriptor(DescCls);
                ++DescAdded;
            }
        }
        UE_LOG(LogSEPBuild, Warning,
            TEXT("[SEPRepair] restored %d recipe(s) + %d descriptor(s) for node entries"),
            Missing.Num(), DescAdded);

        int32 StillMissing = 0;
        for (const TSubclassOf<UFGRecipe>& R : Missing)
        {
            if (!Manager->IsRecipeAvailable(R))
            {
                ++StillMissing;
            }
        }
        UE_LOG(LogSEPBuild, Warning,
            TEXT("[SEPRepair] restored %d recipe(s), still missing %d (still-missing 说明这些配方被别处拦住)"),
            Missing.Num() - StillMissing, StillMissing);
    }

    // 老存档清理：正向生物质链配方（石灰石→菌丝体、菌丝体→生物质）已废，
    // 但老存档的 mAvailableRecipes（SaveGame 字段）里还留着 —— 读档时主动移出，
    // 否则玩家还能看到两个已删除的配方。幂等：没有就跳过。
    {
        TArray<TSubclassOf<UFGRecipe>> Retired;
        Retired.Add(USEPSepRecipe_LimestoneToMycelia::StaticClass());
        Retired.Add(USEPSepRecipe_MyceliaToBiomass::StaticClass());
        TArray<TSubclassOf<UFGRecipe>> Present;
        for (const TSubclassOf<UFGRecipe>& R : Retired)
        {
            if (R && Manager->IsRecipeAvailable(R))
            {
                Present.Add(R);
            }
        }
        if (Present.Num() > 0)
        {
            Manager->RemoveAvailableRecipes(Present);
            UE_LOG(LogSEPBuild, Warning,
                TEXT("[SEPRepair] removed %d retired biomass-chain recipe(s) from old save"),
                Present.Num());
        }
    }

    return Missing.Num();
}
