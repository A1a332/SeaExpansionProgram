#include "SEPNodeActor.h"

#include "Components/SceneComponent.h"         // USceneComponent（固定根，防视觉偏移带偏 actor 位置）
#include "Components/StaticMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "UObject/UObjectGlobals.h"

#include "SEPResourceNodes.h"                        // 资源表（描述符路径）
#include "Resources/FGResourceDescriptor.h"
#include "Resources/FGItemDescriptor.h"              // UFGItemDescriptor（桶装物品也是它）
#include "Resources/FGResourceNodeManager.h"         // UFGResourceNodeData / FNodeMeshOverrides
#include "FGCharacterPlayer.h"                      // AFGCharacterPlayer（手挖 OnUse 参数）
#include "FGUseableInterface.h"                     // FUseState（手挖 OnUse 参数）
#include "FGInventoryComponent.h"                   // UFGInventoryComponent（手挖 AddStack）

DEFINE_LOG_CATEGORY_STATIC(LogSEPNodeActor, Log, All);

namespace
{
    /** 原版节点数据资产目录（probe_nodebp.log ：共 12 个，没有 Nitrogen）。 */
    const TCHAR* GSEPNodeDataDir = TEXT("/Game/FactoryGame/-Shared/Blueprint/ResourceNodes/");

    /**
 * 资源 key -> 原版 NodeData 资产名。
 *
 * 没有对应 NodeData 的资源（生物质 / 菌丝体 / 间歇泉 / 氮气）退回复用一个矿石节点外观，
 * 保证至少是圆形节点的样子，不出现空网格。
 * 氮气： 原版中没有这个，要我们自己创建——先用矿石节点外观顶上。
 */
    const TCHAR* NodeDataNameFor(FName Key)
    {
        static const TMap<FName, const TCHAR*> Map = []()
        {
            TMap<FName, const TCHAR*> M;
            M.Add(FName(TEXT("Limestone")), TEXT("LimestoneNodeData"));
            M.Add(FName(TEXT("Iron")),      TEXT("IronNodeData"));
            M.Add(FName(TEXT("Copper")),    TEXT("CopperNodeData"));
            M.Add(FName(TEXT("Coal")),      TEXT("CoalNodeData"));
            M.Add(FName(TEXT("SAM")),       TEXT("SAMNodeData"));
            M.Add(FName(TEXT("Quartz")),    TEXT("QuartzNodeData"));
            M.Add(FName(TEXT("Caterium")),  TEXT("CateriumNodeData"));
            M.Add(FName(TEXT("Sulfur")),    TEXT("SulfurNodeData"));
            M.Add(FName(TEXT("Bauxite")),   TEXT("BauxiteNodeData"));
            M.Add(FName(TEXT("Uranium")),   TEXT("UraniumNodeData"));
            M.Add(FName(TEXT("Oil")),       TEXT("LiquidOilNodeData"));
            // 没有专属 NodeData 的，借用矿石外观
            M.Add(FName(TEXT("Biomass")),   TEXT("LimestoneNodeData"));
            M.Add(FName(TEXT("Mycelia")),   TEXT("LimestoneNodeData"));
            M.Add(FName(TEXT("Leaves")),    TEXT("LimestoneNodeData"));
            M.Add(FName(TEXT("Geyser")),    TEXT("LimestoneNodeData"));
            M.Add(FName(TEXT("Nitrogen")),  TEXT("LimestoneNodeData"));
            return M;
        }();
        return Map.FindRef(Key);
    }
}

AFGSEPResourceNodeActor::AFGSEPResourceNodeActor()
{
    // 这一行是矿机能不能放上去的开关（基类默认 false）。
    mCanPlaceResourceExtractor = true;

    // 无限量：玩家自己建的节点不该挖完消失。
    mAmount = EResourceAmount::RA_Infinite;

    // 修节点世界位置漂到 (0,0)（实证）：
    // 以前 `if (!GetRootComponent()) SetRootComponent(SEPMesh)` —— 基类若没有根，
    // SEPMesh 自己当根；而 `SEPApplyVisual` 里 `SEPMesh->SetRelativeLocation(mPositionOffset)`
    // 会**连带移动 actor 世界位置**（根组件相对偏移 = actor 原点偏移）⇒ 节点 XY/Z 全错。
    // ⇒ 始终显式建一个 SceneComponent 根（SEPRoot），SEPMesh/SEPCollision 挂它下面，
    // 视觉偏移只影响子组件，不再影响 actor 位置。
    USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("SEPRoot"));
    Root->SetMobility(EComponentMobility::Movable);
    SetRootComponent(Root);

    // 必须是 Movable（ 根因）：
    // 组件是 Static 移动性时，运行时调 `SetStaticMesh` 会被引擎**直接拒绝**，
    // 只留一行 Warning：
    // `Calling SetStaticMesh on '...SEPMesh' but Mobility is Static.`
    // 后果 = 网格设不上去 ⇒ 节点完全看不见、也没有任何碰撞 ⇒ 矿机放不上去。
    // 我们是在运行时才按资源换网格的，所以只能是 Movable。
    SEPMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("SEPMesh"));
    SEPMesh->SetMobility(EComponentMobility::Movable);
    // 碰撞交给下面的专用盒子，网格本体不参与碰撞（避免依赖美术网格是否带 simple collision）。
    SEPMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SEPMesh->SetupAttachment(Root);

    // 矿机射线能打到这个节点的碰撞盒（默认尺寸，SEPApplyVisual 里按真实网格再校准）。
    // 碰撞箱太离谱：原版节点交互盒 ±50（1m 见方，
    // boxExtentZ=50 实证）。之前 300×300×150（6m×3m）是试错残留，改回原版量级。
    SEPCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("SEPCollision"));
    SEPCollision->SetMobility(EComponentMobility::Movable);
    SEPCollision->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    SEPCollision->SetCollisionProfileName(TEXT("BlockAll"));
    SEPCollision->SetBoxExtent(FVector(50.f, 50.f, 50.f));
    SEPCollision->SetupAttachment(Root);

    // 手挖交互盒（只留 Visibility，不参物理）——手挖走这条，不碰 SEPCollision。
    // 尺寸改回原版 ±50（1m 见方，原版 boxExtentZ=50 实证；之前 300 太大）。
    SEPInteractBox = CreateDefaultSubobject<UBoxComponent>(TEXT("SEPInteractBox"));
    SEPInteractBox->SetMobility(EComponentMobility::Movable);
    SEPInteractBox->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    SEPInteractBox->SetCollisionProfileName(TEXT("Custom"));
    SEPInteractBox->SetCollisionResponseToAllChannels(ECR_Ignore);
    SEPInteractBox->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    SEPInteractBox->SetBoxExtent(FVector(50.f, 50.f, 50.f));
    SEPInteractBox->SetupAttachment(Root);
}

void AFGSEPResourceNodeActor::SEPInit(FName ResourceKey, EResourcePurity Purity)
{
    SEPResourceKey = ResourceKey;
    SEPPurity = Purity;

    const FSEPResourceNodeDef* Def = USEPResourceNodeSubsystem::Find(ResourceKey);
    if (!Def)
    {
        UE_LOG(LogSEPNodeActor, Error,
            TEXT("[SEPNode] '%s' not in resource table"), *ResourceKey.ToString());
        return;
    }

    // 走 SEPLoadNodeResourceClass：
    // 生物质/菌丝体返回 SEP 自建的合法资源描述符（原版那两个不是 UFGResourceDescriptor，
    // 塞进去会被类型校验清空 ⇒ 矿机放不上 / 界面 N/A）；其余资源仍按表里的路径加载。
    UClass* ItemCls = SEPLoadNodeResourceClass(ResourceKey);
    if (!ItemCls)
    {
        UE_LOG(LogSEPNodeActor, Error,
            TEXT("[SEPNode] '%s': could not load resource class %s"),
            *ResourceKey.ToString(), *Def->ResourceClassPath);
        return;
    }

    // 统一产出类：
    // 节点 mResourceClass 若存 SEP 自建类（USEPSepBiomassResource），采矿机/便携矿机
    // 产出 SEP 类 → 发电机燃料表/配方/回收站全按原版类匹配 → 机器不认、0 产出、
    // 左下角 HUD 显示 0（日志 outItem=SEPSepBiomassResource 铁证）。
    // ⇒ 对生物质/菌丝体/草叶：mResourceClass 直接写**原版类**（表里 ResourceClassPath =
    // Desc_GenericBiomass / Desc_Mycelia / Desc_Leaves）。用 FClassProperty 反射写绕开
    // TSubclassOf 构造/赋值/序列化校验（原版类非 UFGResourceDescriptor 子类，
    // 走 SetResourceClass 会被清空）——反射写是裸指针赋值，读档时存档存的就是
    // 原版类引用，原版系统读 GetResourceClass() 直接拿到原版类 ⇒ 全链路统一。
    if (ResourceKey == FName(TEXT("Biomass")) || ResourceKey == FName(TEXT("Mycelia"))
        || ResourceKey == FName(TEXT("Leaves")))
    {
        UClass* Vanilla = SEPLoadItemClass(Def->ResourceClassPath);
        if (Vanilla)
        {
            if (FClassProperty* ResProp = CastField<FClassProperty>(
                    AFGResourceNodeBase::StaticClass()->FindPropertyByName(TEXT("mResourceClass"))))
            {
                ResProp->SetObjectPropertyValue_InContainer(this, Vanilla);
                UE_LOG(LogSEPNodeActor, Warning,
                    TEXT("[SEPNode] '%s' mResourceClass -> vanilla %s (unified output class)"),
                    *ResourceKey.ToString(), *Vanilla->GetName());
            }
        }
    }
    else
    {
        const TSubclassOf<UFGResourceDescriptor> AsResource(ItemCls);
        SetResourceClass(AsResource);
    }

    SetResourcePurity(Purity);

    // 无限资源：mResourcesLeft 对 RA_Infinite 不参与计算，仍置 0 以免残留随机值。
    mResourcesLeft = 0;
    mAmount = EResourceAmount::RA_Infinite;

    SEPApplyVisual(ResourceKey);

    // 便携矿机开关（原版 PlainNode 分支在 SEPNodeBuildable.cpp 设；自建节点跳过该分支，
    // 必须在这里设，否则默认未初始化随机值 → 便携矿机随机放不上）。
    // 生物质/菌丝体/普通矿都允许便携矿机；石油/氮气/间歇泉只给矿机（与 SEPNodeBuildable 一致）。
    mCanPlacePortableMiner = !(ResourceKey == FName(TEXT("Oil"))
                               || ResourceKey == FName(TEXT("Nitrogen"))
                               || ResourceKey == FName(TEXT("Geyser")));

    const bool bIsRealResourceDesc = ItemCls->IsChildOf(UFGResourceDescriptor::StaticClass());
    UE_LOG(LogSEPNodeActor, Warning,
        TEXT("[SEPNode] created '%s' purity=%d item=%s isResourceDescriptor=%s form=%d"),
        *ResourceKey.ToString(), static_cast<int32>(Purity), *ItemCls->GetName(),
        bIsRealResourceDesc ? TEXT("yes") : TEXT("no(packaged item)"),
        static_cast<int32>(UFGItemDescriptor::GetForm(ItemCls)));
}

float AFGSEPResourceNodeActor::GetExtractionSpeedMultiplier() const
{
    switch (SEPPurity)
    {
    case EResourcePurity::RP_Inpure: return 0.5f;
    case EResourcePurity::RP_Pure:   return 2.0f;
    default:                         return 1.0f;
    }
}

// ：手挖/矿机产出的物品类 = 原版类（绕 TSubclassOf 读时校验死结）。
// `GetResourceClass()` 返回 `TSubclassOf<UFGResourceDescriptor>`，若直接返回原版生物质
// （UFGItemDescriptor 子类，非 UFGResourceDescriptor），调用方读时校验会清成 nullptr
// ⇒ 崩档。这里**覆写**：用裸 UClass* 缓存原版类，构造 TSubclassOf 时**不校验**
// （TSubclassOf(UClass*) 构造不做 IsChildOf），原版内部按 UFGItemDescriptor 用 ⇒ 成立。
TSubclassOf<UFGResourceDescriptor> AFGSEPResourceNodeActor::GetResourceClass() const
{
    // 有 override 就用 override（原版游戏可能改过节点资源），否则返回本节点资源类。
    // 生物质/菌丝体：本节点存的是 SEP 自建类（UFGResourceDescriptor 子类，校验能过），
    // 但矿机/手挖产出 SEP 类会让 HUD 提示 0（转换泵副作用）。⇒ 这里直接返回**原版类**。
    static TMap<FName, UClass*> GVanillaCache;
    if (UClass* const* Cached = GVanillaCache.Find(SEPResourceKey))
    {
        return TSubclassOf<UFGResourceDescriptor>(*Cached);
    }
    UClass* Vanilla = nullptr;
    if (const FSEPResourceNodeDef* Def = USEPResourceNodeSubsystem::Find(SEPResourceKey))
    {
        // 表里 ResourceClassPath：生物质 = Desc_GenericBiomass、菌丝体 = Desc_Mycelia
        // （原版类路径）；六矿等自建矿表里也是自建类路径，加载出来就是同一类。
        Vanilla = SEPLoadItemClass(Def->ResourceClassPath);
    }
    if (!Vanilla)
    {
        // 表里找不到 → 退回基类的 mResourceClass（SEPInit 已 SetResourceClass）。
        Vanilla = GetResourceClassOriginal().Get();
    }
    if (Vanilla)
    {
        GVanillaCache.Add(SEPResourceKey, Vanilla);
    }
    UE_LOG(LogSEPNodeActor, Warning,
        TEXT("[SEPNode] '%s' GetResourceClass -> %s (hand-mining / miner output is vanilla class)"),
        *SEPResourceKey.ToString(), Vanilla ? *Vanilla->GetName() : TEXT("NULL"));
    return TSubclassOf<UFGResourceDescriptor>(Vanilla);
}

// ：手挖实现。原版 BP_ResourceNode 的手挖在蓝图里（纯 C++ 子类没有），
// 这里直接覆写：调 `ExtractResourceAndGiveToPlayer` 给玩家资源。
// 产出物品类走上面的 GetResourceClass()（= 原版类）⇒ 手挖直接给原版生物质/菌丝体，
// 左下角数量正常、可烧/可投 sink/可交费用。
void AFGSEPResourceNodeActor::UpdateUseState_Implementation(AFGCharacterPlayer* byCharacter,
                                                              const FVector& atLocation,
                                                              UPrimitiveComponent* componentHit,
                                                              FUseState& out_useState)
{
    // 手挖诊断：这条被调 = 交互系统把节点当候选目标了。
    static int32 GCalls = 0;
    if (GCalls < 5)
    {
        ++GCalls;
        UE_LOG(LogSEPNodeActor, Warning,
            TEXT("[SEPNode] '%s' UpdateUseState called (comp=%s) -> force Valid"),
            *SEPResourceKey.ToString(),
            componentHit ? *componentHit->GetName() : TEXT("none"));
    }
    // 手挖修复：基类 `AFGResourceNodeBase::UpdateUseState` 对
    // 非 UFGResourceDescriptor 子类的资源（原版生物质/菌丝体，我们的
    // GetResourceClass 返回的就是它们）会设成 `UFGUseState_NonConveyorResource`
    // （mIsUsableState=false）⇒ 玩家按 E 没有任何反应（手挖无效）。
    // ⇒ 一律强制 `UFGUseState_Valid`（可用），手挖永远能触发 OnUse。
    // ⚠️ `FUseState::SetUseState` 在 SDK 里是空 stub —— 但 mod 运行时挂的是
    // 游戏真 dll，走真实现（stub 只在编译期链接用）。为稳妥，这里反射写 State。
    out_useState.SetUseState(UFGUseState_Valid::StaticClass());
    out_useState.UseLocation = atLocation;
    out_useState.bIsTraceHit = (componentHit != nullptr);
}

void AFGSEPResourceNodeActor::OnUse_Implementation(AFGCharacterPlayer* byCharacter,
                                                     const FUseState& state)
{
    Super::OnUse_Implementation(byCharacter, state);
    if (!byCharacter)
    {
        return;
    }
    // 持续手挖（原版逻辑）：OnUse 启动 0.5s 循环，每 tick 给 1 个；
    // 玩家松开 E 走 OnUseStop 停止。SEPMiningPlayer 记录持有者（Timer 回调用）。
    SEPMiningPlayer = byCharacter;
    if (!SEPHandMineTimer.IsValid())
    {
        // 立即给第一个（按下的瞬间出 1 个，原版手感）
        SEPHandMineTick();
        GetWorldTimerManager().SetTimer(
            SEPHandMineTimer, this, &AFGSEPResourceNodeActor::SEPHandMineTick,
            0.5f, /*bLoop=*/true);
        UE_LOG(LogSEPNodeActor, Warning,
            TEXT("[SEPNode] '%s' hand-mine loop started (0.5s/tick, player=%s)"),
            *SEPResourceKey.ToString(), *byCharacter->GetName());
    }
}

void AFGSEPResourceNodeActor::SEPHandMineTick()
{
    if (!SEPMiningPlayer || !IsValid(SEPMiningPlayer))
    {
        StopMining();
        return;
    }

    // 手挖一次给 1 个（原版手感）。用 UFGItemDescriptor 层加（生物质/菌丝体原版类是
    // UFGItemDescriptor 子类，AddStack 按 UFGItemDescriptor 用，天然成立）。
    UClass* VanillaCls = nullptr;
    if (const FSEPResourceNodeDef* Def = USEPResourceNodeSubsystem::Find(SEPResourceKey))
    {
        VanillaCls = SEPLoadItemClass(Def->ResourceClassPath);
    }
    if (!VanillaCls)
    {
        UE_LOG(LogSEPNodeActor, Warning,
            TEXT("[SEPNode] '%s' hand-mine: no vanilla resource class -> stop"),
            *SEPResourceKey.ToString());
        StopMining();
        return;
    }

    UFGInventoryComponent* Inv = SEPMiningPlayer->GetInventory();
    if (Inv && IsValid(Inv))
    {
        const int32 Added = Inv->AddStack(FInventoryStack(1, TSubclassOf<UFGItemDescriptor>(VanillaCls)),
                                          /*bAllowPartialAdd*/ true);
        UE_LOG(LogSEPNodeActor, Warning,
            TEXT("[SEPNode] '%s' hand-mined: added=%d x %s (player=%s)"),
            *SEPResourceKey.ToString(), Added,
            *VanillaCls->GetName(),
            *SEPMiningPlayer->GetName());
    }
}

void AFGSEPResourceNodeActor::StopMining()
{
    if (SEPHandMineTimer.IsValid())
    {
        GetWorldTimerManager().ClearTimer(SEPHandMineTimer);
        SEPHandMineTimer.Invalidate();
    }
    SEPMiningPlayer = nullptr;
}

void AFGSEPResourceNodeActor::RegisterInteractingPlayer_Implementation(AFGCharacterPlayer* player)
{
    Super::RegisterInteractingPlayer_Implementation(player);
    // 持续交互开始（长按 E）：启动手挖（OnUse 也会来，这里兜底）
    if (player)
    {
        SEPMiningPlayer = player;
        if (!SEPHandMineTimer.IsValid())
        {
            GetWorldTimerManager().SetTimer(
                SEPHandMineTimer, this, &AFGSEPResourceNodeActor::SEPHandMineTick,
                0.5f, /*bLoop=*/true);
        }
    }
}

void AFGSEPResourceNodeActor::OnUseStop_Implementation(AFGCharacterPlayer* byCharacter,
                                                        const FUseState& state)
{
    // ⚠️ 不调 Super::OnUseStop_Implementation：520140 运行时原版实现会访问
    // AFGCharacterPlayer::GetActiveResourceMiner()（FGResourceNode.cpp:133），
    // 而 SEP 手挖走自建 Timer（SEPHandMineTimer），不注册原版 ActiveResourceMiner
    // ⇒ 原版逻辑读到空/坏指针崩（0xffffffffffffffff 铁证）。跳过原版，只停自己的。
    // 玩家松开 E → 停手挖
    StopMining();
}

void AFGSEPResourceNodeActor::UnregisterInteractingPlayer_Implementation(AFGCharacterPlayer* player)
{
    Super::UnregisterInteractingPlayer_Implementation(player);
    // 玩家离开交互 → 停手挖
    StopMining();
}

void AFGSEPResourceNodeActor::BeginPlay()
{
    Super::BeginPlay();

    // 运行时造出来的节点必须自己保证看得见、有碰撞：
    // 基类的显隐/裁剪逻辑是按地图里预摆好的节点设计的，我们绕过它。
    SetActorHiddenInGame(false);
    SetActorEnableCollision(true);

    UE_LOG(LogSEPNodeActor, Warning,
        TEXT("[SEPNode] BeginPlay '%s': hidden=%d actorCollision=%d mesh=%s meshVisible=%d range=%.0f"),
        *SEPResourceKey.ToString(),
        IsHidden() ? 1 : 0,
        GetActorEnableCollision() ? 1 : 0,
        (SEPMesh && SEPMesh->GetStaticMesh()) ? *SEPMesh->GetStaticMesh()->GetName() : TEXT("NULL"),
        (SEPMesh && SEPMesh->IsVisible()) ? 1 : 0,
        GetSignificanceRange_Implementation());
}

void AFGSEPResourceNodeActor::GainedSignificance_Implementation()
{
    SetActorHiddenInGame(false);
}

void AFGSEPResourceNodeActor::LostSignificance_Implementation()
{
    // 故意留空：原版基地图节点靠这里做远近裁剪，我们建的节点永远不该被藏。
}

float AFGSEPResourceNodeActor::GetSignificanceRange_Implementation() const
{
    // 无限大 ⇒ 一直算"显著"，不会被 significance 系统藏起来。
    return 1.0e9f;
}

FVector AFGSEPResourceNodeActor::GetPlacementLocation(const FVector& hitLocation) const
{
    // 矿机吸附到本节点所在位置。没有伴生 AFGNodeMeshActor 时必须自己给出，
    // 否则基类可能返回零向量 → 矿机被吸到世界原点（表现为放不上去）。
    return GetActorLocation();
}

FRotator AFGSEPResourceNodeActor::GetPlacementRotation(const FVector& hitLocation) const
{
    return GetActorRotation();
}

FString AFGSEPResourceNodeActor::SEPGetResourceName() const
{
    // 修按 E 开采 None：key 空或
    // 表里找不到时，绝不能让提示显示 "None"。兜底顺序：
    // ① 资源表 DisplayName（中文名，主路径）
    // ② GetResourceClass() 加载出的原版类名（类路径加载成功即有名字）
    // ③ key 的 ToString
    if (const FSEPResourceNodeDef* Def = USEPResourceNodeSubsystem::Find(SEPResourceKey))
    {
        if (!Def->DisplayName.IsEmpty())
        {
            return Def->DisplayName;
        }
    }
    // 表里没有（或 DisplayName 空）→ 用加载出的资源类名兜底（HUD 显示类名而非 None）。
    // ⚠️ 不能走 `GetResourceClass().Get()`：返回类型 TSubclassOf<UFGResourceDescriptor>
    // 对原版生物质/菌丝体（UFGItemDescriptor 子类，非 UFGResourceDescriptor）读时
    // IsChildOf 校验会清成 nullptr ⇒ 兜底失效。直接查表加载裸类（无校验）。
    UClass* Cls = nullptr;
    if (const FSEPResourceNodeDef* Def = USEPResourceNodeSubsystem::Find(SEPResourceKey))
    {
        Cls = SEPLoadItemClass(Def->ResourceClassPath);
    }
    if (!Cls)
    {
        Cls = GetResourceClassOriginal().Get();   // 基类 mResourceClass（SEPInit 已设）
    }
    if (Cls)
    {
        // 静态 GetItemName(TSubclassOf<UFGItemDescriptor>)：原版类/自建 SEP 资源类
        // 都是 UFGItemDescriptor 子类，TSubclassOf 校验能过，安全取中文名。
        const FText ItemName = UFGItemDescriptor::GetItemName(TSubclassOf<UFGItemDescriptor>(Cls));
        if (!ItemName.IsEmpty())
        {
            return ItemName.ToString();
        }
        return Cls->GetName();
    }
    UE_LOG(LogSEPNodeActor, Warning,
        TEXT("[SEPNode] '%s' SEPGetResourceName: no def & no class (key=%s) -> showing key"),
        *SEPResourceKey.ToString(), *SEPResourceKey.ToString());
    return SEPResourceKey.ToString();
}

FText AFGSEPResourceNodeActor::GetResourcePurityText() const
{
    // ：原版 stub 返回空 FText ⇒ 交互提示纯度显示成枚举名（RP_Pure）。
    // 改成中文（与 SEPLocalize 口径一致：SEP 海图是中文环境）。
    switch (SEPPurity)
    {
    case EResourcePurity::RP_Inpure: return FText::FromString(TEXT("不纯"));
    case EResourcePurity::RP_Pure:   return FText::FromString(TEXT("纯净"));
    default:                         return FText::FromString(TEXT("普通"));
    }
}

FText AFGSEPResourceNodeActor::GetLookAtDecription_Implementation(AFGCharacterPlayer* byCharacter,
                                                                    const FUseState& state) const
{
    // ：交互提示文本 = 按 E 开采 资源名（纯度）（原版 stub 返回空，
    // HUD 会 fallback 成资源枚举名/纯度枚举名，如 RP_Pure）。
    // 补按 E 开采动作前缀（截图对比：原版提示带动作词）。
    return FText::FromString(
        FString::Printf(TEXT("按 E 开采 %s（%s）"), *SEPGetResourceName(), *GetResourcePurityText().ToString()));
}

void AFGSEPResourceNodeActor::SEPApplyVisual(FName ResourceKey)
{
    if (!SEPMesh)
    {
        return;
    }

    const TCHAR* DataName = NodeDataNameFor(ResourceKey);
    if (!DataName)
    {
        UE_LOG(LogSEPNodeActor, Warning,
            TEXT("[SEPNode] '%s' has no vanilla NodeData -> mesh left empty (needs custom art)"),
            *ResourceKey.ToString());
        return;
    }

    const FString Path = FString(GSEPNodeDataDir) + DataName + TEXT(".") + DataName;
    UFGResourceNodeData* NodeData = LoadObject<UFGResourceNodeData>(nullptr, *Path);
    if (!NodeData)
    {
        UE_LOG(LogSEPNodeActor, Error, TEXT("[SEPNode] could not load NodeData %s"), *Path);
        return;
    }

    const FNodeMeshOverrides* Overrides = NodeData->mNodeMeshOverrides.Find(ENodeMeshType::MT_Node);
    if (!Overrides || !Overrides->mMesh)
    {
        UE_LOG(LogSEPNodeActor, Error, TEXT("[SEPNode] NodeData %s has no MT_Node mesh"), *Path);
        return;
    }

    SEPMesh->SetStaticMesh(Overrides->mMesh);
    for (int32 i = 0; i < Overrides->mMaterials.Num(); ++i)
    {
        if (Overrides->mMaterials[i])
        {
            SEPMesh->SetMaterial(i, Overrides->mMaterials[i]);
        }
    }

    // 原版节点有个位置偏移（补偿不同网格高度），照搬。
    SEPMesh->SetRelativeLocation(Overrides->mPositionOffset);

    // 碰撞盒按真实网格校准：矿机的射线要能稳定打到节点本体。
    const FBoxSphereBounds MeshBounds = Overrides->mMesh->GetBounds();
    const FVector Extent(
        FMath::Max(MeshBounds.BoxExtent.X, 100.f),
        FMath::Max(MeshBounds.BoxExtent.Y, 100.f),
        FMath::Max(MeshBounds.BoxExtent.Z, 100.f));

    // 生物质/菌丝体/草叶是地表有机薄层，不该是立着的石块：
    // 厚度砍 75%（Z 缩到 25%）并下沉嵌入地面，让节点像嵌在地表的薄矿层而不是浮空石块
    // （ 指令生物质节点厚度砍75%成下去；草叶同款）。
    const bool bFlatDeposit =
        (ResourceKey == FName(TEXT("Biomass"))) || (ResourceKey == FName(TEXT("Mycelia")))
        || (ResourceKey == FName(TEXT("Leaves")));
    const float ZScale = bFlatDeposit ? 0.25f : 1.f;
    const float ZSink  = bFlatDeposit ? MeshBounds.BoxExtent.Z * (1.f - ZScale) : 0.f;

    if (SEPMesh)
    {
        SEPMesh->SetRelativeScale3D(FVector(1.f, 1.f, ZScale));
        SEPMesh->SetRelativeLocation(Overrides->mPositionOffset - FVector(0.f, 0.f, ZSink));
    }
    if (SEPCollision)
    {
        SEPCollision->SetBoxExtent(FVector(Extent.X, Extent.Y, Extent.Z * ZScale));
        SEPCollision->SetRelativeLocation(Overrides->mPositionOffset + MeshBounds.Origin - FVector(0.f, 0.f, ZSink));
        SEPCollision->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    }
    // 手挖交互盒：**整个模型表面**（实证：原版碰撞盒打在整个模型表面，
    // 准星对准岩石任意处都能 E 手挖）。之前缩成 XY 一半 = 边缘对准无反应（截图对比实锤）。
    // ⇒ 与 SEPCollision 同尺寸（网格全范围），只留 Visibility 通道（不参物理）。
    if (SEPInteractBox)
    {
        SEPInteractBox->SetBoxExtent(FVector(Extent.X, Extent.Y, Extent.Z * ZScale));
        SEPInteractBox->SetRelativeLocation(Overrides->mPositionOffset + MeshBounds.Origin - FVector(0.f, 0.f, ZSink));
        SEPInteractBox->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    }

    UE_LOG(LogSEPNodeActor, Warning,
        TEXT("[SEPNode] visual '%s' <- %s (materials=%d)"),
        *ResourceKey.ToString(), DataName, Overrides->mMaterials.Num());
}
