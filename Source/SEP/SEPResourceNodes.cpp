#include "SEPResourceNodes.h"

#include "Engine/World.h"
#include "TimerManager.h"                     // 重试绑定委托
#include "Kismet/GameplayStatics.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"              // 调试控制台命令
#include "UObject/UObjectGlobals.h"           // LoadClass
#include "UObject/UnrealType.h"               // FSoftObjectProperty/FindFProperty —— SEP.DumpNodes
#include "UObject/UObjectIterator.h"          // TObjectIterator<UClass> —— SEP.DumpManagers
#include "EngineUtils.h"                      // TActorIterator —— SEP.DumpNodes
#include "Resources/FGResourceNodeBase.h"     // AFGResourceNodeBase —— SEP.DumpNodes
#include "Misc/PackageName.h"                  // FPackageName::GetShortName

#include "Resources/FGResourceDescriptor.h"   // UFGResourceDescriptor
#include "Resources/FGResourceDeposit.h"      // AFGResourceDeposit —— 非 abstract 的矿石沉积物
#include "Resources/FGItemDescriptor.h"       // UFGItemDescriptor（发矿用）
#include "FGResourceNodeGeyser.h"             // AFGResourceNodeGeyser —— 非 abstract 的间歇泉节点
#include "FGSchematic.h"                      // UFGSchematic, EST_Milestone, GetTechTier
#include "FGSchematicManager.h"               // AFGSchematicManager + 购买委托
#include "FGTutorialIntroManager.h"           // AFGTutorialIntroManager（T0 完成 / 跳过开局）
#include "FGCharacterPlayer.h"                // AFGCharacterPlayer::GetInventory()
#include "FGInventoryComponent.h"             // UFGInventoryComponent::AddStack
#include "SEPNodeResourceDescriptors.h"       // SEP 自建的生物质/菌丝体资源描述符
#include "SEPMilestones.h"                    // SEPFindMilestoneByClass（解锁里程碑 → 资源）
#include "SEPShop.h"                          // SEPSepShopProducts（SEP.Status 里报数量）
#include "SEPNodeBuildData.h"                 // 建造枪条目：解锁 / 诊断 / 隐藏原版石油井
#include "SEPNodeActor.h"                     // AFGSEPResourceNodeActor（调试用直接生成节点）
#include "SEPNodeBuildable.h"                 // AFGSEPNodeBuildable（SEP.NodeDiag 统计/接口检查）
#include "FGSampleInterface.h"                // IFGSampleInterface（SEP.NodeDiag 中键复制接口检查）

DEFINE_LOG_CATEGORY_STATIC(LogSEPResNode, Log, All);

namespace
{
    /** 海平面（cm），与 gen_sea_map.py 的 Z_OFFSET_M=1000 同口径。 */
    constexpr float SEPSeaLevelZ = 100000.f;

    /** 节点摆在外圈多远（cm）。80m，落在平台外侧、玩家一眼能看到。 */
    constexpr float SEPNodeRingRadius = 8000.f;

    /** T0 开局物资：每种矿发多少（= 1 组）。 */
    constexpr int32 SEPStartGrantAmount = 100;

    /** 三档纯度的固定顺序：不纯 -> 普通 -> 纯净。 */
    const EResourcePurity GThreePurities[3] = {
        EResourcePurity::RP_Inpure,
        EResourcePurity::RP_Normal,
        EResourcePurity::RP_Pure
    };

    const TCHAR* PuritySuffix(EResourcePurity Purity)
    {
        switch (Purity)
        {
        case EResourcePurity::RP_Inpure: return TEXT("不纯");
        case EResourcePurity::RP_Pure:   return TEXT("纯净");
        default:                         return TEXT("普通");
        }
    }

    /** 节点唯一 id：Key#纯度。 */
    FName MakeNodeId(FName Key, EResourcePurity Purity)
    {
        return FName(*FString::Printf(TEXT("%s#%d"), *Key.ToString(), static_cast<int32>(Purity)));
    }
}

// --------------------------------------------------------------------------- //
// 原版描述符类加载（所有 LoadClass 都必须走这里）
// --------------------------------------------------------------------------- //
UClass* SEPLoadItemClass(const FString& AssetPath)
{
    if (AssetPath.IsEmpty())
    {
        return nullptr;
    }

    // ① 原样：原生 C++ 类路径，或调用方已经自带 `_C`。
    if (UClass* Cls = LoadClass<UObject>(nullptr, *AssetPath, /*Filename*/ nullptr, LOAD_NoWarn))
    {
        return Cls;
    }

    // ② 蓝图资产的正解：`/Game/A/Desc_X.Desc_X` -> `/Game/A/Desc_X.Desc_X_C`。
    const FString Suffixed = AssetPath + TEXT("_C");
    if (UClass* Cls = LoadClass<UObject>(nullptr, *Suffixed, /*Filename*/ nullptr, LOAD_NoWarn))
    {
        return Cls;
    }

    // ③ 兜底：只给了包路径（没有 `.对象名`）时自己补全成 `Pkg.Pkg_C`。
    if (!AssetPath.Contains(TEXT(".")))
    {
        const FString ShortName = FPackageName::GetShortName(AssetPath);
        const FString Full = FString::Printf(TEXT("%s.%s_C"), *AssetPath, *ShortName);
        if (UClass* Cls = LoadClass<UObject>(nullptr, *Full, /*Filename*/ nullptr, LOAD_NoWarn))
        {
            return Cls;
        }
    }

    UE_LOG(LogSEPResNode, Error,
        TEXT("[SEPResNode] SEPLoadItemClass failed for '%s' (tried plain / _C / Pkg.Pkg_C)"),
        *AssetPath);
    return nullptr;
}

UClass* SEPLoadNodeResourceClass(FName ResourceKey)
{
    // 生物质 / 菌丝体 / 草叶：**必须用 SEP 自建类**（2026-11-19 二次实测铁证）：
    // 原版这三个物品只是普通 UFGItemDescriptor（非 UFGResourceDescriptor 子类）。
    // ① 直接 SetResourceClass(原版类)：TSubclassOf 读时校验清空 → mResourceClass 空；
    // ② 反射写 mResourceClass=原版类：能存进去，但 GetResourceClass() 返回时
    //    TSubclassOf 拷贝校验再次清空 → FGResourceNode.cpp:235 `check(GetResourceClass())`
    //    assert 崩（采矿机 BeginPlay 铁证）。
    // ⇒ 节点资源类只能是 SEP 自建类（UFGResourceDescriptor 子类，校验恒过）。
    // 产出转原版类：生物质/菌丝体靠转换泵；**草叶靠自建节点 GetResourceClass() 覆写
    // 直接返回原版 Desc_Leaves（裸指针绕校验）⇒ 零泵、机器/手搓/便携/HUD 全认**。
    if (ResourceKey == FName(TEXT("Biomass")))
    {
        return USEPSepBiomassResource::StaticClass();
    }
    if (ResourceKey == FName(TEXT("Mycelia")))
    {
        return USEPSepMyceliaResource::StaticClass();
    }
    if (ResourceKey == FName(TEXT("Leaves")))
    {
        return USEPSepLeavesResource::StaticClass();
    }

    const FSEPResourceNodeDef* Def = USEPResourceNodeSubsystem::Find(ResourceKey);
    if (!Def)
    {
        UE_LOG(LogSEPResNode, Error,
            TEXT("[SEPResNode] SEPLoadNodeResourceClass: '%s' not in table"),
            *ResourceKey.ToString());
        return nullptr;
    }
    return SEPLoadItemClass(Def->ResourceClassPath);
}

// --------------------------------------------------------------------------- //
// 设计草案表
// --------------------------------------------------------------------------- //
const TArray<FSEPResourceNodeDef>& USEPResourceNodeSubsystem::GetTable()
{
    static const TArray<FSEPResourceNodeDef> Table = []()
    {
        TArray<FSEPResourceNodeDef> T;

        // bThree == true -> 出三种纯度（不纯 / 普通 / 纯净）
        // bThree == false -> 只出中纯（Normal）一个（草叶节点）
        // bGeyser == true -> 用间歇泉节点类（AFGResourceNodeGeyser）
        auto Add = [&T](const TCHAR* Key, const TCHAR* Name, int32 Tier,
                        const TCHAR* ResPath, int32 Cost, bool bThree, bool bGeyser = false,
                        bool bNewMine = false)
        {
            FSEPResourceNodeDef& D = T.AddDefaulted_GetRef();
            D.Key = FName(Key);
            D.DisplayName = Name;
            D.MilestoneTier = Tier;
            D.ResourceClassPath = ResPath;
            D.BuildCost = Cost;
            // 费用已上移到**里程碑**（SEPMilestones 的 ShardCost），节点创建本身不扣费。
            D.CostShardAmount = 0;
            D.bThreePurities = bThree;
            D.bGeyserNode = bGeyser;
            D.bSEPNewMine = bNewMine;
        };

        // 所有描述符路径都是 在编辑器里 list_assets 逐条查出来的真路径
        // （probe_rd.log），不是凭印象写的。原版命名和中文叫法不一致的已标注：
        // 石灰石 = Desc_Stone（原版叫 Stone） / 钦金 = Desc_OreGold（原版叫 Gold）
        // 生物质 = Desc_GenericBiomass / 间歇泉 = Desc_Geyser

        // ---- T0：**手动解锁但免费**（BuildCost=0）----
        // ：**草叶节点**（T0 解锁中纯，只有中纯一档，bThree=false）。
        // 产出 = 原版草叶（Desc_Leaves），玩家用原版配方「草叶→生物质」
        // （Recipe_Biomass_Leaves，10 草叶→5 生物质，手搓台+构造器）搓生物质。
        // ResourceClassPath 填**原版** Desc_Leaves——它用于里程碑发放 100 个草叶
        // + 建造费扣原版草叶（玩家背包里是原版类，扣得到）；节点实际资源类由
        // SEPLoadNodeResourceClass("Leaves") 特判成 SEP 自建壳类（铁律：塞原版类会崩）。
        Add(TEXT("Limestone"), TEXT("石灰石"), 0,
            TEXT("/Game/FactoryGame/Resource/RawResources/Stone/Desc_Stone.Desc_Stone"),
            0, true);
        Add(TEXT("Leaves"), TEXT("草叶"), 0,
            TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_Leaves.Desc_Leaves"),
            0, false);
        // 旧存档兼容：**生物质节点条目保留**（原 T0 生物质节点已定稿改草叶，不再新增建造）。
        // 老存档里已建的生物质节点（key=Biomass）读档时 Find("Biomass") 必须能查到，
        // 否则 SEPResourceClass 解析失败 → 矿机罢工。
        // 资源类走 SEP 自建壳类（USEPSepBiomassResource），矿机产出 SEP 类 → 皮带转换泵
        // 换原版生物质（与草叶同链路）。建造条目不注册（gen 脚本已不含 Biomass，
        // 新玩家菜单里只有草叶节点）。
        Add(TEXT("Biomass"), TEXT("生物质"), 0,
            TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_GenericBiomass.Desc_GenericBiomass"),
            0, false);
        Add(TEXT("Iron"), TEXT("铁矿石"), 0,
            TEXT("/Game/FactoryGame/Resource/RawResources/OreIron/Desc_OreIron.Desc_OreIron"),
            0, true);
        Add(TEXT("Copper"), TEXT("铜矿石"), 0,
            TEXT("/Game/FactoryGame/Resource/RawResources/OreCopper/Desc_OreCopper.Desc_OreCopper"),
            0, true);

        // ---- T1 ----
        // ：**菌丝体不做节点**（同上，配方制造）。
        Add(TEXT("SAM"), TEXT("SAM"), 1,
            TEXT("/Game/FactoryGame/Resource/RawResources/SAM/Desc_SAM.Desc_SAM"),
            100, true);

        // ---- T2 ----
        Add(TEXT("Quartz"), TEXT("石英"), 2,
            TEXT("/Game/FactoryGame/Resource/RawResources/RawQuartz/Desc_RawQuartz.Desc_RawQuartz"),
            100, true);
        Add(TEXT("Caterium"), TEXT("钦金"), 2,
            TEXT("/Game/FactoryGame/Resource/RawResources/OreGold/Desc_OreGold.Desc_OreGold"),
            100, true);

        // ---- T3 / T4 ----
        Add(TEXT("Coal"), TEXT("煤"), 3,
            TEXT("/Game/FactoryGame/Resource/RawResources/Coal/Desc_Coal.Desc_Coal"),
            100, true);
        Add(TEXT("Sulfur"), TEXT("硫"), 4,
            TEXT("/Game/FactoryGame/Resource/RawResources/Sulfur/Desc_Sulfur.Desc_Sulfur"),
            100, true);

        // ---- T5 石油（ 定：走原版）----
        // 资源类 = 原版**液体**石油 `Desc_LiquidOil`，于是原版油泵（Oil Extractor）
        // 能正常识别并放上去，产出也跟原版一样是液体石油。
        // （之前用桶装石油描述符，油泵的允许列表里没有它 ⇒ 放不上，报的就是这个）
        Add(TEXT("Oil"), TEXT("石油"), 5,
            TEXT("/Game/FactoryGame/Resource/RawResources/CrudeOil/Desc_LiquidOil.Desc_LiquidOil"),
            100, true);

        // ---- T6 间歇泉（ 定：走原版）----
        // 资源类回到原版 `Desc_Geyser`：它只服务**地热发电机**（形态 RF_INVALID，矿机挖不了），
        // 这正是原版间歇泉的行为，也是说间歇泉节点错误的正解。
        Add(TEXT("Geyser"), TEXT("间歇泉"), 6,
            TEXT("/Game/FactoryGame/Resource/RawResources/Geyser/Desc_Geyser.Desc_Geyser"),
            100, true);

        // ---- T7 ----
        Add(TEXT("Bauxite"), TEXT("铝土"), 7,
            TEXT("/Game/FactoryGame/Resource/RawResources/OreBauxite/Desc_OreBauxite.Desc_OreBauxite"),
            100, true);

        // ---- T8 铀 ----
        Add(TEXT("Uranium"), TEXT("铀"), 8,
            TEXT("/Game/FactoryGame/Resource/RawResources/OreUranium/Desc_OreUranium.Desc_OreUranium"),
            100, true);

        // ---- T8 氮气（ 定：走原版）----
        // 资源类回到原版 `Desc_NitrogenGas`。这样资源井（Resource Well）链路才认，
        // 而不是像桶装氮气那样谁都放不上。
        Add(TEXT("Nitrogen"), TEXT("氮气"), 8,
            TEXT("/Game/FactoryGame/Resource/RawResources/NitrogenGas/Desc_NitrogenGas.Desc_NitrogenGas"),
            100, true);

        // 把新 7 大矿先从代码中移除，我先跑一遍完整流程：
        // 锌/钛/镁/镭/深钇/星尘 七矿注册已整体移除（含里程碑/节点配方/物品注册，
        // 见 SEPMilestones.cpp / SEPNodeBuildEntries.cpp / SEPNodeResourceDescriptors.cpp），
        // 只保留原版资源节点（石灰石/铁/铜/草叶/SAM/石英/钦金/煤/硫/石油/间歇泉/
        // 铝土/铀/氮气）。七矿重新开放时按 SEPSixMinerals.h 的类恢复即可。

        return T;
    }();

    return Table;
}

const FSEPResourceNodeDef* USEPResourceNodeSubsystem::Find(FName Key)
{
    for (const FSEPResourceNodeDef& D : GetTable())
    {
        if (D.Key == Key)
        {
            return &D;
        }
    }
    return nullptr;
}

// --------------------------------------------------------------------------- //
// 生命周期
// --------------------------------------------------------------------------- //
bool USEPResourceNodeSubsystem::IsSepWorld(UWorld& World)
{
    // 与 SEPEnvironmentSubsystem 完全一致的激活判据
    //（那边踩过判据写错 -> 整个修复静默不生效的坑）。
    TArray<AActor*> Found;
    UGameplayStatics::GetAllActorsWithTag(&World, FName("SEPEnvSun"), Found);
    if (Found.Num() > 0)
    {
        return true;
    }

    const FString MapName = World.GetMapName();
    return MapName.Contains(TEXT("SeaLevel")) ||
           World.GetName().Contains(TEXT("SeaLevel")) ||
           MapName.Contains(TEXT("/SEP/"));
}

void USEPResourceNodeSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);

    // 自建资源描述符的图标必须在这里补（越早越好，早于任何 UI 打开）：
    // 原版 `UFGItemDescriptor::GetSmallIcon()` 是静态函数直接读 `mSmallIcon` 成员，
    // 不经过 `Internal_GetSmallIcon()` 虚函数 ⇒ 不填成员就是灰叉。
    SEPSepEnsureResourceIcons(&InWorld);

    bIsSepWorld = IsSepWorld(InWorld);
    if (!bIsSepWorld)
    {
        return;
    }

    // ：T0 的四个要手动解锁，但是它是免费的。
    // ⇒ T0 档位开局就处于已解锁（可手动解锁节点）状态，不需要买里程碑；
    // 节点仍然要玩家手动点解锁才创建，不是开局自动生成。
    UnlockedTiers.Add(0);

    const TArray<FSEPResourceNodeDef>& Table = GetTable();
    int32 T0Count = 0, ThreeP = 0;
    for (const FSEPResourceNodeDef& D : Table)
    {
        if (D.MilestoneTier == 0) { ++T0Count; }
        if (D.bThreePurities)     { ++ThreeP; }
    }
    UE_LOG(LogSEPResNode, Warning,
        TEXT("[SEPResNode] table loaded: %d entries (T0=%d free-manual, %d three-purity)"),
        Table.Num(), T0Count, ThreeP);

    if (!TryBindHooks())
    {
        // 子系统还没 spawn 全：每 0.5s 重试，全部绑上即停。
        UE_LOG(LogSEPResNode, Warning,
            TEXT("[SEPResNode] managers not ready -> retrying hook bind every 0.5s"));
        InWorld.GetTimerManager().SetTimer(
            BindRetryTimer, FTimerDelegate::CreateWeakLambda(this, [this]()
            {
                TryBindHooks();
            }), 0.5f, true);
    }

    // 定：把 MOD 中隐藏的全部开放，玩家要能看得见、可以建造，且跟随里程碑解锁。
    // 原先这里有个每 2 秒重试的隐藏原版油泵 / 地热发电机 / 资源井定时器，
    // 会把买完里程碑的油井从建造菜单里踢掉（ `[SEPBuild] hide from build menu`）。
    // 现在整块删掉：不隐藏任何原版建筑，解锁完全交给原版里程碑（这些建筑原版本来就有）。

    // 但是：`AFGRecipeManager::mAvailableRecipes` 是 **SaveGame 字段** ——
    // 老存档里被旧代码隐藏掉的油泵/资源井这个删除动作已经被写进存档了，
    // 光删代码救不回来（我是全解锁情况下还是没有油井）。
    // ⇒ 进图后跑一次把已购里程碑声明解锁、但可用列表里没有的配方补回去。
    // 为什么用定时器重试：schematic/recipe 管理器是 BeginPlay 之后才就绪的，
    // 存档数据也是那时才 PostLoadGame 灌进来。
    FTimerDelegate RepairDelegate = FTimerDelegate::CreateWeakLambda(this, [this]()
    {
        UWorld* W = GetWorld();
        if (!W)
        {
            return;
        }
        if (SEPSepRestoreUnlockedRecipes(W) >= 0)
        {
            W->GetTimerManager().ClearTimer(RecipeRepairTimer);
        }
    });
    InWorld.GetTimerManager().SetTimer(RecipeRepairTimer, RepairDelegate, 3.f, true);
}

bool USEPResourceNodeSubsystem::TryBindHooks()
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return false;
    }

    if (!bSchematicBound)
    {
        if (AFGSchematicManager* Manager = AFGSchematicManager::Get(World))
        {
            Manager->PurchasedSchematicInstigatorDelegate.AddDynamic(
                this, &USEPResourceNodeSubsystem::HandleSchematicPurchased);
            bSchematicBound = true;
            UE_LOG(LogSEPResNode, Warning, TEXT("[SEPResNode] milestone hook bound"));
        }
    }

    if (!bIntroBound)
    {
        if (AFGTutorialIntroManager* Intro = AFGTutorialIntroManager::Get(World))
        {
            // 跳过开局两条路都会走：教程完成 / 开场序列被跳过。
            Intro->mOnTutorialCompleted.AddDynamic(
                this, &USEPResourceNodeSubsystem::HandleTutorialCompleted);
            Intro->OnIntroSkipped.AddDynamic(
                this, &USEPResourceNodeSubsystem::HandleIntroSkipped);
            bIntroBound = true;
            UE_LOG(LogSEPResNode, Warning, TEXT("[SEPResNode] T0 intro hook bound"));
        }
    }

    if (bSchematicBound && bIntroBound)
    {
        World->GetTimerManager().ClearTimer(BindRetryTimer);

        // T0 四种资源**不做**进图自动解锁（ ：改到T0，玩家建设枢纽后，
        // 去里程碑T0里手动解锁）⇒ 完全由 T0 里程碑购买回调驱动。

        // ：这里原来会把原版油泵 / 资源井从建造枪菜单隐藏，已删除。
        // 现在原版建筑一律可见、可建，解锁跟随各自里程碑。
        return true;
    }
    return false;
}

// --------------------------------------------------------------------------- //
// 里程碑 -> 标记已解锁（手动解锁才创建节点）
// --------------------------------------------------------------------------- //
FVector USEPResourceNodeSubsystem::NodeLocationFor(int32 Tier, int32 Index)
{
    // 确定性摆放：按档位错开角度，避免同一个位置重叠。
    const float Angle = FMath::DegreesToRadians(
        static_cast<float>((Tier * 40 + Index * 37) % 360));
    const float Radius = SEPNodeRingRadius + 600.f * static_cast<float>(Index);
    return FVector(FMath::Cos(Angle) * Radius,
                   FMath::Sin(Angle) * Radius,
                   SEPSeaLevelZ);
}

bool USEPResourceNodeSubsystem::HasNodeBeenCreated(FName Key) const
{
    const FString Prefix = Key.ToString() + TEXT("#");
    for (const FName& Id : CreatedNodeIds)
    {
        if (Id.ToString().StartsWith(Prefix))
        {
            return true;
        }
    }
    return false;
}

/** 解锁时发放的资源数量（T1到T9解锁的初始只发放100矿/石油氮气发放 100 桶）。 */
namespace
{
    constexpr int32 SEPUnlockGrantAmount = 100;
}

UFGInventoryComponent* USEPResourceNodeSubsystem::GetPlayerInventory() const
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return nullptr;
    }

    APlayerController* PC = World->GetFirstPlayerController();
    AFGCharacterPlayer* Character = PC ? Cast<AFGCharacterPlayer>(PC->GetPawn()) : nullptr;
    return Character ? Character->GetInventory() : nullptr;
}

int32 USEPResourceNodeSubsystem::GrantUnlockResources(const TArray<FName>& Keys, int32 Amount)
{
    UFGInventoryComponent* Inventory = GetPlayerInventory();
    if (!Inventory)
    {
        UE_LOG(LogSEPResNode, Warning,
            TEXT("[SEPResNode] grant skipped: player inventory not available"));
        return 0;
    }

    int32 Granted = 0;
    for (const FName& Key : Keys)
    {
        const FSEPResourceNodeDef* Def = Find(Key);
        if (!Def)
        {
            continue;
        }

        // 防重复发放：同一资源只发一次初始物资。
        // T0 在教程完成 / 跳过开局已经发过，再买免费的 T0 里程碑不能再发一次。
        if (GrantedResources.Contains(Key))
        {
            UE_LOG(LogSEPResNode, Warning,
                TEXT("[SEPResNode] grant skipped (already granted once): %s"), *Def->DisplayName);
            continue;
        }

        UClass* Cls = SEPLoadItemClass(Def->ResourceClassPath);
        if (!Cls)
        {
            UE_LOG(LogSEPResNode, Error,
                TEXT("[SEPResNode] grant: could not load %s"), *Def->ResourceClassPath);
            continue;
        }

        Inventory->AddStack(FInventoryStack(Amount, Cls), /*allowPartialAdd*/ true);
        GrantedResources.Add(Key);
        ++Granted;
        UE_LOG(LogSEPResNode, Warning,
            TEXT("[SEPResNode] grant: %d x %s"), Amount, *Def->DisplayName);
    }
    return Granted;
}

int32 USEPResourceNodeSubsystem::CreateNodesForKeys(const TArray<FName>& Keys)
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return 0;
    }

    // 修初始三矿发了 2 组：里程碑购买回调**不再发物品**。
    // 原来这里 GrantUnlockResources(100) + HUB 奖励区 GiveItems(100) 双通道各发一遍
    // ⇒ 铁矿/铜矿/石灰石每个到手 200（2 组）。
    // 发放统一收敛到 HUB 奖励区 GiveItems（卡片上可见+100，账目清楚）；
    // 本回调只负责解锁建造条目。
    const int32 Unlocked = SEPSepUnlockNodeBuildEntries(World, Keys);

    for (const FName& Key : Keys)
    {
        UnlockedResources.Add(Key);
    }

    UE_LOG(LogSEPResNode, Warning,
        TEXT("[SEPResNode] CreateNodesForKeys: %d key(s) -> %d build entr(ies) unlocked (items come from the HUB reward panel)"),
        Keys.Num(), Unlocked);
    return Unlocked;
}

int32 USEPResourceNodeSubsystem::CreateNodesForTier(int32 Tier)
{
    if (!GetWorld())
    {
        return 0;
    }

    TArray<FName> Keys;
    for (const FSEPResourceNodeDef& D : GetTable())
    {
        if (D.MilestoneTier == Tier)
        {
            Keys.Add(D.Key);
        }
    }

    if (Keys.Num() == 0)
    {
        UE_LOG(LogSEPResNode, Warning, TEXT("[SEPResNode] T%d has no resource"), Tier);
        return 0;
    }

    UnlockedTiers.Add(Tier);

    const int32 Unlocked = CreateNodesForKeys(Keys);
    UE_LOG(LogSEPResNode, Warning,
        TEXT("[SEPResNode] T%d manual unlock: %d resource(s), %d build entr(ies)"),
        Tier, Keys.Num(), Unlocked);
    return Unlocked;
}

int32 USEPResourceNodeSubsystem::CreateNodesForResource(FName Key)
{
    if (!GetWorld())
    {
        return 0;
    }

    if (!Find(Key))
    {
        UE_LOG(LogSEPResNode, Warning, TEXT("[SEPResNode] '%s' not in table"), *Key.ToString());
        return 0;
    }

    const int32 Unlocked = CreateNodesForKeys({ Key });
    UE_LOG(LogSEPResNode, Warning,
        TEXT("[SEPResNode] '%s' manual unlock: %d build entr(ies)"), *Key.ToString(), Unlocked);
    return Unlocked;
}

AFGResourceNode* USEPResourceNodeSubsystem::SpawnResourceNode(
    FName Key, const FVector& Location, EResourcePurity Purity)
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return nullptr;
    }

    const FSEPResourceNodeDef* Def = Find(Key);
    if (!Def)
    {
        UE_LOG(LogSEPResNode, Warning, TEXT("[SEPResNode] '%s' not in table"), *Key.ToString());
        return nullptr;
    }

    // 用我们自己的圆形节点（可放 MK1~MK3 矿机）。
    // 原版 AFGResourceDeposit（矿机放不上）/ AFGResourceNodeGeyser（只接地热）都不合适。
    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    AFGSEPResourceNodeActor* Node = World->SpawnActor<AFGSEPResourceNodeActor>(
        AFGSEPResourceNodeActor::StaticClass(),
        FTransform(FRotator::ZeroRotator, Location), Params);
    if (!Node)
    {
        UE_LOG(LogSEPResNode, Error,
            TEXT("[SEPResNode] '%s': SpawnActor failed"), *Key.ToString());
        return nullptr;
    }

    Node->SEPInit(Key, Purity);

    CreatedNodeIds.Add(MakeNodeId(Key, Purity));

    UE_LOG(LogSEPResNode, Warning,
        TEXT("[SEPResNode] spawned debug node '%s'(%s) at %s purity=%s"),
        *Def->DisplayName, *Key.ToString(), *Location.ToCompactString(), PuritySuffix(Purity));

    return Node;
}

// --------------------------------------------------------------------------- //
// T0 开局物资：四种矿各 100
// --------------------------------------------------------------------------- //
int32 USEPResourceNodeSubsystem::GrantT0StartingResources()
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return 0;
    }

    APlayerController* PC = World->GetFirstPlayerController();
    AFGCharacterPlayer* Character = PC ? Cast<AFGCharacterPlayer>(PC->GetPawn()) : nullptr;
    UFGInventoryComponent* Inventory = Character ? Character->GetInventory() : nullptr;
    if (!Inventory)
    {
        UE_LOG(LogSEPResNode, Warning,
            TEXT("[SEPResNode] T0 grant skipped: player inventory not available yet"));
        return 0;
    }

    int32 Granted = 0;
    for (const FSEPResourceNodeDef& D : GetTable())
    {
        if (D.MilestoneTier != 0)
        {
            continue;
        }

        // 已经通过 T0 里程碑发过了 -> 不重复发。
        if (GrantedResources.Contains(D.Key))
        {
            continue;
        }

        UClass* Cls = SEPLoadItemClass(D.ResourceClassPath);
        if (!Cls)
        {
            UE_LOG(LogSEPResNode, Error,
                TEXT("[SEPResNode] T0 grant: could not load %s"), *D.ResourceClassPath);
            continue;
        }

        Inventory->AddStack(FInventoryStack(SEPStartGrantAmount, Cls), /*allowPartialAdd*/ true);
        // 记一笔：之后再买免费的 T0 里程碑时不会再发一遍。
        GrantedResources.Add(D.Key);
        ++Granted;
        UE_LOG(LogSEPResNode, Warning,
            TEXT("[SEPResNode] T0 grant: %d x %s"), SEPStartGrantAmount, *D.DisplayName);
    }

    UE_LOG(LogSEPResNode, Warning,
        TEXT("[SEPResNode] T0 starting resources granted: %d kind(s) x %d"),
        Granted, SEPStartGrantAmount);
    return Granted;
}

void USEPResourceNodeSubsystem::HandleTutorialCompleted()
{
    if (!bIsSepWorld || bT0ResourcesGranted)
    {
        return;
    }
    bT0ResourcesGranted = true;
    // 不再在这里发矿： 改到T0，玩家建设枢纽后，去里程碑T0里手动解锁
    // ⇒ 解锁 + 100 个矿全部由 T0 里程碑的购买回调驱动。
    UE_LOG(LogSEPResNode, Warning,
        TEXT("[SEPResNode] T0 tutorial completed (T0 resources now come from the T0 milestone)"));
}

void USEPResourceNodeSubsystem::HandleIntroSkipped()
{
    if (!bIsSepWorld || bT0ResourcesGranted)
    {
        return;
    }
    bT0ResourcesGranted = true;
    // 同上：开局不再自动发，交给 T0 里程碑。
    UE_LOG(LogSEPResNode, Warning,
        TEXT("[SEPResNode] intro skipped (= T0 done) -- T0 resources come from the T0 milestone"));
}

void USEPResourceNodeSubsystem::HandleSchematicPurchased(
    TSubclassOf<UFGSchematic> PurchasedSchematic, AFGCharacterPlayer* /*PurchaseInstigator*/)
{
    if (!PurchasedSchematic || !bIsSepWorld)
    {
        return;
    }

    // 先看是不是我们自己的资源节点里程碑。
    // T1~T8 每个矿一个里程碑；T0 是四个矿合并成一个里程碑，
    // 所以这里按里程碑 → 一组资源 key解锁，而不是按档位。
    if (const FSEPMilestoneDef* Def = SEPFindMilestoneByClass(PurchasedSchematic))
    {
        UE_LOG(LogSEPResNode, Warning,
            TEXT("[SEPResNode] SEP milestone '%s' purchased -> unlocking %d resource(s)"),
            *Def->DisplayName, Def->NodeKeys.Num());
        CreateNodesForKeys(Def->NodeKeys);
        return;
    }

    // 原版 HUB 里程碑：只记（原版里程碑不驱动我们的节点解锁）。
    const ESchematicType Type = UFGSchematic::GetType(PurchasedSchematic);
    if (Type != ESchematicType::EST_Milestone)
    {
        return;
    }

    const int32 Tier = UFGSchematic::GetTechTier(PurchasedSchematic);
    UnlockedTiers.Add(Tier);

    UE_LOG(LogSEPResNode, Warning,
        TEXT("[SEPResNode] vanilla milestone %s purchased (T%d) -> recorded only, "
             "SEP nodes are unlocked by SEP milestones"),
        *PurchasedSchematic->GetName(), Tier);

    if (bAutoCreateOnMilestone)
    {
        CreateNodesForTier(Tier);
    }
}

// --------------------------------------------------------------------------- //
// 调试控制台命令（正式 UI 没做之前，用它们验证链路）
// SEP.CreateNode <Key> [0=不纯 1=普通 2=纯净]
// SEP.CreateTier <Tier>
// SEP.GrantT0
// --------------------------------------------------------------------------- //
namespace
{
    USEPResourceNodeSubsystem* GetSepSubsystem(UWorld* World)
    {
        return World ? World->GetSubsystem<USEPResourceNodeSubsystem>() : nullptr;
    }

    FAutoConsoleCommandWithWorldAndArgs GSepCmdCreateNode(
        TEXT("SEP.CreateNode"),
        TEXT("Create one SEP resource node: SEP.CreateNode <Key> [purity 0=impure 1=normal 2=pure]"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& Args, UWorld* World)
            {
                USEPResourceNodeSubsystem* S = GetSepSubsystem(World);
                if (!S || Args.Num() < 1)
                {
                    return;
                }
                const int32 P = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 1;
                const EResourcePurity Purity =
                    (P == 0) ? EResourcePurity::RP_Inpure :
                    (P == 2) ? EResourcePurity::RP_Pure :
                               EResourcePurity::RP_Normal;
                S->SpawnResourceNode(FName(*Args[0]),
                                     FVector(0.f, 0.f, 0.f), Purity);
            }));

    FAutoConsoleCommandWithWorldAndArgs GSepCmdCreateTier(
        TEXT("SEP.CreateTier"),
        TEXT("Create all SEP resource nodes of a milestone tier: SEP.CreateTier <0-8>"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& Args, UWorld* World)
            {
                USEPResourceNodeSubsystem* S = GetSepSubsystem(World);
                if (!S || Args.Num() < 1)
                {
                    return;
                }
                S->CreateNodesForTier(FCString::Atoi(*Args[0]));
            }));

    FAutoConsoleCommandWithWorldAndArgs GSepCmdGrantT0(
        TEXT("SEP.GrantT0"),
        TEXT("Grant the T0 starting resources (100 of each T0 mineral) to the player"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& /*Args*/, UWorld* World)
            {
                if (USEPResourceNodeSubsystem* S = GetSepSubsystem(World))
                {
                    S->GrantT0StartingResources();
                }
            }));

    FAutoConsoleCommandWithWorldAndArgs GSepCmdBuildDiag(
        TEXT("SEP.BuildDiag"),
        TEXT("Dump SEP build-gun entries: table size, unlocked recipes, build category, costs"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& /*Args*/, UWorld* World)
            {
                SEPSepDumpNodeBuildDiag(World);
            }));

    // 诊断命令：①每种资源节点的实际数量（对 25 上限逐一核对）
    // ②dll 里 IFGSampleInterface 是否已注册（对中键复制失效定位）。
    // 用法：控制台 `SEP.NodeDiag`
    FAutoConsoleCommandWithWorldAndArgs GSepCmdNodeDiag(
        TEXT("SEP.NodeDiag"),
        TEXT("Dump per-type SEP node counts and verify IFGSampleInterface is registered on the node class"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& /*Args*/, UWorld* World)
            {
                if (!World)
                {
                    return;
                }
                UE_LOG(LogSEPResNode, Warning,
                    TEXT("[SEPNodeDiag] === per-type node counts (GetAllActorsOfClass) ==="));
                TMap<FName, int32> Counts;
                // ★12-01 18:1x TActorIterator 在旧 SDK+520140 下返回空（ABI 铁律），
                //   换成 GetAllActorsOfClass，否则这里永远打 total 0。
                TArray<AActor*> AllNodes;
                UGameplayStatics::GetAllActorsOfClass(World,
                    AFGSEPNodeBuildable::StaticClass(), AllNodes);
                for (AActor* A : AllNodes)
                {
                    const AFGSEPNodeBuildable* B = Cast<AFGSEPNodeBuildable>(A);
                    if (!IsValid(B))
                    {
                        continue;
                    }
                    const FName Key = B->SEPGetResourceKey();
                    Counts.FindOrAdd(Key)++;
                    if (Key.IsNone())
                    {
                        UE_LOG(LogSEPResNode, Warning,
                            TEXT("[SEPNodeDiag] node at %s has EMPTY key (purity=%d, class=%s)"),
                            *B->GetActorLocation().ToCompactString(),
                            static_cast<int32>(B->SEPGetPurity()),
                            *B->GetClass()->GetName());
                    }
                }
                for (const auto& KV : Counts)
                {
                    UE_LOG(LogSEPResNode, Warning,
                        TEXT("[SEPNodeDiag] %s = %d"), *KV.Key.ToString(), KV.Value);
                }
                UE_LOG(LogSEPResNode, Warning,
                    TEXT("[SEPNodeDiag] total %d node(s)"), Counts.Num());

                // ② sample 接口注册检查：节点类必须实现 IFGSampleInterface
                // （中键复制失效的常见根因 = 接口虚表没进 UHT/类没实现）。
                if (UClass* NodeCls = AFGSEPNodeBuildable::StaticClass())
                {
                    const bool bHasIface = NodeCls->ImplementsInterface(UFGSampleInterface::StaticClass());
                    UE_LOG(LogSEPResNode, Warning,
                        TEXT("[SEPNodeDiag] %s ImplementsInterface(UFGSampleInterface) = %s"),
                        *NodeCls->GetName(), bHasIface ? TEXT("YES") : TEXT("NO"));
                    // 反射层再验一遍 CanSample / GetSampledRecipe 的 UFUNCTION 是否在类上可查。
                    for (const FName& Fn : { TEXT("CanSample"), TEXT("GetSampledRecipe") })
                    {
                        // UClass::FindFunction 是 private ⇒ 走 UObject 公开接口（UObject.h:FindFunction）。
                        UFunction* F = static_cast<const UObject*>(NodeCls)->FindFunction(Fn);
                        UE_LOG(LogSEPResNode, Warning,
                            TEXT("[SEPNodeDiag] FindFunction(%s) = %s"),
                            *Fn.ToString(), F ? *F->GetName() : TEXT("NULL"));
                    }
                }
            }));

    FAutoConsoleCommandWithWorldAndArgs GSepCmdUnlockAll(
        TEXT("SEP.UnlockAll"),
        TEXT("Unlock every SEP resource build entry (all 15 resources x 3 purities) and grant 100 each"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& /*Args*/, UWorld* World)
            {
                USEPResourceNodeSubsystem* S = GetSepSubsystem(World);
                if (!S)
                {
                    return;
                }
                TArray<FName> All;
                for (const FSEPResourceNodeDef& D : USEPResourceNodeSubsystem::GetTable())
                {
                    All.Add(D.Key);
                }
                S->CreateNodesForKeys(All);
            }));

    // ：运行时 dump 所有已加载的 Manager/Subsystem/ResourceNode 类名。
    // 指路：在 FModel 搜 AssetManager/BlueprintAsset/PoolManager 或运行时遍历 UObject，
    // 找带 Manager/Subsystem 后缀的类 —— 定位原版资源节点管理器的一手入口。
    // GUI FModel 本地无原版资产导出，故走运行时 TObjectIterator<UClass>。
    FAutoConsoleCommandWithWorldAndArgs GSepCmdDumpManagers(
        TEXT("SEP.DumpManagers"),
        TEXT("Dump all loaded UClass names containing Manager/Subsystem/ResourceNode (find vanilla node manager)"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& /*Args*/, UWorld* /*World*/)
            {
                UE_LOG(LogSEPResNode, Warning,
                    TEXT("[SEPResNode] ===== SEP.DumpManagers: loaded classes ====="));
                int32 Count = 0;
                for (TObjectIterator<UClass> It; It; ++It)
                {
                    const UClass* C = *It;
                    if (!C)
                    {
                        continue;
                    }
                    const FString Name = C->GetName();
                    const bool bHit =
                        Name.Contains(TEXT("Manager")) ||
                        Name.Contains(TEXT("Subsystem")) ||
                        Name.Contains(TEXT("ResourceNode")) ||
                        Name.Contains(TEXT("NodeMesh")) ||
                        Name.Contains(TEXT("AssetMgr"));
                    if (!bHit)
                    {
                        continue;
                    }
                    const UClass* Super = C->GetSuperClass();
                    UE_LOG(LogSEPResNode, Warning,
                        TEXT("[SEPResNode] CLS %-56s super=%-44s flags=0x%08x"),
                        *Name,
                        Super ? *Super->GetName() : TEXT("NULL"),
                        static_cast<uint32>(C->GetClassFlags()));
                    ++Count;
                }
                UE_LOG(LogSEPResNode, Warning,
                    TEXT("[SEPResNode] ===== SEP.DumpManagers done: %d classes ====="), Count);
            }));

    // 手挖对比诊断：遍历世界所有资源节点（原版/PEP/SEP），
    // dump 类/父类/位置/mNodeActor/mMeshActor/组件清单/通道。
    // 用法：放一个 PEP 节点 + 一个 SEP 节点，控制台执行 SEP.DumpNodes，
    // 两边组件与转发链差异一目了然（不靠猜）。
    FAutoConsoleCommandWithWorldAndArgs GSepCmdDumpNodes(
        TEXT("SEP.DumpNodes"),
        TEXT("Dump every AFGResourceNodeBase in world: class, loc, mNodeActor/mMeshActor, component list, channel resp"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& /*Args*/, UWorld* World)
            {
                if (!World)
                {
                    return;
                }
                UE_LOG(LogSEPResNode, Warning,
                    TEXT("[SEPResNode] ===== SEP.DumpNodes: resource nodes in world ====="));
                int32 Count = 0;
                for (TActorIterator<AFGResourceNodeBase> It(World); It; ++It)
                {
                    AFGResourceNodeBase* N = *It;
                    if (!N || !IsValid(N))
                    {
                        continue;
                    }
                    const UClass* NClass = N->GetClass();
                    const UClass* NSuper = NClass ? NClass->GetSuperClass() : nullptr;
                    UE_LOG(LogSEPResNode, Warning,
                        TEXT("[SEPResNode] NODE[%d] cls=%s super=%s loc=%s"),
                        Count, NClass ? *NClass->GetName() : TEXT("NULL"),
                        NSuper ? *NSuper->GetName() : TEXT("NULL"),
                        *N->GetActorLocation().ToCompactString());

                    // mNodeActor / mMeshActor 都是 TSoftObjectPtr（反射读，绕开 protected）
                    // · 节点本体（AFGResourceNodeBase 子类）：mMeshActor = TSoftObjectPtr<AActor>
                    // · 岩石（AFGNodeMeshActor）：mNodeActor = TSoftObjectPtr<AFGResourceNodeBase>
                    AActor* NodeRef = nullptr;
                    AActor* MeshRef = nullptr;
                    if (FSoftObjectProperty* SoftProp =
                            FindFProperty<FSoftObjectProperty>(N->GetClass(), TEXT("mMeshActor")))
                    {
                        MeshRef = Cast<AActor>(SoftProp->GetObjectPropertyValue_InContainer(N));
                    }
                    if (FSoftObjectProperty* SoftProp =
                            FindFProperty<FSoftObjectProperty>(N->GetClass(), TEXT("mNodeActor")))
                    {
                        NodeRef = Cast<AActor>(SoftProp->GetObjectPropertyValue_InContainer(N));
                    }
                    // 若本 actor 是节点本体：沿 mMeshActor 找岩石，再沿岩石 mNodeActor 读回节点
                    if (MeshRef)
                    {
                        if (AFGNodeMeshActor* Rock = Cast<AFGNodeMeshActor>(MeshRef))
                        {
                            if (!NodeRef)
                            {
                                NodeRef = Rock->mNodeActor.Get();
                            }
                        }
                    }
                    UE_LOG(LogSEPResNode, Warning,
                        TEXT("[SEPResNode]   nodeRef=%s meshRef=%s"),
                        NodeRef ? *NodeRef->GetName() : TEXT("NULL"),
                        MeshRef ? *MeshRef->GetName() : TEXT("NULL"));

                    // 组件清单 + Visibility/Interact 通道
                    TArray<UPrimitiveComponent*> Prims;
                    N->GetComponents<UPrimitiveComponent>(Prims);
                    UE_LOG(LogSEPResNode, Warning,
                        TEXT("[SEPResNode]   prims=%d"), Prims.Num());
                    for (UPrimitiveComponent* C : Prims)
                    {
                        if (!C)
                        {
                            continue;
                        }
                        const FName CName = C->GetFName();
                        UE_LOG(LogSEPResNode, Warning,
                            TEXT("[SEPResNode]     comp=%s enabled=%d prof=%s visResp=%d intResp=%d loc=%s"),
                            *CName.ToString(),
                            static_cast<int32>(C->GetCollisionEnabled()),
                            *C->GetCollisionProfileName().ToString(),
                            static_cast<int32>(C->GetCollisionResponseToChannel(ECC_Visibility)),
                            static_cast<int32>(C->GetCollisionResponseToChannel(ECC_GameTraceChannel13)),
                            *C->GetComponentLocation().ToCompactString());
                    }

                    // 资源状态
                    UE_LOG(LogSEPResNode, Warning,
                        TEXT("[SEPResNode]   canExtractor=%d occupied=%d class=%s"),
                        N->CanPlaceResourceExtractor() ? 1 : 0,
                        N->IsOccupied() ? 1 : 0,
                        N->GetResourceClass()
                            ? *N->GetResourceClass()->GetName() : TEXT("NULL"));
                    ++Count;
                }
                UE_LOG(LogSEPResNode, Warning,
                    TEXT("[SEPResNode] ===== SEP.DumpNodes done: %d nodes ====="), Count);
            }));

    FAutoConsoleCommandWithWorldAndArgs GSepCmdStatus(
        TEXT("SEP.Status"),
        TEXT("Print SEP resource node / milestone registration status"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& /*Args*/, UWorld* World)
            {
                USEPResourceNodeSubsystem* S = GetSepSubsystem(World);
                if (!S)
                {
                    UE_LOG(LogSEPResNode, Warning, TEXT("[SEPResNode] SEP.Status: subsystem missing"));
                    return;
                }

                UE_LOG(LogSEPResNode, Warning,
                    TEXT("[SEPResNode] ===== SEP STATUS ====="));
                UE_LOG(LogSEPResNode, Warning,
                    TEXT("[SEPResNode] table=%d shopProducts=%d milestones=%d"),
                    USEPResourceNodeSubsystem::GetTable().Num(),
                    SEPSepShopProducts().Num(),
                    SEPSepMilestones().Num());

                for (const FSEPResourceNodeDef& D : USEPResourceNodeSubsystem::GetTable())
                {
                    UE_LOG(LogSEPResNode, Warning,
                        TEXT("[SEPResNode]   T%d %-10s unlocked=%s created=%s"),
                        D.MilestoneTier, *D.Key.ToString(),
                        S->IsResourceUnlocked(D.Key) ? TEXT("yes") : TEXT("no"),
                        S->HasNodeBeenCreated(D.Key) ? TEXT("yes") : TEXT("no"));
                }

                for (const FSEPMilestoneDef& M : SEPSepMilestones())
                {
                    UE_LOG(LogSEPResNode, Warning,
                        TEXT("[SEPResNode]   milestone %-10s tier=T%d cost=%d keys=%d"),
                        *M.Key.ToString(), M.Tier, M.ShardCost, M.NodeKeys.Num());
                }
            }));
}
