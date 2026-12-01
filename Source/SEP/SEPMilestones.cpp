#include "SEPMilestones.h"

#include <initializer_list>
#include "UObject/UObjectGlobals.h"        // LoadClass / StaticLoadClass
#include "UObject/UnrealType.h"            // FArrayProperty（反射写 BP 解锁项的 mRecipes）
#include "Resources/FGItemDescriptor.h"    // UFGItemDescriptor
#include "Unlocks/FGUnlockGiveItem.h"      // UFGUnlockGiveItem（HUB 奖励区图标来源）
#include "Engine/Texture2D.h"
#include "Styling/SlateBrush.h"
#include "Math/UnrealMathUtility.h"        // FMath::Clamp

#include "SEPShop.h"                       // USEPSepUnlockGiveItem
#include "SEPNodeBuildData.h"              // 建造配方类（HUB 解锁区要显示它们）
#include "SEPNodeBuildEntries.h"           // SEPSepNodeRecipeClasses()（45 个配方类清单）
#include "SEPBiomassRecipes.h"             // SEPSepBiomassRecipeClasses()（逆向配方：生物质→菌丝体）
#include "SEPSepMineralChain.h"             // SEPSepMineralRecipeDefs()（六矿加工链配方挂载清单，）
#include "FGRecipe.h"                      // UFGRecipe（追加原版建筑配方要用完整类型）
#include "SEPResourceNodes.h"              // 资源表（拿资源的物品描述符）

DEFINE_LOG_CATEGORY_STATIC(LogSEPMilestone, Log, All);

// ★2026-11-24 同进程换图崩溃根治（同 SEPShop.cpp）：CDO 跨世界存活，
// mItemsToGive 残留上次引用 → SML 第二次注册读野指针崩 -1。每次 configure 前反射清空。
static void SEPResetMilestoneGiveItems(UFGUnlockGiveItem* Unlock)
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
            UE_LOG(LogSEPMilestone, Warning,
                TEXT("[SEPMilestone] reset mItemsToGive: %d stale item ref(s) cleared"), Before);
        }
    }
}

namespace
{
    /** 解锁里程碑的交付物：能量碎片（与 SEPResourceNodes 同一路径，probe_sh.log）。 */
    const TCHAR* GSEPMilestoneShardPath =
        TEXT("/Game/FactoryGame/Resource/Environment/Crystal/Desc_CrystalShard.Desc_CrystalShard");

    /** 买里程碑后发放的初始物资数量（每种资源）。 */
    constexpr int32 GSEPMilestoneGrantAmount = 100;

    /**
 * 第二次核对后定调：
 * 氮气节点里，不要放【资源井增压站/资源抽取器】两个建筑，这两个建筑原版有；
 * 石油节点也是，不要放【油井】建筑。
 *
 * ⇒ 原版建筑**不再塞进资源节点的里程碑奖励区**（清单看起来才干净），
 * 它们本来就挂在原版里程碑下面，玩家照原版进度解锁即可，建造菜单里也能正常看到
 * （之前看不见是因为我们主动把它们从菜单隐藏了，那段代码已删除）。
 */

    /**
 * HUB 里程碑面板奖励区用的解锁项类。
 *
 * 一手依据：官方文档 + 同项目 Remote_Factory（Smart_Factory）的 Registry：
 * mUnlocks must hold a BP_UnlockRecipe_C instance: **the HUB's reward panel is drawn by
 * blueprint graphs that only that class carries**, so a native UFGUnlockRecipe renders an
 * empty panel.
 * 我们之前用的是自建 C++ 子类 `USEPSepUnlockRecipe`（原版类的子类）——数据是对的、
 * 也显示有 12 条配方，但面板就是空白，原因就在这里：**必须是那个蓝图类**。
 */
    UClass* SEPGetBPUnlockRecipeClass()
    {
        static UClass* Cached = nullptr;
        if (!Cached)
        {
            Cached = StaticLoadClass(UFGUnlockRecipe::StaticClass(), nullptr,
                TEXT("/Game/FactoryGame/Unlocks/BP_UnlockRecipe.BP_UnlockRecipe_C"));
            if (Cached)
            {
                // 静态裸 UClass* 不是 GC 引用 ⇒ 必须 root 住（RF 同做法）。
                Cached->AddToRoot();
            }
            UE_LOG(LogSEPMilestone, Warning,
                TEXT("[SEPMilestone] BP_UnlockRecipe_C = %s"),
                Cached ? *Cached->GetName() : TEXT("NULL (HUB 奖励区会空白)"));
        }
        return Cached;
    }

    /**
 * 把配方写进解锁项的 `mRecipes`。
 * 这个对象是**原版蓝图类**的实例，不是我们的子类 ⇒ 没有 friend/protected 特权，
 * 只能走反射写 TArray<TSubclassOf<UFGRecipe>>。
 */
    bool SEPWriteUnlockRecipes(UFGUnlockRecipe* Unlock, const TArray<TSubclassOf<UFGRecipe>>& Recipes)
    {
        if (!Unlock)
        {
            return false;
        }
        FArrayProperty* ArrProp = FindFProperty<FArrayProperty>(Unlock->GetClass(), TEXT("mRecipes"));
        if (!ArrProp)
        {
            UE_LOG(LogSEPMilestone, Error,
                TEXT("[SEPMilestone] %s has no mRecipes array"), *Unlock->GetClass()->GetName());
            return false;
        }

        void* ArrayPtr = ArrProp->ContainerPtrToValuePtr<void>(Unlock);
        FScriptArrayHelper Helper(ArrProp, ArrayPtr);
        Helper.EmptyValues();

        int32 Written = 0;
        for (const TSubclassOf<UFGRecipe>& R : Recipes)
        {
            if (!R)
            {
                continue;
            }
            const int32 Index = Helper.AddValue();
            if (ArrProp->Inner->ImportText_Direct(*R->GetPathName(), Helper.GetRawPtr(Index), Unlock, 0, nullptr))
            {
                ++Written;
            }
        }
        return Written == Recipes.Num();
    }
}

// --------------------------------------------------------------------------- //
// 里程碑表
// --------------------------------------------------------------------------- //
const TArray<FSEPMilestoneDef>& SEPSepMilestones()
{
    static const TArray<FSEPMilestoneDef> Table = []()
    {
        TArray<FSEPMilestoneDef> T;

        auto Add = [&T](const TCHAR* Key, int32 Tier, const TCHAR* Name, const TCHAR* Desc,
                        std::initializer_list<const TCHAR*> NodeKeys, int32 ShardCost, float Priority,
                        int32 BiomassCost = 0)
        {
            FSEPMilestoneDef& D = T.AddDefaulted_GetRef();
            D.Key = FName(Key);
            D.Tier = Tier;
            D.DisplayName = Name;
            D.Description = Desc;
            for (const TCHAR* K : NodeKeys)
            {
                D.NodeKeys.Add(FName(K));
            }
            D.ShardCost = ShardCost;
            D.MenuPriority = Priority;
            D.BiomassCost = BiomassCost;
        };

        // ：T0 = 石灰石 + 铁矿石 + 铜矿石 + 草叶（合并里程碑，免费）。
        // 三种矿石解锁 不纯(低纯)+普通(中纯) 两档；草叶只有中纯一档
        // （草叶只有一个纯度即，中纯纯度）。
        // 草叶 → 生物质：玩家用**原版配方**「草叶→生物质」（Recipe_Biomass_Leaves，
        // 10 草叶→5 生物质，手搓台+构造器）搓，不额外发生物质。
        // 逆向配方生物质→菌丝体不在这里（T2 之前不开放，挂石英里程碑）。
        Add(TEXT("T0"), 0,
            TEXT("资源节点：初始矿脉"),
            TEXT("解锁石灰石/铁矿石/铜矿石资源节点（不纯+普通两档）与草叶资源节点（中纯），"
                 "并各发放 100 个对应资源。"
                 "草叶可用原版配方手搓/构造器制成生物质（10 草叶→5 生物质），"
                 "生物质供生物质燃烧器发电；"
                 "纯净节点统一走 T6「高纯解锁」里程碑（草叶没有高纯）。免费。"),
            { TEXT("Limestone"), TEXT("Iron"), TEXT("Copper"), TEXT("Leaves") }, 0, 0.f);

        // 高纯解锁里程碑（T6 高纯节点需要玩家自己花费材料解锁）：
        // HUB T6 档，花费能量碎片 10 个。只补 **T5 及以下解锁的资源**的高纯（纯净）配方
        // —— T6 及以后的节点里程碑（间歇泉/铝土/铀/氮气）自带三档，无需购买。
        // 高纯解锁不发放矿物；草叶没有高纯。
        Add(TEXT("PureNodes"), 6,
            TEXT("资源节点：高纯解锁"),
            TEXT("解锁 T5 及以下解锁的资源（石灰石/铁/铜/SAM/石英/钦金/煤/硫/石油）"
                 "的高纯（纯净）节点配方，共 9 种矿，费用为能量碎片（9）。"
                 "【提示】T6 及以后的节点里程碑自带三档，无需购买；"
                 "只对已解锁的资源生效；高纯解锁不再发放矿物；草叶节点没有高纯。"),
            { }, 9, 9.f);

        // ---- T1 起：**每个矿单独一个里程碑**（明确不要合并）----
        // 菌丝体里程碑删除（不做节点，配方制造）。
        // 试点结束，全部恢复注册；描述改为不纯/普通两档——
        // 高纯统一走 T6 的高纯解锁里程碑（定）。
        Add(TEXT("SAM"), 1, TEXT("资源节点：SAM"),
            TEXT("解锁 SAM 资源节点（不纯/普通两档，纯净走T6高纯解锁里程碑）。"),
            { TEXT("SAM") }, 1, 1.f);

        Add(TEXT("Quartz"), 2, TEXT("资源节点：石英"),
            TEXT("解锁石英资源节点（不纯/普通两档，纯净走T6高纯解锁里程碑）。"),
            { TEXT("Quartz") }, 1, 1.f);

        // ：菌丝体逆向配方不要挂石英，单独做一个里程碑。
        // 独立里程碑（T2 档）：只解锁逆向配方生物质→菌丝体，
        // 不放任何节点（菌丝体不做节点，配方制造）。
        // ：菌丝体逆向配方解锁费用改成 200 生物质——
        // 费用从 1 能量碎片改为 200 生物质（BiomassCost=200，ShardCost=0）。
        Add(TEXT("Mycelia"), 2, TEXT("资源节点：菌丝体培养"),
            TEXT("解锁逆向配方「生物质→菌丝体」（生物质 ×1 → 菌丝体 ×1，"
                 "在制造机中制作）。菌丝体供 MAM 研究与六矿「菌丝体防护涂层（液体）」"
                 "等配方使用。费用：200 生物质。"),
            { }, 0, 3.f, 200);
        Add(TEXT("Caterium"), 2, TEXT("资源节点：钦金"),
            TEXT("解锁钦金资源节点（不纯/普通两档，纯净走T6高纯解锁里程碑）。"),
            { TEXT("Caterium") }, 1, 2.f);

        Add(TEXT("Coal"), 3, TEXT("资源节点：煤"),
            TEXT("解锁煤资源节点（不纯/普通两档，纯净走T6高纯解锁里程碑）。"),
            { TEXT("Coal") }, 1, 1.f);

        Add(TEXT("Sulfur"), 4, TEXT("资源节点：硫"),
            TEXT("解锁硫资源节点（不纯/普通两档，纯净走T6高纯解锁里程碑）。"),
            { TEXT("Sulfur") }, 2, 1.f);

        // T5 石油（ 定：走原版 —— 资源类 = 原版液体石油，油泵开采）
        Add(TEXT("Oil"), 5, TEXT("资源节点：石油"),
            TEXT("解锁石油资源节点（不纯/普通两档，纯净走T6高纯解锁里程碑），节点资源为原版液体石油。"
                 "建造费为能量碎片（1 / 5 / 10）。"),
            { TEXT("Oil") }, 2, 1.f);

        Add(TEXT("Geyser"), 6, TEXT("资源节点：间歇泉"),
            TEXT("解锁间歇泉资源节点（一次开放不纯/普通/纯净三档）。建造费为能量碎片（1 / 5 / 10）。"),
            { TEXT("Geyser") }, 2, 1.f);

        Add(TEXT("Bauxite"), 7, TEXT("资源节点：铝土"),
            TEXT("解锁铝土资源节点（一次开放不纯/普通/纯净三档）。"),
            { TEXT("Bauxite") }, 3, 1.f);

        Add(TEXT("Uranium"), 8, TEXT("资源节点：铀"),
            TEXT("解锁铀资源节点（一次开放不纯/普通/纯净三档）。"),
            { TEXT("Uranium") }, 3, 1.f);

        // T8 氮气（ 定：走原版 —— 资源类 = 原版氮气，资源井开采）
        Add(TEXT("Nitrogen"), 8, TEXT("资源节点：氮气"),
            TEXT("解锁氮气资源节点（一次开放不纯/普通/纯净三档），节点资源为原版氮气。"
                 "建造费为能量碎片（1 / 5 / 10），建成即带 1 个主节点 + 4 个卫星。"),
            { TEXT("Nitrogen") }, 3, 2.f);

        // 把新 7 大矿先从代码中移除，我先跑一遍完整流程：
        // 七矿（锌/钛/镁/镭/深钇/星尘）里程碑注册已整体移除（含 Zinc/ZincT2 及
        // Titanium/Magnesium/Radium/DeepYttrium/Stardust 全部），只保留原版资源节点
        // 里程碑流程。七矿重新开放时恢复 SEPSepMilestone_* 的 Add 调用即可。

        return T;
    }();

    return Table;
}

const FSEPMilestoneDef* SEPFindMilestone(FName Key)
{
    for (const FSEPMilestoneDef& D : SEPSepMilestones())
    {
        if (D.Key == Key)
        {
            return &D;
        }
    }
    return nullptr;
}

// --------------------------------------------------------------------------- //
// 类清单（顺序与表一致）
// --------------------------------------------------------------------------- //
const TArray<TSubclassOf<UFGSchematic>>& SEPSepMilestoneClasses()
{
    static const TArray<TSubclassOf<UFGSchematic>> Classes = []()
    {
        TArray<TSubclassOf<UFGSchematic>> T;

        // T0 必须注册进 HUB（ 更正）：
        // 改到T0，玩家建设枢纽后，去里程碑T0里手动解锁
        // 试点精简（指令）：**只留 T0（石灰石）**，其余矿里程碑全部
        // 注释掉 —— 试点期只测石灰石蓝图资产，铁/铜/SAM/石英/钦金/煤/硫/石油/间歇泉/
        // 铝土/铀/氮气 的建造条目全部锁住（玩家只能放石灰石节点）。试点结束恢复。
        T.Add(USEPSepMilestone_T0::StaticClass());
        T.Add(USEPSepMilestone_SAM::StaticClass());
        T.Add(USEPSepMilestone_Quartz::StaticClass());
        // 菌丝体逆向配方独立里程碑（不挂石英）。
        T.Add(USEPSepMilestone_Mycelia::StaticClass());
        T.Add(USEPSepMilestone_Caterium::StaticClass());
        T.Add(USEPSepMilestone_Coal::StaticClass());
        T.Add(USEPSepMilestone_Sulfur::StaticClass());
        T.Add(USEPSepMilestone_Oil::StaticClass());
        T.Add(USEPSepMilestone_Geyser::StaticClass());
        T.Add(USEPSepMilestone_Bauxite::StaticClass());
        T.Add(USEPSepMilestone_Uranium::StaticClass());
        T.Add(USEPSepMilestone_Nitrogen::StaticClass());
        // 高纯解锁里程碑（T6 档，购买制，见 PureNodes 表条目）。
        T.Add(USEPSepMilestone_PureNodes::StaticClass());
        // 把新 7 大矿先从代码中移除：七矿里程碑注册已移除
        // （Zinc 及 ZincT2/Titanium/Magnesium/Radium/DeepYttrium/Stardust 全部）。
        return T;
    }();
    return Classes;
}

const FSEPMilestoneDef* SEPFindMilestoneByClass(TSubclassOf<UFGSchematic> SchematicClass)
{
    if (!SchematicClass)
    {
        return nullptr;
    }

    // 只认自己的类（原版里程碑一个都不接管）
    for (const TSubclassOf<UFGSchematic>& Cls : SEPSepMilestoneClasses())
    {
        if (Cls == SchematicClass)
        {
            const USEPSepMilestoneSchematic* CDO =
                Cast<USEPSepMilestoneSchematic>(Cls->GetDefaultObject());
            return CDO ? SEPFindMilestone(CDO->SEPMilestoneKey) : nullptr;
        }
    }
    return nullptr;
}

// --------------------------------------------------------------------------- //
// 里程碑 CDO
// --------------------------------------------------------------------------- //
// --------------------------------------------------------------------------- //
// 配方型 unlock（HUB 卡片解锁区）
// --------------------------------------------------------------------------- //
USEPSepUnlockRecipe::USEPSepUnlockRecipe()
{
    // mRecipes 在 SEPAddRecipes() 里填（构造期不能 LoadClass）。
}

void USEPSepUnlockRecipe::SEPAddRecipes(const TArray<TSubclassOf<UFGRecipe>>& InRecipes)
{
    // mRecipes 是 protected，子类这里能直接写。
    for (const TSubclassOf<UFGRecipe>& R : InRecipes)
    {
        if (R)
        {
            mRecipes.AddUnique(R);
        }
    }
}

USEPSepMilestoneSchematic::USEPSepMilestoneSchematic()
{
    // 兜底默认值；真正数据在 SEPConfigureMilestone() 里盖。
    mType = ESchematicType::EST_Milestone;
    mTechTier = 1;
    mMenuPriority = 0.f;
    mIsPlayerSpecific = false;
    mTimeToComplete = 0.f;

    // HUB 卡片中间解锁区显示的是 mUnlocks 里的 UFGUnlockRecipe
    // （UFGUnlockGiveItem 只是物品容器，面板不渲染它）。
    SEPUnlockRecipes = CreateDefaultSubobject<USEPSepUnlockRecipe>(TEXT("SEPUnlockRecipes"));
    if (SEPUnlockRecipes)
    {
        mUnlocks.Add(SEPUnlockRecipes);
    }

    // 购买后给物品的容器（原版注释：Doesn't actually do anything on unlock，
    // 但其他系统会用它查"这个 schematic 该给什么"）。同样必须构造函数里建，
    // 运行时 NewObject 塞进 mUnlocks 会让 HUB 渲染/读档构造时崩。
    if (!USEPSepUnlockGiveItem::StaticClass()->HasAnyClassFlags(CLASS_Abstract))
    {
        SEPGiveUnlock = CreateDefaultSubobject<USEPSepUnlockGiveItem>(TEXT("SEPGiveUnlock"));
        if (SEPGiveUnlock)
        {
            mUnlocks.Add(SEPGiveUnlock);
        }
    }
}

bool USEPSepMilestoneSchematic::SEPConfigureMilestone()
{
    const FSEPMilestoneDef* D = SEPFindMilestone(SEPMilestoneKey);
    if (!D)
    {
        UE_LOG(LogSEPMilestone, Error,
            TEXT("[SEPMilestone] key '%s' not in table (%s)"),
            *SEPMilestoneKey.ToString(), *GetName());
        return false;
    }

    // ★2026-11-24 去掉 early-return guard（同 SEPShop）：同进程换图 CDO 跨世界存活，
    // mItemsToGive 残留旧引用会让 SML 第二次注册读野指针崩 -1。每次都刷新。
    SEPResetMilestoneGiveItems(SEPGiveUnlock);

    mType = ESchematicType::EST_Milestone;
    // 原版 HUB 档位就是 1..9（probe_milestone2.log: Schematic_1-1 … Schematic_9-x）。
    // 我们的 T1..T8 直接就是原版档位 1..8 —— **不再 +1**
    // （+1 是因为之前 T0 也注册进了 HUB，把大家整体挤后一档；T0 现在不进 HUB 了）。
    mTechTier = D->Tier;
    mMenuPriority = D->MenuPriority;
    // 原版里程碑 mSchematicCategory 就是空的（probe 里 cat=> ），照抄。
    mSchematicCategory = nullptr;
    mDisplayName = FText::FromString(D->DisplayName);
    mDescription = FText::FromString(D->Description);
    mIsPlayerSpecific = false;
    // ：节点解锁里程碑要有解锁倒计时（原来全是 0=即时解锁，HUB 不显示时间）。
    // 全部档位按原版典型解锁时间砍 3/4（T0 保持即时 0）：
    // T1=60s / T2=90s / T3=120s / T4=120s / T5=240s / T6=300s / T7=300s / T8=300s
    static const float SEPUnlockTimeByTier[9] = { 0.f, 60.f, 90.f, 120.f, 120.f, 240.f, 300.f, 300.f, 300.f };
    mTimeToComplete = SEPUnlockTimeByTier[FMath::Clamp(D->Tier, 0, 8)];

    mCost.Reset();
    if (D->ShardCost > 0)
    {
        UClass* ShardClass = SEPLoadItemClass(GSEPMilestoneShardPath);
        if (!ShardClass)
        {
            UE_LOG(LogSEPMilestone, Error,
                TEXT("[SEPMilestone] '%s': could not load shard class %s"),
                *D->Key.ToString(), GSEPMilestoneShardPath);
            return false;
        }
        mCost.Add(FItemAmount(ShardClass, D->ShardCost));
    }
    // ：菌丝体逆向里程碑费用 = 200 生物质（不走碎片）。
    if (D->BiomassCost > 0)
    {
        // 修正：生物质真实路径是 Resource/**Parts**/GenericBiomass
        // （UnrealPak -list 原版包实证）。上一轮误写成 RawResources 导致类加载失败 → 费用区数量显示 (0)。
        UClass* BiomassClass = SEPLoadItemClass(
            TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_GenericBiomass.Desc_GenericBiomass_C"));
        if (!BiomassClass)
        {
            UE_LOG(LogSEPMilestone, Error,
                TEXT("[SEPMilestone] '%s': could not load biomass class"),
                *D->Key.ToString());
            return false;
        }
        mCost.Add(FItemAmount(BiomassClass, D->BiomassCost));
        UE_LOG(LogSEPMilestone, Warning,
            TEXT("[SEPMilestone] '%s': biomass cost %d added"),
            *D->Key.ToString(), D->BiomassCost);
    }

    // HUB 卡片图标 + 奖励区：
    // 图标统一取该里程碑第一个资源的**原版物品图标**（ ：
    // 直接把资源节点的图标套过来）；奖励区靠构造函数里建好的 SEPGiveUnlock
    // （每种资源 x100），原版 HUB 会把它渲染成带图标的奖励条目。
    UTexture2D* IconTex = nullptr;
    TArray<FItemAmount> GiveItems;

    for (int32 i = 0; i < D->NodeKeys.Num(); ++i)
    {
        const FSEPResourceNodeDef* R = USEPResourceNodeSubsystem::Find(D->NodeKeys[i]);
        if (!R)
        {
            UE_LOG(LogSEPMilestone, Warning,
                TEXT("[SEPMilestone] '%s': resource key '%s' not in table"),
                *D->Key.ToString(), *D->NodeKeys[i].ToString());
            continue;
        }

        UClass* ItemCls = SEPLoadItemClass(R->ResourceClassPath);
        if (!ItemCls)
        {
            UE_LOG(LogSEPMilestone, Error,
                TEXT("[SEPMilestone] '%s': could not load item %s"),
                *D->Key.ToString(), *R->ResourceClassPath);
            continue;
        }

        if (!IconTex)
        {
            IconTex = UFGItemDescriptor::GetSmallIcon(ItemCls);
            if (!IconTex)
            {
                IconTex = UFGItemDescriptor::GetBigIcon(ItemCls);
            }
        }

        // 两个发放地方留一个：草叶只发**一笔 200**（100 造中纯
        // 节点【费用已降为 100】+ 100 启动库存），不再另发第二条；其余资源仍 100。
        const int32 Amount = (D->NodeKeys[i] == FName(TEXT("Leaves")))
            ? 200
            : GSEPMilestoneGrantAmount;
        GiveItems.Add(FItemAmount(ItemCls, Amount));
    }

    // PureNodes 里程碑没有 NodeKeys ⇒ 图标用能量碎片（它也是本里程碑的建造费）。
    if (D->Key == FName(TEXT("PureNodes")) && !IconTex)
    {
        if (UClass* ShardCls = SEPLoadItemClass(GSEPMilestoneShardPath))
        {
            IconTex = UFGItemDescriptor::GetSmallIcon(ShardCls);
            if (!IconTex)
            {
                IconTex = UFGItemDescriptor::GetBigIcon(ShardCls);
            }
        }
    }

    // 崩溃修复：无 NodeKeys 的里程碑 IconTex 为空 ⇒ HUB 点它渲染 null 图标
    // SetTextureParameterValue 崩（0x38 / 0xffffffffffffffff 实证）。给它们直接指定图标。
    // ZincT2（锌线成型）= 锌综合零件（最终产物）；Mycelia（菌丝体培养）= 原版菌丝体图标。
    if (D->Key == FName(TEXT("ZincT2")) && !IconTex)
    {
        IconTex = LoadObject<UTexture2D>(nullptr,
            TEXT("/SEP/UI/Icons/T_Icon_ZincComposite.T_Icon_ZincComposite"));
    }
    if (D->Key == FName(TEXT("Mycelia")) && !IconTex)
    {
        if (UClass* MyceliaCls = SEPLoadItemClass(
                TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_Mycelia.Desc_Mycelia_C")))
        {
            IconTex = UFGItemDescriptor::GetSmallIcon(MyceliaCls);
            if (!IconTex)
            {
                IconTex = UFGItemDescriptor::GetBigIcon(MyceliaCls);
            }
        }
    }

    // （T0 生物质的额外原版类发放已删除——发放收敛到 NodeKeys 循环一笔 200。）

    if (SEPGiveUnlock && GiveItems.Num() > 0)
    {
        SEPGiveUnlock->AddItemsToGive(GiveItems);
    }

    // HUB 卡片中间的解锁区 / 奖励区：必须挂一个**原版蓝图类**的
    // `BP_UnlockRecipe_C` 实例（自建 C++ 子类面板不渲染，空白），
    // 配方通过反射写进它的 mRecipes。
    {
        // 纯度门控（定）：里程碑只发**不纯+普通**两档配方；
        // 纯度规则改版（定）：
        // T6 及以后的节点里程碑（间歇泉/铝土/铀/氮气）**一次开放三种纯度**；
        // T5 及以下的里程碑只发 不纯+普通，纯净统一走 T6高纯解锁里程碑（购买制）。
        // 草叶特殊：只有中纯一档（草叶只有一个纯度即，中纯纯度）。
        const bool bIncludePure = (D->Tier >= 6);
        TArray<TSubclassOf<UFGRecipe>> Recipes;
        for (const FName& Key : D->NodeKeys)
        {
            // 草叶特殊：只有中纯一档（草叶节点T0解锁中纯，且只有中纯一个节点）。
            const bool bIsSingleTierKey = (Key == FName(TEXT("Leaves")));
            for (const TSubclassOf<UFGRecipe>& RecipeCls : SEPSepNodeRecipeClasses())
            {
                const USEPSepNodeRecipeBase* RecipeCDO =
                    RecipeCls ? Cast<USEPSepNodeRecipeBase>(RecipeCls->GetDefaultObject()) : nullptr;
                if (!RecipeCDO || RecipeCDO->SEPResourceKey != Key)
                {
                    continue;
                }
                // T5 及以下的里程碑不发高纯（走 PureNodes）；T6+ 自带三档。
                if (RecipeCDO->SEPPurity == EResourcePurity::RP_Pure && !bIncludePure)
                {
                    continue;
                }
                // 草叶只发中纯。
                if (bIsSingleTierKey && RecipeCDO->SEPPurity != EResourcePurity::RP_Normal)
                {
                    continue;
                }
                Recipes.AddUnique(RecipeCls);
            }
        }

        // 核对后：原版采集建筑（油井 / 资源井增压站 / 资源井抽取器）
        // **不要**放进资源节点的里程碑奖励区 —— 它们原版本来就有，走原版里程碑解锁。
        // 这里只放本 mod 自己的节点配装（每种纯度一条）。
        //
        // （逆向配方）：正向石灰石→菌丝体→生物质已废——
        // 生物质改由节点开采；逆向配方生物质→菌丝体**不在 T2 之前开放**，
        // ：不要挂石英，单独做一个里程碑⇒ 移到独立
        // 里程碑 key=Mycelia（T2 档，费用 1 碎片）奖励区。
        // （菌丝体供 MAM 研究与六矿菌丝体防护涂层（液体）配方。）
        if (D->Key == FName(TEXT("Mycelia")))
        {
            for (const TSubclassOf<UFGRecipe>& RecipeCls : SEPSepBiomassRecipeClasses())
            {
                if (RecipeCls)
                {
                    Recipes.AddUnique(RecipeCls);
                }
            }
        }

        // 高纯解锁里程碑（PureNodes，HUB T6 购买制）：奖励区挂
        // **T5 及以下解锁的资源**的高纯（纯净）节点配方（T6+ 资源的纯净由各自里程碑
        // 自带；生物质只有中纯一档）。
        // 购买后由 SEPNodeRepairSubsystem 按该资源普通纯度已解锁逐个补发进配方管理器。
        if (D->Key == FName(TEXT("PureNodes")))
        {
            for (const TSubclassOf<UFGRecipe>& RecipeCls : SEPSepNodeRecipeClasses())
            {
                const USEPSepNodeRecipeBase* RecipeCDO =
                    RecipeCls ? Cast<USEPSepNodeRecipeBase>(RecipeCls->GetDefaultObject()) : nullptr;
                if (!RecipeCDO || RecipeCDO->SEPPurity != EResourcePurity::RP_Pure
                    || RecipeCDO->SEPResourceKey == FName(TEXT("Leaves")))
                {
                    continue;
                }
                // 产物/原料为空的配方不上奖励区（configure 未覆盖的孤儿 CDO 会显示 N/A）。
                if (RecipeCDO->GetProducts().Num() == 0 || RecipeCDO->GetIngredients().Num() == 0)
                {
                    continue;
                }
                // 只补 T5 及以下资源的纯净（T6+ 资源的纯净由各自里程碑自带）。
                const FSEPResourceNodeDef* RD = nullptr;
                for (const FSEPResourceNodeDef& RT : USEPResourceNodeSubsystem::GetTable())
                {
                    if (RT.Key == RecipeCDO->SEPResourceKey)
                    {
                        RD = &RT;
                        break;
                    }
                }
                if (RD && RD->MilestoneTier < 6)
                {
                    Recipes.AddUnique(RecipeCls);
                }
            }
        }

        // ★2026-11-29 六矿整体从代码中移除（源码保留）：这里原本要遍历
        //   SEPSepMineralRecipeDefs() 统计"被排除出奖励区的矿链配方数"。
        //   六矿里程碑已不进 SEPSepMilestoneClasses()，该遍历永远匹配不到，
        //   摘掉后行为完全不变，同时断开对 SEPSepMineralChain 的唯一活引用。
#if 0
        // 六矿加工链配方挂载：按里程碑 key 匹配 SEPSepMineralRecipeDefs()。
        // ⚠ 崩溃修复：**不再塞进 BP_UnlockRecipe_C 奖励区**——
        // HUB 奖励区 UI 蓝图对 C++ 配方类（USEPSepR_*）execDynamicCast 崩
        // （点锌线成型里程碑展开奖励区 → 0xffffffffffffffff 崩）。
        // C++ 配方改由 SEPSepRegisterMineralChainRecipes()（AddAvailableRecipe，
        // 同节点配方机制）在购买后/世界就绪时注册，绕开奖励区 UI 渲染。
        // 奖励区只保留节点配方（蓝图 BP 类，UI 可正常渲染）。
        {
            int32 MineralSkipped = 0;
            for (const FSEPSepMineralRecipeDef& Def : SEPSepMineralRecipeDefs())
            {
                if (Def.MilestoneKey != D->Key || !Def.Class)
                {
                    continue;
                }
                ++MineralSkipped;
            }
            if (MineralSkipped > 0)
            {
                UE_LOG(LogSEPMilestone, Warning,
                    TEXT("[SEPMilestone] '%s': %d mineral-chain recipe(s) skipped from reward area "
                         "(C++ recipe class would crash HUB UI; registered via AddAvailableRecipe)"),
                    *D->Key.ToString(), MineralSkipped);
            }
        }
#endif

        // CDO 是跨世界存活的：先把上次留下的 recipe 解锁项摘干净，否则同进程换档会越积越多
        // （悬空/重复条目，RF 那边为此专门写过跨世界重建）。
        for (int32 i = mUnlocks.Num() - 1; i >= 0; --i)
        {
            UFGUnlock* U = mUnlocks[i];
            if (!U)
            {
                mUnlocks.RemoveAt(i);
                continue;
            }
            if (UFGUnlockRecipe* RecipeUnlock = Cast<UFGUnlockRecipe>(U))
            {
                if (RecipeUnlock->IsRooted())
                {
                    RecipeUnlock->RemoveFromRoot();
                }
                mUnlocks.RemoveAt(i);
            }
        }

        UClass* BPUnlockClass = SEPGetBPUnlockRecipeClass();
        if (BPUnlockClass && Recipes.Num() > 0)
        {
            UFGUnlockRecipe* Unlock = NewObject<UFGUnlockRecipe>(this, BPUnlockClass);
            if (Unlock)
            {
                const bool bWriteOk = SEPWriteUnlockRecipes(Unlock, Recipes);
                // ROOT-PIN：运行时 NewObject 的实例若被 GC 掉，mUnlocks 里就是悬空指针
                // （本 mod 之前在这里踩过读 0x1e3... 的 AV）。
                Unlock->AddToRoot();
                mUnlocks.Add(Unlock);
                UE_LOG(LogSEPMilestone, Warning,
                    TEXT("[SEPMilestone] '%s': %d recipe(s) into %s (writeOk=%d, mUnlocks=%d)"),
                    *D->Key.ToString(), Recipes.Num(), *Unlock->GetClass()->GetName(),
                    bWriteOk ? 1 : 0, mUnlocks.Num());
            }
            else
            {
                UE_LOG(LogSEPMilestone, Error,
                    TEXT("[SEPMilestone] '%s': NewObject(BP_UnlockRecipe) failed"), *D->Key.ToString());
            }
        }
        else
        {
            UE_LOG(LogSEPMilestone, Error,
                TEXT("[SEPMilestone] '%s': no BP unlock class -> 奖励区会空白"), *D->Key.ToString());
        }
    }

    if (IconTex)
    {
        mSmallSchematicIcon = IconTex;

        // 运行时构造 FSlateBrush：必须显式给 ImageType=FullColor，
        // SetResourceObject 不会把默认的 NoImage 升级成 FullColor（本项目踩过）。
        FSlateBrush Brush;
        Brush.ImageType = ESlateBrushImageType::FullColor;
        Brush.DrawAs = ESlateBrushDrawType::Image;
        Brush.SetResourceObject(IconTex);
        Brush.ImageSize = FVector2D(64.f, 64.f);
        mSchematicIcon = Brush;
    }
    else
    {
        UE_LOG(LogSEPMilestone, Warning,
            TEXT("[SEPMilestone] '%s': no icon resolved (icon will be blank)"), *D->Key.ToString());
    }

    UE_LOG(LogSEPMilestone, Warning,
        TEXT("[SEPMilestone] configured '%s' -> vanillaTier=%d, cost=%d shard(s), %d resource(s), %d unlock(s), icon=%s"),
        *D->DisplayName, mTechTier, D->ShardCost, D->NodeKeys.Num(), mUnlocks.Num(),
        IconTex ? *IconTex->GetName() : TEXT("none"));
    return true;
}

int32 SEPSepConfigureMilestones()
{
    int32 Ok = 0;
    for (const TSubclassOf<UFGSchematic>& Cls : SEPSepMilestoneClasses())
    {
        if (!Cls)
        {
            continue;
        }
        USEPSepMilestoneSchematic* CDO = Cast<USEPSepMilestoneSchematic>(Cls->GetDefaultObject());
        if (CDO && CDO->SEPConfigureMilestone())
        {
            ++Ok;
        }
    }

    UE_LOG(LogSEPMilestone, Warning,
        TEXT("[SEPMilestone] configured %d / %d milestone(s)"),
        Ok, SEPSepMilestoneClasses().Num());
    return Ok;
}

// --------------------------------------------------------------------------- //
// 各里程碑类的构造：只记 key（数据在 SEPConfigureMilestone 里填）
// --------------------------------------------------------------------------- //
USEPSepMilestone_T0::USEPSepMilestone_T0()       { SEPMilestoneKey = FName(TEXT("T0")); }
USEPSepMilestone_SAM::USEPSepMilestone_SAM()     { SEPMilestoneKey = FName(TEXT("SAM")); }
USEPSepMilestone_Quartz::USEPSepMilestone_Quartz()     { SEPMilestoneKey = FName(TEXT("Quartz")); }
USEPSepMilestone_Mycelia::USEPSepMilestone_Mycelia()   { SEPMilestoneKey = FName(TEXT("Mycelia")); }
USEPSepMilestone_Caterium::USEPSepMilestone_Caterium() { SEPMilestoneKey = FName(TEXT("Caterium")); }
USEPSepMilestone_Coal::USEPSepMilestone_Coal()         { SEPMilestoneKey = FName(TEXT("Coal")); }
USEPSepMilestone_Sulfur::USEPSepMilestone_Sulfur()     { SEPMilestoneKey = FName(TEXT("Sulfur")); }
USEPSepMilestone_Oil::USEPSepMilestone_Oil()           { SEPMilestoneKey = FName(TEXT("Oil")); }
USEPSepMilestone_Geyser::USEPSepMilestone_Geyser()     { SEPMilestoneKey = FName(TEXT("Geyser")); }
USEPSepMilestone_Bauxite::USEPSepMilestone_Bauxite()   { SEPMilestoneKey = FName(TEXT("Bauxite")); }
USEPSepMilestone_Uranium::USEPSepMilestone_Uranium()   { SEPMilestoneKey = FName(TEXT("Uranium")); }
USEPSepMilestone_Nitrogen::USEPSepMilestone_Nitrogen() { SEPMilestoneKey = FName(TEXT("Nitrogen")); }
USEPSepMilestone_PureNodes::USEPSepMilestone_PureNodes() { SEPMilestoneKey = FName(TEXT("PureNodes")); }
USEPSepMilestone_Zinc::USEPSepMilestone_Zinc()             { SEPMilestoneKey = FName(TEXT("Zinc")); }
USEPSepMilestone_ZincT2::USEPSepMilestone_ZincT2()         { SEPMilestoneKey = FName(TEXT("ZincT2")); }
USEPSepMilestone_Titanium::USEPSepMilestone_Titanium()     { SEPMilestoneKey = FName(TEXT("Titanium")); }
USEPSepMilestone_Magnesium::USEPSepMilestone_Magnesium()   { SEPMilestoneKey = FName(TEXT("Magnesium")); }
USEPSepMilestone_Radium::USEPSepMilestone_Radium()         { SEPMilestoneKey = FName(TEXT("Radium")); }
USEPSepMilestone_DeepYttrium::USEPSepMilestone_DeepYttrium() { SEPMilestoneKey = FName(TEXT("DeepYttrium")); }
USEPSepMilestone_Stardust::USEPSepMilestone_Stardust()     { SEPMilestoneKey = FName(TEXT("Stardust")); }