#include "SEPNodeRepairSubsystem.h"

#include "EngineUtils.h"                  // TActorIterator
#include "Kismet/GameplayStatics.h"       // GetAllActorsOfClass（替代 TActorIterator，规避 ABI 接口差异）
#include "UObject/ScriptInterface.h"      // FScriptInterface（反射读 mExtractableResource）
#include "UObject/UnrealType.h"            // FindFProperty / FIntProperty（读 mResourcesLeft）
#include "Engine/World.h"
#include "Misc/CoreDelegates.h"          // FTSTicker（替代 UTickableWorldSubsystem 的 Tick，规避 ABI）
#include "Containers/Ticker.h"           // FTSTicker::FDelegateHandle
#include "CollisionQueryParams.h"          // FCollisionQueryParams（孤儿节点贴地射线）
#include "TimerManager.h"                 // FTimerHandle / GetTimerManager
#include "Misc/Paths.h"                   // FPaths::ProjectModsDir（AllNodesPure 兼容检测）
#include "Stats/Stats.h"                  // TStatId / RETURN_QUICK_DECLARE_CYCLE_STAT（Tickable 子系统）
#include "SEPNodeBuildable.h"             // AFGSEPNodeBuildable
#include "SEPResourceNodes.h"             // SEPLoadNodeResourceClass
#include "Resources/FGResourceNode.h"     // AFGResourceNodeBase / GetResourceClassOriginal / AFGNodeMeshActor
#include "Buildables/FGBuildable.h"       // AFGBuildable（地基顶面探测）
#include "GameFramework/Actor.h"            // AActor（延迟对齐用的弱引用）
#include "Resources/FGResourceDescriptor.h"
#include "Resources/FGExtractableResourceInterface.h"
#include "Buildables/FGBuildableResourceExtractor.h"      // GetNumExtractedItemsPerCycle
#include "Buildables/FGBuildableResourceExtractorBase.h"
#include "FGInventoryComponent.h"         // GetInventoryStacks / FInventoryStack
#include "Resources/FGItemDescriptor.h"    // GetStackSize（堆叠上限）
#include "SEPNodeResourceDescriptors.h"   // SEPSepRegisterItemsInVanillaSystems（物品登记重试）
#include "SEPShop.h"                       // SEPSepDiagnoseShop（商店条目状态诊断）
#include "FGPortableMiner.h"               // AFGPortableMiner（落点诊断）
#include "FGSchematicManager.h"            // AFGSchematicManager（高纯里程碑购买状态）
#include "FGRecipeManager.h"               // AFGRecipeManager（补发高纯配方）
#include "SEPNodeBuildEntries.h"           // SEPSepNodeRecipeClasses（SEP 节点配方类清单）
#include "SEPNodeBuildData.h"              // USEPSepNodeRecipeBase（SEPResourceKey/SEPPurity）
#include "SEPMilestones.h"                 // USEPSepMilestone_PureNodes（高纯解锁里程碑类）

DEFINE_LOG_CATEGORY_STATIC(LogSEPRepair, Log, All);

namespace
{
    // ★AllNodesPure 兼容（2026-11-23）：孤儿节点修复同样用存档纯度显式 InitResource，
    // 会把 AllNodesPure 的 Pure 默认盖回放置档 ⇒ 与 SEPNodeBuildable 同款助手。
    static TEnumAsByte<EResourcePurity> SEPRepairResolvedPurity(TEnumAsByte<EResourcePurity> InPurity)
    {
        static const bool bAllNodesPureInstalled =
            FPaths::DirectoryExists(FPaths::ProjectModsDir() / TEXT("AllNodesPure"));
        return bAllNodesPureInstalled ? TEnumAsByte<EResourcePurity>(EResourcePurity::RP_Pure) : InPurity;
    }

    /** 认领半径：节点是玩家在这块地基上放的，正常距离几乎为 0，800uu 已经非常宽。 */
    constexpr float GSEPOrphanSearchRadius = 800.f;

    /** */

    /** */

    /**
 * 氮气专用半径：4 个卫星散落在 ±HalfSize(2800) 的方阵里，对角可达 ~3960uu，
 * 用 800 根本够不着 —— 这就是崩的是氮气抽取机的直接原因（抽取机站在卫星上）。
 */
    constexpr float GSEPNitroSearchRadius = 4500.f;

    /**
 * 把裸资源类包成原版 API 用的 `TSubclassOf<UFGResourceDescriptor>`。
 * 构造不做类型校验（SubclassOf.h L46），所以自建的生物质/菌丝体描述符也能塞进去。
 */
    TSubclassOf<UFGResourceDescriptor> SEPWrapClass(UClass* Cls)
    {
        return TSubclassOf<UFGResourceDescriptor>(Cls);
    }

    /**
 * 一次性诊断（ ：菌丝体/生物质矿机始终无产出，要定位根本原因）。
 *
 * 原版矿机的产出链路是：
 * `Factory_TickProducing` → `ExtractResource(node, mItemsPerCycle)`
 * → `mStandardStack.Item.ItemClass = Execute_GetResourceClass(node)`
 * → `mOutputInventory->AddStack(...)`
 * 这条链上任何一环为空（节点资源类为空 / 每周期取到 0 个 / 输出物品类为空）
 * 表现都是矿机转得挺好，但一个物品都不出。
 *
 * 这里在 `WorldBeginPlay` 之后 8 秒（此时所有 actor 的 BeginPlay 都跑完、
 * 矿机也已经挂好资源节点）把每个提取器的真实状态打出来，一眼就能看出断在哪一环。
 */
    void SEPLogExtractorStates(UWorld* World)
    {
        if (!World)
        {
            return;
        }

        int32 Count = 0;
        TArray<AActor*> Extractors;
        UGameplayStatics::GetAllActorsOfClass(World, AFGBuildableResourceExtractorBase::StaticClass(), Extractors);
        for (AActor* ExActor : Extractors)
        {
            AFGBuildableResourceExtractorBase* Extractor = Cast<AFGBuildableResourceExtractorBase>(ExActor);
            if (!IsValid(Extractor))
            {
                continue;
            }
            ++Count;

            // mExtractableResource 是 TScriptInterface（struct 属性），反射读避免
            // FORCEINLINE GetExtractableResource() 的编译期偏移（502094/517554 ABI）。
            UObject* ResourceObj = nullptr;
            if (FStructProperty* ResProp = CastField<FStructProperty>(
                    AFGBuildableResourceExtractorBase::StaticClass()->FindPropertyByName(TEXT("mExtractableResource"))))
            {
                if (const void* StructVal = ResProp->ContainerPtrToValuePtr<void>(Extractor))
                {
                    if (const FScriptInterface* IfacePtr = reinterpret_cast<const FScriptInterface*>(StructVal))
                    {
                        ResourceObj = IfacePtr->GetObject();
                    }
                }
            }

            // 直接走 C++ 接口的虚函数：`Execute_GetResourceClass()` 这种 Blueprint 辅助
            // 只对 BlueprintNativeEvent/ImplementableEvent 生成，普通 BlueprintCallable
            // 纯虚函数没有它（UHT 只生成 execGetResourceClass thunk）。
            // 注意：不再 `Cast<IFGExtractableResourceInterface>` —— 接口 Cast 内部走
            // GetInterfaceAddress（vtable 偏移 ABI 敏感），502094/517554 下必崩；
            // 这里是诊断日志，改用对象类型判断拿资源类，拿不到记 -1 不崩。
            TSubclassOf<UFGResourceDescriptor> NodeClass;
            int32 NodeHasAny = -1;
            if (AFGResourceNodeBase* ResNode = Cast<AFGResourceNodeBase>(ResourceObj))
            {
                NodeClass = ResNode->GetResourceClass();
                NodeHasAny = ResNode->HasAnyResources() ? 1 : 0;
            }

            // 产出无效定位：矿机实际挂的到底是建造物还是底层 PlainNode。
            // 若为 Build_Miner... 之外带 SEPNodeBuildable，说明挂的是建造物接口；
            // 若是 AFGResourceNode / 蓝图节点，说明挂的是底层节点 —— 两种路径产出走法不同。
            FString ResObjClass = ResourceObj ? ResourceObj->GetClass()->GetName() : TEXT("NONE");
            // 底层节点的 mResourcesLeft：矿机无产出的根因（被 InitResource 类型校验跳过没赋值）。
            // 反射读实例字段，HAS 不出来就打 -1。
            int32 ResLeft = -1;
            if (ResourceObj)
            {
                if (FIntProperty* LP = FindFProperty<FIntProperty>(ResourceObj->GetClass(), TEXT("mResourcesLeft")))
                {
                    ResLeft = LP->GetPropertyValue_InContainer(ResourceObj);
                }
            }

            // 输出库存里现在有多少个物品（判断到底产没产）
            int32 OutItems = 0;
            FString OutItemName = TEXT("none");
            UFGInventoryComponent* Out = Extractor->GetOutputInventory();
            if (Out)
            {
                TArray<FInventoryStack> Stacks;
                Out->GetInventoryStacks(Stacks, /*getEmptyStacks*/ false);
                for (const FInventoryStack& Stack : Stacks)
                {
                    OutItems += Stack.NumItems;
                    if (OutItemName == TEXT("none") && Stack.NumItems > 0)
                    {
                        // `ItemClass` 是 FInventoryItem 的私有成员，只能走 GetItemClass()。
                        UClass* ItemCls = Stack.Item.GetItemClass();
                        OutItemName = ItemCls ? ItemCls->GetName() : TEXT("NULLCLASS");
                    }
                }
            }

            // 抽取成功但进不了仓库的现场取证：
            // 堆叠上限是烘焙缓存（mCachedStackSize），运行时自建的物品类没 cook 过，
            // 一旦它是 -1，`HasEnoughSpaceForStack()` 就永远判放不下⇒ 进度永远 0%。
            int32 StackSize = -1;
            bool bHasSpace = false;
            if (Out && NodeClass)
            {
                const TSubclassOf<UFGItemDescriptor> ItemCls(NodeClass);
                StackSize = UFGItemDescriptor::GetStackSize(ItemCls);
                bHasSpace = Out->HasEnoughSpaceForStack(FInventoryStack(1, ItemCls));
            }

            UE_LOG(LogSEPRepair, Warning,
                TEXT("[SEPRepair] extractor '%s' -> resource='%s' resObjClass=%s nodeClass=%s any=%d left=%d cycle=%.3f "
                     "itemsPerCycle=%d outItems=%d outItem=%s stack=%d space=%d prog=%.2f"),
                *Extractor->GetName(),
                ResourceObj ? *ResourceObj->GetName() : TEXT("NONE(not attached!)"),
                *ResObjClass,
                NodeClass ? *NodeClass->GetName() : TEXT("NULL"),
                NodeHasAny, ResLeft,
                Extractor->GetProductionCycleTime(),
                // `GetNumExtractedItemsPerCycle()` 只声明在 AFGBuildableResourceExtractor 上
                // （FGBuildableResourceExtractor.h），基类没有，必须 cast 后取。
                Cast<AFGBuildableResourceExtractor>(Extractor)
                    ? Cast<AFGBuildableResourceExtractor>(Extractor)->GetNumExtractedItemsPerCycle()
                    : -1,
                OutItems, *OutItemName, StackSize, bHasSpace ? 1 : 0,
                Extractor->GetProductionProgress());
        }

        UE_LOG(LogSEPRepair, Warning,
            TEXT("[SEPRepair] extractor state probe done: %d extractor(s) in this world"), Count);
    }
}

/**
 * 便携矿机落点诊断（低频 5 秒一次，只在有便携矿机时打）。
 * 定位便携矿机悬空/贴错高度：打印每个便携矿机的世界位置、它认的节点、
 * 节点位置，以及矿机底部与节点顶面的高度差 —— 差值就是悬空量。
 */
void USEPNodeRepairSubsystem::SEPLogPortableMinerState()
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return;
    }

    static double GLastLog = 0.0;
    const double Now = World->GetTimeSeconds();
    // 便携矿机散布在碰撞箱周围：放置瞬间矿机落原版
    // GetPlacementLocation 的偏高+散开位置，靠本函数 5 秒一次拉回太慢（观感一直错位）。
    // 降到 1 秒：放置后 1 秒内归位到节点中心，错位观感基本消失。
    if (Now - GLastLog < 1.0)
    {
        return;
    }
    GLastLog = Now;

    /**
 * 落点规范（确认：一个节点叠放 26 个便携矿机是**原版预期行为**，
 * 不是 bug——占用拦截已撤销，绝不拦放置）。
 * 真正的 bug = 落点：SEP 节点 spawn 的原版 BP_ResourceNode 走 C++ GetPlacementLocation，
 * 返回 node.Z+73 的固定偏高值（实证：新放矿机 Z 全部精确 217.6 = 144.6+73，
 * XY 绕节点散开至 Snap 球半径附近）⇒ 矿机悬空浮在 SEP 岩石上方 73uu。
 * 修复 = probe 每 5 秒把绑 SEP 节点的矿机规范到**节点 actor 位置**
 * （node.Z = 网格顶面 SEPMeshTopZ 口径，矿机原点在底部 ⇒ 直接贴顶面，
 * 多个矿机同点叠罗汉 = PEP 同款叠放行为）。
 * SEP 节点判定 = tag 前缀 "SEPNode:"（spawn/restore 链打，读档后重建）。 */
    auto SEPIsSEPNodeByTag = [](const AFGResourceNodeBase* Node) -> bool
    {
        if (!Node)
        {
            return false;
        }
        for (const FName& Tag : Node->Tags)
        {
            if (Tag.ToString().StartsWith(TEXT("SEPNode:")))
            {
                return true;
            }
        }
        return false;
    };

    int32 Count = 0;
    int32 Relocated = 0;

    // 原版天然节点也开放叠放（ 12:31：把其他的原版节点也加上吧）：
    // 原版节点放第一个便携矿机后 IsOccupied=true + mCanPlacePortableMiner=false ⇒ 拦住第二个。
    // 对齐 SEP 节点行为：每 5 秒把原版节点重置回可放——占用清 false + 便携开关回 true。
    // 落点不动（原版节点自己的 GetPlacementLocation 对原版岩石是正常的），矿机绑定/产出不受影响。
    // SEP 节点（tag 前缀 SEPNode:）跳过——它们由下面的落点规范逻辑管。
    //
    // 12:34 补充：把便携式采矿机和 1~3 级采矿机区分开⇒ 解锁只针对**便携矿机**：
    // 被 1~3 级采矿机（AFGBuildableResourceExtractor）绑定的节点**跳过解锁**——
    // 采矿机的原版占用语义保持不动（放了采矿机的节点不能再放便携矿机/第二台采矿机）。
    // 便携矿机绑定不拦（放了一个便携矿机的节点继续开放，可叠第 2 个）。
    TSet<AFGResourceNodeBase*> SEPExtractorBoundNodes;
    TArray<AActor*> ExActors;
    UGameplayStatics::GetAllActorsOfClass(World, AFGBuildableResourceExtractorBase::StaticClass(), ExActors);
    for (AActor* ExActor : ExActors)
    {
        AFGBuildableResourceExtractorBase* Ex = Cast<AFGBuildableResourceExtractorBase>(ExActor);
        if (!IsValid(Ex))
        {
            continue;
        }
        // 反射读 mExtractableResource（TScriptInterface），避免 FORCEINLINE ABI 偏移。
        UObject* ExResObj = nullptr;
        if (FStructProperty* ResProp = CastField<FStructProperty>(
                AFGBuildableResourceExtractorBase::StaticClass()->FindPropertyByName(TEXT("mExtractableResource"))))
        {
            if (const void* StructVal = ResProp->ContainerPtrToValuePtr<void>(Ex))
            {
                if (const FScriptInterface* IfacePtr = reinterpret_cast<const FScriptInterface*>(StructVal))
                {
                    ExResObj = IfacePtr->GetObject();
                }
            }
        }
        AFGResourceNodeBase* Bound = Cast<AFGResourceNodeBase>(ExResObj);
        if (Bound && IsValid(Bound))
        {
            SEPExtractorBoundNodes.Add(Bound);
        }
    }

    int32 VanillaUnlocked = 0;
    // 补全：遍历 AFGResourceNodeBase 覆盖全部原版节点类——
    // 旧循环只遍历 AFGResourceNode（普通矿/间歇泉/矿脉/压裂卫星），
    // 漏了 AFGResourceNodeFrackingCore（直接继承 Base，无 mCanPlacePortableMiner 字段）。
    // FrackingCore 只做占用解锁；AFGResourceNode 系（含卫星/间歇泉/矿脉）占用+便携开关都解锁。
    TArray<AActor*> VNodes;
    UGameplayStatics::GetAllActorsOfClass(World, AFGResourceNodeBase::StaticClass(), VNodes);
    for (AActor* VNActor : VNodes)
    {
        AFGResourceNodeBase* VNode = Cast<AFGResourceNodeBase>(VNActor);
        if (!IsValid(VNode) || SEPIsSEPNodeByTag(VNode))
        {
            continue;
        }
        // 便携矿机/采矿机区分：采矿机绑定的节点保持原版占用语义，不解锁。
        if (SEPExtractorBoundNodes.Contains(VNode))
        {
            continue;
        }
        bool bChanged = false;
        if (VNode->IsOccupied())
        {
            VNode->SetIsOccupied(false);
            bChanged = true;
        }
        // FrackingCore 没有 mCanPlacePortableMiner（字段在 AFGResourceNode 上），只清占用。
        if (AFGResourceNode* AsNode = Cast<AFGResourceNode>(VNode))
        {
            if (!AsNode->mCanPlacePortableMiner)
            {
                AsNode->mCanPlacePortableMiner = true;
                bChanged = true;
            }
        }
        if (bChanged)
        {
            ++VanillaUnlocked;
            UE_LOG(LogSEPRepair, Warning,
                TEXT("[SEPRepair] vanilla node '%s' (%s) unlocked for portable-miner stacking (occupied->false, canPlacePortable->true)"),
                *VNode->GetName(), *VNode->GetClass()->GetName());
        }
    }
    if (VanillaUnlocked > 0)
    {
        UE_LOG(LogSEPRepair, Warning,
            TEXT("[SEPRepair] vanilla node stacking unlocked: %d node(s) re-opened this pass"), VanillaUnlocked);
    }

    // 高纯节点补发（定：T6 高纯节点需要玩家自己花费材料解锁）：
    // 玩家在 HUB 购买 T6 的资源节点：高纯解锁里程碑（PureNodes，花费能量碎片）后，
    // 这里按该资源普通纯度已解锁逐个把高纯（纯净）节点配方补进配方管理器。
    // 生物质跳过——它只有中纯一档。幂等：已在配方管理器里的不再补。
    if (AFGSchematicManager* SchMgr = AFGSchematicManager::Get(World))
    {
        const bool bPurePurchased = SchMgr->IsSchematicPurchased(USEPSepMilestone_PureNodes::StaticClass());
        if (bPurePurchased)
        {
            if (AFGRecipeManager* RecipeMgr = AFGRecipeManager::Get(World))
            {
                TArray<TSubclassOf<UFGRecipe>> PureToAdd;
                for (const TSubclassOf<UFGRecipe>& C : SEPSepNodeRecipeClasses())
                {
                    const USEPSepNodeRecipeBase* CDO =
                        C ? Cast<USEPSepNodeRecipeBase>(C->GetDefaultObject()) : nullptr;
                    if (!CDO || CDO->SEPPurity != EResourcePurity::RP_Pure)
                    {
                        continue;
                    }
                    // 草叶没有高纯（只有中纯一档）。
                    if (CDO->SEPResourceKey == FName(TEXT("Leaves")))
                    {
                        continue;
                    }
                    // 只补该资源普通纯度已解锁的——节点里程碑没买的资源不发高纯。
                    bool bBaseUnlocked = false;
                    for (const TSubclassOf<UFGRecipe>& N : SEPSepNodeRecipeClasses())
                    {
                        const USEPSepNodeRecipeBase* NCDO =
                            N ? Cast<USEPSepNodeRecipeBase>(N->GetDefaultObject()) : nullptr;
                        if (NCDO && NCDO->SEPResourceKey == CDO->SEPResourceKey
                            && NCDO->SEPPurity == EResourcePurity::RP_Normal)
                        {
                            bBaseUnlocked = RecipeMgr->IsRecipeAvailable(N);
                            break;
                        }
                    }
                    if (!bBaseUnlocked || RecipeMgr->IsRecipeAvailable(C))
                    {
                        continue;
                    }
                    PureToAdd.Add(C);
                }
                if (PureToAdd.Num() > 0)
                {
                    RecipeMgr->AddAvailableRecipes(PureToAdd);
                    UE_LOG(LogSEPRepair, Warning,
                        TEXT("[SEPRepair] pure nodes unlocked (PureNodes milestone purchased): %d recipe(s) granted"),
                        PureToAdd.Num());
                }
            }
        }
    }

    TArray<AActor*> Miners;
    UGameplayStatics::GetAllActorsOfClass(World, AFGPortableMiner::StaticClass(), Miners);
    for (AActor* M : Miners)
    {
        AFGPortableMiner* Miner = Cast<AFGPortableMiner>(M);
        if (!IsValid(Miner))
        {
            continue;
        }
        ++Count;
        const FVector MinerLoc = Miner->GetActorLocation();
        // 便携矿机认的节点（mExtractResourceNode 是 TObjectPtr<AFGResourceNode>，FGPortableMiner.h）
        AFGResourceNode* Node = Miner->mExtractResourceNode;

        // ★11-25 18:53 修正落点：XY 叠到节点中心，Z 保持原版放置高度（石头顶）。
        //   历史：旧代码 SetActorLocation(Node位置) 把 XY 和 Z 一起拉到节点 actor(100050=地基面)
        //   ⇒ 矿机掉地基；18:41 我整段删掉 ⇒ XY 又不叠中心（散在准星落点）。
        //   正解：只对齐 XY 到节点中心，Z 完全不动（保留原版放在石头顶 100160.7 的高度）。
        if (Node && IsValid(Node) && SEPIsSEPNodeByTag(Node))
        {
            const FVector TargetXY = Node->GetActorLocation();
            if (FVector::DistXY(MinerLoc, TargetXY) > 2.0)
            {
                const FVector Old = MinerLoc;
                // 只改 XY，Z 用矿机自己的（=石头顶），不再拉到节点 Z=地基面
                Miner->SetActorLocation(FVector(TargetXY.X, TargetXY.Y, MinerLoc.Z));
                ++Relocated;
                UE_LOG(LogSEPRepair, Warning,
                    TEXT("[SEPRepair] miner center-align '%s': XY %.0f,%.0f -> %.0f,%.0f (Z kept %.1f = rock top)"),
                    *Miner->GetName(), Old.X, Old.Y, TargetXY.X, TargetXY.Y, Old.Z);
            }
        }

        const FVector MinerLoc2 = Miner->GetActorLocation();
        const FString NodeInfo = (Node && IsValid(Node))
            ? FString::Printf(TEXT("%s at Z=%.1f"), *Node->GetName(), Node->GetActorLocation().Z)
            : TEXT("NONE");
        UE_LOG(LogSEPRepair, Warning,
            TEXT("[SEPRepair] portable miner '%s' at Z=%.1f (XY=%s) node=%s meshTopZ=%.1f"),
            *Miner->GetName(), MinerLoc2.Z,
            *FString::Printf(TEXT("%.0f,%.0f"), MinerLoc2.X, MinerLoc2.Y),
            *NodeInfo,
            MinerLoc2.Z);

        // 落点诊断三件套（定位便携矿机落点问题）：
        // ① 节点算的落点 GetPlacementLocation(矿机当前位置) —— 原版落点虚函数，
        // SEP 节点被 ALIGN 挪过 Z ⇒ 若它内部用缓存/旧位置，返回值会偏离实际岩石表面；
        // ② 矿机正下方 trace（Visibility）命中组件与高度 —— 看矿机到底站在谁身上
        // （岩石 mesh？SEPSnapSphere 球面？Clearance 盒顶面？）；
        // ③ 两个高度差：矿机Z-节点落点Z（节点口径悬空量）、矿机Z-trace命中Z（物理悬空量）。
        if (Node && IsValid(Node))
        {
            const FVector PlaceLoc = Node->GetPlacementLocation(MinerLoc2);
            FCollisionQueryParams QP(SCENE_QUERY_STAT(SEPMinerProbe), false);
            QP.AddIgnoredActor(Miner);
            FHitResult Hit;
            const FVector TraceStart = MinerLoc2 + FVector(0.f, 0.f, 200.f);
            const FVector TraceEnd = MinerLoc2 - FVector(0.f, 0.f, 600.f);
            const bool bHit = World->LineTraceSingleByChannel(Hit, TraceStart, TraceEnd, ECC_Visibility, QP);
            UE_LOG(LogSEPRepair, Warning,
                TEXT("[SEPRepair] miner landing diag '%s': nodePlacement=%s (dz=%.1f) | below: %s (hitZ=%.1f, dz=%.1f)"),
                *Miner->GetName(),
                *PlaceLoc.ToString(),
                MinerLoc2.Z - PlaceLoc.Z,
                bHit ? *Hit.GetComponent()->GetName() : TEXT("nothing"),
                bHit ? Hit.ImpactPoint.Z : -1.f,
                bHit ? (MinerLoc2.Z - Hit.ImpactPoint.Z) : -1.f);
        }
    }
    if (Count > 0)
    {
        UE_LOG(LogSEPRepair, Warning,
            TEXT("[SEPRepair] portable miner state probe done: %d portable miner(s) in this world, %d landing-fixed"),
            Count, Relocated);
    }
}

void USEPNodeRepairSubsystem::Deinitialize()
{
    if (SEPTickHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(SEPTickHandle);
        SEPTickHandle.Reset();
    }
    Super::Deinitialize();
}

void USEPNodeRepairSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);

    // ★2026-11-22 SEP 海图和原版图彻底隔离（不只里程碑）。
    // 本子系统是 UWorldSubsystem，**原版世界也会实例化**。若不加门控：
    //  ① 470-480 行会无条件注册每帧 FTSTicker → 每帧在原版图跑
    //     SEPSepPumpItemConversion（遍历原版库存换物品类）+ 绑玩家背包委托；
    //  ② 682-712 行会无条件起 4 秒重试的物品登记 → 把 SEP 自建物品类
    //     硬塞进原版配方管理器 / 传送带渲染器（mAllItemDescriptors / mKnownItems）。
    // ⇒ 与 USEPResourceNodeSubsystem（315 行）同款门控：非 SEP 世界直接 dormant，
    // 不注册任何 ticker / 定时器 / 委托。海图专用逻辑全部只跑在海图。
    if (!USEPResourceNodeSubsystem::IsSepWorld(InWorld))
    {
        UE_LOG(LogSEPRepair, Warning,
            TEXT("[SEPRepair] non-SEP world '%s' -> repair subsystem dormant (no ticker / no item-registration)"),
            *InWorld.GetMapName());
        return;
    }

    // 用 FTSTicker 驱动每帧物品转换泵（不继承 UTickableWorldSubsystem：
    // 游戏本体更新后该基类的虚表/接口布局可能变化，旧 SDK 编译的子类 Tick 会读坏接口崩）。
    if (!SEPTickHandle.IsValid())
    {
        SEPTickHandle = FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateUObject(this, &USEPNodeRepairSubsystem::SEPOnTick));
    }

    // 定位有分栏、没物品、没图标：确认我们的 10 个条目到底注册/可见了没有、
    // 分类指向谁、发放条目是否为空。
    TWeakObjectPtr<UWorld> WeakWorldShop(&InWorld);
    FTimerHandle ShopDiagHandle;
    InWorld.GetTimerManager().SetTimer(
        ShopDiagHandle,
        FTimerDelegate::CreateLambda([WeakWorldShop]()
        {
            SEPSepDiagnoseShop(WeakWorldShop.Get());
        }),
        2.f, /*bLoop*/ false);

    // ---- 1) 收集我们的节点（资源 key + 落点 + 纯度）----
    struct FSEPNodeAnchor
    {
        FVector Location = FVector::ZeroVector;
        FName ResourceKey;
        EResourcePurity Purity = EResourcePurity::RP_Normal;
    };

    TArray<FSEPNodeAnchor> Anchors;
    TArray<AActor*> SEPNodes;
    UGameplayStatics::GetAllActorsOfClass(&InWorld, AFGSEPNodeBuildable::StaticClass(), SEPNodes);
    for (AActor* NodeActor : SEPNodes)
    {
        const AFGSEPNodeBuildable* Node = Cast<AFGSEPNodeBuildable>(NodeActor);
        if (!IsValid(Node))
        {
            continue;
        }
        const FName Key = Node->SEPGetResourceKey();
        if (Key.IsNone())
        {
            continue;
        }
        FSEPNodeAnchor Anchor;
        Anchor.Location = Node->GetActorLocation();
        Anchor.ResourceKey = Key;
        Anchor.Purity = Node->SEPGetPurity();
        Anchors.Add(Anchor);
    }

    if (Anchors.Num() == 0)
    {
        return;   // 这张图没有我们的节点
    }

    UE_LOG(LogSEPRepair, Warning,
        TEXT("[SEPRepair] world begin play: %d SEP node(s) to anchor"), Anchors.Num());

    // ---- 2) 扫所有资源类为空的原版节点，按最近距离修 ----
    int32 Repaired = 0;
    int32 Freed = 0;

    // 兜底类：万一一个锚点都匹配不上，也不能让它带着空资源类进 BeginPlay（那就 assert 崩档）。
    UClass* FallbackClass = SEPLoadNodeResourceClass(FName(TEXT("Limestone")));

    TArray<AActor*> ResNodes;
    UGameplayStatics::GetAllActorsOfClass(&InWorld, AFGResourceNodeBase::StaticClass(), ResNodes);
    for (AActor* RNActor : ResNodes)
    {
        AFGResourceNodeBase* ResourceNode = Cast<AFGResourceNodeBase>(RNActor);
        if (!IsValid(ResourceNode))
        {
            continue;
        }

        // 已经合法的（含世界自带的、我们新 spawn 的）一律不动。
        // GetResourceClassOriginal() 返回 TSubclassOf，operator bool 内部走类型校验：
        // 脏值（Desc_GenericBiomass 这类非 UFGResourceDescriptor 子类）在这里就是 false。
        if (ResourceNode->GetResourceClassOriginal())
        {
            // 但 override 也可能是脏的（GetResourceClass 会优先取 override）—— 一并清掉。
            if (!ResourceNode->GetResourceClass() && ResourceNode->GetResourceClassOverride())
            {
                ResourceNode->SetResourceClassOverride(TSubclassOf<UFGResourceDescriptor>());
                ++Freed;
                UE_LOG(LogSEPRepair, Warning,
                    TEXT("[SEPRepair] cleared stale resource class override on '%s'"),
                    *ResourceNode->GetName());
            }
            continue;
        }

        const FVector NodeLoc = ResourceNode->GetActorLocation();

        float BestDistSq = TNumericLimits<float>::Max();
        const FSEPNodeAnchor* BestAnchor = nullptr;

        for (const FSEPNodeAnchor& Anchor : Anchors)
        {
            // 氮气卫星散得远，用大半径；其他资源用标准半径。
            const float Radius = (Anchor.ResourceKey == FName(TEXT("Nitrogen")))
                ? GSEPNitroSearchRadius
                : GSEPOrphanSearchRadius;
            const float RadiusSq = FMath::Square(Radius);

            const float DistSq = FVector::DistSquared2D(Anchor.Location, NodeLoc);
            if (DistSq <= RadiusSq && DistSq < BestDistSq)
            {
                BestDistSq = DistSq;
                BestAnchor = &Anchor;
            }
        }

        UClass* GoodClass = nullptr;
        FString SourceDesc;
        EResourcePurity GoodPurity = EResourcePurity::RP_Normal;

        if (BestAnchor)
        {
            GoodClass = SEPLoadNodeResourceClass(BestAnchor->ResourceKey);
            SourceDesc = BestAnchor->ResourceKey.ToString();
            GoodPurity = BestAnchor->Purity;
        }
        if (!GoodClass)
        {
            // 不崩兜底：宁可让它产石灰石，也不能让它空着资源类去 assert 崩掉整个存档。
            GoodClass = FallbackClass;
            SourceDesc = TEXT("<no anchor nearby -> fallback>");
        }
        if (!GoodClass)
        {
            UE_LOG(LogSEPRepair, Error,
                TEXT("[SEPRepair] orphan node '%s': no usable class at all -> will still crash"),
                *ResourceNode->GetName());
            continue;
        }

        // 只补资源类是不够的（ 深夜）：
        // `mAmount`(储量档位) / `mPurity` / `mExtractMultiplier` 都不是 SaveGame 属性，
        // 读档后会退回蓝图默认值，而 `mResourcesLeft` 是 SaveGame。
        // 两者错位 ⇒ 节点变成非无限档位 + 残值储量⇒ 矿机每周期取到 0 个却照转
        // （症状：菌丝体/生物质矿机始终无产出）。
        // 所以对 AFGResourceNode 直接重跑一遍 InitResource，把刚建好的状态整个写回去。
        if (AFGResourceNode* PlainNode = Cast<AFGResourceNode>(ResourceNode))
        {
            PlainNode->InitResource(SEPWrapClass(GoodClass), EResourceAmount::RA_Infinite, SEPRepairResolvedPurity(GoodPurity));
            // 储量兜底（同节点生成/恢复路径）：绕过 InitResource 内部被类型校验跳过的 mResourcesLeft，
            // 否则孤儿节点修好资源类后仍然 HasAnyResources()==false，矿机照样无产出。
            SEPForceNodeResourcesLeft(PlainNode, GSEPInfiniteResourcesLeft);
            // ：mAmount 兜底（同节点生成/恢复路径）：类型校验跳过整个赋值块，
            // 孤儿节点 mAmount 保持蓝图默认 ⇒ HasAnyResources() 判假 ⇒ 矿机罢工。
            SEPForceNodeAmountInfinite(PlainNode);
        }
        else
        {
            // TSubclassOf 的构造**不做**类型校验（SubclassOf.h L46），这里只是把裸类包回去。
            ResourceNode->SetResourceClass(SEPWrapClass(GoodClass));
        }
        // override 优先于 mResourceClass（GetResourceClass 会先看它）——
        // 旧存档里如果它也是脏值，只修 mResourceClass 仍然会读到 nullptr，必须一起清。
        ResourceNode->SetResourceClassOverride(TSubclassOf<UFGResourceDescriptor>());

        // 位置对齐不在这里做：这 4 个孤儿节点其实就是 `AFGSEPNodeBuildable` 自己生成的
        // 底层实体节点（ `re-attached saved node` 可证），位置由 buildable 负责。
        // ⇒ 统一在 `AFGSEPNodeBuildable::SEPAlignHologramAndNode()` 里做
        // 全息网格贴地 + 实体节点可视网格与全息重合（ 口径）。
        ++Repaired;

        UE_LOG(LogSEPRepair, Warning,
            TEXT("[SEPRepair] repaired orphan node '%s' (%s) -> '%s' class=%s purity=%d (dist=%.0f)"),
            *ResourceNode->GetName(), *ResourceNode->GetClass()->GetName(), *SourceDesc,
            *GoodClass->GetName(), (int32)GoodPurity,
            BestAnchor ? FMath::Sqrt(BestDistSq) : -1.f);
    }

    UE_LOG(LogSEPRepair, Warning,
        TEXT("[SEPRepair] done: %d orphan node(s) repaired, %d stale override(s) cleared"),
        Repaired, Freed);

    // ---- 2.5) 位置对齐已移交 `AFGSEPNodeBuildable::SEPAlignHologramAndNode()` ----

    // ---- 3) 8 秒后打一次矿机到底卡在哪一环的现场 ----
    // 放在这里是因为：`OnWorldBeginPlay` 早于所有 actor 的 BeginPlay，
    // 必须等矿机自己把资源节点挂好、把产出周期算完再看，否则读到的是中间态。
    // 改成每 15 秒一次、连打 6 次（覆盖 8~95 秒）：往往在世界加载后才摆矿机，
    // 原来单次 8 秒探针经常扑空（实证：probe done: 0 extractor(s)），抓不到真实产出现场。
    TWeakObjectPtr<UWorld> WeakWorld(&InWorld);
    FTimerHandle ProbeHandle;
    InWorld.GetTimerManager().SetTimer(
        ProbeHandle,
        FTimerDelegate::CreateLambda([WeakWorld]()
        {
            SEPLogExtractorStates(WeakWorld.Get());
        }),
        15.f, /*bLoop*/ true);
    // 90 秒后自动停，避免一直在刷（6 次 × 15 秒 = 75~90 秒）。
    FTimerHandle ProbeStopHandle;
    InWorld.GetTimerManager().SetTimer(
        ProbeStopHandle,
        FTimerDelegate::CreateLambda([WeakWorld, ProbeHandle]()
        {
            if (UWorld* W = WeakWorld.Get())
            {
                FTimerHandle H = ProbeHandle;
                W->GetTimerManager().ClearTimer(H);
            }
        }),
        95.f, /*bLoop*/ false);

    // ---- 4) 生物质/菌丝体物品登记：反复重试直到原版各表都认到 ----
    // ：`OnWorldBeginPlay` 时原版配方管理器物品表还是空的（ total=1/2 全是我加的），
    // 传送带链索引也还是 -1 ⇒ 用过的每一次登记都被原版随后的初始化覆盖掉了。
    // 不认的后果是**直接崩**（`AFGConveyorItemSubsystem::Update` 拿 -1 当数组下标）。
    // 所以这里每 4 秒重试一次，最多 15 次（约 1 分钟），已全部就绪就停。
    // 修：原来把 `ItemRegHandle` 按值捕获进 lambda 时它还是空的（`SetTimer` 尚未赋值），
    // `ClearTimer(空句柄)` 无效 ⇒ 定时器永远停不下来，stopped after 50/51/…/61 attempt(s)一路涨。
    // 改用 shared handle：先建对象再 `SetTimer(*Handle)`，lambda 里清 `*Handle`，才真正停得住。
    TSharedPtr<FTimerHandle> ItemRegHandle = MakeShared<FTimerHandle>();
    TSharedPtr<int32> ItemRegTries = MakeShared<int32>(0);
    InWorld.GetTimerManager().SetTimer(
        *ItemRegHandle,
        FTimerDelegate::CreateLambda([WeakWorld, ItemRegTries, ItemRegHandle]()
        {
            UWorld* W = WeakWorld.Get();
            if (!W)
            {
                return;
            }
            ++(*ItemRegTries);
            // 全就绪就停；或试满 20 次（约 80 秒）也停，避免无意义刷。
            if (SEPSepRegisterItemsInVanillaSystems(W) || *ItemRegTries >= 20)
            {
                W->GetTimerManager().ClearTimer(*ItemRegHandle);
                UE_LOG(LogSEPRepair, Warning,
                    TEXT("[SEPRepair] item registration retry loop stopped after %d attempt(s)"),
                    *ItemRegTries);
            }
        }),
        4.f, /*bLoop*/ true);

    // ---- 5) 物品转换改成每个 Tick 一次（见 USEPNodeRepairSubsystem::Tick）
    // ：别用时间戳换，改成每次 Tick 只塞一次但一次塞满整格，原版就是这么干的。
    // 已经不需要定时器了 —— 跟引擎 Tick 走才不会和原版矿机的产出节奏错拍。
}

// --------------------------------------------------------------------------- //
// 每个 Tick：物品转换（生物质/菌丝体自建类 → 原版类）
// --------------------------------------------------------------------------- //
bool USEPNodeRepairSubsystem::SEPOnTick(float DeltaTime)
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return true;
    }

    // 首次 Tick 打一条，确认跟着引擎 Tick 走真的跑起来了（诊断用，只打一次）。
    static bool GLoggedTickStart = false;
    if (!GLoggedTickStart)
    {
        GLoggedTickStart = true;
        UE_LOG(LogSEPRepair, Warning, TEXT("[SEPRepair] item pump is now running on world tick (no timer)"));
    }

    // 每个 Tick 的物品泵：**全部库存每 tick 换类**（矿机输出槽 + 便携 + 玩家背包 + 皮带，
    // 2026-11-20 定稿消灭两类物品；内存直改 SetItemClass，不广播事件不抖 HUD）。
    SEPSepPumpItemConversion(World);

    // 每 Tick 尝试给玩家背包绑物品加入委托（内部去重），覆盖晚生成的玩家。
    SEPSepBindPlayerInventoryBridge(World);

    // 便携矿机落点诊断（低频 5 秒，定位石灰石悬空）。
    SEPLogPortableMinerState();

    return true;
}
