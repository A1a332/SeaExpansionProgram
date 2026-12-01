#include "SEPNodeBuildable.h"

#include "Components/StaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SceneComponent.h"        // USceneComponent（运行时给节点挂网格时用）
#include "EngineUtils.h"                      // TActorIterator（复用读档后已存在的节点 actor）
#include "Components/BoxComponent.h"
#include "Components/SphereComponent.h"      // USphereComponent —— PEP 同款 Snap 球（手挖 use 命中面）
#include "Components/DecalComponent.h"        // UDecalComponent（节点地面贴花：隐藏/销毁，问题10）
#include "Engine/StaticMesh.h"
#include "PhysicsEngine/BodySetup.h"             // UBodySetup（矿石网格碰撞诊断）
#include "Engine/World.h"
#include "TimerManager.h"
#include "Materials/MaterialInterface.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"               // FindFProperty / FObjectProperty（反射写卫星 mCore）

#include "SEPNodeBuildData.h"                 // USEPSepNodeRecipeBase / SEPLoadItemClass
#include "SEPNodeVisuals.h"                   // 与全息图共用的外观表
#include "SEPNodeHologram.h"                  // 全息图（节点外观表 / 配方网格共用）
#include "SEPNodeActor.h"                     // AFGSEPResourceNodeActor（自建底层节点，）
#include "SEPResourceNodes.h"
#include "FGRadioactivitySubsystem.h"         // AFGRadioactivitySubsystem（铀节点自己补放射源）
#include "FGOutlineComponent.h"               // UFGOutlineComponent（拆除高亮走原版 outline）
#include "Kismet/GameplayStatics.h"           // UGameplayStatics::GetPlayerController（高亮兜底取玩家）
#include "Resources/FGItemDescriptor.h"       // UFGItemDescriptor::GetRadioactiveDecay
#include "Resources/FGResourceNodeManager.h"  // UFGResourceNodeData / FNodeMeshOverrides
#include "Resources/FGResourceNodeFrackingCore.h"       // AFGResourceNodeFrackingCore（氮气主节点）
#include "Resources/FGResourceNodeFrackingSatellite.h"  // AFGResourceNodeFrackingSatellite（4 个卫星）
#include "Buildables/FGBuildableFoundation.h"           // AFGBuildableFoundation（贴地只认地基/平台）
#include "FGPortableMiner.h"                             // AFGPortableMiner（对齐射线忽略便携矿机）

// 拆除 vs 矿机碰撞切换要查玩家的建造枪状态
#include "FGCharacterPlayer.h"                // AFGCharacterPlayer::GetBuildGun()
#include "Equipment/FGResourceScanner.h"      // AFGResourceScanner::GenerateNodeClusters()（KBFL 对照 ）
#include "Equipment/FGBuildGun.h"             // AFGBuildGun::GetCurrentState()
#include "Equipment/FGBuildGunDismantle.h"    // UFGBuildGunStateDismantle
#include "GameFramework/PlayerController.h"   // APlayerController::GetPawn()
#include "GameFramework/Character.h"                    // ACharacter（取玩家脚下真实地面）
#include "GameFramework/CharacterMovementComponent.h"   // UCharacterMovementComponent::CurrentFloor
#include "Misc/Paths.h"                                  // FPaths::ProjectModsDir（AllNodesPure 兼容检测）

DEFINE_LOG_CATEGORY_STATIC(LogSEPNodeBuildable, Log, All);

// ★AllNodesPure 兼容：该 mod 靠把 BP_ResourceNode 蓝图默认 mPurity
// 改成 Pure 生效；SEP 读档/修复时用存档里的放置档纯度显式 InitResource，把它盖回低纯度
// ⇒ 重进存档后矿机按放置档算产量，只有拆掉重放矿机才刷新成高纯。
// 这里在 SEP 写节点纯度前过一道：装了 AllNodesPure 就一律返回 Pure。
// 只影响节点的 mPurity（矿机产量），不动 buildable 的 SEPNodePurity 存档属性
// （配方查找 SEPSepFindNodeRecipeClass 走后者，保持放置档一一对应，不会错位）。
// 文件级 static，不改 .h（避开 UHT 过时的 C2143）。
static TEnumAsByte<EResourcePurity> SEPResolvedPurity(TEnumAsByte<EResourcePurity> InPurity)
{
    static const bool bAllNodesPureInstalled = []() -> bool
    {
        const FString ModDir = FPaths::ProjectModsDir() / TEXT("AllNodesPure");
        const bool bInstalled = FPaths::DirectoryExists(ModDir);
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] AllNodesPure compat: %s (%s) -> force PURE"),
            bInstalled ? TEXT("DETECTED") : TEXT("not installed"), *ModDir);
        return bInstalled;
    }();
    return bAllNodesPureInstalled ? TEnumAsByte<EResourcePurity>(EResourcePurity::RP_Pure) : InPurity;
}

// 全局可见的储量兜底助手（声明见 SEPNodeBuildable.h）。
// 不放进匿名命名空间：Repair 子系统也要调用，需要外部链接。
// 修矿机/便携矿机落点错位（停地基/悬空）：
// 原版 `AFGResourceNodeBase::GetPlacementLocation` 靠伴生岩石 `mMeshActor`
// 定位落点（矿机吸附到岩石位置 + 高度偏移）；我们 spawn 的 BP_ResourceNode
// 没有设置 `mMeshActor` ⇒ 落点 fallback 到节点 actor 位置（地基）⇒ 矿机停地基。
// `mMeshActor` 是 protected `TSoftObjectPtr<AActor>`（FGResourceNodeBase.h:311），
// 无 setter ⇒ 用反射（FSoftObjectProperty）把它的值设为 buildable 自己
// （buildable 带着可见网格 SEPPreviewMesh，位于网格顶面）。
void SEPSetNodeMeshActor(AFGResourceNodeBase* Node, AActor* MeshHost)
{
    if (!Node || !MeshHost)
    {
        return;
    }
    if (FSoftObjectProperty* Prop =
            FindFProperty<FSoftObjectProperty>(Node->GetClass(), TEXT("mMeshActor")))
    {
        // 修正：属性类型是 `FSoftObjectPtr`。用 `FSoftObjectPath`
        // （从 actor 的路径构造）再喂给 FSoftObjectPtr —— 两边的构造都明确存在。
        const FSoftObjectPath AnchorPath(MeshHost);
        const FSoftObjectPtr SoftAnchor(AnchorPath);
        Prop->SetPropertyValue_InContainer(Node, SoftAnchor);
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] set mMeshActor -> %s (%s) (placement anchor fixed)"),            *MeshHost->GetName(), *AnchorPath.ToString());
    }
    else
    {
        UE_LOG(LogSEPNodeBuildable, Error,
            TEXT("[SEPNodeBuild] mMeshActor property not found on %s"),
            *Node->GetClass()->GetName());
    }
}

// ：反射写岩石的 mNodeActor（SetNodeActor 是 SDK 空桩，见 h 注释）。
// 原版手挖：准星 Interact trace 命中岩石 mesh → 沿岩石 mNodeActor 找节点 → IFGUseableInterface。
void SEPSetRockNodeActor(AActor* RockHost, AFGResourceNodeBase* Node)
{
    if (!RockHost || !Node)
    {
        return;
    }
    if (FSoftObjectProperty* Prop =
            FindFProperty<FSoftObjectProperty>(RockHost->GetClass(), TEXT("mNodeActor")))
    {
        const FSoftObjectPath NodePath(Node);
        const FSoftObjectPtr SoftNode(NodePath);
        Prop->SetPropertyValue_InContainer(RockHost, SoftNode);
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] set rock mNodeActor -> %s (%s) (hand-mine forward link fixed)"),
            *Node->GetName(), *NodePath.ToString());
    }
    else
    {
        UE_LOG(LogSEPNodeBuildable, Error,
            TEXT("[SEPNodeBuild] mNodeActor property not found on %s"),
            *RockHost->GetClass()->GetName());
    }
}

// （PEP OCR 实证：节点挂进蓝图资产管理器= BP_ResourceNodeManager）。
// 21:4x 链接实证：AFGResourceNodeManager **没有 FACTORYGAME_API 导出宏**
// （FGResourceNodeManager.h:94），Get/PairNodesWithMeshes 不导出 DLL 符号，
// mod 直调必 LNK2019（ 2 个无法解析的外部符号）⇒ C++ 直调这条路不通。
// 判断：手挖交互 = 准星 trace + IFGUseableInterface 解析，**不从管理器池取候选**，
// 注册管理器不是手挖的必要条件。SEP 的互指（mNodeActor/mMeshActor 双向）+ 交互盒
// （Visibility/Interact 双 Block）才是关键，管理器留待扫描器/地图显示层面再议。
// ⇒ 本函数保留签名与调用点（未来若走蓝图 ProcessEvent 可复用），内部空转 + 说明。
void SEPRegisterNodeToManager(AFGResourceNodeBase* Node, AActor* /*RockHost*/)
{
    if (!Node)
    {
        return;
    }
    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] '%s' manager pairing SKIPPED (AFGResourceNodeManager API not DLL-exported; "
             TEXT("hand-mining uses trace+IFGUseableInterface, manager pool not required)")),
        *Node->GetName());
}

// （ Step 1）：节点 actor 零碰撞组件是硬伤，优先修。
// 原版节点的 mBoxComponent 很可能就是交互/放置碰撞盒（ConditionallySetupComponents
// 运行时创建）。SEP spawn 的节点没走这条 ⇒ 节点上无任何可命中组件（NODEDIAG total=0）。
// 确保交互盒存在：
// ① 已有 → dump extent/relTransform/profile/通道响应（抄原版验证）；
// ② 没有 → 以岩石 mesh 的世界 bounds 自动生成（局部空间，XY×1.10/Z×1.05，中心对准），
// **不手填全局固定值**（ 19:48 明确指示）；
// ③ QueryOnly + 抄原版 ResourceMesh profile + 显式 Interact(GameTraceChannel13)=Block。
// ：交互盒必须锚定可见岩石(NodeMeshActor 网格) 的世界包围盒。
// Bounds.GetBox() 返回组件局部空间，不能直接当相对节点的偏移；
// 必须加上网格组件世界位置、再减节点世界位置。
// 旧代码 Center.Z=Max(Center.Z,Half.Z*0.8) 把盒心抬到 +64 ⇒ 盒浮在岩石上方 ⇒ 装饰。
static bool SEPComputeRockInteractBox(AFGResourceNodeBase* Node, AActor* RockHost,
                                      FVector& OutCenter, FVector& OutHalf)
{
    if (!Node || !RockHost)
    {
        return false;
    }
    const AStaticMeshActor* SMActor = Cast<AStaticMeshActor>(RockHost);
    if (!SMActor)
    {
        return false;
    }
    const UStaticMeshComponent* RockMesh = SMActor->GetStaticMeshComponent();
    if (!RockMesh)
    {
        return false;
    }
    const FBox RockBox = RockMesh->Bounds.GetBox();
    if (!RockBox.IsValid)
    {
        return false;
    }
    OutHalf = (RockBox.Max - RockBox.Min) * 0.5f;
    OutHalf.X *= 1.10f;
    OutHalf.Y *= 1.10f;
    OutHalf.Z *= 1.05f;

    // 四次修装饰/交互盒飞走（铁证 4807/4808，这次是一次到位）：
    // 实证 `RockMesh->Bounds.GetBox()` 返回的是**世界空间包围盒**——
    // localBounds Min=(-1950,-2743,35.874) Max=(-1250,-2056,188.452)，中心
    // =(-1600,-2400,112.163) **正好等于岩石世界位置**（节点在 (-1600,-2400)）。
    // ⇒ 前几次全错在把世界 bounds 中心或root 组件的世界位置直接当相对偏移。
    // ✓唯一正确：交互盒挂在节点上，**盒心相对节点 = 岩石世界 bounds 中心 − 节点世界位置**。
    // 岩石世界位置 ≈ 节点位置 + offset，减完就是小偏移（≈(0,0,-10)），盒贴石头。
    const FVector RockWorldCenter = (RockBox.Min + RockBox.Max) * 0.5f;
    const FVector NodeWorldLoc = Node->GetActorLocation();
    OutCenter = RockWorldCenter - NodeWorldLoc;
    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] '%s' ROCKBOX rel: rockWorldCenter=%s nodeWorld=%s -> relLoc=%s (worldCenter-node, rock==node loc)"),
        *Node->GetName(), *RockWorldCenter.ToString(),
        *NodeWorldLoc.ToString(), *OutCenter.ToString());
    return true;
}

void SEPEnsureNodeInteractBox(AFGResourceNodeBase* Node, AActor* RockHost)
{
    if (!Node)
    {
        return;
    }

    // 手挖断链最终修复（PEP DumpNodes + 主 DLL PDB 双铁证）：
    // PEP 节点自带一个 **Snap 球**（SphereComponent，profile=Resource，Interact=Overlap，
    // Visibility=Ignore）—— DumpNodes 实证 PEP 的 SKBK_Node_Biomass_C 组件列表里有它；
    // PDB 实证 AFGResourceNode 本身实现 UpdateUseState/OnUse（IFGUseableInterface）。
    // ⇒ 手挖链路 = use trace/overlap 命中 Snap 球 → Owner=节点 → UpdateUseState/OnUse → 能挖。
    // SEP 节点此前只有 mBoxComponent（Interact=Ignore）⇒ use 全穿透 ⇒ E 无效。
    // 此函数是唯一活路径（SEPNodeBuildable.cpp:2378/2697 两个调用点都在放置/读档链上）；
    // SEPBuildNodeProbe() 是死函数（全工程零调用者），别把运行时组件创建放那里。
    // Snap 球挂在**节点 actor** 上（Owner 即节点，PEP 同款）；find-or-create 保证
    // 读档/重调不重复创建。尺寸 = 岩石局部 bounds（与 mBoxComponent 同锚），fallback 150。
    {
        USphereComponent* Snap = nullptr;
        TArray<USphereComponent*> SphereComps;
        Node->GetComponents<USphereComponent>(SphereComps);
        for (USphereComponent* S : SphereComps)
        {
            if (S && S->GetFName() == TEXT("SEPSnapSphere"))
            {
                Snap = S;
                break;
            }
        }
        const bool bExisted = (Snap != nullptr);
        if (!Snap)
        {
            Snap = NewObject<USphereComponent>(Node, TEXT("SEPSnapSphere"));
            Snap->SetMobility(EComponentMobility::Movable);
            if (USceneComponent* RootComp = Node->GetRootComponent())
            {
                Snap->SetupAttachment(RootComp);
            }
        }
        FVector SnapCenter = FVector::ZeroVector;
        FVector SnapHalf(180.f, 180.f, 130.f);
        SEPComputeRockInteractBox(Node, RockHost, SnapCenter, SnapHalf);
        Snap->SetSphereRadius(static_cast<float>(FMath::Max3(SnapHalf.X, SnapHalf.Y, 150.0)));
        Snap->SetRelativeLocation(SnapCenter);
        // enabled=0 修复（DumpNodes 实证 SEPSnapSphere enabled=0）：
        // 上一版 SetCollisionEnabled(QueryOnly) 在 SetCollisionProfileName("Resource")
        // **之前**调——游戏里不存在名为 "Resource" 的碰撞 profile，profile 应用把
        // 碰撞状态重置掉了。⇒ ① 改用引擎自带的 **OverlapAllDynamic**（PEP 的 Snap
        // DumpNodes 就是它：prof=OverlapAllDynamic visResp=1 intResp=1 enabled=1）；
        // ② **SetCollisionEnabled 放最后**，保证 profile/响应设置后状态不被覆盖。
        Snap->SetCollisionProfileName(TEXT("OverlapAllDynamic"));                // 全通道 Overlap（PEP 同款）
        Snap->SetCollisionObjectType(ECC_GameTraceChannel3);                     // ObjectType=Resource
        Snap->SetCollisionResponseToChannel(ECC_GameTraceChannel13, ECR_Overlap); // Interact=Overlap 保险（profile 已给）
        Snap->SetGenerateOverlapEvents(true);
        Snap->SetVisibility(false);
        Snap->SetHiddenInGame(true);
        if (!Snap->IsRegistered())
        {
            Snap->RegisterComponent();
        }
        Snap->SetCollisionEnabled(ECollisionEnabled::QueryOnly);                 // 最后设，防 profile 覆盖
        Snap->RecreatePhysicsState();
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' SNAP sphere %s (radius=%.0f relLoc=%s prof=%s enabled=%d intResp=%d visResp=%d)"),
            *Node->GetName(),
            bExisted ? TEXT("updated") : TEXT("created"),
            Snap->GetUnscaledSphereRadius(),
            *Snap->GetRelativeLocation().ToString(),
            *Snap->GetCollisionProfileName().ToString(),
            static_cast<int32>(Snap->GetCollisionEnabled()),
            static_cast<int32>(Snap->GetCollisionResponseToChannel(ECC_GameTraceChannel13)),
            static_cast<int32>(Snap->GetCollisionResponseToChannel(ECC_Visibility)));
    }

    // （ A）：打印岩石 mesh 对所有 ECC_* 通道的响应，
    // 确认放置 trace 通道（BuildGun 等）和 Interact(GameTraceChannel13) 的精确值。
    // ResourceMesh 对 Interact=Ignore 不代表对放置通道也 Ignore——两系统必须分开确认。
    if (RockHost)
    {
        if (AStaticMeshActor* SMActor = Cast<AStaticMeshActor>(RockHost))
        {
            if (UStaticMeshComponent* RockMesh = SMActor->GetStaticMeshComponent())
            {
                FString RespStr;
                for (int32 ch = 0; ch < ECC_MAX; ++ch)
                {
                    const ECollisionResponse R = RockMesh->GetCollisionResponseToChannel(static_cast<ECollisionChannel>(ch));
                    if (R != ECR_Ignore)
                    {
                        RespStr += FString::Printf(TEXT(" ch%d=%d"), ch, static_cast<int32>(R));
                    }
                }
                UE_LOG(LogSEPNodeBuildable, Warning,
                    TEXT("[SEPNodeBuild] '%s' ROCKCHANNELS profile=%s enabled=%d physState=%d resp:%s"),
                    *Node->GetName(),
                    *RockMesh->GetCollisionProfileName().ToString(),
                    static_cast<int32>(RockMesh->GetCollisionEnabled()),
                    RockMesh->IsPhysicsStateCreated() ? 1 : 0,
                    *RespStr);

                // 方向纠正（PEP 蓝图组件一手实证，推翻上一版）：
                // PEP 节点蓝图的 BoxComponent(400×400×128) profile=**Clearance**，
                // Visibility=Ignore / Interact=Ignore —— 那是矿机间距盒，**不是交互盒**。
                // 原版 mBoxComponent 默认 nullptr。
                // ⇒ 手挖链路 = 准星 trace 命中**岩石网格**（原版 ResourceMesh profile，
                // Visibility=Block）→ 命中 actor 是 AFGNodeMeshActor → 游戏沿它的
                // `mNodeActor` 转发到真正的资源节点 actor（有 IFGUseableInterface）⇒ 能挖。
                // 上一版把岩石网格改 Ignore = 把唯一能被打中的目标关掉 ⇒ 反向错误，撤销。
                // 这里显式恢复 Block（原版 ResourceMesh 本就是这个值），确保转发链可用。
                RockMesh->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
                RockMesh->SetCollisionResponseToChannel(ECC_GameTraceChannel13, ECR_Block);
                UE_LOG(LogSEPNodeBuildable, Warning,
                    TEXT("[SEPNodeBuild] '%s' ROCK use-target RESTORED: visResp=%d intResp=%d (trace hits rock, mNodeActor forwards to node)"),
                    *Node->GetName(),
                    static_cast<int32>(RockMesh->GetCollisionResponseToChannel(ECC_Visibility)),
                    static_cast<int32>(RockMesh->GetCollisionResponseToChannel(ECC_GameTraceChannel13)));
            }
        }
    }

    // ① 反射读回 mBoxComponent，看是否已存在（读档恢复的节点若原版建过则有）。
    UBoxComponent* Box = nullptr;
    if (FObjectProperty* Prop =
            FindFProperty<FObjectProperty>(Node->GetClass(), TEXT("mBoxComponent")))
    {
        Box = Cast<UBoxComponent>(Prop->GetObjectPropertyValue_InContainer(Node));
    }
    if (Box)
    {
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' interact box EXISTS: extent=%s relLoc=%s relRot=%s profile=%s enabled=%d intResp=%d visResp=%d"),
            *Node->GetName(),
            *Box->GetUnscaledBoxExtent().ToString(),
            *Box->GetRelativeLocation().ToString(),
            *Box->GetRelativeRotation().ToString(),
            *Box->GetCollisionProfileName().ToString(),
            static_cast<int32>(Box->GetCollisionEnabled()),
            static_cast<int32>(Box->GetCollisionResponseToChannel(ECC_GameTraceChannel13)),
            static_cast<int32>(Box->GetCollisionResponseToChannel(ECC_Visibility)));
        // ：已存在的盒同样重定位到岩石局部 bounds 中心（相对节点），
        // 保证与新建路径口径一致（盒心=局部中心，不叠加世界坐标）。
        {
            FVector RockCenter, RockHalf;
            if (SEPComputeRockInteractBox(Node, RockHost, RockCenter, RockHalf))
            {
                Box->SetBoxExtent(RockHalf);
                Box->SetRelativeLocation(RockCenter);
            }
        }
        // 方向纠正（PEP 节点蓝图组件一手实证）：
        // PEP 的 BoxComponent profile=**Clearance**，Visibility=Ignore / Interact=Ignore，
        // 只 Block Clearance/ClearanceDetector —— 它是**矿机/提取器间距检测盒**。
        // 原版 mBoxComponent 默认 nullptr。
        // ⇒ 手挖**不靠这个盒**（靠岩石网格 + mNodeActor 转发），这里改成 Clearance 语义，
        // **不再 Block Visibility**（否则等于给节点套一个超大隐形可挖区，明确反对）。
        Box->SetCollisionProfileName(TEXT("Clearance"));
        Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Box->RecreatePhysicsState();
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' box set to Clearance (visResp=%d intResp=%d clearResp=%d) - hand-mine uses rock mesh, not this box"),
            *Node->GetName(),
            static_cast<int32>(Box->GetCollisionResponseToChannel(ECC_Visibility)),
            static_cast<int32>(Box->GetCollisionResponseToChannel(ECC_GameTraceChannel13)),
            static_cast<int32>(Box->GetCollisionResponseToChannel(ECC_GameTraceChannel4)));
        return;
    }

    // ② 没有 ⇒ 以岩石 mesh 的世界 bounds 自动生成（转节点局部空间）。
    FBox WorldBox;
    bool bHaveBox = false;
    if (RockHost)
    {
        // GetStaticMeshComponent 是 AStaticMeshActor 的（不是 AActor），先 Cast。
        if (AStaticMeshActor* SMActor = Cast<AStaticMeshActor>(RockHost))
        {
            if (UStaticMeshComponent* RockMesh = SMActor->GetStaticMeshComponent())
            {
                WorldBox = RockMesh->Bounds.GetBox();
                bHaveBox = (WorldBox.IsValid != 0);
            }
        }
    }
    FVector Center = FVector::ZeroVector;
    FVector Half = FVector(180.f, 180.f, 130.f);   // fallback（仅当拿不到 mesh bounds）
    if (bHaveBox)
    {
        // 定稿（铁证）：`RockMesh->Bounds.GetBox()` 返回的是
        // **组件空间（局部）bounds**——UE 里 `UPrimitiveComponent::Bounds` 是属性、
        // 组件空间；`GetBounds()` 方法才是世界空间。实证 worldBox=±350 对称、中心≈(0,0,-7)
        // （节点在 X=-800 却显示 Min=-350 ⇒ 不是世界坐标）。
        // 之前用 `局部中心 - Node->GetActorLocation()` ⇒ Center=(800,0,-57) ⇒ 盒子 relLoc=X=800
        // ⇒ 盒子世界位置 = -800+800 = **世界原点 (0,0,~64)** ⇒ ①世界原点冒出实体（截图实证）
        // + ②准星对着 -800 的节点永远命不中（交互无效）。
        // 正确：岩石 spawn 在节点位置（restore 复用孤儿岩石也会 SetActorLocation 同步回节点），
        // 所以相对节点的局部中心= mesh 局部 bounds 中心本身，**不再减 NodeLoc**。
        // ：盒心锚定可见岩石世界包围盒；旧 FMath::Max 抬高已删除。
        SEPComputeRockInteractBox(Node, RockHost, Center, Half);
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' interact box from rock bounds: localBounds=%s localCenter=%s half=%s (box attaches to node; rock spawns at node loc)"),
            *Node->GetName(), *WorldBox.ToString(), *Center.ToString(), *Half.ToString());
    }
    else
    {
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' no rock bounds -> fallback extent=%s (must calibrate)"),
            *Node->GetName(), *Half.ToString());
    }

    UBoxComponent* NewBox = NewObject<UBoxComponent>(Node, TEXT("mBoxComponent"));
    NewBox->SetMobility(EComponentMobility::Movable);
    if (USceneComponent* RootComp = Node->GetRootComponent())
    {
        NewBox->SetupAttachment(RootComp);
    }
    NewBox->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    NewBox->SetCollisionProfileName(TEXT("Clearance"));
    NewBox->SetCollisionObjectType(ECC_WorldStatic);
    NewBox->SetGenerateOverlapEvents(false);
    NewBox->SetBoxExtent(Half);
    NewBox->SetRelativeLocation(Center);
    NewBox->SetRelativeRotation(FRotator::ZeroRotator);
    NewBox->RegisterComponent();
    // 方向纠正（PEP 节点蓝图组件一手实证）：
    // 手挖链路 = 准星 trace 命中**岩石网格**（Block Visibility）→ AFGNodeMeshActor
    // → 沿 mNodeActor 转发到节点（IFGUseableInterface）⇒ 能挖。**不经过这个盒**。
    // 原版 mBoxComponent 默认 nullptr（FGResourceNodeBase.cpp:25），只在"无网格只
    // 贴花"时当碰撞。PEP 自带的 BoxComponent 是 **Clearance** 语义（矿机/提取器间距
    // 检测，Visibility/Interact 全 Ignore，只 Block Clearance/ClearanceDetector）。
    // ⇒ 这里统一成 Clearance：**不再 Block Visibility**（否则等于给节点套超大隐形
    // 可挖区，明确反对）。盒心=岩石局部 bounds 中心（相对节点，岩石在节点位置）。
    // profile 应用 + RegisterComponent 会把通道重置成 profile 默认，Clearance profile
    // 本身 Visibility=Ignore/Interact=Ignore，无需再覆盖；RecreatePhysicsState 生效。
    NewBox->SetCollisionResponseToAllChannels(ECR_Ignore);
    NewBox->SetCollisionResponseToChannel(ECC_GameTraceChannel4, ECR_Block);   // Clearance
    NewBox->SetCollisionResponseToChannel(ECC_GameTraceChannel10, ECR_Block);  // ClearanceDetector
    NewBox->RecreatePhysicsState();

    if (FObjectProperty* Prop =
            FindFProperty<FObjectProperty>(Node->GetClass(), TEXT("mBoxComponent")))
    {
        Prop->SetObjectPropertyValue_InContainer(Node, NewBox);
    }
    Box = NewBox;
    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] '%s' interact box CREATED (extent=%s relLoc=%s profile=Clearance intResp=%d visResp=%d)"),
        *Node->GetName(), *Box->GetUnscaledBoxExtent().ToString(),
        *Box->GetRelativeLocation().ToString(),
        static_cast<int32>(Box->GetCollisionResponseToChannel(ECC_GameTraceChannel13)),
        static_cast<int32>(Box->GetCollisionResponseToChannel(ECC_Visibility)));

    // （ Step 3）：节点可放状态全量诊断。
    // 便携矿机放置校验：mResourcesLeft>0 / mIsOccupied=false / mResourceClass 非空 /
    // mNodeMeshType=MT_Node。这些字段多数 protected ⇒ 反射读 + 公开 getter。
    {
        const TSubclassOf<UFGResourceDescriptor> RC = Node->GetResourceClass();
        int32 ResourcesLeft = -1;
        if (FIntProperty* Prop = FindFProperty<FIntProperty>(Node->GetClass(), TEXT("mResourcesLeft")))
        {
            ResourcesLeft = Prop->GetPropertyValue_InContainer(Node);
        }
        int32 MeshType = -1;
        if (FByteProperty* Prop = FindFProperty<FByteProperty>(Node->GetClass(), TEXT("mNodeMeshType")))
        {
            MeshType = Prop->GetPropertyValue_InContainer(Node);
        }
        int32 CanPortable = -1;
        if (FBoolProperty* Prop = FindFProperty<FBoolProperty>(Node->GetClass(), TEXT("mCanPlacePortableMiner")))
        {
            CanPortable = Prop->GetPropertyValue_InContainer(Node) ? 1 : 0;
        }
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' NODESTATE resClass=%s left=%d occupied=%d meshType=%d portable=%d canExtractor=%d"),
            *Node->GetName(),
            RC ? *RC->GetName() : TEXT("NULL"),
            ResourcesLeft,
            Node->IsOccupied() ? 1 : 0,
            MeshType,
            CanPortable,
            Node->CanPlaceResourceExtractor() ? 1 : 0);
    }
}

void SEPForceNodeResourcesLeft(AFGResourceNodeBase* Node, int32 Value)
{
    if (!Node)
    {
        return;
    }
    // mResourcesLeft 是 AFGResourceNode 上的 SaveGame 实例字段；反射写实例，不碰 CDO。
    if (FIntProperty* Prop = FindFProperty<FIntProperty>(Node->GetClass(), TEXT("mResourcesLeft")))
    {
        Prop->SetPropertyValue_InContainer(Node, Value);
    }
}

// 修生物质/菌丝体读档后矿机罢工：
// InitResource 内部对 SEP 自建类（非 UFGResourceDescriptor 子类）的类型校验失败时，
// 整个赋值块被跳过——包括 mAmount。读档后 mAmount 回蓝图默认（RA_Poor），
// 即使 mResourcesLeft 被 SEPForceNodeResourcesLeft 写成 1 亿，
// HasAnyResources() 内部若查 mAmount == RA_Infinite 就返回 false ⇒ 矿机罢工。
// 这里反射写 mAmount = RA_Infinite（= enum 值 3），绕过类型校验。
void SEPForceNodeAmountInfinite(AFGResourceNodeBase* Node)
{
    if (!Node)
    {
        return;
    }
    // mAmount 是 TEnumAsByte<EResourceAmount>，底层是 uint8；RA_Infinite = 3。
    if (FByteProperty* Prop = FindFProperty<FByteProperty>(Node->GetClass(), TEXT("mAmount")))
    {
        Prop->SetPropertyValue_InContainer(Node, static_cast<uint8>(EResourceAmount::RA_Infinite));
    }
}

namespace
{
    /** 预览默认网格：先用铁矿节点，BeginPlay 时再按资源换。 */
    const TCHAR* GSEPDefaultNodeData = TEXT("IronNodeData");

    // 删掉了Z 分层那套（原 GSEPNodeSplitRatio / GSEPSplitMinSegment / SEPSplitZ）：
    // 原来把建造物碰撞盒压到网格下半部、探针只占上半部，想让拆除和放矿机/增压器
    // 共用同一条 Visibility 射线。氮气主节点总高只有 ~230uu 时上半部只剩百来 uu，
    // 增压器根本瞄不中 ⇒ 资源井放不上去。
    // 现在改成**按模式独占**（见 SEPApplyCollisionMode）：建造态只有探针、
    // 拆除态只有建造物碰撞盒，结构上不存在抢射线的问题。

    /**
 * ：矿点包围盒有空气墙，玩家奔跑时需要跳一下才能越过。
 *
 * 原因：这些碰撞盒原来用 `BlockAll` —— 它不只挡放置/拆除用的 Visibility 射线，
 * 连 `ECC_Pawn` 一起挡，于是节点外面凭空多出一圈看不见的墙，玩家跑过去会被卡住。
 *
 * 深夜修正（空气墙好了，但所有节点不能拆、矿机都放不上）：
 * 第一版改法是只 Block `ECC_Visibility`、其余全 Ignore—— 结果建造枪/拆除的射线
 * 走的**不是** `ECC_Visibility` 通道（FG 的建造枪有自己的 trace channel），
 * 于是射线直接穿过节点，节点既拆不掉、矿机也找不到落脚点。
 * ⇒ 正确做法是**除了不能挡的以外全 Block**：
 * · `ECC_Pawn` —— 挡了就是空气墙（角色移动是 Pawn 通道的 sweep query）
 * · `ECC_PhysicsBody` / `ECC_Vehicle` / `ECC_Destructible` —— 与节点无关，别参与
 * · `ECC_Camera` —— 挡了摄像机就会被这个隐形盒顶开/拉近（ ：别挡人/载具之类的）
 * · 其余通道（Visibility + 建造枪/拆除的自定义通道 + World*）一律 Block
 * ⇒ 任何通道的射线都能命中，拆除/放置恢复正常；人和载具依旧穿得过。
 * `QueryOnly` 本身不产生物理模拟（不会推挤、不给踏面），只会参与查询。
 */
    void SEPMakeTraceOnly(UPrimitiveComponent* Comp)
    {
        if (!Comp)
        {
            return;
        }
        // 定稿：运行时 NewObject 的组件默认 ObjectType=WorldDynamic，
        // 原版节点的 mBoxComponent 是 WorldStatic。矿机/便携放置 trace 若带
        // `ECC_WorldStatic` object-type 过滤，WorldDynamic 组件会被直接滤掉
        // ⇒ 射线穿到底 → 落点错乱（停地基/悬空）。统一设 WorldStatic 对齐原版。
        Comp->SetCollisionObjectType(ECC_WorldStatic);
        Comp->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Comp->SetCollisionProfileName(TEXT("Custom"));
        Comp->SetCollisionResponseToAllChannels(ECR_Block);
        // 不挡人/载具/物理体/可破坏物/相机 —— 这些都不是瞄准用的通道
        Comp->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
        Comp->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Ignore);
        Comp->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Ignore);
        Comp->SetCollisionResponseToChannel(ECC_Destructible, ECR_Ignore);
        Comp->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
        // 放行 Interact（GameTraceChannel13）：手挖 use 射线走 Interact，
        // 命中节点上的 Snap 球（SEPEnsureNodeInteractBox, Interact=Overlap）才有效。
        // 若这里 Block，玩家准星打节点先被 buildable 盒挡住 ⇒ 手挖 E 无反应
        // （/14 的修复会回归）。拆除走 Visibility 不受影响。
        Comp->SetCollisionResponseToChannel(ECC_GameTraceChannel13, ECR_Ignore);
    }

    /**
 * 修节点与地基之间空隙 / 便携矿机掉到地基上：
 * 原来探针用 `SEPMakeTraceOnly`，把 `ECC_PhysicsBody` 设成 Ignore —— 于是矿机（便携/机器）
 * 的物理胶囊在节点上找不到可停靠的地面，直接穿过落到地基平台上，视觉上就像节点悬空、矿机在底下。
 * ⇒ 探针改成 **QueryAndPhysics + 挡住物理/世界通道、只放过 Pawn/Camera**：
 * · QueryAndPhysics 给矿机一个实体落点（落站在节点顶部，不再掉到地基）；
 * · Visibility / World* 仍 Block ⇒ 放置/采矿/手挖/拆除射线照常命中（节点照常被识别）；
 * · ECC_Pawn Ignore ⇒ 玩家能直接穿过去，不会在节点外圈凭空多一圈空气墙
 * （之前 `BlockAll` 把 Pawn 也挡了，才出现跑过去要跳一下的空气墙）；
 * · ECC_Camera Ignore ⇒ 摄像机不会被这个隐形盒顶开/拉近。
 */
    void SEPMakeNodeFloor(UPrimitiveComponent* Comp)
    {
        if (!Comp)
        {
            return;
        }
        // 定稿（煤/硫/油/氮气空气墙 3×3 地基、石灰石空气墙）：
        // 探针 Pawn 必须 **Ignore** —— 探针尺寸=网格 AABB（几百 uu 大盒），Pawn Block
        // 会让玩家被巨大隐形盒挡住（煤/硫/油/氮气网格大 ⇒ 3×3 空气墙）。
        // 便携矿机落点已不依赖探针 Pawn Block（实证：落点由 GetPlacementLocation
        // = 节点位置决定，见 SEPRestoreNodeRuntimeState/对齐逻辑），Pawn Block 纯有害。
        // 探针只服务**放置射线/交互射线命中**（Visibility/World* Block），不挡玩家。
        // 回滚（节点又成装饰了？）：
        // Visibility 曾改 Ignore（想让它穿探针命中岩石表面解决便携矿机落点统一高度），
        // 结果手挖交互射线也穿探针、岩石命中链没接上 ⇒ 节点不可交互（装饰）。
        // ⇒ 恢复 Visibility **Block**（交互/手挖/拆除射线命中探针，节点可交互）。
        // 便携矿机落点随表面：**PhysicsBody 改 Ignore**——
        // 便携矿机放置 trace 若走 PhysicsBody，让它穿探针命中岩石（岩石已全通道 Block）；
        // Visibility 保持 Block（手挖/交互不受影响）。
        Comp->SetCollisionObjectType(ECC_WorldStatic);
        Comp->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
        Comp->SetCollisionProfileName(TEXT("Custom"));
        Comp->SetCollisionResponseToAllChannels(ECR_Ignore);
        // 定稿（精确指引）：
        // · **Visibility Ignore** —— 手挖/便携矿机（准星 Visibility trace）**穿透探针**，
        // 命中节点的交互组件（mBoxComponent，Owner=节点 actor 有 IFGUseableInterface）
        // ⇒ 手挖正常。探针/岩石若 Block Visibility，射线先命中它们但交互接口在
        // actor 上不在盒上 ⇒ 判无效 ⇒ 手挖 E 无反应（实证 UpdateUseState 从未触发）。
        // · **GameTraceChannel5（BuildGun）Block** —— 矿机（建造枪）放置射线命中探针
        // ⇒ 矿机放置正常。
        // · **PhysicsBody Block** —— 给矿机/便携矿机实体物理落点（停靠站得住）。
        Comp->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
        Comp->SetCollisionResponseToChannel(ECC_GameTraceChannel5, ECR_Block);   // BuildGun（矿机放置）
        Comp->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);          // 物理落点
        Comp->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
        Comp->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Ignore);
        Comp->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
        Comp->RecreatePhysicsState();
    }

    /**
 * 定稿 v4（原版建筑依旧能放节点上）：
 * 自建节点的 SEPCollision 是**节点实体盒**——参考原版节点行为：
 * · QueryAndPhysics + **全通道 Block**（BlockAll 语义）：建筑放置检测/矿机/
 * 拆除射线全命中，原版建筑（电线杆等）不能放节点上；
 * · Pawn 也 Block ⇒ 玩家靠近节点被挡（原版节点就是实体，要绕/跳）——
 * 这不是空气墙：空气墙是之前**探针**（隐形大盒）Pawn Block 造成的，
 * 探针已改回 Pawn Ignore；SEPCollision 是节点本体的实体盒，范围=矿石堆。
 * · Camera Ignore（镜头不被顶开）。
 * 手挖**交互**（准星 Visibility trace）靠单独的 SEPInteractBox，不靠这个盒。
 */
    void SEPMakeNodeSolidBox(UPrimitiveComponent* Comp)
    {
        if (!Comp)
        {
            return;
        }
        Comp->SetCollisionObjectType(ECC_WorldStatic);
        Comp->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
        Comp->SetCollisionProfileName(TEXT("BlockAll"));
        Comp->SetCollisionResponseToAllChannels(ECR_Block);
        Comp->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
        // 物理状态刷新（同 SEPMakeNodeFloor）：profile 后的通道覆盖
        // 不会自动生效，必须 RecreatePhysicsState。
        Comp->RecreatePhysicsState();
    }

    /**
 * 新增：**只留 Visibility 的交互盒**（手挖/准星交互用）。
 * 口径：手挖交互盒只留 Visibility，不参物理，不挡人不挡车。
 * QueryOnly + 只 Block Visibility ⇒ 玩家准星 trace 命中它=看到节点 → 手挖触发；
 * 物理通道全 Ignore ⇒ 不参与采矿机放置/建筑放置检测/碰撞。
 */
    void SEPMakeInteractBox(UPrimitiveComponent* Comp)
    {
        if (!Comp)
        {
            return;
        }
        Comp->SetCollisionObjectType(ECC_WorldStatic);
        Comp->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Comp->SetCollisionProfileName(TEXT("Custom"));
        Comp->SetCollisionResponseToAllChannels(ECR_Ignore);
        Comp->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
        // 物理状态刷新（同 SEPMakeNodeFloor）：profile 后的通道覆盖
        // 不会自动生效，必须 RecreatePhysicsState。
        Comp->RecreatePhysicsState();
    }

    /**
 * 把裸资源类指针包成原版 API 要的 `TSubclassOf<UFGResourceDescriptor>`。
 * 这里的安全前提（SubclassOf.h 一手核实）：**构造不校验类型，只有读出来才校验** ——
 * L46 `TSubclassOf(UClass* From) : Class(From) {}`。
 * 所以生物质/菌丝体/桶装物料这些不是 UFGResourceDescriptor 子类的物品类
 * 照样能塞进原版接口；原版内部按 `UFGItemDescriptor` 用它，天然成立。
 * ⚠️ 反过来**不要**把它存成 UPROPERTY 的 `TSubclassOf<UFGResourceDescriptor>`，
 * 也不要对它做 `if (...)` / `->` / `Get()` —— 那些都会经过 L110 的类型校验变成 nullptr。
 */
    TSubclassOf<UFGResourceDescriptor> SEPWrapResourceClass(UClass* Cls)
    {
        return TSubclassOf<UFGResourceDescriptor>(Cls);
    }

    /**
 * 放射源登记量：按节点里存了多少个该物品折算辐射强度。
 * `UFGItemDescriptor::mRadioactiveDecay` 官方注释给定范围 0~1（1 ≈ 1e15 衰变/秒），
 * 所以 500 × 0.0009 量级 ≈ 0.45，属于站在旁边会掉血、但不是秒杀的档位。
 * 想更狠/更温柔就只改这一个数（会打出 decay 和这个量）。
 */
    constexpr int32 GSEPRadioactiveItemAmount = 500;

    /**
 * ：原版铀矿点靠近有辐射、开挖也有辐射，我们放的铀节点一点提示都没有。
 *
 * 原版辐射是在 `AFGResourceNode::InitRadioactivity()`（FGResourceNode.h:155，**protected**）
 * 里按当时的资源类往辐射子系统注册放射源；它由 `BeginPlay` 触发。
 * 我们是在 `SpawnActor` 之后才 `InitResource()` 把资源类改成铀的 —— 那一刻 `BeginPlay`
 * 早就跑完了（当时资源类还是蓝图默认值），所以永远不会补注册。
 *
 * 修法：用辐射子系统的 **public** 接口自己登记一个源（唯一 owner = 节点 actor，
 * 节点被拆/被销毁时子系统会跟着清掉），衰减量直接取物品描述符自己的 mRadioactiveDecay。
 */
    void SEPRegisterRadioactivity(AFGResourceNodeBase* Node, UClass* ResCls)
    {
        if (!Node || !ResCls)
        {
            return;
        }
        // 只对真的是物品描述符的资源类算（桶装物料/生物质也是 UFGItemDescriptor，
        // 只是 decay 为 0，下面会直接返回）。
        if (!ResCls->IsChildOf(UFGItemDescriptor::StaticClass()))
        {
            return;
        }

        const TSubclassOf<UFGItemDescriptor> ItemCls(ResCls);
        const float Decay = UFGItemDescriptor::GetRadioactiveDecay(ItemCls);
        if (Decay <= 0.f)
        {
            return;   // 非放射性资源，正常情况
        }

        UWorld* World = Node->GetWorld();
        if (!World)
        {
            return;
        }
        AFGRadioactivitySubsystem* Radio = AFGRadioactivitySubsystem::Get(World);
        if (!Radio)
        {
            UE_LOG(LogSEPNodeBuildable, Error,
                TEXT("[SEPNodeBuild] radioactivity subsystem missing -> '%s' will not radiate"),
                *ResCls->GetName());
            return;
        }

        Radio->SetEmitter(Node, Node->GetRootComponent(), FVector::ZeroVector,
            ItemCls, GSEPRadioactiveItemAmount, /*UID*/ 0);

        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] radiation emitter registered for '%s': decay=%.6f x %d item(s)"),
            *ResCls->GetName(), Decay, GSEPRadioactiveItemAmount);
    }
}

AFGSEPNodeBuildable::AFGSEPNodeBuildable()
{
    // ★12-01 20:4x 联机"全部统一"：节点对所有客户端永远相关（不受距离剔除）。
    //   原因：节点数量限制用 GetAllActorsOfClass 遍历世界节点统计；若节点按距离剔除，
    //   各玩家看到的节点数不同 ⇒ 限制额度不统一。bAlwaysRelevant 是 AActor 原生 UPROPERTY，
    //   构造函数里直接设，不改 .h、零 UHT/C2143 风险。
    bAlwaysRelevant = true;

    // 明确的层级：Root(actor 原点=地基表面) -> {网格, 碰撞盒}
    // 为什么必须显式建根：如果让网格自己当根，网格的 mPositionOffset 会变成 actor 位移，
    // 碰撞盒再叠一次 offset 就偏移两倍；层级固定后两者的相对位置都相对同一个原点算，
    // 不会因为AFGBuildable 有没有自带根而出现两种行为。（ 复核）
    USceneComponent* Root = GetRootComponent();
    if (!Root)
    {
        Root = CreateDefaultSubobject<USceneComponent>(TEXT("SEPRoot"));
        Root->SetMobility(EComponentMobility::Movable);
        SetRootComponent(Root);
    }

    // 建造物的可见网格（就是节点本体）。
    // Mobility 必须是 Movable：Static 组件在运行时调 SetStaticMesh 会被引擎拒绝
    // （只有一行 `Calling SetStaticMesh ... but Mobility is Static`），
    // 网格根本设不上去 ⇒ 既看不见也没碰撞。（ 根因）
    SEPPreviewMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("SEPPreviewMesh"));
    SEPPreviewMesh->SetMobility(EComponentMobility::Movable);
    SEPPreviewMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    // 深夜（修 Nanite 流送崩溃）：节点网格一律走 Nanite 的 **fallback**，
    // 不参与 Nanite 流送。理由：崩溃栈在
    // Nanite::FStreamingManager::AddPendingGPURequests -> RegisteredVirtualPages[202] (size 195)
    // 是GPU 的分页请求 vs CPU 的虚拟页表跨帧竞态，触发条件是
    // **Nanite 资源被反复注册/注销**（全息图每次换配方都会建/拆网格组件）。
    // 我们的节点网格本来就是小道具（都有 LOD），走 fallback 视觉上没区别，
    // 但从此不再往 Nanite 流送里塞资源。网格没有 Nanite 数据时这行是空操作。
    SEPPreviewMesh->bDisallowNanite = true;
    SEPPreviewMesh->SetupAttachment(Root);

    // 唯一实体碰撞：矿机放置射线、拆除射线都打它。
    // 默认就是只挡射线不挡人，避免生成到 BeginPlay 之间出现一帧空气墙。
    SEPCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("SEPCollision"));
    SEPCollision->SetMobility(EComponentMobility::Movable);
    SEPMakeTraceOnly(SEPCollision);
    SEPCollision->SetBoxExtent(FVector(300.f, 300.f, 150.f));
    SEPCollision->SetupAttachment(Root);

    // 拆除/矿机两套碰撞要按玩家模式切换，必须能 Tick（AFGBuildable 默认关掉了）。
    // 0.25s 一次足够（切换模式是玩家手动操作，人的反应比这慢），
    // 而且 AFGBuildable 在玩家远离时会自动停掉 PrimaryActorTick，远处不耗性能。
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.bStartWithTickEnabled = true;
    PrimaryActorTick.TickInterval = 0.25f;
}

// --------------------------------------------------------------------------- //
// 拆除 / 矿机 两套碰撞（ ：拆不了和矿机放不上必须同时成立）
// --------------------------------------------------------------------------- //
void AFGSEPNodeBuildable::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);

    // 晚撤除占用隐藏：菌丝体已改为复用生物质薄层模型（SM_Biomass_01，
    // ZScale 随生物质 0.25），与生物质同形、不再穿模，故矿机占用时无需隐藏节点，
    // 节点保持原地可见（定节点还在、不变坐标）。SEPOccupied/IsOccupied 保留供矿机判定占用。

    if (!SEPCollision)
    {
        return;
    }

    const bool bDismantle = SEPIsPlayerInDismantleMode();
    if (bDismantle != SEPDismantleModeActive)
    {
        SEPApplyCollisionMode(bDismantle);
    }
}

bool AFGSEPNodeBuildable::SEPIsPlayerInDismantleMode() const
{
    const UWorld* World = GetWorld();
    if (!World)
    {
        return false;
    }

    // 只看本地玩家就够了：拆除必定由玩家手持建造枪发起。
    for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
    {
        const APlayerController* PC = It->Get();
        if (!PC)
        {
            continue;
        }
        const AFGCharacterPlayer* Character = Cast<AFGCharacterPlayer>(PC->GetPawn());
        if (!Character)
        {
            continue;
        }
        const AFGBuildGun* Gun = Character->GetBuildGun();
        if (!Gun)
        {
            continue;
        }
        const UFGBuildGunState* State = Gun->GetCurrentState();
        if (State && State->IsA(UFGBuildGunStateDismantle::StaticClass()))
        {
            return true;
        }
    }
    return false;
}

void AFGSEPNodeBuildable::SEPApplyCollisionMode(bool bDismantle)
{
    const bool bChanged = (SEPDismantleModeActive != bDismantle);
    SEPDismantleModeActive = bDismantle;

    if (SEPCollision)
    {
        // 拆除态：碰撞盒包住整个网格 ⇒ 拆除射线一定先命中建造物（它才是可拆的 buildable）。
        // 建造/采矿态：建造物碰撞盒**只挡 Visibility 射线**（不挡 Pawn/物理）——
        // 改（问题6鼠标中键不可复制）：
        // 原版 sample 链路 `TraceForBuildingSample`（ECC_Visibility）命中 actor 后
        // `Cast<AFGBuildable>` 才认。以前建造态这里 `NoCollision` ⇒ 中键射线打到底层
        // 节点（AFGResourceNode，不是 buildable）⇒ sample 失败 ⇒ 中键复制无效。
        // ⇒ 改为 `SEPMakeTraceOnly`（QueryOnly + Block Visibility、不挡 Pawn/物理）：
        // 中键/拆除射线能命中 buildable；矿机放置射线瞄网格**顶部**时先命中探针薄盘
        // （探针在网格顶面、比 buildable 盒顶高，见 SEPBuildNodeProbe）⇒ 矿机照常放。
        // ⚠️ 副作用：若矿机射线从侧面平射，可能先命中 buildable 盒（它不是
        // AFGResourceNodeBase）⇒ 矿机判定失败 —— 但探针薄盘覆盖顶面，平射命中概率低。
        SEPCollision->SetBoxExtent(bDismantle ? SEPColliderDismantleExtent : SEPColliderBuildExtent);
        SEPCollision->SetRelativeLocation(bDismantle ? SEPColliderDismantleLoc : SEPColliderBuildLoc);
        if (bDismantle)
        {
            // 拆除态：只挡 Visibility（拆除射线命中 buildable）。
            SEPMakeTraceOnly(SEPCollision);
        }
        else
        {
            // 定稿：建造/采矿态 **SEPCollision = TraceOnly（QueryOnly + 全 Block，
            // 只放行 Pawn/物理/相机）**。
            // 历史（ 曾 NoCollision）：当时为矿机放置正确性把盒彻底关掉，
            // sample（中键复制）射线打不到 buildable ⇒ 中键复制失效。
            // ⇒ 改为 TraceOnly：①中键/拆除的 Visibility 射线命中 buildable ⇒ 复制有效；
            // ②矿机放置射线瞄网格**顶部**时先命中探针薄盘（SEPBuildNodeProbe 在网格顶面、
            // 比盒顶高）⇒ 落点由 GetPlacementLocation 决定 ⇒ 不会停地基/悬空；
            // ③QueryOnly 不产生物理 ⇒ 不挡玩家/载具。
            SEPMakeTraceOnly(SEPCollision);
        }
    }

    if (SEPNodeProbe && SEPNodeProbe->IsValidLowLevelFast())
    {
        // 拆除态把探针关掉：否则射线有机会打中真节点（它不是 buildable ⇒ 拆不掉，
        // 玩家看到的就是瞄着节点按拆除没反应）。
        if (bDismantle)
        {
            SEPNodeProbe->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        }
        else
        {
            // 采矿态：探针给矿机一个**实体落点**（QueryAndPhysics，挡物理/世界、只放过 Pawn/Camera）。
            // 便携/机器矿机放置后稳稳停在节点顶部，不再穿过节点掉到地基（见 SEPMakeNodeFloor）。
            SEPMakeNodeFloor(SEPNodeProbe);
        }
    }
    // Snap 球（手挖 use 命中面，挂在**节点 actor** 上）同探针一起开关：
    // 拆除态关掉防残留交互，采矿态恢复 QueryOnly + Interact=Overlap。
    // （Snap 在 SEPEnsureNodeInteractBox 里 find-or-create，这里只做开关。）
    if (SEPUnderlyingNode && SEPUnderlyingNode->IsValidLowLevelFast())
    {
        USphereComponent* Snap = SEPUnderlyingNode->FindComponentByClass<USphereComponent>();
        if (Snap && Snap->IsValidLowLevelFast())
        {
            if (bDismantle)
            {
                Snap->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            }
            else
            {
                // 采矿态恢复 = PEP 同款（OverlapAllDynamic：全通道 Overlap + QueryOnly，
                // enabled 最后设防覆盖，见 SEPEnsureNodeInteractBox 创建段注释）。
                Snap->SetCollisionProfileName(TEXT("OverlapAllDynamic"));
                Snap->SetCollisionObjectType(ECC_GameTraceChannel3);
                Snap->SetCollisionResponseToChannel(ECC_GameTraceChannel13, ECR_Overlap);
                Snap->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
                Snap->RecreatePhysicsState();
            }
        }
    }

    // 铀/铝土拆不掉实锤修复：自建节点的 SEPCollision（物理实体盒）和
    // SEPInteractBox（Visibility 盒）挂在**节点 actor** 上，拆除态如果不关，拆除射线
    // 从上方打下去先命中它们（节点不是 buildable ⇒ 拆不掉）。⇒ 拆除态全关、
    // 采矿态恢复（SEPCollision 恢复物理实体、SEPInteractBox 恢复 QueryOnly Visibility）。
    if (SEPUnderlyingNode && SEPUnderlyingNode->IsValidLowLevelFast())
    {
        TArray<UPrimitiveComponent*> NodePrims;
        SEPUnderlyingNode->GetComponents<UPrimitiveComponent>(NodePrims);
        for (UPrimitiveComponent* NC : NodePrims)
        {
            if (!NC)
            {
                continue;
            }
            const FName NCName = NC->GetFName();
            const bool bIsNodeCollision =
                NCName.ToString().Contains(TEXT("Collision")) ||
                NCName.ToString().Contains(TEXT("Interact"));
            if (!bIsNodeCollision)
            {
                continue;
            }
            if (bDismantle)
            {
                NC->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            }
            else if (NCName.ToString().Contains(TEXT("Interact")))
            {
                SEPMakeInteractBox(NC);
            }
            else
            {
                SEPMakeNodeSolidBox(NC);
            }
        }
    }

    if (bChanged)
    {
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' collision mode -> %s (buildable box %s, probe %s)"),
            *SEPNodeResourceKey.ToString(),
            bDismantle ? TEXT("DISMANTLE") : TEXT("BUILD"),
            *SEPColliderDismantleExtent.ToCompactString(),
            bDismantle ? TEXT("off") : TEXT("on"));
    }
}

// --------------------------------------------------------------------------- //
// 拆除高亮（ ：拆除颜色做好，不然我没法分辨）
// （FactoryGame 一手源码）：
// 原版 AFGBuildable::TogglePendingDismantleMaterial()（Private/Buildables/FGBuildable.cpp:2236）
// **不换任何材质**，唯一动作是 UFGOutlineComponent::ShowOutline(actor, EOutlineColor::OC_DISMANTLE)。
// OC_DISMANTLE = 8（橙红）；而 stencil 6 是 OC_INVALIDHOLOGRAM（无效全息图，浅红半透明）——
// 之前我们拿 stencil 6 + 全息图 invalid 材质去染，正是看到的浅红透明。
// --------------------------------------------------------------------------- //
void AFGSEPNodeBuildable::StartIsLookedAtForDismantle_Implementation(AFGCharacterPlayer* byCharacter)
{
    // ：SDK 里 AFGBuildable 父链没有这两个虚函数的基类实现
    // （抽干版空桩）⇒ Super:: 调用编译错 C2039（解析到 AActor）。直接调自己的高亮逻辑。
    SEPApplyDismantleHighlight(byCharacter, true);
}

void AFGSEPNodeBuildable::StopIsLookedAtForDismantle_Implementation(AFGCharacterPlayer* byCharacter)
{
    SEPApplyDismantleHighlight(byCharacter, false);
}

void AFGSEPNodeBuildable::SEPApplyDismantleHighlight(AFGCharacterPlayer* ByCharacter, bool bHighlight)
{
    // 兜底取玩家：与 TogglePendingDismantleMaterial 的做法一致（有些路径拿不到 character）。
    AFGCharacterPlayer* Char = ByCharacter;
    if (!Char)
    {
        if (APlayerController* PC = UGameplayStatics::GetPlayerController(GetWorld(), 0))
        {
            Char = Cast<AFGCharacterPlayer>(PC->GetPawn());
        }
    }

    UFGOutlineComponent* Outline = Char ? Char->GetOutline() : nullptr;
    if (!Outline)
    {
        // 再兜一层：直接从世界取（服务端 / 非本地 pawn 时 pawn 上可能没有）
        Outline = UFGOutlineComponent::Get(GetWorld());
    }

    const bool bHasUnderlying = SEPUnderlyingNode && IsValid(SEPUnderlyingNode);

    // 三次（：拆除时没有原版的高亮）：
    // 已经证明原版 outline 代理给我们的网格建了 **0 个**：
    // `dismantle outline on for 'Biomass' (... proxies self=0/under=0)`
    // ⇒ `UFGOutlineComponent::ShowOutline` 对我们这种运行时 NewObject 出来的网格组件
    // 压根不生成代理，再怎么调都不会有形。
    //
    // 原版高亮的真正机制（一手核实）：描边代理/全息网格**写 custom depth + stencil**，
    // 屏幕上的颜色由后处理 `PPI_OutlineHologram` 按 stencil 去查
    // （EOutlineColor：OC_HOLOGRAM=5 / OC_INVALIDHOLOGRAM=6 / OC_DISMANTLE=8，见 FGBlueprintFunctionLibrary.h:98）。
    // SEPEnvironment 已经把 PPI_OutlineHologram 挂到世界 PPV 上、并且设了 r.CustomDepth=3，
    // 所以这里**直接给自己的网格写 stencil** 就能拿到和原版一模一样的高亮，不依赖代理。
    //
    // 顺序很关键：这段必须在outline 组件取不到就 return**之前**执行 ——
    // stencil 这条路根本不需要 UFGOutlineComponent，别被它的判空连坐。
    const uint8 DismantleStencil = static_cast<uint8>(EOutlineColor::OC_DISMANTLE);   // = 8，橙红

    if (SEPPreviewMesh)
    {
        SEPPreviewMesh->SetRenderCustomDepth(bHighlight);
        SEPPreviewMesh->SetCustomDepthStencilValue(bHighlight ? DismantleStencil : 0);
    }

    if (!Outline)
    {
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] dismantle stencil %s for '%s' (stencil=%d) — no outline component, "
                 "skipping ShowOutline (char=%s)"),
            bHighlight ? TEXT("on") : TEXT("off"), *SEPNodeResourceKey.ToString(),
            bHighlight ? (int32)DismantleStencil : 0, Char ? TEXT("ok") : TEXT("null"));
        return;
    }

    if (bHighlight)
    {
        Outline->ShowOutline(this, EOutlineColor::OC_DISMANTLE);
        // 背后那个原版真节点是**另一个 actor**，outline 不会顺着建造物带过去，单独描
        // （它的网格被我们隐藏了，所以通常看不到；留着不影响）
        if (bHasUnderlying)
        {
            Outline->ShowOutline(SEPUnderlyingNode.Get(), EOutlineColor::OC_DISMANTLE);
        }
    }
    else
    {
        Outline->HideOutline(this);
        if (bHasUnderlying)
        {
            Outline->HideOutline(SEPUnderlyingNode.Get());
        }
    }

    // 诊断：outline 系统是靠给 mesh 建 proxy 组件着色的（FActorOutlineState::OutlineProxies）。
    // proxy=0 说明它没认出我们的网格 —— 这条正是本回合改成直接写 stencil的依据。
    auto CountProxies = [Outline](AActor* A) -> int32
    {
        if (!A)
        {
            return -1;
        }
        const FActorOutlineState* St = Outline->GetImmutableOutlineStateForActor(A);
        return St ? (St->OutlineProxies.Num() + St->InstancedOutlineProxies.Num()) : -1;
    };

    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] dismantle highlight %s for '%s' (stencil=%d customDepth=%d, "
             "outline proxies self=%d/under=%d, underlying=%s)"),
        bHighlight ? TEXT("on") : TEXT("off"),
        *SEPNodeResourceKey.ToString(),
        bHighlight ? (int32)DismantleStencil : 0,
        bHighlight ? 1 : 0,
        CountProxies(this),
        CountProxies(SEPUnderlyingNode.Get()),
        bHasUnderlying ? TEXT("yes") : TEXT("no"));
}

void AFGSEPNodeBuildable::SEPSetDefaultPreviewMesh()
{
    if (!SEPPreviewMesh || SEPPreviewMesh->GetStaticMesh())
    {
        return;
    }

    FSEPNodeVisual Visual;
    if (!SEPFindNodeVisual(FName(TEXT("Iron")), Visual))
    {
        return;
    }

    SEPPreviewMesh->SetStaticMesh(Visual.Mesh);
    // 这里**故意不设材质覆盖**（不调 SetMaterial）。
    // 本函数是在**类 CDO** 上跑的，给 CDO 的组件填 OverrideMaterials 会在退出游戏 GC 时炸。
    // 网格用自带材质即可；实际外观由 BeginPlay 里的 SEPApplyPreviewMesh 负责。
    SEPPreviewMesh->SetRelativeLocation(Visual.Offset);

    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] default preview mesh set from %s"), GSEPDefaultNodeData);
}

void AFGSEPNodeBuildable::SEPApplyPreviewMesh(FName ResourceKey)
{
    if (!SEPPreviewMesh)
    {
        return;
    }

    FSEPNodeVisual Visual;
    if (!SEPFindNodeVisual(ResourceKey, Visual))
    {
        UE_LOG(LogSEPNodeBuildable, Error,
            TEXT("[SEPNodeBuild] '%s' has no node mesh -> keeping default look"), *ResourceKey.ToString());
        SEPUpdateCollision();
        return;
    }

    SEPPreviewMesh->SetStaticMesh(Visual.Mesh);
    for (int32 i = 0; i < Visual.Materials.Num(); ++i)
    {
        if (Visual.Materials[i])
        {
            SEPPreviewMesh->SetMaterial(i, Visual.Materials[i]);
        }
    }
    const FVector AlignedOffset = Visual.Offset;
    SEPPreviewMesh->SetRelativeScale3D(Visual.Scale3D());
    SEPPreviewMesh->SetRelativeLocation(AlignedOffset);
    SEPPreviewMesh->SetVisibility(true, /*bPropagateToChildren*/ true);
    // 修正（纠正）：原版资源节点是有碰撞的，玩家踩在节点上走也有颠簸感，
    // 不是直接穿透。⇒ 可见网格（土丘）既挡 **Pawn** 也挡 **Vehicle**：
    // · 载具碾过节点 ⇒ 翻小土丘的颠簸感（跌宕起伏），且能开过去；
    // · 玩家踩在节点上走 ⇒ 同样有起伏脚感，不会像穿透一样毫无踩踏感。
    // 矿机落点 / 其他机器不可建造仍由探针(SEPMakeNodeFloor)负责（挡物理/世界），这里不掺和；
    // 探针对 Pawn/Vehicle 是 Ignore，所以玩家/载具不会被探针的方盒边缘卡成空气墙，
    // 真正的踏面碰撞交给这层圆滑的土丘网格。
    // （原版建筑能放在节点上）：矿石堆网格补上
    // WorldStatic/WorldDynamic Block ⇒ 其他建筑放置检测（扫世界通道）命中矿石堆的
    // **不规则形状**，和原版节点一样不能随意叠放。Visibility 保持 Ignore：
    // 矿机/手挖/拆除射线穿过网格命中探针/SEPCollision（认节点），不回归装饰。
    SEPPreviewMesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    SEPPreviewMesh->SetCollisionProfileName(TEXT("Custom"));
    SEPPreviewMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
    SEPPreviewMesh->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
    SEPPreviewMesh->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Block);
    SEPPreviewMesh->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
    SEPPreviewMesh->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Block);

    SEPUpdateCollision();

    // 诊断（原版建筑能放节点上）：打印矿石网格是否自带碰撞几何。
    // 有 BodySetup = 网格带 simple collision ⇒ World* Block 后建筑放置检测命中不规则形状；
    // 无 = 碰撞全依赖 SEPCollision 规则盒。
    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] '%s' mesh collision: bodySetup=%s"),
        *ResourceKey.ToString(),
        (Visual.Mesh && Visual.Mesh->GetBodySetup()) ? *Visual.Mesh->GetBodySetup()->GetName() : TEXT("NONE"));

    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] visual '%s' <- %s mesh=%s materials=%d offset=%s naniteAsset=%d (component disabled)"),
        *ResourceKey.ToString(), *Visual.Source, *Visual.Mesh->GetName(),
        Visual.Materials.Num(), *AlignedOffset.ToCompactString(),
        Visual.Mesh->HasValidNaniteData() ? 1 : 0);
}

// --------------------------------------------------------------------------- //
// 全息网格贴地 + 实体节点与全息重合
// 口径：先修全息节点坐标位置，然后全息位置放置的就是实体
// 节点生成的位置。所以这里做两件互为一体的事：
// ① 全息（`SEPPreviewMesh`，也就是玩家看到的那块岩石）最低点压到下方地面；
// ② 底层实体节点的可视网格挪到和全息完全重合的位置。
// 为什么必须延迟 + 重试：`BeginPlay` 那一刻静态网格资产/组件包围盒、以及附近
// 地基建筑都还没稳定（以前的就是 `boxMinZ=0` 空盒），所以从 1 秒起每秒
// 重试，最多 20 次，直到实体网格拿到真实包围盒。
// --------------------------------------------------------------------------- //
void AFGSEPNodeBuildable::SEPStartAlign()
{
    if (!GetWorld())
    {
        return;
    }
    SEPAlignTries = 0;
    GetWorldTimerManager().ClearTimer(SEPAlignTimer);
    // 重考：放置即先对齐一次（不等 1s 定时器），避免第一秒看到浮空。
    SEPAlignHologramAndNode();
    GetWorldTimerManager().SetTimer(
        SEPAlignTimer, this, &AFGSEPNodeBuildable::SEPAlignHologramAndNode,
        1.0f, /*bLoop*/ true);
    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] '%s' scheduled hologram/node alignment (1s, retry up to 20)"),
        *SEPNodeResourceKey.ToString());
}

void AFGSEPNodeBuildable::SEPAlignHologramAndNode()
{
    ++SEPAlignTries;

    // 修复（探针诊断 hit=0/命中地基）：探针在节点刚 spawn 时创建，
    // 物理状态可能未就绪（节点蓝图 BeginPlay 未跑）⇒ 强制重建物理 + 刷新变换。
    // 放在对齐循环（1s 定时器）里：此时节点已完全初始化。
    if (SEPNodeProbe && SEPNodeProbe->IsValidLowLevelFast())
    {
        if (!SEPNodeProbe->IsRegistered())
        {
            SEPNodeProbe->RegisterComponent();
        }
        SEPNodeProbe->RecreatePhysicsState();
        SEPNodeProbe->UpdateComponentToWorld(EUpdateTransformFlags::None, ETeleportType::TeleportPhysics);
    }
    if (SEPUnderlyingNode && IsValid(SEPUnderlyingNode))
    {
        // 原版节点 mBoxComponent（交互盒）同样强制就绪。
        TArray<UBoxComponent*> Boxes;
        SEPUnderlyingNode->GetComponents<UBoxComponent>(Boxes);
        for (UBoxComponent* B : Boxes)
        {
            if (B && B->IsValidLowLevelFast() && !B->IsRegistered())
            {
                B->RegisterComponent();
                B->RecreatePhysicsState();
            }
        }
    }

    float GroundZ = GetActorLocation().Z;
    SEPAlignHologramToGround(GroundZ);

    // 全息贴地后 `SEPUpdateCollision()` 已把既有值重算：SEPMeshBottomZ = 网格最低点相对 actor。
    const float HologramBottomZ = GetActorLocation().Z + SEPMeshBottomZ;
    // ：参数从全息底面改成真实地面 Z——底层节点的原点要落在**地面**上
    // （探针 = 矿机落点跟着下来），不是落在被下沉过的岩石底面上。
    const bool bSettled = SEPAlignUnderlyingNodeToHologram(GroundZ);

    if (bSettled || SEPAlignTries >= 20)
    {
        GetWorldTimerManager().ClearTimer(SEPAlignTimer);
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' align done after %d try(ies): groundZ=%.0f "
                 "hologramBottomZ=%.0f underlyingSettled=%d"),
            *SEPNodeResourceKey.ToString(), SEPAlignTries, GroundZ, HologramBottomZ,
            bSettled ? 1 : 0);
    }
}

// --------------------------------------------------------------------------- //
// ：向下射线找脚下真实承接面——贴地的唯一可信基准
// --------------------------------------------------------------------------- //
bool AFGSEPNodeBuildable::SEPTraceGroundZ(const FVector& From, float& OutGroundZ) const
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return false;
    }

    // 从 actor 上方 200 打到下方 6000：既能打到脚下平台，也不会被 actor 自己挡住，
    // 更不会像上方 500那样可能翻到天花板/屋顶上把屋顶当成地面。
    // 轻量化（合并）地基命中的是 AAbstractInstanceManager，但 `ImpactPoint.Z` 仍是真实顶面 Z。
    FCollisionQueryParams Params(FName(TEXT("SEPNodeGround")), /*bTraceComplex*/ true);
    Params.AddIgnoredActor(this);
    if (SEPUnderlyingNode && IsValid(SEPUnderlyingNode))
    {
        // 节点上的探针是可见性碰撞体，别让它把自己当地面。
        Params.AddIgnoredActor(SEPUnderlyingNode);
    }
    // 修读档后铁/铜节点悬空：
    // `AddIgnoredActor(this)` 只忽略 actor 本体，**不忽略子组件**。
    // SEPPreviewMesh 是 this 的子组件，且带 QueryAndPhysics + Block Visibility 碰撞
    // （玩家踏面）。读档/便携矿机放置后网格已被对齐逻辑挪过（relZ 负了几十），
    // 射线从 actor+200 往下打，第一个命中的就是**自己的网格顶面**
    // ⇒ GroundZ 被锁在网格顶面 ⇒ 每帧对齐都往上顶 ⇒ 铁/铜（大网格）看起来永远悬空。
    // 石灰石/生物质是矮网格，自锁高度低不明显；铁/铜高，悬空一眼可见。
    if (SEPPreviewMesh)
    {
        Params.AddIgnoredComponent(static_cast<UPrimitiveComponent*>(SEPPreviewMesh));
    }
    // 探针是可见性碰撞体，同样不能当自己的地面（AddIgnoredActor(SEPUnderlyingNode)
    // 只忽略了节点 actor 本体，SEPNodeProbe 是挂在节点上的独立组件）。
    if (SEPNodeProbe && SEPNodeProbe->IsValidLowLevelFast())
    {
        Params.AddIgnoredComponent(static_cast<UPrimitiveComponent*>(SEPNodeProbe));
    }

    TArray<FHitResult> Hits;
    World->LineTraceMultiByChannel(
        Hits, From + FVector(0.f, 0.f, 200.f), From - FVector(0.f, 0.f, 6000.f),
        ECC_Visibility, Params);

    // 重考：LineTraceMulti 的 Hits 已按距离升序排列，
    // 第一个通过 skip 的 hit 就是脚下最近的可信承接面（平台顶面 / 地形 / 海图底板）。
    // 不再取最高 hit——那会取到半空的 SEP 节点岩石(≈450)或乱跳的合并地基实例，
    // 导致 GroundZ 自我锁死浮空。
    for (const FHitResult& H : Hits)
    {
        AActor* HitActor = H.GetActor();
        if (!HitActor)
        {
            continue;
        }
        // 跳过一切不是地面的东西：资源节点 / 它的岩石 / 其它 SEP 节点建造物
        if (HitActor->IsA(AFGResourceNodeBase::StaticClass()) ||
            HitActor->IsA(AFGNodeMeshActor::StaticClass()) ||
            HitActor->IsA(AFGSEPNodeBuildable::StaticClass()))
        {
            continue;
        }
        // 关键补漏（z 坐标不对）：**矿机/其它建筑不是地面**。
        // 以前只跳过节点/岩石，矿机压在节点上时，向下射线第一个命中的是**矿机底座顶面**
        // （比平台高 60~100uu），GroundZ 被抬到机器底座上 ⇒ 菌丝体薄层飘在半空、怎么也贴不到台面。
        // 只放行真地基（AFGBuildableFoundation）。SEP 海图的平台是轻量化合并地基，
        // 命中的是 AAbstractInstanceManager（不是 AFGBuildable），所以不会被这条误跳过。
        if (HitActor->IsA(AFGBuildable::StaticClass()) &&
            !HitActor->IsA(AFGBuildableFoundation::StaticClass()))
        {
            continue;
        }
        // 修放置便携矿机后节点悬空：
        // 便携矿机（AFGPortableMiner，AActor）放在节点上时，向下射线第一个命中的是
        // 它的胶囊/网格 ⇒ GroundZ 被抬到便携矿机底部 ⇒ 节点被往上顶 ⇒ 悬空。
        // 便携矿机不是地面，必须跳过。
        if (HitActor->IsA(AFGPortableMiner::StaticClass()))
        {
            continue;
        }
        // ★★读档后节点沉海修复（2026-11-20）：
        // 读档瞬间轻量化合并地基（AAbstractInstanceManager）还没加载完，向下 6000uu
        // 的射线**穿透平台**命中海底/海面（SEP 海图海面 Z=100000，海底约 Z=50）⇒
        // GroundZ 被错记成 Z=50，`SEPLastGroundZ` 被污染，后续对齐把节点往海面拉
        // （日志铁证：`groundZ=50 ... delta=99998`，节点在 100050 却算出地面 50）。
        // ⇒ 命中点若比射线起点低太多（> 1500uu，远超任何平台/地基厚度），
        // 视为穿透误命中，跳过继续找；全部穿透则返回 false（调用方保留原位置）。
        const float HitZ = static_cast<float>(H.ImpactPoint.Z);
        if (From.Z - HitZ > 1500.f)
        {
            continue;
        }
        // 第一个通过的就是最近地面表面
        OutGroundZ = HitZ;
        SEPLogGroundDiag(FName(TEXT("trace-surface")), From, OutGroundZ, Hits);
        return true;
    }
    return false;
}

void AFGSEPNodeBuildable::SEPLogGroundDiag(FName Src, const FVector& From, float GroundZ, const TArray<FHitResult>& Hits) const
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return;
    }
    const double Now = World->GetTimeSeconds();
    if (Now - SEPGroundDiagTime < 1.0)
    {
        return;   // 1 秒内只打一次（对齐定时器每秒一次、还有读档批量跑）
    }
    SEPGroundDiagTime = Now;

    // 玩家脚下真实地面：引擎判定的站立面，用来核对actor 到底在不在平台上。
    float PawnFloorZ = 0.f;
    FString PawnFloorSrc = TEXT("none");
    if (APlayerController* PC = World->GetFirstPlayerController())
    {
        if (ACharacter* Character = Cast<ACharacter>(PC->GetPawn()))
        {
            if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
            {
                PawnFloorZ = static_cast<float>(Move->CurrentFloor.HitResult.ImpactPoint.Z);
                const AActor* FloorActor = Move->CurrentFloor.HitResult.GetActor();
                PawnFloorSrc = FloorActor ? FloorActor->GetClass()->GetName() : TEXT("?");
            }
        }
    }
    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] diag '%s' fromXY=(%.0f,%.0f) fromZ=%.1f start=%.1f end=%.1f ground=%.1f(%s) pawnFloor=%.1f(%s) hits=%d"),
        *SEPNodeResourceKey.ToString(), From.X, From.Y, From.Z, From.Z + 200.f, From.Z - 6000.f,
        GroundZ, *Src.ToString(), PawnFloorZ, *PawnFloorSrc, Hits.Num());
    for (int32 Index = 0; Index < FMath::Min(Hits.Num(), 12); ++Index)
    {
        const FHitResult& H = Hits[Index];
        const AActor* HitActor = H.GetActor();
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild]   hit[%d] Z=%.1f dist=%.1f actor=%s class=%s"),
            Index, static_cast<float>(H.ImpactPoint.Z),
            (From.Z + 200.f) - static_cast<float>(H.ImpactPoint.Z),
            HitActor ? *HitActor->GetName() : TEXT("null"),
            HitActor ? *HitActor->GetClass()->GetName() : TEXT("null"));
    }
}

void AFGSEPNodeBuildable::SEPAlignHologramToGround(float& OutGroundZ)
{
    UWorld* World = GetWorld();
    if (!World || !SEPPreviewMesh || !SEPPreviewMesh->GetStaticMesh())
    {
        return;
    }
    const FVector ActorLoc = GetActorLocation();

    // ① 地面 = **脚下那块地基/平台**的顶面。
    // 关键修正（全部浮在半空中你又改反了）：
    // 以前这里扫所有 AFGBuildable —— 别的 SEP 资源节点 / 机器也是 AFGBuildable，
    // 顶面在 ~130~200uu，结果被当成地面把网格**抬高**（ ground=133(FGSEPNodeBuildable)）。
    // 现在只认真地基（AFGBuildableFoundation），并允许低于 actor的地基（actor 被建造枪抬高时也要落回平台）。
    // 重考：默认用上次成功落到的地面 Z兜底，绝不用半空 actorZ
    // （actorZ 兜底会让 GroundZ 自我锁死到 450 而永久浮空）。
    float GroundZ = SEPLastGroundZ;
    FString GroundSrc = TEXT("lastGround");

    // ★★读档后节点沉海修复（2026-11-20）：
    // SEP 海图高度体系（SEPEnvironment.h 一手）：海面=100000、海床顶面=80000、
    // 平台顶面≈100050。**海床顶面（80000）以下不存在任何可信地面**——
    // 射线打到 <80000 的唯一可能 = 读档瞬间平台（AAbstractInstanceManager 合并地基）
    // 还没加载完，射线穿透打到海底/虚空（日志铁证 groundZ=50）。
    // ⇒ 低于 80000 的 GroundZ 一律判无效：SEPLastGroundZ 不能记这种脏值，
    // 本轮也绝不能拿它把节点拉向海面。
    constexpr float GSEPMinTrustedGroundZ = 80000.f;
    if (GroundZ < GSEPMinTrustedGroundZ)
    {
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' stale groundZ=%.0f below sea-bed top (80000) -> reset to actor Z %.0f"),
            *SEPNodeResourceKey.ToString(), GroundZ, GetActorLocation().Z);
        GroundZ = GetActorLocation().Z;   // 保持原位，宁可不贴地也不沉海
        SEPLastGroundZ = GroundZ;
        GroundSrc = TEXT("reset-keepPosition");
    }

    // 第三版（依旧悬空）：**向下打射线**取真实承接面。
    // 实证 `ground=450(actorZ)` / `ground=597(actorZ)` —— 地基扫描一块都没扫到，
    // 全部回退成 actor 自己的 Z，网格就贴着半空的 actor，永远悬空。
    // 射线是建造枪自己用的判据，且能命中轻量化地基（AAbstractInstanceManager），不会漏。
    float TracedGroundZ = 0.f;
    bool bTraced = SEPTraceGroundZ(ActorLoc, TracedGroundZ);

    float BestUnder = -FLT_MAX;   // actor XY 落在它 footprint 内的最高地基顶面
    float BestNear  = -FLT_MAX;   // 附近（中心距 ≤1200）的最高地基顶面
    bool  bUnder = false;
    bool  bNear  = false;
    for (TActorIterator<AFGBuildable> It(World); It; ++It)
    {
        AFGBuildable* Other = *It;
        if (!IsValid(Other) || Other == this)
        {
            continue;
        }
        if (!Other->IsA(AFGBuildableFoundation::StaticClass()))
        {
            continue;   // 只认地基/平台；排除资源节点、机器等，免得把它们顶面当地面抬上去
        }
        const FBox OtherBox = Other->GetComponentsBoundingBox(/*bNonColliding*/ false);
        if (!OtherBox.IsValid)
        {
            continue;
        }
        if (OtherBox.Max.Z > ActorLoc.Z + 100.f)
        {
            continue;   // 头顶以上的不算地面
        }
        const bool bUnderXY =
            (ActorLoc.X >= OtherBox.Min.X && ActorLoc.X <= OtherBox.Max.X &&
             ActorLoc.Y >= OtherBox.Min.Y && ActorLoc.Y <= OtherBox.Max.Y);
        if (bUnderXY)
        {
            if (OtherBox.Max.Z > BestUnder)
            {
                BestUnder = OtherBox.Max.Z;
                bUnder = true;
            }
        }
        else if (FVector::DistSquared2D(Other->GetActorLocation(), ActorLoc) <= 1200.f * 1200.f)
        {
            if (OtherBox.Max.Z > BestNear)
            {
                BestNear = OtherBox.Max.Z;
                bNear = true;
            }
        }
    }
    if (bUnder)
    {
        GroundZ = BestUnder;
        GroundSrc = TEXT("foundationUnderXY");
    }
    else if (bNear)
    {
        GroundZ = BestNear;
        GroundSrc = TEXT("foundationNear");
    }
    // 验证结论（实锤 02:29）：SEP 海图平台是**轻量化/合并地基**，
    // `TActorIterator<AFGBuildable>` 扫不到（命中只是 AAbstractInstanceManager），
    // 地基扫描永远一无所获 → 若地基优先则节点永远贴半空 actor（回归悬空）。
    // ⇒ 射线（SEPTraceGroundZ）才是唯一可信基准，必须**优先**；地基扫描只作兜底。
    if (bTraced)
    {
        GroundZ = TracedGroundZ;
        GroundSrc = TEXT("trace");
    }
    else if (bUnder)
    {
        GroundZ = BestUnder;
        GroundSrc = TEXT("foundationUnderXY");
    }
    else if (bNear)
    {
        GroundZ = BestNear;
        GroundSrc = TEXT("foundationNear");
    }
    // 重考：记住本次成功落到过的地面，下次射线/地基都失效时仍可用它兜底。
    SEPLastGroundZ = GroundZ;
    OutGroundZ = GroundZ;

    // ③ 本轮关键：**连 actor 本体一起落到地面**（以前只挪网格，从来没挪 actor）。
    // 实证：`placed transform actorLoc=Z=450`，而脚下平台顶面 `ground=50` —— 建造枪按
    // clearance 把 actor 抬高了 400uu。只把网格相对 Z 减 400 会让看得见的岩石落地，
    // 但底层实体节点（矿机落点、探针）还在 450 —— 机器照样浮空，而且射线每次都打到
    // 半空那块岩石 ⇒ `ground=450` 自我锁死。所以先搬 actor，再微调网格。
    // 偏差 >50uu 才动（避免每帧抖动）。
    // ★★读档后节点沉海修复（2026-11-20）：若本次射线失败（穿透/平台未加载）且
    // SEPLastGroundZ 是脏值（如读档瞬间的海底 Z=50），绝不能拿它当"地面"把节点拉下去。
    // ⇒ 当 (SEPLastGroundZ - actorZ) 的绝对值超过 3000 时，丢弃脏值，保持 actor 原位。
    {
        const float DirtyGuard = SEPLastGroundZ - GetActorLocation().Z;
        if (FMath::Abs(DirtyGuard) > 3000.f)
        {
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] '%s' stale SEPLastGroundZ=%.0f vs actorZ=%.0f -> DISCARDED (keep position)"),
                *SEPNodeResourceKey.ToString(), SEPLastGroundZ, GetActorLocation().Z);
            SEPLastGroundZ = GetActorLocation().Z;   // 重置为原位，绝不用海底脏值
        }
    }
    const float ActorDelta = GroundZ - GetActorLocation().Z;
    // 重考：阈值从 50 放宽到 20，避免小偏差漏搬导致轻微浮空。
    if (FMath::Abs(ActorDelta) > 20.f && FMath::Abs(ActorDelta) < 3000.f)
    {
        const float OldActorZ = GetActorLocation().Z;
        AddActorWorldOffset(FVector(0.f, 0.f, ActorDelta), /*bSweep*/ false);

        // 底层实体节点不是本 actor 的子物体 ⇒ 单独跟着搬（矿机是按它的探针定位的）。
        if (SEPUnderlyingNode && IsValid(SEPUnderlyingNode))
        {
            SEPUnderlyingNode->AddActorWorldOffset(FVector(0.f, 0.f, ActorDelta), /*bSweep*/ false);
            // 岩石若在独立 `AFGNodeMeshActor` 上且**没有**挂到节点，也得同步搬（挂了会自动跟）。
            if (AActor* RockActor = SEPFindNodeMeshActor(SEPUnderlyingNode))
            {
                if (RockActor->GetAttachParentActor() != SEPUnderlyingNode.Get())
                {
                    RockActor->AddActorWorldOffset(FVector(0.f, 0.f, ActorDelta), /*bSweep*/ false);
                }
            }
        }

        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' actor dropped onto ground: Z %.0f -> %.0f (shift %.0f) ground=%.0f(%s)"),
            *SEPNodeResourceKey.ToString(), OldActorZ, GetActorLocation().Z, ActorDelta, GroundZ, *GroundSrc);
    }

    // ② 全息网格最低点（世界）→ 差多少补多少，使最低点**正好坐在地面** GroundZ：
    // 重考（节点中心比平台高 30~50uu）：原先 `GroundZ - 12` 让底面
    // 陷进地基 12uu，再加上矿石岩锥本身高、ZScale=1.0 立着，节点整体像悬在半空的柱子。
    // PEPmod 的节点是底部平铺坐地、矮、同水平高度。改成底面正好在 GroundZ（不陷不悬），
    // 配合 SEPNodeVisuals 把矿石 ZScale 压到 0.55，中心降到约 20uu，整棵节点坐实到平台上。
    const float TargetZ = GroundZ;
    // 晚（节点底部坐标要完整贴合在地基平台上）：
    // 贴地基准 = 模型最低点 + 底部突出尖的抬高量 ⇒ 对齐的是**石板主体底面**，
    // 石板底面完整平贴平台顶面，那截尖沉进平台被遮住（不再把石板顶在半空）。
    const float GroundRaise = SEPNodeContactRaise(SEPMeshBottomZ, SEPMeshTopZ, SEPNodeResourceKey);
    const float GroundContactZ = SEPMeshBottomZ + GroundRaise;
    // 注意用搬过之后的 actor 位置（上面可能刚把 actor 落到地面）。
    const float HologramBottomZ = GetActorLocation().Z + GroundContactZ;
    const float Delta = HologramBottomZ - TargetZ;
    if (FMath::Abs(Delta) > 1.f && FMath::Abs(Delta) < 2000.f)
    {
        const FVector Rel = SEPPreviewMesh->GetRelativeLocation();
        SEPPreviewMesh->SetRelativeLocation(FVector(Rel.X, Rel.Y, Rel.Z - Delta));
        SEPUpdateCollision();   // 重算 SEPMeshBottomZ / TopZ / 碰撞盒
        // 诊断：打印最终 mesh 顶面/底面世界 Z，定位整棵埋进平台看不见的矿种
        // （如煤/硫）。belowPlatform=YES 即整棵在平台面以下 → 看不见；NO 即至少顶露在台面上。
        {
            const float FinalTopZ    = TargetZ + (SEPMeshTopZ - SEPMeshBottomZ) - GroundRaise;
            const float FinalBottomZ = TargetZ - GroundRaise;
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] '%s' final mesh world Z: bottom=%.0f top=%.0f ground=%.0f belowPlatform=%s raise=%.0f"),
                *SEPNodeResourceKey.ToString(), FinalBottomZ, FinalTopZ, TargetZ,
                (FinalTopZ < TargetZ) ? TEXT("YES") : TEXT("no"), GroundRaise);
        }
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' hologram grounded: bottom %.0f -> %.0f (shift %.0f) ground=%.0f target=%.0f raise=%.0f(%s)"),
            *SEPNodeResourceKey.ToString(), HologramBottomZ, TargetZ, Delta, GroundZ, TargetZ, GroundRaise, *GroundSrc);
    }
    else
    {
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' hologram on ground already: bottom=%.0f ground=%.0f(%s) delta=%.0f raise=%.0f"),
            *SEPNodeResourceKey.ToString(), HologramBottomZ, GroundZ, *GroundSrc, Delta, GroundRaise);
    }
}

AActor* AFGSEPNodeBuildable::SEPFindNodeMeshActor(const AFGResourceNodeBase* Node) const
{
    if (!Node)
    {
        return nullptr;
    }
    UWorld* World = GetWorld();
    if (!World)
    {
        return nullptr;
    }
    const FVector NodeLoc = Node->GetActorLocation();

    // ③ 先看本节点**挂下的子 actor**：部分版本岩石是子 actor 而非独立顶层 actor，
    // 这时它一定就是本节点的岩石，直接认领（也避开了下面遍历找不到子 actor 的问题）。
    {
        TArray<AActor*> Attached;
        Node->GetAttachedActors(Attached);
        for (AActor* A : Attached)
        {
            if (Cast<AFGNodeMeshActor>(A))
            {
                return A;
            }
        }
    }

    // ① 正规链路：`AFGNodeMeshActor::mNodeActor` 是 public，直接指回本节点 ⇒ 立即命中。
    AActor* BestByRef = nullptr;
    // ② 兜底：XY 就近认领（不再强求 mNodeActor 为空）。
    // SEP 程序化 spawn 的节点常常没给岩石设 mNodeActor（或设成了别的节点），
    // 导致旧逻辑两路都不中、返回 none、原版岩石永远不隐藏 → 看着像浮空。
    // 岩石就长在本节点坐标上，所以XY 最近的那块就是它的。半径收紧到 400uu 防误领隔壁节点。
    AActor* BestNearby = nullptr;
    float BestDistSq = 400.f * 400.f;
    for (TActorIterator<AFGNodeMeshActor> It(World); It; ++It)
    {
        AFGNodeMeshActor* Rock = *It;
        if (!IsValid(Rock) ||
            static_cast<const void*>(Rock) == static_cast<const void*>(Node))
        {
            continue;
        }
        if (Rock->mNodeActor.Get() == Node)
        {
            BestByRef = Rock;   // 正规链路命中，最后优先返回
            continue;
        }
        const float DistSq = static_cast<float>(
            FVector::DistSquared2D(Rock->GetActorLocation(), NodeLoc));
        if (DistSq < BestDistSq)
        {
            BestDistSq = DistSq;
            BestNearby = Rock;
        }
    }
    if (BestByRef)
    {
        return BestByRef;
    }
    if (!BestNearby)
    {
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' SEPFindNodeMeshActor: no rock within 400uu (nodeXY=%.0f,%.0f)"),
            *SEPNodeResourceKey.ToString(), NodeLoc.X, NodeLoc.Y);
    }
    return BestNearby;
}

bool AFGSEPNodeBuildable::SEPAlignUnderlyingNodeToHologram(float GroundZ)
{
    AFGResourceNodeBase* Node = SEPUnderlyingNode;
    if (!Node || !IsValid(Node))
    {
        return true;   // 没有实体节点，没有可对齐的东西
    }

    // ① 找到那块**岩石**：优先正规链路（mNodeActor 反指），兜底按 XY 就近认领
    // （SEP 程序化 spawn 的节点可能没给岩石设 mNodeActor，或设成了别的节点）。
    // 也看本节点挂下的子 actor（部分版本岩石是子 actor）。
    AActor* RockActor = SEPFindNodeMeshActor(Node);
    bool bRockHidden = true;
    if (IsValid(RockActor) && RockActor != this)
    {
        // 双石堆修复（截图实证）：SEPPreviewMesh（buildable 视觉，
        // NoCollision、带拆除高亮）与原版 NodeMeshActor 岩石（mesh 被手动换成同一张
        // Resource_Stone_01）同时渲染 ⇒ 两堆石堆互相穿插。
        // ⇒ 回归 定稿口径：**可见岩石由 SEPPreviewMesh 负责，
        // 原版岩石一律 SetActorHiddenInGame(true)**。隐藏只关渲染、不关碰撞 ——
        // 手挖 use trace / mNodeActor 转发链照常命中（原版 ResourceMesh 碰撞保留）。
        RockActor->SetActorHiddenInGame(true);
        bRockHidden = true;
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' ALIGN rock found+HIDDEN: rock@%s node@%s (collision kept, visual=SEPPreviewMesh)"),
            *SEPNodeResourceKey.ToString(),
            *RockActor->GetActorLocation().ToCompactString(),
            *Node->GetActorLocation().ToCompactString());
    }
    else if (!RockActor && SEPAlignTries < 15)
    {
        // 岩石可能还没 spawn 出来（节点 BeginPlay 晚于本对齐定时器），下一轮再找。
        bRockHidden = false;
    }

    // ② 老系统的岩锥是直接挂在节点 actor 上的，一并压掉（探针是不可见碰撞体，保留）。
    {
        TArray<UPrimitiveComponent*> Prims;
        Node->GetComponents<UPrimitiveComponent>(Prims);
        for (UPrimitiveComponent* C : Prims)
        {
            if (!C)
            {
                continue;
            }
            // 定稿：**保留Box/Probe组件的碰撞** ——
            // · 原版节点的 `mBoxComponent`（±50 交互/放置盒）是**矿机/便携矿机
            // 放置射线认节点**的关键（实证：关掉后矿机/便携全放不上/停地基）；
            // · 探针（Probe）是给放置射线命中的（Visibility Block）。
            // 其余组件（岩石网格/贴花）一律 NoCollision（它们不是放置判定目标）。
            // ⚠️ mBoxComponent 只挡 Visibility（原版设计），不挡 Pawn ⇒ 无空气墙。
            // 手挖修复：自建节点 SEPCollision 同样保留（见 SEPSpawnUnderlyingNode 循环）。
            const FName CompName = C->GetFName();
            const bool bIsOwnNode = (Cast<AFGSEPResourceNodeActor>(Node) != nullptr);
            const bool bKeepCollision =
                CompName.ToString().Contains(TEXT("Box")) ||
                CompName.ToString().Contains(TEXT("Probe")) ||
                // ：SEPSnapSphere 是手挖 use 命中面（PEP 同款），绝不关碰撞——
                // 上一版就是被这个循环 NoCollision 掉的（DumpNodes 实证 enabled=0）。
                CompName.ToString().Contains(TEXT("Snap")) ||
                (bIsOwnNode && CompName.ToString().Contains(TEXT("Collision"))) ||
                (bIsOwnNode && CompName.ToString().Contains(TEXT("Interact")));
            if (!bKeepCollision)
            {
                C->SetVisibility(false, /*bPropagateToChildren*/ true);
                C->SetHiddenInGame(true);
                C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            }
            else if (bIsOwnNode && CompName.ToString().Contains(TEXT("Collision")))
            {
                // 自建节点的碰撞盒：**物理实体 + 挡世界/Visibility、不挡 Pawn**——
                // 让矿机/便携放置射线命中、原版建筑（电线杆等）放置检测被挡住。
                // ：**不隐藏**（SetHiddenInGame 会把组件标记为不参与
                // 部分物理查询，导致放置检测扫不到）。
                SEPMakeNodeSolidBox(C);
            }
            else if (bIsOwnNode && CompName.ToString().Contains(TEXT("Interact")))
            {
                // 手挖交互盒：QueryOnly + 只挡 Visibility，不隐藏（隐藏过滤交互 trace）。
                SEPMakeInteractBox(C);
            }
            else
            {
                // （DumpNodes 实锤）：SEPSnapSphere（手挖 use 命中面，
                // PEP 同款 Overlap/Overlap 语义）**绝不能进这个分支**——本分支会把响应
                // 覆盖成全 Ignore + Visibility=Block，把 PEP 同款配置抹掉。
                // 实证：NODE[1]（-1500,-3200）ensure 创建后 2ms 被 ALIGN 覆盖成
                // visResp=2(Block) intResp=0(Ignore) ⇒ 按 E 不能挖；NODE[0]（读档恢复，
                // ensure 在 ALIGN 之后跑）保持 Overlap ⇒ 好的。两系统打架，谁后跑谁生效。
                // ⇒ Snap 的碰撞只由 SEPEnsureNodeInteractBox 创建/维护，这里直接跳过。
                if (CompName.ToString().Contains(TEXT("Snap")))
                {
                    continue;
                }
                // 修复（E 无效手挖+ 无 UpdateUseState）：
                // Box（mBoxComponent）= 原版节点的**交互盒**（准星 trace 命中它才触发
                // UpdateUseState → OnUse → 手挖）。之前 SetHiddenInGame(true) 把组件
                // 标记为不参与交互查询⇒ 手挖完全失效（实证：UpdateUseState 从未被调）。
                // ⇒ **不隐藏、保留碰撞**（mBoxComponent 本身是隐形盒，不隐藏也不可见）。
                // 14:28 定稿：手挖射线（Visibility）穿透探针/岩石后，**命中这个盒**——
                // 盒的 Owner = 节点 actor（有 IFGUseableInterface）⇒ 交互正常。
                // QueryOnly + Visibility Block（原版设计，不挡 Pawn/物理）。
                C->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
                C->SetCollisionObjectType(ECC_WorldStatic);
                C->SetCollisionResponseToAllChannels(ECR_Ignore);
                C->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
                C->RecreatePhysicsState();
            }
        }
    }

    // 对齐时把节点锁到建造物原点：所有矿机落同一中心点，不随各自网格大小/高低散开。
    // 伴生岩石跟着一起平移，手挖命中与矿机落点才落在同一处。
    const FVector NodeTargetLoc = GetActorLocation();
    const float NodeTargetZ = NodeTargetLoc.Z;
    const float NodeDelta = NodeTargetZ - Node->GetActorLocation().Z;
    if (FMath::Abs(NodeDelta) > 20.f && FMath::Abs(NodeDelta) < 3000.f)
    {
        const FVector OldNodeLoc = Node->GetActorLocation();
        Node->SetActorLocation(NodeTargetLoc);
        // 关键补齐：节点落地会平移，伴生岩石必须**跟着走同样位移**，
        // 否则岩石留在 spawn 点/原点，与节点错位 ⇒ 准星对着石头够不到节点 ⇒ 装饰。
        if (IsValid(RockActor) && RockActor != this)
        {
            const FVector OldRockLoc = RockActor->GetActorLocation();
            RockActor->SetActorLocation(
                OldRockLoc + (NodeTargetLoc - OldNodeLoc));
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] '%s' ALIGN drop rock synced: rock %s -> %s (node %s -> %s)"),
                *SEPNodeResourceKey.ToString(),
                *OldRockLoc.ToCompactString(),
                *RockActor->GetActorLocation().ToCompactString(),
                *OldNodeLoc.ToCompactString(),
                *NodeTargetLoc.ToCompactString());
        }
        else
        {
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] '%s' ALIGN drop rock NOT synced (RockActor invalid=%d sameAsThis=%d)"),
                *SEPNodeResourceKey.ToString(),
                IsValid(RockActor) ? 0 : 1,
                (RockActor == this) ? 1 : 0);
        }
        // 全回退：自建伴生岩石已删，节点位置对齐即可（原版节点自带
        // mesh/落点逻辑，矿机/便携矿机落点由原版 GetPlacementLocation 决定）。
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' underlying node dropped onto ground: %s -> %s (shift Z %.0f)"),
            *SEPNodeResourceKey.ToString(), *OldNodeLoc.ToCompactString(),
            *NodeTargetLoc.ToCompactString(), NodeDelta);
        return false;   // 下一轮再确认（网格 actor 可能要跟着重建/重挂）
    }
    else if (FVector::DistSquared2D(Node->GetActorLocation(), FVector(
        GetActorLocation().X, GetActorLocation().Y, 0.f)) > 1.f)
    {
        // Z 已就位但 XY 漂了，锁回建造物 XY。
        const FVector OldNodeLoc = Node->GetActorLocation();
        Node->SetActorLocation(NodeTargetLoc);
        // 同上：XY 锁回时岩石同步同样位移。
        if (IsValid(RockActor) && RockActor != this)
        {
            const FVector OldRockLoc = RockActor->GetActorLocation();
            RockActor->SetActorLocation(
                OldRockLoc + (NodeTargetLoc - OldNodeLoc));
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] '%s' ALIGN xy-lock rock synced: rock %s -> %s (node %s -> %s)"),
                *SEPNodeResourceKey.ToString(),
                *OldRockLoc.ToCompactString(),
                *RockActor->GetActorLocation().ToCompactString(),
                *OldNodeLoc.ToCompactString(),
                *NodeTargetLoc.ToCompactString());
        }
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' underlying node XY locked back: -> %s"),
            *SEPNodeResourceKey.ToString(), *NodeTargetLoc.ToCompactString());
    }

    // ④ 节点已在地面、岩石已找到（可见岩石 = 伴生 AFGNodeMeshActor，不隐藏，
    // 视觉/碰撞全由它承担）才算 settled。
    // 修正：旧逻辑 bRockHidden（隐藏岩石）才 settled，但
    // 起已改为不隐藏岩石（全抄原版）⇒ bRockHidden 恒 false ⇒
    // 永远 return false ⇒ 20 次重试耗尽 underlyingSettled=0（ 5054 实锤）。
    // 现在改为岩石存在即 settled。
    if (!IsValid(RockActor) || RockActor == this)
    {
        return false;   // 继续等岩石 actor 出现后再 settle
    }
    return true;   // 节点已在地面、岩石已就位：可见岩石 = 伴生 AFGNodeMeshActor
}

// 贴地基准：网格下方埋地突出排除出碰撞盒 / 贴地基准，盒底与贴地基准都夹到 actor 原点（0）。
// ⇒ 建造枪按盒底贴地落地时 actor 直接坐到地面（不再被埋地那截顶高），埋地突出沉进平台被遮住。
void AFGSEPNodeBuildable::SEPUpdateCollision()
{
    if (!SEPCollision)
    {
        return;
    }

    if (SEPPreviewMesh && SEPPreviewMesh->GetStaticMesh())
    {
        // 修正拆除要偏 2 个地基才瞄得中 / 盒子埋在地基下面：
        // 以前是拿资产 bounds 手推 AABB——`Raw.Origin` 竟然没乘缩放（只缩了 BoxExtent），
        // 只要网格 pivot 不在几何中心就整体偏移；再叠上非等比缩放/旋转就彻底跑飞。
        // 实证：氮气算出来 Z=[-77..-34]，一个 43uu 高的盒子躺在地基下面 55uu 处，
        // 玩家自然怎么瞄都拆不到。
        // 现在改成：把资产 AABB 的 8 个角点按组件**相对变换**投到 actor 空间再取 AABB。
        // —— 和引擎自己渲染/剔除用的是同一套几何，不可能再偏。
        const FBoxSphereBounds Raw = SEPPreviewMesh->GetStaticMesh()->GetBounds();
        const FTransform RelTM = SEPPreviewMesh->GetRelativeTransform();

        FVector Corners[8];
        int32 CornerIdx = 0;
        for (int32 sx = -1; sx <= 1; sx += 2)
        {
            for (int32 sy = -1; sy <= 1; sy += 2)
            {
                for (int32 sz = -1; sz <= 1; sz += 2)
                {
                    const FVector Corner = Raw.Origin + FVector(
                        Raw.BoxExtent.X * static_cast<float>(sx),
                        Raw.BoxExtent.Y * static_cast<float>(sy),
                        Raw.BoxExtent.Z * static_cast<float>(sz));
                    Corners[CornerIdx++] = RelTM.TransformPosition(Corner);
                }
            }
        }
        const FBox LocalBox(Corners, 8);
        const FVector BoxCenter = LocalBox.GetCenter();

        SEPMeshBottomZ = LocalBox.Min.Z;
        SEPMeshTopZ    = LocalBox.Max.Z;
        SEPMeshCenterXY = FVector(BoxCenter.X, BoxCenter.Y, 0.f);
        // 半径按离 actor 原点最远的水平距离算：真节点的探针是以节点原点为心的
        // 立方盒，用最远距离才不会有一角露在外面（露出来就会被射线打中却拆不掉）。
        SEPMeshRadiusXY = FMath::Max(
            FMath::Max(FMath::Abs(LocalBox.Min.X), FMath::Abs(LocalBox.Max.X)),
            FMath::Max(FMath::Abs(LocalBox.Min.Y), FMath::Abs(LocalBox.Max.Y)));

        const float HalfX = FMath::Max((LocalBox.Max.X - LocalBox.Min.X) * 0.5f, 50.f);
        const float HalfY = FMath::Max((LocalBox.Max.Y - LocalBox.Min.Y) * 0.5f, 50.f);

        // ---- ① 建造/采矿态 ----
        // 改模型（主节点的资源井放不上去）：
        // 以前把建造物碰撞盒压到网格下半部、探针只占上半部，想靠 Z 分层让两者共存。
        // 结果上半部只有百来 uu（氮气主节点总高才 ~230uu），增压器/矿机的放置射线
        // 几乎打不中那条细缝，玩家看到的就是放不上去。
        // 现在改成**按模式独占**：
        // · 建造/采矿态 → 建造物碰撞盒**完全不参与**（见 SEPApplyCollisionMode 关掉它），
        // 整个网格高度都交给真节点的探针 ⇒ 射线怎么瞄都在核心 actor 上。
        // · 拆除态 → 探针关闭、建造物盒包住整个网格 ⇒ 拆的一定是我们这个 buildable。
        // 晚（红框截图）：网格下方那截突出的尖/柱不算进碰撞盒。
        // 它是原版节点插进地形的那截，SEP 平台是浮空板没地可埋；若算进盒底，建造枪按
        // 盒底贴地落地时会把整块石板顶到半空悬着。⇒ 盒底抬到石板主体底面，
        // 尖沉进平台被遮住、石板底面完整平贴平台顶面。
        const float CollRaise = SEPNodeContactRaise(SEPMeshBottomZ, SEPMeshTopZ, SEPNodeResourceKey);
        const float CollBottom = SEPMeshBottomZ + CollRaise;
        const float CollTop = SEPMeshTopZ;
        const float BuildFullH = FMath::Max((CollTop - CollBottom) * 0.5f, 20.f);
        const float BuildCenterZ = (CollTop + CollBottom) * 0.5f;
        SEPColliderBuildExtent = FVector(HalfX * 1.02f, HalfY * 1.02f, BuildFullH * 1.02f);
        SEPColliderBuildLoc = FVector(BoxCenter.X, BoxCenter.Y, BuildCenterZ);

        // ---- ② 拆除态：碰撞盒仍包住整个网格（含埋地突出），方便点选拆除 ----
        // 这样拆除射线必定命中建造物而不是背后的节点 actor（节点不是 buildable ⇒ 拆不掉）。
        const float FullH = FMath::Max((SEPMeshTopZ - SEPMeshBottomZ) * 0.5f, 20.f);
        const float FullCenterZ = (SEPMeshTopZ + SEPMeshBottomZ) * 0.5f;
        SEPColliderDismantleExtent = FVector(HalfX * 1.10f, HalfY * 1.10f, FullH * 1.06f);
        SEPColliderDismantleLoc = FVector(BoxCenter.X, BoxCenter.Y, FullCenterZ);

        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] bounds '%s': local box X[%.0f..%.0f] Y[%.0f..%.0f] Z[%.0f..%.0f]"),
            *SEPNodeResourceKey.ToString(),
            LocalBox.Min.X, LocalBox.Max.X, LocalBox.Min.Y, LocalBox.Max.Y,
            LocalBox.Min.Z, LocalBox.Max.Z);
    }

    // 不要在这里写死 BlockAll：具体响应由 SEPApplyCollisionMode 按模式设
    // （它只挡 Visibility，绝不挡玩家 —— 否则节点外面一圈空气墙）。
    SEPMakeTraceOnly(SEPCollision);

    // 按当前模式把几何套上去（首次摆放时默认是建造态）。
    SEPApplyCollisionMode(SEPDismantleModeActive);
}

// ----- IFGSampleInterface（中键 sample 复制节点， 指令）-----
// 原版链路：建造枪对准本建筑按中键 → IsValidActorSample → CanSample
// → GetSampledRecipe → SetActiveRecipe → 全息图按该配方重建。
// 相当于把建造枪直接切到同资源+同纯度的节点条目，造价/上限校验照常走。
bool AFGSEPNodeBuildable::CanSample_Implementation() const
{
    return true;
}

TSubclassOf<UFGRecipe> AFGSEPNodeBuildable::GetSampledRecipe_Implementation() const
{
    // 读档路径 key 也已恢复（SEPResolveFromRecipe 会写 SEPNodeResourceKey/SEPPurity）。
    const TSubclassOf<UFGRecipe> Recipe =
        SEPSepFindNodeRecipeClass(SEPNodeResourceKey, SEPNodePurity);
    if (!Recipe)
    {
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] sample: no recipe class for '%s' (purity %d)"),
            *SEPNodeResourceKey.ToString(), static_cast<int32>(SEPNodePurity));
    }
    return Recipe;
}

bool AFGSEPNodeBuildable::SEPResolveFromRecipe()
{    // 1) SaveGame 里已经有 key（读档路径）就直接用，否则按建造时用的配方反查。
    if (SEPNodeResourceKey.IsNone())
    {
        const TSubclassOf<UFGRecipe> Recipe = GetBuiltWithRecipe();
        if (!Recipe)
        {
            return false;
        }

        const USEPSepNodeRecipeBase* RecipeCDO = Cast<USEPSepNodeRecipeBase>(Recipe->GetDefaultObject());
        if (!RecipeCDO)
        {
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] built with recipe %s is not a SEP node recipe"), *Recipe->GetName());
            return false;
        }

        SEPNodeResourceKey = RecipeCDO->SEPResourceKey;
        SEPNodePurity = RecipeCDO->SEPPurity;
    }

    if (SEPNodeResourceKey.IsNone())
    {
        return false;
    }

    // 2) 必须把对外声明的资源类也设上：矿机放置时要问 GetResourceClass()，
    // 空的话矿机放不上去（ 报的第 6 个问题就是这里）。
    // 读档路径同样要走这里，所以放在 early-return 之后统一处理。
    // 判据不能只看是否为空：旧存档里存的是 Desc_GenericBiomass（非空但不是
    // UFGResourceDescriptor 子类）⇒ 必须按类型是否合法重解析，否则矿机读节点
    // 资源类拿到 nullptr，在 FGResourceNode.cpp:235 `assert GetResourceClass()` 崩档。
    const bool bDescriptorOk = SEPResourceClass
        && SEPResourceClass->IsChildOf(UFGResourceDescriptor::StaticClass());
    if (!bDescriptorOk)
    {
        if (const FSEPResourceNodeDef* Def = USEPResourceNodeSubsystem::Find(SEPNodeResourceKey))
        {
            // 生物质/菌丝体走 SEP 自建的合法资源描述符（原版那两个不是 UFGResourceDescriptor，
            // 存进去会被 TSubclassOf 的类型校验清成 nullptr ⇒ 矿机放不上 / 显示 N/A / 手挖失效）。
            if (UClass* ItemCls = SEPLoadNodeResourceClass(SEPNodeResourceKey))
            {
                // 存裸 UClass*（成员注释里写了为什么不能用 TSubclassOf：
                // 生物质/菌丝体/桶装物料不是 UFGResourceDescriptor 子类，
                // TSubclassOf 一读就按类型校验变成 nullptr）。
                SEPResourceClass = ItemCls;

                UE_LOG(LogSEPNodeBuildable, Warning,
                    TEXT("[SEPNodeBuild] '%s' resource class resolved -> %s (path=%s)"),
                    *SEPNodeResourceKey.ToString(), *ItemCls->GetName(), *Def->ResourceClassPath);
            }
            else
            {
                UE_LOG(LogSEPNodeBuildable, Error,
                    TEXT("[SEPNodeBuild] '%s': could not load resource class %s -> miners will refuse"),
                    *SEPNodeResourceKey.ToString(), *Def->ResourceClassPath);
            }
        }
        else
        {
            UE_LOG(LogSEPNodeBuildable, Error,
                TEXT("[SEPNodeBuild] '%s' not in resource table -> miners will refuse"),
                *SEPNodeResourceKey.ToString());
        }
    }

    return true;
}

void AFGSEPNodeBuildable::BeginPlay()
{
    Super::BeginPlay();

    // AFGBuildable 的 PrimaryActorTick 默认是关的（远处自动停 tick 省性能），
    // 父类 BeginPlay 里可能再关一次 —— 这里明确重新打开，
    // 否则拆除/矿机两套碰撞永远不会切换（症状：拆除时好时坏）。
    SetActorTickEnabled(true);

    // /OPT:REF 防裁：中键 sample 的 UFUNCTION（CanSample/GetSampledRecipe）
    // 只被 UHT 反射表引用时会被链接器 /OPT:REF 裁掉（dll 里 execCanSample=0 实锤）。
    // 铁律：新增运行时代码必须被活代码调用。BeginPlay 里调一次，保住虚函数+exec。
    if (CanSample())
    {
        (void)GetSampledRecipe();
    }

    // 不区分端：外观两端都要设，否则联机时客机看不到节点。
    if (SEPResolveFromRecipe())
    {
        SEPApplyPreviewMesh(SEPNodeResourceKey);
        // 矿机能不能开采就看这三项（ 加，用于定位矿机挖不动）
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] ready: key='%s' purity=%d resourceClass=%s occupied=%d"),
            *SEPNodeResourceKey.ToString(), (int32)SEPNodePurity.GetValue(),
            SEPResourceClass ? *SEPResourceClass->GetName() : TEXT("NULL"),
            SEPOccupied ? 1 : 0);

        // 深夜：和全息图那条预览**成对**看，专门定位预览和实物不一致。
        // 两边都打actor 绝对位置 + yaw + 网格相对位置 + 网格相对缩放：
        // · 四个数全一样 ⇒ 差异只可能在材质/渲染层；
        // · actorLoc 不一样 ⇒ 建造枪/原版把落点改写了（位置错位的真凶）；
        // · meshRelLoc/Scale 不一样 ⇒ 外观表在两个上下文里算出了不同结果。
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] placed transform: actorLoc=%s yaw=%.1f meshRelLoc=%s meshScale=%s"),
            *GetActorLocation().ToCompactString(), GetActorRotation().Yaw,
            SEPPreviewMesh ? *SEPPreviewMesh->GetRelativeLocation().ToCompactString() : TEXT("none"),
            SEPPreviewMesh ? *SEPPreviewMesh->GetRelativeScale3D().ToCompactString() : TEXT("none"));

        // 挂上真正的原版节点：便携矿机/手动挖只认 AFGResourceNode 类型。
        SEPSpawnUnderlyingNode();
        // ：预览节点时它就是悬空的，要让它平躺在地基上。
        SEPStartAlign();
        return;
    }

    // 时序保险：原版建造流程里 `SetBuiltWithRecipe` 不保证发生在 BeginPlay 之前。
    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] built-with recipe not set yet -> retrying (0.1s x 30)"));
    GetWorldTimerManager().SetTimer(
        SEPResolveTimer, this, &AFGSEPNodeBuildable::SEPResolveRetry, 0.1f, true);
}

void AFGSEPNodeBuildable::SEPResolveRetry()
{
    ++SEPResolveTries;

    if (SEPResolveFromRecipe())
    {
        GetWorldTimerManager().ClearTimer(SEPResolveTimer);
        SEPApplyPreviewMesh(SEPNodeResourceKey);
        SEPSpawnUnderlyingNode();
        SEPStartAlign();   // 同上：全息贴地 + 实体与全息重合
        return;
    }

    if (SEPResolveTries >= 30)
    {
        GetWorldTimerManager().ClearTimer(SEPResolveTimer);
        UE_LOG(LogSEPNodeBuildable, Error,
            TEXT("[SEPNodeBuild] gave up resolving resource key after %d tries "
                 "(built with recipe = %s) -> this node will not work"),
            SEPResolveTries,
            GetBuiltWithRecipe() ? *GetBuiltWithRecipe()->GetName() : TEXT("none"));
    }
}

void AFGSEPNodeBuildable::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    if (UWorld* World = GetWorld())
    {
        World->GetTimerManager().ClearTimer(SEPResolveTimer);
    }
    // 建造物被拆/被销毁时，背后的节点也要一起消失，否则会留下挖不完的“幽灵节点”。
    SEPDestroyUnderlyingNode();
    Super::EndPlay(EndPlayReason);
}

// --------------------------------------------------------------------------- //
// 背后的原版资源节点
// --------------------------------------------------------------------------- //
namespace
{
    /** 普通资源节点蓝图（AFGResourceNode 是 Abstract，只能 spawn 蓝图子类）。 */
    const TCHAR* GSEPNodeBlueprintPath = TEXT("/Game/FactoryGame/Resource/BP_ResourceNode.BP_ResourceNode_C");

    /** 间歇泉有专属节点类（AFGResourceNodeGeyser，给地热发电机用），必须用这个蓝图。
 * 依据：ResourceNodeCreator 引用的就是 /Script/FactoryGame.FGResourceNodeGeyser
 * 和 /Game/FactoryGame/Resource/BP_ResourceNodeGeyser。 */
    const TCHAR* GSEPGeyserNodeBlueprintPath =
        TEXT("/Game/FactoryGame/Resource/BP_ResourceNodeGeyser.BP_ResourceNodeGeyser_C");

    /**
 * ：氮气的，主节点+4卫星节点是一体的整体占用 3*3 大小
 * 氮气在原版只能靠**资源井**采：1 个核心（FrackingCore）+ 4 个卫星（FrackingSatellite），
 * 卫星必须注册到核心上，加压器放核心、抽取器放卫星才有效。
 */
    const TCHAR* GSEPNitroCoreBlueprintPath =
        TEXT("/Game/FactoryGame/Resource/BP_FrackingCore.BP_FrackingCore_C");
    const TCHAR* GSEPNitroSatelliteBlueprintPath =
        TEXT("/Game/FactoryGame/Resource/BP_FrackingSatellite.BP_FrackingSatellite_C");

    /**
 * 卫星的氮气材质（ 探针）：
 * 卫星网格 `SM_FrackingNode_Small_01` 的默认材质是**水**版 `MI_FrackingNodes_Water_01`，
 * 蓝图不一定按资源类型换，所以这里强制刷成氮气版，免得卫星是水井的颜色。
 */
    const TCHAR* GSEPNitroSatelliteMaterialPath =
        TEXT("/Game/FactoryGame/Resource/RawResources/FrackingNode/Material/MI_FrackingNodes_Nitrogen_Small.MI_FrackingNodes_Nitrogen_Small");

    /** 卫星的网格（原版资源井卫星就是这块小岩锥；蓝图本身不带网格组件）。 */
    const TCHAR* GSEPNitroSatelliteMeshPath =
        TEXT("/Game/FactoryGame/Resource/RawResources/FrackingNode/SM_FrackingNode_Small_01.SM_FrackingNode_Small_01");

    /**
 * ：氮气节点大小改成 7×7，3×3 不够放卫星节点，
 * 一个主节点就占满了。
 * 场地尺寸/卫星半径/随机算法都移到 `SEPNitroField`（SEPNodeHologram.h）做**唯一数据源** ——
 * 预览和实建必须用同一套，否则看到的和造出来的会对不上。
 */

    /** 本建造物生成的节点用这个 tag 认亲（读档后复用，避免重复 spawn）。 */
    FName SEPNodeTagFor(const AActor* Owner)
    {
        return FName(*FString::Printf(TEXT("SEPNode:%s"), *Owner->GetName()));
    }

    /**
 * 定：石油 / 氮气 / 间歇泉 **只允许矿机采集**，
 * 普通矿石则三种方式都行（手挖 / 便携矿机 / 矿机）。
 * 对应到原版就是 `AFGResourceNode::mCanPlacePortableMiner` 这个开关。
 */
    bool SEPIsMinerOnlyResource(FName Key)
    {
        return Key == FName(TEXT("Oil"))
            || Key == FName(TEXT("Nitrogen"))
            || Key == FName(TEXT("Geyser"));
    }
}

bool AFGSEPNodeBuildable::SEPOwnsNodeActor(const AActor* Actor) const
{
    return Actor && Actor->Tags.Contains(SEPNodeTagFor(this));
}

void AFGSEPNodeBuildable::SEPSpawnUnderlyingNode()
{
    if (!SEPResourceClass)
    {
        // 这里以前是静默 return，导致生物质矿机放不上只能靠猜。显式报错。
        UE_LOG(LogSEPNodeBuildable, Error,
            TEXT("[SEPNodeBuild] '%s' has NO resource class -> underlying node + probe NOT spawned "
                 "(miner placement / hand-mining will fail)"),
            *SEPNodeResourceKey.ToString());
        return;
    }
    UWorld* World = GetWorld();
    if (!World)
    {
        return;
    }

    // ---- ① 存档里带回来的引用（`UPROPERTY(SaveGame)`，最可靠的一条路）----
    // 深夜：以前这里只认 tag，而 `AActor::Tags` 不是 SaveGame 属性，
    // 读档后 tag 全丢 ⇒ 每次读档都重建一整代新节点（ `spawned real node` 14 次 /
    // `re-attached` 0 次），孤儿节点越堆越多、氮气卫星每次都换位置。
    if (SEPUnderlyingNode)
    {
        if (IsValid(SEPUnderlyingNode) && SEPUnderlyingNode->GetWorld() == World)
        {
            SEPRestoreNodeRuntimeState(/*bMoveNode*/ true);
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] re-attached saved node %s for '%s' (runtime state restored)"),
                *SEPUnderlyingNode->GetName(), *SEPNodeResourceKey.ToString());
            return;
        }
        // 引用指向别的世界（换图/关卡重载）⇒ 丢掉，按下面重建。
        SEPUnderlyingNode = nullptr;
    }

    // ---- ② 老存档兜底：靠 tag 认领 ----
    const FName Tag = SEPNodeTagFor(this);
    for (TActorIterator<AFGResourceNodeBase> It(World); It; ++It)
    {
        if (It->Tags.Contains(Tag))
        {
            SEPUnderlyingNode = *It;
            SEPRestoreNodeRuntimeState(/*bMoveNode*/ true);
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] re-attached tagged node %s for '%s' (legacy save, state restored)"),
                *It->GetName(), *SEPNodeResourceKey.ToString());
            return;
        }
    }

    // 定稿 v2（手挖/左下角 0 根治，换回自建节点）：
    // 原版 BP_ResourceNode 的手挖/矿机产出物品类 = 节点 `GetResourceClass()`。
    // 生物质/菌丝体资源类若存原版类会被 `TSubclassOf<UFGResourceDescriptor>` 读时
    // 校验清空（崩档死结），存 SEP 自建类则产出 SEP 类 → 背包泵换原版 → 左下角提示 0
    // 。⇒ 必须用**自建 AFGSEPResourceNodeActor**：
    // 它覆写 `GetResourceClass()` 返回原版类（裸指针绕校验）+ `OnUse_Implementation`
    // 实现手挖（调 ExtractResourceAndGiveToPlayer）⇒ 手挖/矿机直接产原版类，
    // 转换泵退役，HUD/燃料/sink/费用全对。
    // 便携落点/拾取：落点由探针 Pawn Block 顶面（=节点=网格顶面）决定，与节点类无关；
    // 拾取靠便携矿机在节点顶面、准星先命中它。氮气/间歇泉保持原版。
    UClass* NodeClass = nullptr;
    if (SEPNodeResourceKey == FName(TEXT("Nitrogen")))
    {
        NodeClass = LoadClass<AFGResourceNodeBase>(nullptr, GSEPNitroCoreBlueprintPath);
    }
    else if (SEPNodeResourceKey == FName(TEXT("Geyser")))
    {
        NodeClass = LoadClass<AFGResourceNodeBase>(nullptr, GSEPGeyserNodeBlueprintPath);
    }
    // 修石灰石节点是装饰：之前让石灰石走 SEP 自建蓝图 SEP_Node_Limestone，
    // 运行时从 mod pak 里 LoadClass 自建蓝图类不可靠（返回 null ⇒ 节点未 spawn ⇒ 装饰）。
    // 和 PEP 的 SKBK_Node_Ore 一样，正确做法是直接用**原版 BP_ResourceNode** + 运行时
    // InitResource(Desc_Stone)。⇒ 石灰石不再特判，统一走下方 else 的普通矿路径（SEPResourceClass
    // 已解析为 Desc_Stone_C，走 InitResource 自然配好资源类）。
    else
    {
        // 普通矿**全部改用原版 BP_ResourceNode**（原版交互/手挖动画/提示文本
        // 挖掘 XXX/碰撞盒行为全对齐，零差异）。
        // ⚠️ 生物质/菌丝体/草叶也走原版 BP_ResourceNode（2026-11-19 实测铁证）：
        // 自建 AFGSEPResourceNodeActor 覆写大量虚函数（GetResourceClass/HasAnyResources/
        // CanPlaceResourceExtractor/ExtractResource），520140 ABI 下 vtable 调用
        // 不稳定（NODESTATE resClass=NULL left=0 portable=-1 实测 = 装饰）⇒ 完全挖不了。
        // 原版 BP_ResourceNode 无覆写，vtable 稳；资源类由下方 PlainNode 分支
        // SEPWrapResourceClass + 反射写兜底设成**SEP 自建壳类**（SEPLoadNodeResourceClass 已改，
        // 草叶=USEPSepLeavesResource），产出靠皮带转换泵换成原版草叶（同生物质稳定方案）。
        NodeClass = LoadClass<AFGResourceNodeBase>(nullptr, GSEPNodeBlueprintPath);
    }
    if (!NodeClass)
    {
        UE_LOG(LogSEPNodeBuildable, Error,
            TEXT("[SEPNodeBuild] could not resolve node class for '%s' -> this node cannot be mined"),
            *SEPNodeResourceKey.ToString());
        return;
    }

    // 节点生成在建造物原点：矿机落点统一到这个中心，不受网格大小和高度影响。
    const FVector NodeSpawnLoc = GetActorLocation();
    FTransform NodeXf(GetActorRotation(), NodeSpawnLoc);
    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] spawn node '%s' at %s (actor=%s, unified center)"),
        *SEPNodeResourceKey.ToString(), *NodeSpawnLoc.ToCompactString(),
        *GetActorLocation().ToCompactString());

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    Params.Owner = this;

    AFGResourceNodeBase* Node = World->SpawnActor<AFGResourceNodeBase>(
        NodeClass, NodeXf, Params);
    if (!Node)
    {
        UE_LOG(LogSEPNodeBuildable, Error, TEXT("[SEPNodeBuild] failed to spawn node actor"));
        return;
    }

    // 自建节点：SEPInit 设资源类/储量/纯度/视觉/碰撞（矿机/便携矿机靠它命中）。
    // 必须放在隐藏原组件之前调用（SEPInit 内部创建 SEPMesh/SEPCollision，
    // 之后统一隐藏视觉组件、保留碰撞给矿机射线）。
    if (AFGSEPResourceNodeActor* OwnNode = Cast<AFGSEPResourceNodeActor>(Node))
    {
        OwnNode->SEPInit(SEPNodeResourceKey, SEPResolvedPurity(SEPNodePurity));
        // 便携矿机开关：普通矿 true / 石油氮气间歇泉 false（ 定）。
        OwnNode->mCanPlacePortableMiner = !SEPIsMinerOnlyResource(SEPNodeResourceKey);
    }

    Node->Tags.AddUnique(Tag);
    SEPUnderlyingNode = Node;

    // 诊断用：记录补之前节点到底有没有资源类（能区分是蓝图自带、还是全靠我们补）。
    const TSubclassOf<UFGResourceDescriptor> ResourceClassBefore = Node->GetResourceClass();

    // 自建节点（SEPResourceNodes.cpp 的 SEPSpawnUnderlyingNode 用）：SEPInit 已完整初始化。
    // 生物质/菌丝体节点走原版 BP_ResourceNode（vtable 稳），PlainNode 分支补类。
    // 若 spawn 的是自建节点（其他路径），PlainNode 分支对它也适用（Cast<AFGResourceNode> 成立），
    // 但 SEPInit 已设好 mResourceClass（反射写原版类），PlainNode 的 SetResourceClass 会覆盖——
    // 对自建节点跳过（SEPInit 优先）。原版 BP_ResourceNode 正常走 PlainNode 补类。
    if (!Cast<AFGSEPResourceNodeActor>(Node))
    {
    if (AFGResourceNode* PlainNode = Cast<AFGResourceNode>(Node))
    {
        // 修：石灰石不再走自建蓝图（运行时 LoadClass 自建类不可靠 ⇒ 装饰），
        // 统一走下方原版 BP_ResourceNode + InitResource(Desc_Stone)路径（原 Limestone 特判已删）。
        {

            // 无限储量：和可无限采集的建造节点的设定一致。
            // 资源类用 SEPWrapResourceClass 包一层：生物质/菌丝体/桶装物料不是
            // UFGResourceDescriptor 子类，直接存 TSubclassOf 会被类型校验清空。
            PlainNode->InitResource(
                SEPWrapResourceClass(SEPResourceClass), EResourceAmount::RA_Infinite,
                SEPResolvedPurity(SEPNodePurity));
            // 储量兜底：InitResource 内部对 mResourcesLeft 的赋值被 resourceClass 的 TSubclassOf
            // 类型校验（SEP 类非 UFGResourceDescriptor 子类）整段跳过 ⇒ mResourcesLeft 恒为 0
            // ⇒ HasAnyResources()==false ⇒ 矿机/手挖/便携矿机全无产出。这里直接反射写实例兜底。
            SEPForceNodeResourcesLeft(PlainNode, GSEPInfiniteResourcesLeft);
            // ：mAmount 兜底（同 mResourcesLeft 原因：类型校验跳过整个赋值块）。
            SEPForceNodeAmountInfinite(PlainNode);
            // ：mResourceClass 兜底。InitResource 内部对 resourceClass 的 TSubclassOf<UFGResourceDescriptor>
            // 类型校验（SEP 类非其子类）会跳过 mResourceClass 赋值 ⇒ 节点资源类为空 ⇒
            // 矿机/手挖/便携矿机拿不到有效资源身份 ⇒ 全无产出（手挖物品 class 空 → HUD 数量显 0，
            // 节点标签也 fallback 成默认的原矿而非生物质/菌丝体）。
            // 用与下方资源井 else 分支相同的 SetResourceClass 强制写入
            // （TSubclassOf 构造时不校验、直接持有 SEP 类，SetResourceClass 直接存、绕过 InitResource 的跳过）。
            PlainNode->SetResourceClass(SEPWrapResourceClass(SEPResourceClass));

            // 便携矿机开关（public 成员）：
            // 普通矿石 -> true（原版默认，手挖/便携矿机/矿机都行）
            // 石油/氮气/间歇泉 -> false（ 定：这三个只给矿机）
            PlainNode->mCanPlacePortableMiner = !SEPIsMinerOnlyResource(SEPNodeResourceKey);
        }
    }
    else
    {
        // 主节点的资源井（增压器）放不上去的头号嫌疑（查头文件实证）：
        // `AFGResourceNodeFrackingCore` 派生自 **AFGResourceNodeBase**，不是 `AFGResourceNode`，
        // 所以上面那个 3 参数 `InitResource(class, amount, purity)` 分支**根本走不到它**
        // ⇒ 核心的 `mResourceClass` 一直是空的（`InitResource(class)` 是 protected，外部调不到）。
        // 而资源井增压器的全息图（`AFGResourceExtractorHologram::IsAllowedOnResource`）
        // 要拿节点的资源类去比对可采资源 —— 空资源类必然判不合格，
        // 表现就是怎么调碰撞都放不上去。
        // `SetResourceClass()` 是 public（FGResourceNodeBase.h:153），这里直接补上。
        Node->SetResourceClass(SEPWrapResourceClass(SEPResourceClass));
    }
    }   // !Cast<AFGSEPResourceNodeActor>（自建节点跳过 PlainNode 分支）
    Node->SetIsOccupied(false);

    // 铀这类放射性资源：原版是在 `BeginPlay` 里按当时的资源类注册放射源，
    // 我们换成铀是 Spawn 之后的事 ⇒ 必须自己补一次（详见 SEPRegisterRadioactivity）。
    // 调用点放在这里：资源类已确定、节点根组件已就绪。
    SEPRegisterRadioactivity(Node, SEPResourceClass);

    // 诊断：增压器/抽取器能不能放，全看这三项（资源类为空 = 一定放不上）。
    // 注意这里用我们自己的裸指针打：节点侧的 GetResourceClass() 对
    // 生物质/菌丝体（非 UFGResourceDescriptor）会按类型校验返回 nullptr，
    // 直接打它会误报成NULL。
    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] node '%s' class=%s sepResourceClass=%s nodeResourceClass=%s (was %s) occupied=%d canPlaceExtractor=%d"),
        *Node->GetName(), *Node->GetClass()->GetName(),
        SEPResourceClass ? *SEPResourceClass->GetName() : TEXT("NULL"),
        Node->GetResourceClass() ? *Node->GetResourceClass()->GetName() : TEXT("NULL"),
        ResourceClassBefore ? *ResourceClassBefore->GetName() : TEXT("NULL"),
        Node->IsOccupied() ? 1 : 0,
        Node->CanPlaceResourceExtractor() ? 1 : 0);

    // 全回退到原版（把你加过的都撤掉别再自己配碰撞了）：
    // 原版 BP_ResourceNode 的碰撞/交互/耗尽换 depleted mesh 全套都在原版蓝图里。
    // **以下全部撤销**（不再加任何东西）：
    // · 隐藏原组件循环 —— 原版组件（岩石网格/贴花/mBoxComponent）全保留，
    // 原版碰撞预设/通道/复杂度逐字继承；
    // · 自建伴生岩石 AFGNodeMeshActor（C++ 裸类）—— 无原版换网格/耗尽逻辑 ⇒ 装饰；
    // · SEPBuildNodeProbe 探针 —— 原版交互命中靠 mesh 自身碰撞，无中间盒子；
    // · mBox 诊断 —— 移除（原版行为无需验证）。
    // 只保留：InitResource（资源/储量/纯度，设置数据不改碰撞）。

    // 补（原版节点碰撞在 mesh 自己身上打开原版资源节点蓝图
    // 把 mesh 的碰撞预设逐字抄下来）：原版节点的岩石/碰撞/耗尽逻辑全在**伴生
    // NodeMeshActor 蓝图**（-Shared/Blueprint/ResourceNodes/NodeMeshActor.uasset）里。
    // 必须 spawn 这个**蓝图实例**（不是 C++ 裸类）——它自带：
    // · 岩石 StaticMesh（各矿 OverrideMeshAndMaterials 换网格）
    // · mesh 的碰撞预设/复杂度/通道响应（原版逐字继承）
    // · 耗尽换 depleted mesh 逻辑
    // spawn 后互指：mNodeActor（岩石↔节点）+ mMeshActor（节点↔岩石），
    // 矿机/便携矿机落点（GetPlacementLocation 读 mMeshActor）和手挖命中（mesh 碰撞）全原版。
    {
        UClass* RockBP = LoadClass<AFGNodeMeshActor>(
            nullptr, TEXT("/Game/FactoryGame/-Shared/Blueprint/ResourceNodes/NodeMeshActor.NodeMeshActor_C"));
        if (RockBP)
        {
            SEPPlacementRock = World->SpawnActor<AFGNodeMeshActor>(RockBP,
                FTransform(FRotator::ZeroRotator, Node->GetActorLocation()), Params);
            if (SEPPlacementRock)
            {
                SEPPlacementRock->SetNodeActor(Node);          // 岩石→节点
                SEPSetRockNodeActor(SEPPlacementRock, Node);   // 16:3x 补：SetNodeActor 是 SDK 空桩，反射写 mNodeActor（手挖转发链）
                SEPSetNodeMeshActor(Node, SEPPlacementRock);    // 节点→岩石（mMeshActor 反射写）

                // 补（对齐 restore 路径）：新建路径同样验证 mNodeActor
                // 软指针是否真解析（FSoftObjectPath 未解析时 Get() 返回 null ⇒ 手挖桥接断）。
                if (FSoftObjectProperty* CheckProp =
                        FindFProperty<FSoftObjectProperty>(SEPPlacementRock->GetClass(), TEXT("mNodeActor")))
                {
                    const FSoftObjectPtr CheckPtr =
                        CheckProp->GetPropertyValue_InContainer(SEPPlacementRock);
                    UObject* Resolved = CheckPtr.LoadSynchronous();
                    UE_LOG(LogSEPNodeBuildable, Warning,
                        TEXT("[SEPNodeBuild] '%s' mNodeActor CHECK(new): path=%s resolved=%s sameAsNode=%d"),
                        *SEPNodeResourceKey.ToString(), *CheckPtr.ToSoftObjectPath().ToString(),
                        Resolved ? *Resolved->GetName() : TEXT("NULL"),
                        (Resolved == static_cast<UObject*>(Node)) ? 1 : 0);
                }

                // 补（装饰 = 准星打过去一个都没命中）：
                // 原版管理器（BP_ResourceNodeManager）在 PairNodesWithMeshes 时调
                // `OverrideMeshAndMaterials` 换各矿网格 —— 我们手动 spawn 蓝图后**没人调**，
                // mesh 可能保持默认/空 ⇒ 无碰撞 ⇒ trace 全穿透（装饰）。
                // ⇒ 手动调一次（BlueprintNativeEvent，走蓝图覆写换网格/材质）。
                SEPPlacementRock->OverrideMeshAndMaterials(
                    Node,
                    TSubclassOf<UFGResourceDescriptor>(SEPResourceClass),  // original
                    TSubclassOf<UFGResourceDescriptor>(SEPResourceClass)); // override（同原类）

                // 兜底（诊断实证 hasMesh=0：蓝图覆写没换网格）：
                // OverrideMeshAndMaterials 蓝图覆写可能没绑定 ⇒ mesh 空 ⇒ 装饰。
                // ⇒ 手动 SetStaticMesh/SetMaterial（SEP 视觉表，各矿原版网格）。
                // ⚠️ **不动碰撞预设**（profile=ResourceMesh 已是原版对的，enabled=3
                // QueryAndPhysics）——mesh 有了，原版自己的交互通道就能命中。
                if (UStaticMeshComponent* RockMesh = SEPPlacementRock->GetStaticMeshComponent())
                {
                    if (!RockMesh->GetStaticMesh())
                    {
                        FSEPNodeVisual SEPVisual;
                        if (SEPFindNodeVisual(SEPNodeResourceKey, SEPVisual) && SEPVisual.Mesh)
                        {
                            // ：SetStaticMesh 后读空的可能——
                            // ① mesh 软指针未 LoadSynchronous / 被 GC；② CDO/archetype 组件上
                            // AreDynamicDataChangesAllowed=false；③ Mobility=Static 运行时拒。
                            // ⇒ 先保证硬持有（FSEPNodeVisual 的 Mesh 是裸指针，可能被 GC）+
                            // 打 SetStaticMesh 返回值 + Mobility。
                            // （实证 ret=0 + mob=0）：诊断命中——
                            // SetStaticMesh 返回 false = 没设进去；Mobility=Static（mob=0）
                            // 运行时换网格被拒（第 3 点）。⇒ 先改 **Movable** 再 Set。
                            // （蓝图 DefaultSubobject 组件默认 Static，运行时 SetStaticMesh
                            // 直接返回 false，改了等于没改。）
                            RockMesh->SetMobility(EComponentMobility::Movable);
                            const bool bSetOK = RockMesh->SetStaticMesh(SEPVisual.Mesh);
                            UE_LOG(LogSEPNodeBuildable, Warning,
                                TEXT("[SEPNodeBuild] '%s' SetStaticMesh ret=%d mesh=%s valid=%d mob=%d"),
                                *SEPNodeResourceKey.ToString(), bSetOK ? 1 : 0,
                                *SEPVisual.Mesh->GetName(),
                                IsValid(SEPVisual.Mesh) ? 1 : 0,
                                static_cast<int32>(RockMesh->Mobility));
                            for (int32 i = 0; i < SEPVisual.Materials.Num(); ++i)
                            {
                                if (SEPVisual.Materials[i])
                                {
                                    RockMesh->SetMaterial(i, SEPVisual.Materials[i]);
                                }
                            }
                            // （贴图偏移也太离谱了）：手动 SetStaticMesh
                            // 只换了网格，没带视觉表的相对位置/缩放 ⇒ 岩石以 1:1 原尺寸、组件
                            // 默认位置出现（实证 SMC bounds=397×390×86 全尺寸未缩放）。
                            // ⇒ 与全息图路径三件套一致（SetStaticMesh+SetRelativeScale3D+
                            // SetRelativeLocation，SEPNodeHologram.cpp:529-533），把 SEP 视觉表
                            // 的 Offset/Scale 应用到岩石组件 —— 实物外观 = 建造物隐藏预览网格
                            // （SEPPreviewMesh，同一视觉表）= 全息预览。
                            // 根因修复（ROCKDIAG 铁证：岩石世界位置==Offset==世界原点）：
                            // StaticMeshComponent0 是 AStaticMeshActor 的 **root 组件**。在 root
                            // 上调 SetRelativeLocation 等价于 SetActorLocation（世界坐标）⇒ 每块
                            // 石头都被搬到视觉偏移 (-3.39,19.61,-10) = 世界原点，节点原地只剩预览网格
                            // ⇒ 准星够不到、place 点/原点各一堆挖不了的石头。
                            // ⇒ 缩放留在组件上（root 上 SetRelativeScale3D == 缩放网格，正确），
                            // 位置改成 **actor 级** SetActorLocation(节点位置 + 视觉偏移)。
                            RockMesh->SetRelativeScale3D(SEPVisual.Scale3D());
                            SEPPlacementRock->SetActorLocation(Node->GetActorLocation() + SEPVisual.Offset);
                            RockMesh->RecreatePhysicsState();
                            UE_LOG(LogSEPNodeBuildable, Warning,
                                TEXT("[SEPNodeBuild] '%s' rock mesh MANUALLY set: %s (rock actor @ %s = node+offset, vanilla collision kept)"),
                                *SEPNodeResourceKey.ToString(), *SEPVisual.Mesh->GetName(),
                                *SEPPlacementRock->GetActorLocation().ToCompactString());
                        }
                        else
                        {
                            UE_LOG(LogSEPNodeBuildable, Error,
                                TEXT("[SEPNodeBuild] '%s' rock mesh: no visual entry & override failed (still decorative)"),
                                *SEPNodeResourceKey.ToString());
                        }
                    }
                }

                UE_LOG(LogSEPNodeBuildable, Warning,
                    TEXT("[SEPNodeBuild] '%s' spawned VANILLA NodeMeshActor %s (OverrideMeshAndMaterials fired)"),
                    *SEPNodeResourceKey.ToString(), *SEPPlacementRock->GetName());

                // （ Step 1 + 19:48）：岩石就位后确保交互盒
                // （用岩石 mesh bounds 自动生成，不手填固定值）。
                SEPEnsureNodeInteractBox(Node, SEPPlacementRock);

                // （PEP OCR 实证）：把节点+岩石**配对进管理器**——
                // PEP 就是这么做的（节点挂进 BP_ResourceNodeManager）。SEP 之前从不进
                // 管理器 ⇒ 原版交互系统不认识节点 ⇒ 装饰。
                SEPRegisterNodeToManager(Node, SEPPlacementRock);

                // 诊断升级（hasMesh=0 但 MANUALLY set 打了 mesh 名）：
                // 打印全部 StaticMeshComponent + 指针，确认设置和诊断是否同一组件。
                TArray<UStaticMeshComponent*> AllSMCs;
                SEPPlacementRock->GetComponents<UStaticMeshComponent>(AllSMCs);
                for (int32 si = 0; si < AllSMCs.Num(); ++si)
                {
                    UStaticMeshComponent* SMC = AllSMCs[si];
                    if (!SMC)
                    {
                        continue;
                    }
                    UE_LOG(LogSEPNodeBuildable, Warning,
                        TEXT("[SEPNodeBuild] '%s' SMC[%d]: name=%s mesh=%s enabled=%d profile=%s visResp=%d bounds=%s"),
                        *SEPNodeResourceKey.ToString(), si, *SMC->GetName(),
                        SMC->GetStaticMesh() ? *SMC->GetStaticMesh()->GetName() : TEXT("NULL"),
                        static_cast<int32>(SMC->GetCollisionEnabled()),
                        *SMC->GetCollisionProfileName().ToString(),
                        static_cast<int32>(SMC->GetCollisionResponseToChannel(ECC_Visibility)),
                        *SMC->Bounds.BoxExtent.ToCompactString());
                }
            }
        }
        else
        {
            UE_LOG(LogSEPNodeBuildable, Error,
                TEXT("[SEPNodeBuild] '%s' NodeMeshActor blueprint FAILED to load"),
                *SEPNodeResourceKey.ToString());
        }
    }

    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] spawned real node %s for '%s' (pure vanilla + vanilla NodeMeshActor, no probe/collision overrides)"),
        *Node->GetName(), *SEPNodeResourceKey.ToString());

    // ★11-29 13:00 修"氮气卫星节点没了"：
    //   卫星原先**只在读档恢复路径**（SEPRestoreNitrogenRig）里造。一旦核心被重建
    //   （读档时 SEPUnderlyingNode 引用丢失 → 走本函数新建），卫星就永远回不来，
    //   玩家看到的就是一个光秃秃的核心。
    //   新建路径必须和核心一起把 4 个卫星造出来；已有存活卫星则跳过（防重复堆叠）。
    if (SEPNodeResourceKey == FName(TEXT("Nitrogen")))
    {
        AFGResourceNodeFrackingCore* NitroCore = Cast<AFGResourceNodeFrackingCore>(Node);
        if (NitroCore)
        {
            int32 AliveSats = 0;
            for (const TObjectPtr<AFGResourceNodeFrackingSatellite>& S : SEPNitroSatellites)
            {
                if (S && IsValid(S) && S->GetWorld() == World)
                {
                    ++AliveSats;
                }
            }
            // ★11-30 18:3x 不齐就补（原来只有 0 颗才建，剩 1~3 颗时永远缺着）。
            if (AliveSats < SEPNitroField::SatelliteCount)
            {
                UE_LOG(LogSEPNodeBuildable, Warning,
                    TEXT("[SEPNodeBuild] nitrogen: %d/%d satellite(s) alive -> building the missing ones (spawn path)"),
                    AliveSats, SEPNitroField::SatelliteCount);
                SEPBuildNitrogenRig(NitroCore);
            }
            else
            {
                UE_LOG(LogSEPNodeBuildable, Warning,
                    TEXT("[SEPNodeBuild] nitrogen: all %d satellite(s) already alive -> skip rebuild"), AliveSats);
            }
        }
    }

    // （KBFL 对照）：spawn 完成后刷新资源扫描器节点簇，
    // 让原版交互系统认识这个新节点（否则准星不认 = 装饰）。
    // 移除：GenerateNodeClusters 是 protected，AccessTransformers
    // 授友元在无编辑器构建链不生效（C2248）——这条思路待摸底原版后再决定。
}

void AFGSEPNodeBuildable::SEPRestoreNodeRuntimeState(bool bMoveNode)
{
    AFGResourceNodeBase* Node = SEPUnderlyingNode;
    if (!Node || !IsValid(Node) || !SEPResourceClass)
    {
        return;
    }

    // 读档后补打归属 tag：Tags 不进存档，读档会丢；落点修正靠它认 SEP 节点。
    // 不补的话矿机不会被拉回节点中心——重建节点之所以能恢复，就是重建时打上了这个 tag。
    Node->Tags.AddUnique(SEPNodeTagFor(this));

    // ① 位置：一律用建造物自己的坐标重算。
    // 建造物的 transform 本身就是存档属性、每次读档都一样 ⇒ 算出来的落点恒定，
    // 不会再出现读档后设备位置漂移。
    if (bMoveNode)
    {
        // 读档恢复也按建造物原点，与生成/对齐两条路径口径一致。
        Node->SetActorLocation(GetActorLocation());
    }

    // ② 资源类 / 储量 / 纯度：原地重跑一遍 InitResource，等于把节点重新初始化成刚建好。
    // 这是生物质/菌丝体矿机永远无产出的根治点（一手头文件核实）：
    // `mAmount`(储量档位, FGResourceNode.h:174) / `mPurity`(:165) /
    // `mExtractMultiplier`(:186) / `mCanPlaceResourceExtractor`(:182)
    // 全都是 EditInstanceOnly/EditDefaultsOnly，**不是 SaveGame** ⇒ 读档回到蓝图默认；
    // 而 `mResourcesLeft`(:177) **是** SaveGame。
    // 两者错位后节点变成非无限档位 + 残值储量，`ExtractResource()` 每周期返回 0
    // ⇒ 矿机转得挺好、动画正常，但一个物品都不出。
    const TSubclassOf<UFGResourceDescriptor> Wrapped = SEPWrapResourceClass(SEPResourceClass);
    AFGResourceNode* PlainNode = Cast<AFGResourceNode>(Node);
    if (PlainNode)
    {
        // 修：石灰石读档恢复也统一走原版 BP_ResourceNode 完整初始化（原 Limestone 特判已删）。
        {
            PlainNode->InitResource(Wrapped, EResourceAmount::RA_Infinite, SEPResolvedPurity(SEPNodePurity));
            // 储量兜底（同 SEPSpawnUnderlyingNode）：绕过 InitResource 内部被类型校验跳过的 mResourcesLeft。
            SEPForceNodeResourcesLeft(PlainNode, GSEPInfiniteResourcesLeft);
            // ：mAmount 兜底（同 SEPSpawnUnderlyingNode）：类型校验跳过整个赋值块，
            // 读档后 mAmount 回蓝图默认 ⇒ HasAnyResources() 判假 ⇒ 矿机罢工。
            SEPForceNodeAmountInfinite(PlainNode);
            // ：mResourceClass 兜底（同 SEPSpawnUnderlyingNode）：读档恢复同样要强制写入资源类，
            // 否则旧存档读档后节点资源类仍为空 ⇒ 矿机/手挖再次 0 产出。
            PlainNode->SetResourceClass(Wrapped);
            // 便携矿机开关（public 成员）：石油/氮气/间歇泉只给矿机。
            PlainNode->mCanPlacePortableMiner = !SEPIsMinerOnlyResource(SEPNodeResourceKey);
        }
    }
    else
    {
        Node->SetResourceClass(Wrapped);
    }
    // override 优先于 mResourceClass；旧存档里的脏值必须清掉，否则 GetResourceClass() 仍是 nullptr。
    Node->SetResourceClassOverride(TSubclassOf<UFGResourceDescriptor>());
    Node->SetIsOccupied(false);

    // 全回退定稿：**删除隐藏原组件循环**——读档节点的原版组件
    // （岩石 mesh/贴花/mBoxComponent）全保留，原版碰撞/通道/耗尽逻辑继承。
    // （之前残留的这段把组件全 SetCollisionEnabled(NoCollision)+隐藏 ⇒ 读档节点装饰。）

    SEPRegisterRadioactivity(Node, SEPResourceClass);

    // （ Step 1）：节点零组件是交互硬伤 ⇒ 确保交互盒存在。
    // 移除：这里在岩石 spawn **之前**调，SEPPlacementRock 还是 null，
    // 交互盒拿不到岩石 bounds ⇒ 永远 fallback 固定值。移到岩石处理之后（见 re-attached 后）。

    // 读档恢复伴生岩石：旧档节点没有 NodeMeshActor 伴生岩石
    // （读档时 SEPPlacementRock 未存盘/丢失）⇒ 重新 spawn 原版 NodeMeshActor 蓝图
    // + 互指 + 换网格（同新建路径）。
    // 根因实锤：
    // 旧存档里 SEP 之前版本 spawn 的岩石（NodeMeshActor_C_xxx）读档后成**孤儿**——
    // 类/引用对不上，无人认领、无互指、网格可能还是旧的。restore 若直接再 spawn 新的，
    // 世界里就**双份岩石**（孤儿旧岩石 + 新岩石），准星 trace 命中先碰到的孤儿 ⇒ 装饰。
    // ⇒ spawn 前**先找孤儿岩石复用**：遍历世界找离本节点最近的 AFGNodeMeshActor，
    // 认领它（设互指+换网格），没有再 spawn。
    if (!SEPPlacementRock || !IsValid(SEPPlacementRock))
    {
        AFGNodeMeshActor* OrphanRock = nullptr;
        float BestOrphanDistSq = 400.f * 400.f;
        // 修原点残留挖不了（ROCKDIAG 铁证）：
        // 旧逻辑只按 400uu 就近认领未认领的岩石。存档里那块跑飞的岩石在**世界原点**
        // （距节点 5000+uu），虽然它的 mNodeActor 明明指向本节点，却因超出 400uu 认领不到
        // ⇒ 又 spawn 一块新的 ⇒ 旧岩石永久留在原点。
        // ⇒ 先按 **mNodeActor 归属**认领（不看距离），再退回就近认领；
        // 同一节点有**多块**归属岩石时，只保留最近的一块，其余 Destroy（清掉原点残留）。
        TArray<AFGNodeMeshActor*> OwnedRocks;
        float BestOwnedDistSq = TNumericLimits<float>::Max();
        if (UWorld* DiagWorld = GetWorld())
        {
            for (TActorIterator<AFGNodeMeshActor> It(DiagWorld); It; ++It)
            {
                AFGNodeMeshActor* R = *It;
                if (!IsValid(R))
                {
                    continue;
                }
                if (R->mNodeActor.Get() != Node)
                {
                    continue;
                }
                OwnedRocks.Add(R);
                const float D = static_cast<float>(
                    FVector::DistSquared2D(R->GetActorLocation(), Node->GetActorLocation()));
                if (D < BestOwnedDistSq)
                {
                    BestOwnedDistSq = D;
                    OrphanRock = R;
                }
            }
        }
        if (OrphanRock)
        {
            // 重复归属岩石（含跑飞原点的那块）全部销毁，只留最近的一块。
            for (AFGNodeMeshActor* R : OwnedRocks)
            {
                if (R && R != OrphanRock && IsValid(R))
                {
                    UE_LOG(LogSEPNodeBuildable, Warning,
                        TEXT("[SEPNodeBuild] '%s' restore: DESTROY duplicate owned rock %s @ %s (dist %.0f)"),
                        *SEPNodeResourceKey.ToString(), *R->GetName(),
                        *R->GetActorLocation().ToCompactString(), FMath::Sqrt(
                            static_cast<float>(FVector::DistSquared2D(
                                R->GetActorLocation(), Node->GetActorLocation()))));
                    R->Destroy();
                }
            }
            SEPPlacementRock = OrphanRock;
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] '%s' restore: REUSED owned rock %s @ %s (dist %.0f, mNodeActor match)"),
                *SEPNodeResourceKey.ToString(), *OrphanRock->GetName(),
                *OrphanRock->GetActorLocation().ToCompactString(), FMath::Sqrt(BestOwnedDistSq));
        }
        else if (UWorld* DiagWorld = GetWorld())
        {
            // 兜底：没有归属岩石时，仍按 400uu 就近认领一块未认领的（兼容旧档）。
            for (TActorIterator<AFGNodeMeshActor> It(DiagWorld); It; ++It)
            {
                AFGNodeMeshActor* R = *It;
                if (!IsValid(R))
                {
                    continue;
                }
                // 已被本节点或其他节点认领的岩石不碰。
                if (R->mNodeActor.Get() != nullptr)
                {
                    continue;
                }
                const float DistSq = static_cast<float>(
                    FVector::DistSquared2D(R->GetActorLocation(), Node->GetActorLocation()));
                if (DistSq < BestOrphanDistSq)
                {
                    BestOrphanDistSq = DistSq;
                    OrphanRock = R;
                }
            }
        }
        if (OrphanRock)
        {
            // 复用孤儿岩石：不 spawn，直接认领 + 下面统一走互指/换网格。
            SEPPlacementRock = OrphanRock;
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] '%s' restore: REUSED orphan rock %s (no new spawn, dup fixed)"),
                *SEPNodeResourceKey.ToString(), *OrphanRock->GetName());
        }
        else
        {
            UWorld* W = GetWorld();
            FActorSpawnParameters RockParams;
            RockParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
            RockParams.Owner = this;
            UClass* RockBP = LoadClass<AFGNodeMeshActor>(
                nullptr, TEXT("/Game/FactoryGame/-Shared/Blueprint/ResourceNodes/NodeMeshActor.NodeMeshActor_C"));
            if (RockBP && W)
            {
                SEPPlacementRock = W->SpawnActor<AFGNodeMeshActor>(RockBP,
                    FTransform(FRotator::ZeroRotator, Node->GetActorLocation()), RockParams);
                UE_LOG(LogSEPNodeBuildable, Warning,
                    TEXT("[SEPNodeBuild] '%s' restore: spawned NEW NodeMeshActor (no orphan found within 400uu)"),
                    *SEPNodeResourceKey.ToString());
            }
        }
    }
    if (SEPPlacementRock && IsValid(SEPPlacementRock))
    {
        // 无条件清理：凡是 mNodeActor 指向本节点、但不是当前 SEPPlacementRock
        // 的岩石（典型=旧存档跑飞世界原点的那块），一律销毁，杜绝"原点一堆挖不了的石头"。
        if (UWorld* CleanWorld = GetWorld())
        {
            for (TActorIterator<AFGNodeMeshActor> It(CleanWorld); It; ++It)
            {
                AFGNodeMeshActor* R = *It;
                if (R && R != SEPPlacementRock && IsValid(R) && R->mNodeActor.Get() == Node)
                {
                    UE_LOG(LogSEPNodeBuildable, Warning,
                        TEXT("[SEPNodeBuild] '%s' CLEANUP stray owned rock %s @ %s -> Destroy"),
                        *SEPNodeResourceKey.ToString(), *R->GetName(),
                        *R->GetActorLocation().ToCompactString());
                    R->Destroy();
                }
            }
        }
        // ：复用孤儿岩石时位置可能还是旧存档坐标（节点位置可能变了）
        // ⇒ 强制同步到节点位置，保证岩石长在节点上。
        SEPPlacementRock->SetActorLocation(Node->GetActorLocation());
        SEPPlacementRock->SetNodeActor(Node);
        SEPSetRockNodeActor(SEPPlacementRock, Node);   // 16:3x 补（同上：SetNodeActor 空桩）
        SEPSetNodeMeshActor(Node, SEPPlacementRock);   // 节点→岩石（mMeshActor 反射写）

        // 诊断（原版交互沿 mNodeActor 找节点验证）：反射写软指针后
        // 读回并检查是否真的解析成对象。FSoftObjectPtr 若停在路径字符串未解析状态，
        // 真 dll 的 UpdateBestUsableActor 沿它找节点会失败 ⇒ 装饰（岩石全对仍无效）。
        if (FSoftObjectProperty* CheckProp =
                FindFProperty<FSoftObjectProperty>(SEPPlacementRock->GetClass(), TEXT("mNodeActor")))
        {
            const FSoftObjectPtr CheckPtr =
                CheckProp->GetPropertyValue_InContainer(SEPPlacementRock);
            UObject* Resolved = CheckPtr.LoadSynchronous();
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] '%s' mNodeActor CHECK: path=%s resolved=%s sameAsNode=%d"),
                *SEPNodeResourceKey.ToString(), *CheckPtr.ToSoftObjectPath().ToString(),
                Resolved ? *Resolved->GetName() : TEXT("NULL"),
                (Resolved == static_cast<UObject*>(Node)) ? 1 : 0);
        }
        SEPPlacementRock->OverrideMeshAndMaterials(
            Node,
            TSubclassOf<UFGResourceDescriptor>(SEPResourceClass),
            TSubclassOf<UFGResourceDescriptor>(SEPResourceClass));
        // 兜底手动换网格（同新建路径，OverrideMeshAndMaterials 蓝图覆写可能不绑定）。
        if (UStaticMeshComponent* RockMesh = SEPPlacementRock->GetStaticMeshComponent())
        {
            if (!RockMesh->GetStaticMesh())
            {
                FSEPNodeVisual SEPVisual;
                if (SEPFindNodeVisual(SEPNodeResourceKey, SEPVisual) && SEPVisual.Mesh)
                {
                    // 与新建路径对齐：Mobility 必须 Movable（Static 运行时
                    // SetStaticMesh 被引擎拒 ret=0）+ 相对位置/缩放（否则岩石 1:1 原始尺寸
                    // 偏移离谱）。读档路径此前两样都缺（只有 SetStaticMesh+SetMaterial）。
                    RockMesh->SetMobility(EComponentMobility::Movable);
                    RockMesh->SetStaticMesh(SEPVisual.Mesh);
                    for (int32 i = 0; i < SEPVisual.Materials.Num(); ++i)
                    {
                        if (SEPVisual.Materials[i])
                        {
                            RockMesh->SetMaterial(i, SEPVisual.Materials[i]);
                        }
                    }
                    // 同新建路径根因修复：root 组件上 SetRelativeLocation 会在
                    // SetActorLocation(节点) 之后又把岩石 actor 搬到世界原点（Offset 值）。
                    // ⇒ 缩放留组件，位置改 actor 级 = 节点 + 视觉偏移。
                    RockMesh->SetRelativeScale3D(SEPVisual.Scale3D());
                    SEPPlacementRock->SetActorLocation(Node->GetActorLocation() + SEPVisual.Offset);
                    RockMesh->RecreatePhysicsState();
                    UE_LOG(LogSEPNodeBuildable, Warning,
                        TEXT("[SEPNodeBuild] '%s' restore: rock mesh MANUALLY set %s (rock @ %s, vanilla collision kept)"),
                        *SEPNodeResourceKey.ToString(), *SEPVisual.Mesh->GetName(),
                        *SEPPlacementRock->GetActorLocation().ToCompactString());
                }
            }
        }
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' restore: VANILLA NodeMeshActor re-attached %s"),
            *SEPNodeResourceKey.ToString(), *SEPPlacementRock->GetName());
        // 双石堆修复：读档路径同样立即隐藏原版岩石（视觉归 SEPPreviewMesh，
        // 碰撞保留——手挖 trace/mNodeActor 转发不受 HiddenInGame 影响）。ALIGN 轮询会再补一次。
        SEPPlacementRock->SetActorHiddenInGame(true);
    }

    // 修正：交互盒**必须等岩石就位后**再确保（岩石 spawn 前调用
    // 拿不到 bounds ⇒ fallback 固定值 ⇒ 盒子位置错）。现在岩石已复用/spawn+互指+换网格，
    // SEPPlacementRock 有效 ⇒ 交互盒用岩石真实 bounds 生成。
    SEPEnsureNodeInteractBox(Node, SEPPlacementRock);

    // （PEP OCR 实证）：读档恢复的节点同样**配对进管理器**（同新建路径）。
    SEPRegisterNodeToManager(Node, SEPPlacementRock);

    // ④ 氮气：核心 + 卫星是一体的，单独补（绝不挪卫星）。
    if (SEPNodeResourceKey == FName(TEXT("Nitrogen")))
    {
        SEPRestoreNitrogenRig();
    }

    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] '%s' state restored: class=%s left=%s purity=%d"),
        *SEPNodeResourceKey.ToString(),
        Node->GetResourceClass() ? *Node->GetResourceClass()->GetName() : TEXT("NULL"),
        PlainNode ? *PlainNode->GetResourcesLeftText().ToString() : TEXT("n/a"),
        PlainNode ? (int32)PlainNode->GetResourcePurity() : -1);

    // 诊断（读档后装饰根因排查）：盘点世界里全部 NodeMeshActor，
    // 打 mNodeActor 指向 + 位置 + 网格，一眼看出存档旧岩石 vs restore 新岩石是否错配。
    // 症状：同一节点附近有两块岩石（旧的无互指/无网格 + 新的有互指），准星 trace 命中
    // 先碰到的旧岩石 ⇒ 交互断链 ⇒ 装饰。
    if (UWorld* DiagWorld = GetWorld())
    {
        int32 RockCount = 0;
        for (TActorIterator<AFGNodeMeshActor> It(DiagWorld); It; ++It)
        {
            AFGNodeMeshActor* R = *It;
            if (!IsValid(R))
            {
                continue;
            }
            ++RockCount;
            const AFGResourceNodeBase* OwnedNode = R->mNodeActor.Get();
            UStaticMeshComponent* RMC = R->GetStaticMeshComponent();
            const FVector RLoc = R->GetActorLocation();
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] ROCKDIAG[%d] %s @(%s) mNodeActor=%s mesh=%s nodeDist2D=%.0f"),
                RockCount, *R->GetName(), *RLoc.ToCompactString(),
                OwnedNode ? *OwnedNode->GetName() : TEXT("NULL"),
                (RMC && RMC->GetStaticMesh()) ? *RMC->GetStaticMesh()->GetName() : TEXT("NULL"),
                (OwnedNode && Node) ? FVector::Dist2D(RLoc, Node->GetActorLocation()) : -1.f);
        }
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] ROCKDIAG total=%d rocks in world"), RockCount);
    }

    // 诊断（岩石全对但交互仍断排查）：节点的交互盒状态。
    // 原版手挖链路 = 准星 Interact trace 命中**节点 actor 上的 mBoxComponent**（Owner=节点
    // 有 IFGUseableInterface）⇒ UpdateUseState。岩石 mesh 只是视觉（Owner=NodeMeshActor，
    // 无交互接口）。读档后 mBoxComponent 是否注册/响应 Interact 通道 = 交互成败关键。
    {
        TArray<UPrimitiveComponent*> PrimComps;
        Node->GetComponents<UPrimitiveComponent>(PrimComps);
        for (int32 pi = 0; pi < PrimComps.Num(); ++pi)
        {
            UPrimitiveComponent* PC = PrimComps[pi];
            if (!PC)
            {
                continue;
            }
            const FName PCName = PC->GetFName();
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] NODEDIAG '%s' comp=%s enabled=%d profile=%s registered=%d visResp=%d intResp=%d worldStaticResp=%d bounds=%s"),
                *SEPNodeResourceKey.ToString(), *PCName.ToString(),
                static_cast<int32>(PC->GetCollisionEnabled()),
                *PC->GetCollisionProfileName().ToString(),
                PC->IsRegistered() ? 1 : 0,
                static_cast<int32>(PC->GetCollisionResponseToChannel(ECC_Visibility)),
                static_cast<int32>(PC->GetCollisionResponseToChannel(ECC_GameTraceChannel13)),
                static_cast<int32>(PC->GetCollisionResponseToChannel(ECC_WorldStatic)),
                *PC->Bounds.BoxExtent.ToCompactString());
        }
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] NODEDIAG '%s' total=%d primitive components on node"),
            *SEPNodeResourceKey.ToString(), PrimComps.Num());
    }
}

void AFGSEPNodeBuildable::SEPRestoreNitrogenRig()
{
    AFGResourceNodeFrackingCore* Core = Cast<AFGResourceNodeFrackingCore>(SEPUnderlyingNode);
    if (!Core || !SEPResourceClass)
    {
        UE_LOG(LogSEPNodeBuildable, Error,
            TEXT("[SEPNodeBuild] nitrogen reload: underlying node is not a fracking core (%s)"),
            SEPUnderlyingNode ? *SEPUnderlyingNode->GetClass()->GetName() : TEXT("NULL"));
        return;
    }

    const TSubclassOf<UFGResourceDescriptor> Wrapped = SEPWrapResourceClass(SEPResourceClass);
    UWorld* World = GetWorld();

    int32 Valid = 0;
    for (int32 Index = SEPNitroSatellites.Num() - 1; Index >= 0; --Index)
    {
        AFGResourceNodeFrackingSatellite* Sat = SEPNitroSatellites[Index];
        if (!Sat || !IsValid(Sat) || Sat->GetWorld() != World)
        {
            SEPNitroSatellites.RemoveAt(Index);
            continue;
        }

        // 绝不 SetActorLocation：卫星的位置是存档原样恢复的。
        // 以前每次读档都重新随机一套新偏移 ⇒ 站在旧卫星上的抽取器看起来跑位了。
        Sat->InitResource(Wrapped, EResourceAmount::RA_Infinite, SEPResolvedPurity(SEPNodePurity));
        Sat->mCanPlacePortableMiner = false;

        // mCore 是 `EditInstanceOnly`（FGResourceNodeFrackingSatellite.h:71）⇒ 读档必丢，
        // 不补就会刷 `Fracking satellite ... has no core`，而且属于不了这口井（加压器激活不到）。
        Core->RegisterSatellite(Sat);
        SEPFixupNitroSatellite(Sat, Core, Valid);
        ++Valid;
    }

    // ★11-30 18:3x ：老存档里卫星不齐时**补到 4 颗**。
    //   旧逻辑是 Valid > 0 就 return —— 只要还剩 1 颗就当成"齐了"，
    //   于是老存档（早期版本只存了 1~2 颗引用）永远停在 1~2 颗，玩家看到的就是残井。
    //   现在只有**满 4 颗**才算齐；不齐则走 SEPBuildNitrogenRig 补建（那边只补差额、
    //   且跳过与已有卫星重叠的偏移，不会重复堆叠、也不会把已有卫星挪位置）。
    if (Valid >= SEPNitroField::SatelliteCount)
    {
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] nitrogen reload: %d/%d satellite(s) re-attached in place (core %s, offsets kept)"),
            Valid, SEPNitroField::SatelliteCount, *Core->GetName());
        return;
    }

    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] nitrogen reload: only %d/%d satellite(s) alive -> topping up the rest"),
        Valid, SEPNitroField::SatelliteCount);

    // 老存档（卫星引用没进存档）：按持久化的偏移重建，偏移存过就不随机。
    SEPBuildNitrogenRig(Core);
}

void AFGSEPNodeBuildable::SEPBuildNodeProbe()
{
    if (!SEPUnderlyingNode)
    {
        return;
    }

    // ：氮气也照常建探针 —— 主节点外观在建造物自己身上，
    // 探针就是玩家瞄准、矿机/增压器命中的对象（建造态建造物碰撞盒是关的，不抢射线）。
    if (SEPNodeProbe && SEPNodeProbe->IsValidLowLevelFast())
    {
        SEPNodeProbe->DestroyComponent();
        SEPNodeProbe = nullptr;
    }

    // 探针覆盖**整个网格高度**（不再只占上半部）。
    // 原因：上半部只有百来 uu 时，增压器/抽器的放置射线几乎打不中那条细缝 ——
    // 主节点的资源井放不上去。现在建造态建造物碰撞盒完全关掉，
    // 整块体积都归探针，射线怎么瞄都能落在核心 actor 上。
    // 三改定稿（问题3便携矿机掉地基/空气墙来回反复后）：
    // · 探针高度恢复**全网格**（薄盘会让便携矿机放置射线瞄不中 ⇒ 掉地基/放不上）；
    // · `SEPMakeNodeFloor` 的 ECC_Pawn 保持 **Ignore** ⇒ 全高盒也不挡玩家（空气墙不再回归）；
    // · 便携矿机/矿机放置射线（Visibility）命中全高探针 ⇒ 认节点 ⇒ 落到 GetPlacementLocation
    // （= 网格顶面）⇒ 骑在节点上。
    // 定稿（整体范围应该包裹整个节点，XYZ 高度不用超出它的位置，
    // 交互时不对准这个范围就不会交互到）：
    // 探针 = **节点网格的实际 AABB**，不缩不小、不超出：
    // · 半径 = SEPMeshRadiusXY（网格最远水平角距离）⇒ 放置/交互对准网格任意部位都命中；
    // · 半高 = 网格厚度/2，中心 = 网格几何中心 ⇒ 竖直范围正好 [SEPMeshBottomZ, SEPMeshTopZ]。
    // 节点 actor 落在网格**顶面**（SEPMeshTopZ），所以探针相对位置 Z = -MeshHeight/2
    // （把中心从顶面挪回网格中心），半高 = MeshHeight/2 ⇒ 覆盖 [Bottom, Top]。
    // 效果：准星对准节点本体（网格覆盖范围）才交互/放置；站节点顶面之上、旁边都不命中。
    const float MeshHeight = FMath::Max(SEPMeshTopZ - SEPMeshBottomZ, 30.f);
    const float ProbeHalfHeight = MeshHeight * 0.5f;
    const float ProbeRadius = FMath::Max(SEPMeshRadiusXY, 80.f);

    USceneComponent* NodeRoot = SEPUnderlyingNode->GetRootComponent();
    SEPNodeProbe = NewObject<UBoxComponent>(SEPUnderlyingNode, TEXT("SEPNodeProbe"));
    if (NodeRoot)
    {
        SEPNodeProbe->SetupAttachment(NodeRoot);
    }
    SEPNodeProbe->RegisterComponent();
    SEPNodeProbe->SetBoxExtent(FVector(ProbeRadius, ProbeRadius, ProbeHalfHeight));

    // 复盘：本函数是**死代码**（全工程零调用者），曾经把 Snap 球创建写在
    // 这里 ⇒ 编译进 obj 但被 /OPT:REF 裁掉 ⇒ dll 里标记消失、运行时也不生效。
    // Snap 球已移到活路径 SEPEnsureNodeInteractBox()（SEPNodeBuildable.cpp:180）。
    // 定稿（探针盒别用网格厚度/2 从网格底部往上算，
    // 让顶面刚好贴矿石堆真正的最高点）：
    // 节点 actor 现在落在**网格顶面**（GroundZ+SEPMeshTopZ，见对齐逻辑）。
    // 探针中心放在节点位置下方 `MeshHeight/2`、半高 `MeshHeight/2`
    // ⇒ 盒顶 = 节点位置 = 网格顶面 = 矿石堆最高点；盒底 = 顶面 - MeshHeight（网格底部）。
    // ⇒ 便携矿机吸附命中点 Z = 探针盒顶 = 矿石堆最高点，不再悬空。
    SEPNodeProbe->SetRelativeLocation(FVector(0.f, 0.f, -MeshHeight * 0.5f));
    SEPNodeProbe->SetRelativeRotation(FRotator::ZeroRotator);
    // 探针即机器碰撞箱：QueryAndPhysics 给矿机一个实体落点（挡物理/世界、只放过 Pawn/Camera），
    // 矿机放置后稳稳停在节点顶部，不再穿过节点掉到地基；同时挡住载具/其它物体，
    // 但玩家能直接穿过去，不会在节点外圈多一圈空气墙（见 SEPMakeNodeFloor）。
    SEPMakeNodeFloor(SEPNodeProbe);
    // 拆除态下探针必须是关的（拆除射线要打中建造物，见 SEPApplyCollisionMode）。
    if (SEPDismantleModeActive)
    {
        SEPNodeProbe->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    }
    SEPNodeProbe->SetVisibility(false);
    SEPNodeProbe->SetHiddenInGame(true);

    // 诊断（指引）：显式 ECC_Visibility trace 打探针，
    // 打印 HitActor 名字验证Visibility 是否真 Block + 探针是否真可命中。
    // · 空 = 通道被滤（profile/object type 问题）
    // · 有名字但便携矿机还飘 = 纯高度问题（落点 Z 偏移）
    {
        UWorld* W = GetWorld();
        if (W && SEPUnderlyingNode)
        {
            const FVector ProbeCenter = SEPNodeProbe->GetComponentLocation();
            FHitResult Hit;
            FCollisionQueryParams QP(TEXT("SEPProbeDiag"), /*bTraceComplex*/ false);
            QP.AddIgnoredActor(this);
            QP.AddIgnoredActor(SEPUnderlyingNode.Get());
            const bool bHit = W->LineTraceSingleByChannel(
                Hit, ProbeCenter + FVector(0.f, 0.f, 200.f), ProbeCenter - FVector(0.f, 0.f, 200.f),
                ECC_Visibility, QP);
            UE_LOG(LogSEPNodeBuildable, Warning,
                TEXT("[SEPNodeBuild] '%s' probe Visibility diag: hit=%d actor=%s comp=%s (probe@%s)"),
                *SEPNodeResourceKey.ToString(), bHit ? 1 : 0,
                bHit && Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("none"),
                bHit && Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("none"),
                *ProbeCenter.ToCompactString());
        }
    }
}


void AFGSEPNodeBuildable::SEPBuildNitrogenRig(AFGResourceNodeFrackingCore* Core)
{
    UWorld* World = GetWorld();
    if (!World || !Core)
    {
        UE_LOG(LogSEPNodeBuildable, Error,
            TEXT("[SEPNodeBuild] nitrogen: core node missing -> satellites NOT created"));
        return;
    }

    UClass* SatCls = LoadClass<AFGResourceNodeFrackingSatellite>(
        nullptr, GSEPNitroSatelliteBlueprintPath);
    if (!SatCls)
    {
        UE_LOG(LogSEPNodeBuildable, Error,
            TEXT("[SEPNodeBuild] could not load %s -> nitrogen has no satellites"),
            GSEPNitroSatelliteBlueprintPath);
        return;
    }

    // 诊断：原版核心 actor 自己到底画不画东西（决定我们中间那块岩锥会不会和它重叠）。
    {
        TArray<UPrimitiveComponent*> CorePrims;
        Core->GetComponents<UPrimitiveComponent>(CorePrims);
        int32 CoreMeshes = 0;
        for (UPrimitiveComponent* Comp : CorePrims)
        {
            UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Comp);
            if (SMC && SMC->GetStaticMesh())
            {
                ++CoreMeshes;
                UE_LOG(LogSEPNodeBuildable, Warning,
                    TEXT("[SEPNodeBuild] nitrogen core comp '%s' mesh=%s visible=%d hidden=%d"),
                    *SMC->GetName(), *SMC->GetStaticMesh()->GetName(),
                    SMC->IsVisible() ? 1 : 0, SMC->bHiddenInGame ? 1 : 0);
            }
        }
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] nitrogen core '%s' has %d rendered mesh component(s) of %d primitive(s)"),
            *Core->GetName(), CoreMeshes, CorePrims.Num());
    }

    // ：别再这样修了，直接去把原版的氮气节点搬过来+建造后看不见。
    // 上一版把主节点外观挂到核心 actor 上，结果新组件是 Static 而核心根节点是 Movable，
    // 引擎直接拒绝 Attach（实证 `AttachTo: ... is not static, cannot attach ... Aborting`）
    // ⇒ 整个节点彻底看不见。这里回退：主节点外观仍然由**建造物自己的预览网格**画
    // （它就是原版那块 SM_FrackingNode_Mid_01 岩锥），碰撞盒也和它对齐，拆除才瞄得准。

    const FName Tag = SEPNodeTagFor(this);
    const FVector BaseLoc = GetActorLocation();
    // 卫星是**地面装置**，直接坐在建造物所在的那层地基上（actor 原点就在地基面）。
    // 之前按网格中线抬高 ~81uu，结果四个卫星全悬空、看着像没生成（ 没显示）。
    const float RelZ = 0.f;

    // ★11-30 18:3x 补齐模式：
    //   本函数现在既能"从零建整套"，也能"给老存档补差额"。
    //   先数已存活的卫星，只补 SatelliteCount - Alive 颗；已经齐了就直接返回，
    //   绝不重复堆叠（旧版读档路径只要 Valid>0 就 return，导致永远停在 1~2 颗）。
    int32 AliveSats = 0;
    for (const TObjectPtr<AFGResourceNodeFrackingSatellite>& S : SEPNitroSatellites)
    {
        if (S && IsValid(S) && S->GetWorld() == World)
        {
            ++AliveSats;
        }
    }
    const int32 NeedSats = FMath::Max(0, SEPNitroField::SatelliteCount - AliveSats);
    if (NeedSats == 0)
    {
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] nitrogen: %d/%d satellite(s) already present -> nothing to top up"),
            AliveSats, SEPNitroField::SatelliteCount);
        return;
    }

    // ：子节点要在 7×7 范围内，不要超出+放置出来的要和全息投影一致。
    // ⇒ 偏移一律由 SEPNitroField::GenerateSatelliteOffsets() 产生（预览也调它，同一份算法），
    // 并且优先取全息图刚刚摆出的那一组 —— 玩家看到什么，造出来就是什么。
    float SatHalfSize = 0.f;
    if (UStaticMesh* SatMeshForBounds = LoadObject<UStaticMesh>(nullptr, GSEPNitroSatelliteMeshPath))
    {
        const FBoxSphereBounds SB = SatMeshForBounds->GetBounds();
        SatHalfSize = FMath::Max(SB.BoxExtent.X, SB.BoxExtent.Y);
    }
    // 拿不到网格时按 500uu 估（宁可小一点也不要越过场地边缘掉海里）。

    TArray<FVector> SatelliteOffsets;
    const bool bFromHolo = SEPNitroField::ConsumeHoloLayout(GetActorLocation(), SatelliteOffsets)
        && SatelliteOffsets.Num() == SEPNitroField::SatelliteCount;
    // 读档/重建时优先用**存档里那一组**（ 深夜）：
    // 报每次加载存档后，卫星上的资源提取器位置发生偏移——
    // 根因就是这里以前只要没有全息图就无条件重新随机，卫星全换位置，
    // 而抽取器还钉在旧卫星的坐标上。
    const bool bFromSaved = !bFromHolo
        && SEPNitroSatelliteOffsets.Num() == SEPNitroField::SatelliteCount;
    if (bFromSaved)
    {
        SatelliteOffsets = SEPNitroSatelliteOffsets;
    }
    if (SatelliteOffsets.Num() != SEPNitroField::SatelliteCount)
    {
        SEPNitroField::GenerateSatelliteOffsets(SatHalfSize > 0.f ? SatHalfSize : 500.f, SatelliteOffsets);
    }
    // 立刻记进存档（这里存的是**未旋转**的原始偏移，yaw 在下面生成循环里统一施加）。
    SEPNitroSatelliteOffsets = SatelliteOffsets;

    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] nitrogen layout: %d satellite(s) %s (half %.0f uu, field half %.0f uu)"),
        SatelliteOffsets.Num(),
        bFromHolo ? TEXT("taken from the hologram preview")
                  : (bFromSaved ? TEXT("restored from save (deterministic)") : TEXT("randomised (first build)")),
        SatHalfSize, SEPNitroField::HalfSize);

    int32 SpawnedSats = 0;
    for (int32 Index = 0; Index < SatelliteOffsets.Num() && SpawnedSats < NeedSats; ++Index)
    {
        // 偏移直接复用（来自预览或刚随机出来的那一组），已保证落在 7×7 场地内。
        FVector Off = SatelliteOffsets[Index];

        // 全息图的卫星幽灵是挂在 root 上的，玩家旋转全息图时它会跟着转；
        // 实建这边是加世界坐标偏移，必须同样按 yaw 转一下才看到什么造什么。
        const FRotator ActorRot = GetActorRotation();
        if (!FMath::IsNearlyZero(ActorRot.Yaw))
        {
            Off = FRotator(0.f, ActorRot.Yaw, 0.f).RotateVector(Off);
            // 转完之后角落可能越界，再夹一次（同一套夹紧规则）。
            SEPNitroField::ClampOffsetToField(Off, SatHalfSize > 0.f ? SatHalfSize : 500.f);
        }

        const FVector WantLoc = BaseLoc + Off + FVector(0.f, 0.f, RelZ);

        // ★补建时跳过"已经有卫星站着"的位置：老存档可能只存活一两颗，
        //   若照搬整套偏移会在同一处再叠一颗（两颗互相挤、抽取器指向也乱）。
        bool bOccupied = false;
        for (const TObjectPtr<AFGResourceNodeFrackingSatellite>& S : SEPNitroSatellites)
        {
            if (S && IsValid(S)
                && FVector::DistSquared2D(S->GetActorLocation(), WantLoc) < 400.f * 400.f)
            {
                bOccupied = true;
                break;
            }
        }
        if (bOccupied)
        {
            continue;
        }

        FTransform Xf = GetActorTransform();
        Xf.SetTranslation(WantLoc);

        FActorSpawnParameters Params;
        Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        Params.Owner = this;

        AFGResourceNodeFrackingSatellite* Sat =
            World->SpawnActor<AFGResourceNodeFrackingSatellite>(SatCls, Xf, Params);
        if (!Sat)
        {
            UE_LOG(LogSEPNodeBuildable, Error,
                TEXT("[SEPNodeBuild] failed to spawn nitrogen satellite %d"), Index);
            continue;
        }

        Sat->Tags.AddUnique(Tag);
        Sat->InitResource(
            SEPWrapResourceClass(SEPResourceClass), EResourceAmount::RA_Infinite,
            SEPResolvedPurity(SEPNodePurity));
        // 氮气只给资源井抽取器，不给便携矿机 / 手挖。
        Sat->mCanPlacePortableMiner = false;
        Sat->SetIsOccupied(false);

        // 卫星的修复工作（mCore 指向 + 自带网格 + 碰撞）统一走 SEPFixupNitroSatellite，
        // 读档重建时也复用它，避免两处逻辑走偏。
        Core->RegisterSatellite(Sat);
        SEPFixupNitroSatellite(Sat, Core, Index);

        SEPNitroSatellites.Add(Sat);
        ++SpawnedSats;
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] nitrogen satellite %d at offset (%.0f, %.0f) [%d/%d of this top-up]"),
            Index, Off.X, Off.Y, SpawnedSats, NeedSats);
    }

    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] nitrogen rig ready: core %s + %d satellites (field %.0f x %.0f uu)"),
        *Core->GetName(), SEPNitroSatellites.Num(),
        SEPNitroField::HalfSize * 2.f, SEPNitroField::HalfSize * 2.f);
}

void AFGSEPNodeBuildable::SEPFixupNitroSatellite(
    AFGResourceNodeFrackingSatellite* Sat, AFGResourceNodeFrackingCore* Core, int32 Index)
{
    if (!Sat || !Sat->IsValidLowLevelFast())
    {
        return;
    }

    // ① mCore 指向（修矿井放不上去）
    // 原版卫星的 `mCore` 是 `EditInstanceOnly` 私有字段 —— 只有**手工摆在地图上**的卫星
    // 才在编辑器里指向核心。运行时 spawn 的卫星 mCore 是空的，原版自己就刷
    // `Fracking satellite BP_FrackingSatellite_C_xxx has no core`（实证，每个 3 次）。
    // 后果：卫星不属于任何一口井（加压器激活不到）＋ `CanPlaceResourceExtractor()`
    // 可能直接拒绝 ⇒ 放不上资源井抽取器。这里用反射补上。
    if (Core)
    {
        if (FObjectProperty* CoreProp =
                FindFProperty<FObjectProperty>(Sat->GetClass(), TEXT("mCore")))
        {
            CoreProp->SetObjectPropertyValue_InContainer(Sat, Core);
        }
        else
        {
            UE_LOG(LogSEPNodeBuildable, Error,
                TEXT("[SEPNodeBuild] satellite class %s has no 'mCore' property -> extractors may refuse"),
                *Sat->GetClass()->GetName());
        }
    }

    // ② 卫星蓝图**自己没有网格组件**（和核心一样 0 个 primitive），
    // 所以之前怎么 SetVisibility 都看不见 —— 的卫星节点没出来就是这个。
    // ⇒ 自己挂一个静态网格画出来，并给它碰撞（建造枪要能瞄准它才能放抽取器）。
    UStaticMesh* SatMesh = LoadObject<UStaticMesh>(nullptr, GSEPNitroSatelliteMeshPath);
    UMaterialInterface* SatMat =
        LoadObject<UMaterialInterface>(nullptr, GSEPNitroSatelliteMaterialPath);

    int32 ExistingMeshComps = 0;
    TArray<UPrimitiveComponent*> Prims;
    Sat->GetComponents<UPrimitiveComponent>(Prims);
    for (UPrimitiveComponent* Comp : Prims)
    {
        if (!Comp)
        {
            continue;
        }
        // 蓝图自带的组件也强制可见（万一某个版本改成自带网格）。
        Comp->SetVisibility(true, /*bPropagateToChildren*/ true);
        Comp->SetHiddenInGame(false);
        if (UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Comp))
        {
            SMC->bDisallowNanite = true;
            if (SMC->GetStaticMesh())
            {
                ++ExistingMeshComps;
                if (SatMat)
                {
                    const int32 NumSlots = FMath::Max(SMC->GetNumMaterials(), 1);
                    for (int32 Slot = 0; Slot < NumSlots; ++Slot)
                    {
                        SMC->SetMaterial(Slot, SatMat);
                    }
                }
            }
        }
    }

    if (ExistingMeshComps > 0)
    {
        return;
    }

    if (!SatMesh)
    {
        UE_LOG(LogSEPNodeBuildable, Error,
            TEXT("[SEPNodeBuild] could not load satellite mesh %s -> satellite stays invisible"),
            GSEPNitroSatelliteMeshPath);
        return;
    }

    UStaticMeshComponent* SMC = NewObject<UStaticMeshComponent>(Sat, TEXT("SEPNitroSatelliteMesh"));
    USceneComponent* Root = Sat->GetRootComponent();
    if (Root)
    {
        SMC->SetupAttachment(Root);
    }
    // 顺序按本项目踩过的坑：Nanite → Mobility → 碰撞 → RegisterComponent。
    SMC->bDisallowNanite = true;
    SMC->SetMobility(EComponentMobility::Movable);
    SMC->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    SMC->RegisterComponent();
    SMC->SetStaticMesh(SatMesh);
    if (SatMat)
    {
        SMC->SetMaterial(0, SatMat);
    }
    // 卫星网格同样只挡 Visibility：卫星是铺在地上的装置，用 BlockAll 会给玩家
    // 加四道看不见的墙（同主节点探针， 空气墙）。
    SEPMakeTraceOnly(SMC);
    SMC->SetVisibility(true, /*bPropagateToChildren*/ true);
    SMC->SetHiddenInGame(false);
    if (!Root)
    {
        Sat->SetRootComponent(SMC);
    }

    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] satellite %d: blueprint had no mesh -> added own (%s, %s)"),
        Index, *SatMesh->GetName(), SatMat ? *SatMat->GetName() : TEXT("<no mat>"));
}

void AFGSEPNodeBuildable::SEPDestroyUnderlyingNode()
{
    // 氮气：卫星跟主节点是一体的，拆建造物时一并清掉（否则会留下能采的幽灵卫星井）。
    for (TObjectPtr<AFGResourceNodeFrackingSatellite>& Sat : SEPNitroSatellites)
    {
        if (Sat && Sat->IsValidLowLevelFast())
        {
            Sat->Destroy();
        }
    }
    SEPNitroSatellites.Reset();
    // 每次**建造**位置随机的规则靠这里保证：拆掉重放会重新随机，
    // 但同一栋建筑读档永远照抄存档里那一组偏移。
    SEPNitroSatelliteOffsets.Reset();

    if (SEPNodeProbe)
    {
        SEPNodeProbe->DestroyComponent();
        SEPNodeProbe = nullptr;
    }
    // ：伴生岩石（放置锚）单独销毁并清引用（读档防残留）。
    if (SEPPlacementRock && SEPPlacementRock->IsValidLowLevelFast())
    {
        SEPPlacementRock->Destroy();
        SEPPlacementRock = nullptr;
    }
    if (SEPUnderlyingNode)
    {
        // 修拆除后地面残留混凝土贴花：
        // 原版资源节点（BP_ResourceNode 蓝图）会挂 `UDecalComponent` 地面标记，
        // 它**不是 UPrimitiveComponent**（是 USceneComponent 子类），所以
        // `SEPRestoreNodeRuntimeState`/`SEPSpawnUnderlyingNode` 里隐藏原组件的循环
        // 永远扫不到它 ⇒ 贴花一直留在地面上（哪怕节点被隐藏/销毁）。
        // ⇒ 拆节点前先清掉节点身上的贴花组件；同时把独立岩石 actor
        // （AFGNodeMeshActor，可能也带贴花）一起销毁。
        TArray<UDecalComponent*> Decals;
        SEPUnderlyingNode->GetComponents<UDecalComponent>(Decals);
        for (UDecalComponent* Decal : Decals)
        {
            if (Decal)
            {
                Decal->DestroyComponent();
            }
        }
        // 独立岩石 actor：新建路径在 SEPAlignUnderlyingNodeToHologram 里 SetActorHiddenInGame(true)，
        // 但拆除时若只销毁节点 actor，岩石 actor 是顶层 actor、不会跟着销毁 ⇒ 残留。
        if (AActor* RockActor = SEPFindNodeMeshActor(SEPUnderlyingNode))
        {
            RockActor->Destroy();
        }

        // 把放射源摘掉再销毁节点：铀节点拆了以后不能还留着辐射
        // （子系统虽然会在 OnActorDestroyed 里清，但那是广播时序，不保证先于我们）。
        // ⚠️ EndPlay（关图/读档）时 GetWorld() 可能已经是 nullptr，
        // 而 `AFGRadioactivitySubsystem::Get(nullptr)` 内部会解引用 world —— 必须先判空。
        UWorld* RadioWorld = GetWorld();
        if (AFGRadioactivitySubsystem* Radio = RadioWorld ? AFGRadioactivitySubsystem::Get(RadioWorld) : nullptr)
        {
            Radio->RemoveEmitters(SEPUnderlyingNode);
        }
        SEPUnderlyingNode->Destroy();
        SEPUnderlyingNode = nullptr;
    }
}

// --------------------------------------------------------------------------- //
// IFGExtractableResourceInterface
// --------------------------------------------------------------------------- //
void AFGSEPNodeBuildable::SetIsOccupied(bool occupied)
{
    SEPOccupied = occupied;
    UE_LOG(LogSEPNodeBuildable, Warning,
        TEXT("[SEPNodeBuild] '%s' SetIsOccupied(%d) <- a miner/pump claimed this node"),
        *SEPNodeResourceKey.ToString(), occupied ? 1 : 0);
}

bool AFGSEPNodeBuildable::IsOccupied() const
{
    return SEPOccupied;
}

bool AFGSEPNodeBuildable::CanBecomeOccupied() const
{
    return true;
}

bool AFGSEPNodeBuildable::HasAnyResources() const
{
    return true;   // 无限
}

TSubclassOf<UFGResourceDescriptor> AFGSEPNodeBuildable::GetResourceClass() const
{
    // 只打前 3 次：矿机/建造枪会反复问。
    static int32 GAsked = 0;
    if (GAsked < 3)
    {
        ++GAsked;
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' GetResourceClass() -> %s (ask #%d)"),
            *SEPNodeResourceKey.ToString(),
            SEPResourceClass ? *SEPResourceClass->GetName() : TEXT("NULL"), GAsked);
    }
    // 必须走 SEPWrapResourceClass：直接 `return SEPResourceClass;` 会让 TSubclassOf
    // 在返回途中做被调用方的类型校验（生物质等非资源描述符会被清空）。
    return SEPWrapResourceClass(SEPResourceClass);
}

bool AFGSEPNodeBuildable::DoesContainResource(TSubclassOf<UFGResourceDescriptor> ResourceClass) const
{
    // ⚠️不能用 `SEPResourceClass == ResourceClass`：那会把两边都隐式转成 UClass*，
    // 而那个转换对非 UFGResourceDescriptor 子类一律返回 nullptr ⇒ 生物质/菌丝体
    // 会退化成 `nullptr == nullptr` 的偶然为真，其它情况又可能误判。
    // 这里统一提升到 UFGItemDescriptor 这一层再取裸指针：
    // 生物质/菌丝体/桶装物料都是 UFGItemDescriptor 子类，取出来是真类。
    UClass* Wanted = TSubclassOf<UFGItemDescriptor>(ResourceClass).Get();
    return SEPResourceClass && Wanted && SEPResourceClass.Get() == Wanted;
}

int32 AFGSEPNodeBuildable::ExtractResource(int32 amount)
{
    // 只打前 3 次，避免每分钟刷屏；有这条说明矿机确实在抽资源。
    static int32 GCalls = 0;
    if (GCalls < 3)
    {
        ++GCalls;
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' ExtractResource(%d) -> granted (call #%d)"),
            *SEPNodeResourceKey.ToString(), amount, GCalls);
    }
    return amount;   // 无限资源：要多少给多少
}

float AFGSEPNodeBuildable::GetExtractionSpeedMultiplier() const
{
    switch (SEPNodePurity)
    {
    case EResourcePurity::RP_Inpure: return 0.5f;
    case EResourcePurity::RP_Pure:   return 2.0f;
    default:                         return 1.0f;
    }
}

FVector AFGSEPNodeBuildable::GetPlacementLocation(const FVector& hitLocation) const
{
    // ★★11-26 03:24 落点归正
    //   旧实现直接返回 GetActorLocation() —— 那是**建造物原点**，只有在
    //   SEPAlignOffsetToGround 的 XY 修正（Offset.X -= B.Origin.X*ScaleXY）完全生效时
    //   才等于岩石的视觉中心。可是网格原点/缩放/原版 mPositionOffset 三者任何一个变
    //   （不同矿种、读档恢复、原版 NodeData 差异），视觉中心就和 actor 原点错开几十 uu，
    //   矿机/便携矿机落在 actor 原点 ⇒ 看起来"歪在一边"。
    //   ⇒ 改成用**可见网格的世界包围盒中心**定 XY（这才是玩家眼里的正中心），
    //     Z 仍取 actor 原点（= 贴地处理后的地面基准，矿机底座标高不能跟着网格中心跑）。
    FVector Loc = GetActorLocation();
    if (SEPPreviewMesh && SEPPreviewMesh->GetStaticMesh())
    {
        const FBoxSphereBounds B = SEPPreviewMesh->Bounds;
        const FVector Center = B.Origin;
        // 只有网格确实偏离时才纠（避免浮点噪声让落点每帧抖 0.0x uu）
        if (!FMath::IsNearlyEqual(static_cast<float>(Center.X), static_cast<float>(Loc.X), 1.f)
            || !FMath::IsNearlyEqual(static_cast<float>(Center.Y), static_cast<float>(Loc.Y), 1.f))
        {
            Loc.X = Center.X;
            Loc.Y = Center.Y;
        }
    }

    // 诊断：谁在问我们落点？打印 actor 原点 / 网格中心 / 最终落点，一眼看出有没有偏。
    static int32 GCalls = 0;
    if (GCalls < 8)
    {
        ++GCalls;
        UE_LOG(LogSEPNodeBuildable, Warning,
            TEXT("[SEPNodeBuild] '%s' GetPlacementLocation(hit=%s) actor=%s meshCenter=%s -> %s (call #%d)"),
            *SEPNodeResourceKey.ToString(), *hitLocation.ToCompactString(),
            *GetActorLocation().ToCompactString(),
            (SEPPreviewMesh && SEPPreviewMesh->GetStaticMesh())
                ? *SEPPreviewMesh->Bounds.Origin.ToCompactString() : TEXT("none"),
            *Loc.ToCompactString(), GCalls);
    }
    return Loc;
}

FRotator AFGSEPNodeBuildable::GetPlacementRotation(const FVector& hitLocation) const
{
    return GetActorRotation();
}

bool AFGSEPNodeBuildable::CanPlaceResourceExtractor() const
{
    return true;
}
