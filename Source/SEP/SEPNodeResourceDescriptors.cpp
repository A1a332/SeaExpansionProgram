// Copyright Monsue. All Rights Reserved.

#include "SEPNodeResourceDescriptors.h"

#include "Engine/Texture2D.h"            // UTexture2D
#include "Kismet/GameplayStatics.h"      // GetAllActorsOfClass（替代 TActorIterator，规避 ABI 接口差异）
#include "Engine/StaticMesh.h"           // UStaticMesh（mConveyorMesh）
#include "Resources/FGItemDescriptor.h"  // Get/SetSmallIcon / GetStackSize
#include "UObject/UObjectGlobals.h"      // GetMutableDefault
#include "UObject/ConstructorHelpers.h"   // ConstructorHelpers::FObjectFinder（构造时复制原版数据）
#include "UObject/UnrealType.h"          // FindFProperty / FIntProperty / FScriptArrayHelper
#include "UObject/StrongObjectPtr.h"     // TStrongObjectPtr（物品转换监听器）
#include "UObject/ScriptInterface.h"     // FScriptInterface（反射读 mExtractableResource）
#include "Resources/FGResourceNode.h"    // AFGResourceNode::GetResourceClass（矿机资源反查）
#include "SEPResourceNodes.h"            // USEPResourceNodeSubsystem::Find / SEPLoadItemClass
#include "SEPLocalize.h"                 // SEPSepLocalize（中英双语）
#include "SEPSixMinerals.h"             // 六大矿资源描述符（ 设计表）
#include "SEPSepMineralChain.h"         // 六矿加工链配方/物品（图标借用，注册表已停用）

// （崩溃后）：
// 原版的传送带/机器/容器/发电机，全都要认识它们只要有一个地方没注册进去，全得崩
// 原版有三张物品表，运行时自建的 UCLASS 不在 AssetRegistry 里 ⇒ **一张都进不去**：
// ① AFGConveyorChainSubsystem::mAllItemDescriptors —— 传送带网络物品索引（IndexOfByKey 得 -1 就是这个）
// 官方给了专门的钩子：`GetAdditionalItemDescriptors`（注释原文：注册 AssetRegistry 不认识的物品）
// ② AFGRecipeManager::mAllItemDescriptors —— 原版机器/发电机/UI 认物品的来源
// ③ AFGConveyorItemSubsystem —— 传送带**渲染容器**：按 CDO 的 `mItemIndex` 当下标取 RenderBuckets，
// 该值默认 INDEX_NONE(-1) ⇒ 直接越界崩（实证：index -1 into array of size 227）
#include "FGConveyorChainSubsystem.h"    // AFGConveyorChainSubsystem::GetAdditionalItemDescriptors
#include "FGConveyorChainActor.h"       // AFGConveyorChainActor::mConveyorChainItems（传送带上的物品在链 actor 里）
#include "FGConveyorItem.h"             // FConveyorBeltItem
#include "Buildables/FGBuildableConveyorLift.h"  // AFGBuildableConveyorLift（垂直带段识别：跳过换类，防原点渲染残影）
#include "FGConveyorItemSubSystem.h"     // AFGConveyorItemSubsystem::IsKnown
#include "FGRecipeManager.h"             // AFGRecipeManager::mAllItemDescriptors
#include "FGInventoryComponent.h"        // FInventoryStack / OnItemAddedDelegate_Native
#include "Buildables/FGBuildableResourceExtractorBase.h"  // AFGBuildableResourceExtractorBase / GetOutputInventory
#include "Buildables/FGBuildableResourceExtractor.h"
#include "FGPortableMiner.h"             // AFGPortableMiner / GetOutputInventory（便携矿机，独立 AActor，上面那步扫不到）
#include "FGCharacterPlayer.h"           // AFGCharacterPlayer / GetInventory（玩家背包）
#include "GameFramework/PlayerController.h"  // APlayerController（遍历玩家控制器）
#include "EngineUtils.h"                 // TActorIterator
#include "Engine/GameInstance.h"           // UGameInstance::GetGameInstance / GetSubsystem
#include "Subsystems/GameInstanceSubsystem.h" // UGameInstanceSubsystem（UFGItemRegistry 基类）
#include "Blueprint/WidgetBlueprintLibrary.h" // GetAllWidgetsOfClass（清掉旧 SEP 类拾取提示）
#include "Blueprint/UserWidget.h"             // UUserWidget::RemoveFromParent

DEFINE_LOG_CATEGORY_STATIC(LogSEPResIcon, Log, All);

namespace
{
    // 前向声明：本命名空间内后被定义、但先被其它函数调用的辅助函数。
    bool SEPAppendClassToArray(UObject* Owner, const TCHAR* PropName, UClass* Cls);
    int32 SEPSepConvertInventoryInPlace(UFGInventoryComponent* Inv);   // 供下方 SEPSepConvertAddedItem 提前引用
    // 清掉「按旧 SEP 类生成的拾取提示」——否则常驻一个 (0)，与正确的原版 (9) 并存。
    void SEPSepRemoveStalePickupNotifications(UWorld* World, const TSet<UClass*>& OldClasses);

    /**
 * ：`UFGItemDescriptor::GetStackSize()` 读的就是
 * **`mCachedStackSize` 这个烘焙缓存**，不是现场按 `mStackSize` 算：
 * 原版铁矿 / 煤 / 硫 → `stack=100`
 * 我们自建的类 → `stack=-1`（构造函数初值，从没 cook 过）
 * ⇒ `HasEnoughSpaceForStack()` 拿 -1 当上限，永远判放不下
 * ⇒ 矿机每周期抽出来的东西被原地丢掉、进度永远 0%（只转不出货的真凶）。
 * `EStackSize::SS_MEDIUM` 对应的实际值就是 **100**（与矿石一致，实证）。
 * 构造函数里已直接写死 `mCachedStackSize = 100` 规避此坑。
 */

    /** 写一个 int32 UPROPERTY 到指定 CDO，返回旧值。 */
    int32 SEPWriteIntProperty(UClass* Cls, const TCHAR* PropName, int32 Value)
    {
        FIntProperty* Prop = FindFProperty<FIntProperty>(Cls, PropName);
        UObject* CDO = Cls ? Cls->GetDefaultObject() : nullptr;
        if (!Prop || !CDO)
        {
            return -9999;
        }
        const int32 OldValue = Prop->GetPropertyValue_InContainer(CDO);
        Prop->SetPropertyValue_InContainer(CDO, Value);
        return OldValue;
    }

    /** 在 TArray<TSubclassOf<...>> UPROPERTY 里找 Cls 的下标，找不到返回 INDEX_NONE。 */
    int32 SEPFindClassIndexInArray(UObject* Owner, const TCHAR* PropName, UClass* Cls)
    {
        if (!Owner || !Cls)
        {
            return INDEX_NONE;
        }
        FArrayProperty* ArrProp = FindFProperty<FArrayProperty>(Owner->GetClass(), PropName);
        FClassProperty* Inner = ArrProp ? CastField<FClassProperty>(ArrProp->Inner) : nullptr;
        if (!ArrProp || !Inner)
        {
            return INDEX_NONE;
        }
        void* ArrayPtr = ArrProp->ContainerPtrToValuePtr<void>(Owner);
        FScriptArrayHelper Helper(ArrProp, ArrayPtr);
        for (int32 i = 0; i < Helper.Num(); ++i)
        {
            if (Inner->GetObjectPropertyValue(Helper.GetRawPtr(i)) == Cls)
            {
                return i;
            }
        }
        return INDEX_NONE;
    }

    /**
 * 注：目标版本（1.1 / SML 3.x）的 FactoryGame 已**移除** `UFGItemRegistry` 类
 * （UHT 生成的头里完全不存在；SML 改用 `ModContentRegistry::ItemRegistryState`）。
 * 旧代码用 FindObject 查它永远返回 null，每帧刷 "UFGItemRegistry class not found" 纯属误导。
 * SEP 自建 item descriptor 由 SML 在 mod 加载时自动注册，mItemIndex 已由 SML 合法分配
 * （见 [SEPItemReg] 诊断里的 conveyorItemIndex）。这里只做调用点标记，不再依赖不存在的类。
 */
    static void SEPRegisterInItemRegistry(UWorld* World, UClass* Cls)
    {
        UE_LOG(LogSEPResIcon, Verbose,
            TEXT("[SEPItemReg] '%s' item registry handled by SML (UFGItemRegistry removed in this build)"),
            Cls ? *Cls->GetName() : TEXT("null"));
    }

    /** 读一个 int32 UPROPERTY（只读诊断用）。 */
    int32 SEPReadIntProperty(UClass* Cls, const TCHAR* PropName)
    {
        FIntProperty* Prop = FindFProperty<FIntProperty>(Cls, PropName);
        UObject* CDO = Cls ? Cls->GetDefaultObject() : nullptr;
        return (Prop && CDO) ? Prop->GetPropertyValue_InContainer(CDO) : -9999;
    }

    /** 把 SrcCls CDO 上的一个对象属性（如 `mConveyorMesh`）拷到 DstCls CDO。 */
    void SEPAdoptObjectProperty(UClass* DstCls, UClass* SrcCls, const TCHAR* PropName)
    {
        FObjectProperty* DstProp = FindFProperty<FObjectProperty>(DstCls, PropName);
        FObjectProperty* SrcProp = FindFProperty<FObjectProperty>(SrcCls, PropName);
        UObject* DstCDO = DstCls ? DstCls->GetDefaultObject() : nullptr;
        UObject* SrcCDO = SrcCls ? SrcCls->GetDefaultObject() : nullptr;
        if (!DstProp || !SrcProp || !DstCDO || !SrcCDO)
        {
            return;
        }
        UObject* Value = SrcProp->GetObjectPropertyValue_InContainer(SrcCDO);
        DstProp->SetObjectPropertyValue_InContainer(DstCDO, Value);
    }

    /** 把 UClass 追加进某个 `TArray<TSubclassOf<...>>` 的 UPROPERTY（已在里面就跳过）。 */
    bool SEPAppendClassToArray(UObject* Owner, const TCHAR* PropName, UClass* Cls)
    {
        if (!Owner || !Cls)
        {
            return false;
        }
        FArrayProperty* ArrProp = FindFProperty<FArrayProperty>(Owner->GetClass(), PropName);
        FClassProperty* Inner = ArrProp ? CastField<FClassProperty>(ArrProp->Inner) : nullptr;
        if (!ArrProp || !Inner)
        {
            return false;
        }
        void* ArrayPtr = ArrProp->ContainerPtrToValuePtr<void>(Owner);
        FScriptArrayHelper Helper(ArrProp, ArrayPtr);
        for (int32 Index = 0; Index < Helper.Num(); ++Index)
        {
            if (Inner->GetObjectPropertyValue(Helper.GetRawPtr(Index)) == Cls)
            {
                return false;   // 已经有了
            }
        }
        const int32 NewIndex = Helper.AddValue();
        Inner->SetObjectPropertyValue(Helper.GetRawPtr(NewIndex), Cls);
        return true;
    }

    /**
 * SEP 自建的所有 native 物品/资源描述符类。
 * 通用表：生物质/菌丝体先上；后续六大矿 + 各类零件直接往这里加一行即可，
 * 登记钩子 / 启动触碰 / 补图标 / 原版系统登记全部自动覆盖
 * （ 定：六大矿+零件同模式）。
 */
    TArray<UClass*> SEPSepAllNativeItemClasses()
    {
        TArray<UClass*> List;
        List.Add(USEPSepBiomassResource::StaticClass());
        List.Add(USEPSepMyceliaResource::StaticClass());
        // 草叶壳类（草节点 mResourceClass 校验用，产出原版草叶）。
        List.Add(USEPSepLeavesResource::StaticClass());
        // 把新 7 大矿先从代码中移除，我先跑一遍完整流程：
        // 六矿自建资源类 + 矿链零件注册已整体移除（干净流程：只剩生物质/菌丝体/草叶自建类）。
        return List;
    }

    /** 绑给原版传送带链子系统的额外物品钩子（官方就是为运行时物品准备的）。 */
    void SEPSepGatherConveyorItems(UWorld* /*World*/, TSet<TSubclassOf<UFGItemDescriptor>>& Out)
    {
        for (UClass* Cls : SEPSepAllNativeItemClasses())
        {
            if (Cls)
            {
                Out.Add(TSubclassOf<UFGItemDescriptor>(Cls));
            }
        }
    }

    /**
 * 我们的资源物品类 → 原版同类物品类（只对生物质 / 菌丝体生效，其它返回 nullptr）。
 * 生物质节点必须用 SEP 自建类（原版生物质不是 UFGResourceDescriptor，直塞会崩档），
 * 但产出的是 SEP 类，原版费用/回收按类匹配不认，所以要靠转换泵换成原版类。
 */
    UClass* SEPVanillaCounterpart(UClass* OurCls)
    {
        if (!OurCls)
        {
            return nullptr;
        }
        static TMap<UClass*, UClass*> GCache;
        if (UClass** Found = GCache.Find(OurCls))
        {
            return *Found;
        }

        FName Key;
        if (OurCls == USEPSepBiomassResource::StaticClass())
        {
            Key = FName(TEXT("Biomass"));
        }
        else if (OurCls == USEPSepMyceliaResource::StaticClass())
        {
            Key = FName(TEXT("Mycelia"));
        }
        else if (OurCls == USEPSepLeavesResource::StaticClass())
        {
            Key = FName(TEXT("Leaves"));
        }
        else
        {
            return nullptr;
        }

        UClass* Result = nullptr;
        if (const FSEPResourceNodeDef* Def = USEPResourceNodeSubsystem::Find(Key))
        {
            Result = SEPLoadItemClass(Def->ResourceClassPath);
        }
        GCache.Add(OurCls, Result);
        return Result;
    }

    /**
 * （生物质无法供生物质发电机燃烧构造器里的原版配方不认我们的材料）：
 *
 * 原版配方、发电机燃料表都是**按具体物品类**匹配的，而且这些表在 BeginPlay 时**一次算好**，
 * 事后把类补登记进列表也追不上（发电机更是在自己 BeginPlay 就把可燃物列表定死了）。
 * ⇒ 只要矿机吐出来的是我们自建的 `SEPSepBiomassResource`，原版那套永远不认。
 *
 * ⇒ 唯一干净的解法：**矿机产出的瞬间就换成原版物品**（走原版的配方就行）。
 * 拦截点 = 库存组件的原生委托 `OnItemAddedDelegate_Native`（FGInventoryComponent.h:481），
 * 它在 `AddStack` 内部**同步**触发 ⇒ 这一帧还没结束物品就已经是原版类，
 * 传送带 / 箱子 / 机器 / 发电机都只可能见到原版类，不存在竞态，也不会再崩。
 */
    void SEPSepConvertAddedItem(TSubclassOf<UFGItemDescriptor> ItemClass, int32 Num, UFGInventoryComponent* Target)
    {
        if (!Target || Num <= 0)
        {
            return;
        }
        UClass* Vanilla = SEPVanillaCounterpart(ItemClass.Get());
        if (!Vanilla)
        {
            return;
        }

        // 用静默换类（直接改 Item 类，不广播/不动索引）：委托回调里若走 RemoveFromIndex+AddStack，
        // 会拿已失效的快照索引删同一库存并触发 UI 抖动。整库存一次扫完，当场生效。
        const int32 Done = SEPSepConvertInventoryInPlace(Target);
        if (Done > 0)
        {
            UE_LOG(LogSEPResIcon, Log,
                TEXT("[SEPItemBridge] instant-converted %d item(s) in '%s' on item-added"),
                Done, *Target->GetName());
        }
    }

    /**
 * 扫全世界所有库存组件（矿机输出箱 / 集装箱 / 玩家背包 / 机器输入输出全都是
 * `UFGInventoryComponent` 组件，一次遍历全覆盖），把旧的自建资源物品换成原版物品。
 *
 * 只在原版物品表已就绪那一轮调用一次（按世界记，换存档会重扫）。
 * 收尾（这个遗留的瞬手修掉）：改走 `SEPSepConvertInventoryInPlace`
 * —— 静默换类，不再 `RemoveFromIndex + AddStack`。原来那套每进一次图都会对玩家背包
 * （400 件）刷一轮库存事件，纯属白抖一下。
 */
    int32 SEPSepSweepExistingItems(UWorld* World)
    {
        if (!World)
        {
            return 0;
        }
        // 按世界记忆而不是单纯 bool：玩家在同一个进程里换存档 / 换地图时，
        // 新世界的旧物品也要扫一次（`static bool` 会导致第二个存档永远扫不到）。
        static TWeakObjectPtr<UWorld> GSweptWorld;
        if (GSweptWorld.Get() == World)
        {
            return 0;
        }
        GSweptWorld = World;

        int32 TotalItems = 0;
        int32 TotalInvs = 0;

        TArray<AActor*> AllActors;
        UGameplayStatics::GetAllActorsOfClass(World, AActor::StaticClass(), AllActors);
        for (AActor* Actor : AllActors)
        {
            if (!IsValid(Actor))
            {
                continue;
            }
            // 修读档后便携矿机罢工（实证）：
            // sweep 把便携矿机输出箱的 SEP 类换成原版类 ⇒ 便携矿机下一周期产 SEP 类
            // 不能与原版类叠加 ⇒ HasEnoughSpaceForStack false ⇒ 永久 0 进度（罢工）。
            // ⇒ **跳过便携矿机和机器矿机**的输出箱（它们的产出靠皮带转换，
            // SEPSepConvertBeltItems；输出槽内一律不换类，防死锁铁律）。
            if (Actor->IsA(AFGPortableMiner::StaticClass()) ||
                Actor->IsA(AFGBuildableResourceExtractorBase::StaticClass()))
            {
                continue;
            }
            TArray<UFGInventoryComponent*> Invs;
            Actor->GetComponents<UFGInventoryComponent>(Invs);
            for (UFGInventoryComponent* Inv : Invs)
            {
                if (!IsValid(Inv))
                {
                    continue;
                }
                const int32 Done = SEPSepConvertInventoryInPlace(Inv);
                if (Done > 0)
                {
                    TotalItems += Done;
                    ++TotalInvs;
                    UE_LOG(LogSEPResIcon, Warning,
                        TEXT("[SEPItemBridge] sweep: %d item(s) converted in '%s' / '%s'"),
                        Done, *Actor->GetName(), *Inv->GetName());
                }
            }
        }

        UE_LOG(LogSEPResIcon, Warning,
            TEXT("[SEPItemBridge] sweep finished: %d item(s) across %d inventory(ies)"), TotalItems, TotalInvs);
        return TotalItems;
    }

    /**
 * ：手动肯定能放啊，问题是传送带输不进去。
 *
 * 传送带上的物品**不存放在任何库存组件里** —— 它们是
 * `AFGConveyorChainActor::mConveyorChainItems` 里的 `FConveyorBeltItem`（环形缓冲）。
 * 所以 `SEPSepSweepExistingItems()` 扫遍全世界库存也碰不到它们：
 * 改版之前就在跑的那些旧原矿会一直卡在矿机→机器的传送带上，
 * 发电机燃料过滤器 / 构造器配方都按类匹配 ⇒ 永远收不下 ⇒ 传送带堵死（就是输不进去）。
 *
 * ⇒ 这里就地改类：索引 / 偏移 / 间距全都不动，只把 `FInventoryItem::ItemClass` 换成原版类，
 * 物品仍在原位继续往前走，落进机器时已经是原版物品，一切照常。
 *
 * @return 被转换的传送带物品个数。
 */
    int32 SEPSepConvertBeltItems(UWorld* World)
    {
        if (!World)
        {
            return 0;
        }

        int32 Converted = 0;
        int32 TouchedChains = 0;

        TArray<AActor*> Chains;
        UGameplayStatics::GetAllActorsOfClass(World, AFGConveyorChainActor::StaticClass(), Chains);
        for (AActor* ChainActor : Chains)
        {
            AFGConveyorChainActor* Chain = Cast<AFGConveyorChainActor>(ChainActor);
            if (!IsValid(Chain))
            {
                continue;
            }
            // 用公开接口遍历：`mConveyorChainItems` 是 private（FGConveyorChainActor.h:214 起为 private 段），
            // 但 `GetChainSegments()` / `GetItemsForSegmentIndex()` 在 public 段，拿到的正是同一批
            // `FConveyorBeltItem*`（指向环形缓冲里那一条），改字段即改到本体。
            const TArray<FConveyorChainSplineSegment>& Segments = Chain->GetChainSegments();
            bool bTouched = false;
            TArray<FConveyorBeltItem*> SegmentItems;
            for (int32 SegIndex = 0; SegIndex < Segments.Num(); ++SegIndex)
            {
                // 修垂直带物品经过时世界原点出现小台子：
                // 垂直带（Conveyor Lift）段的物品**不换类**。换类 + MarkChainForItemUpdate()
                // 每 2 秒触发原版重推物品状态 ⇒ 垂直带物品的渲染位置被重算到 (0,0) 原点
                // （SEP 物品在垂直带段拿不到正确渲染实例 ⇒ 兜底渲染原点小台子， belt sweep 每10s 复现）。
                // 垂直带只负责运输、不直接进机器，残留 SEP 类无害；源头矿机已由桥输出原版类。
                const FConveyorChainSplineSegment& Seg = Segments[SegIndex];
                if (Seg.ConveyorBase && Seg.ConveyorBase->IsA(AFGBuildableConveyorLift::StaticClass()))
                {
                    continue;
                }
                SegmentItems.Reset();
                Chain->GetItemsForSegmentIndex(SegIndex, SegmentItems);
                for (FConveyorBeltItem* Entry : SegmentItems)
                {
                    if (!Entry)
                    {
                        continue;
                    }
                    UClass* Vanilla = SEPVanillaCounterpart(Entry->Item.GetItemClass());
                    if (!Vanilla)
                    {
                        continue;
                    }
                    Entry->Item.SetItemClass(TSubclassOf<UFGItemDescriptor>(Vanilla));
                    ++Converted;
                    bTouched = true;
                }
            }
            if (bTouched)
            {
                ++TouchedChains;
                // 修物品过传送带/垂直带时世界原点出现小台子：
                // **不再调 MarkChainForItemUpdate()**。它每 2 秒触发原版把整条链的物品状态
                // 重推一遍 ⇒ 渲染实例按物品类索引重建 ⇒ SEP 物品换类后索引与新类不匹配 ⇒
                // 兜底渲染到世界原点 (0,0)（残影小台子， belt sweep 每 10 秒复现）。
                // 换类已在内存完成（SetItemClass 就地改类），物品继续前进、下游机器收到
                // 的就是原版类；本机不需要联机重推（SEP 类与原版类同名同图标，玩家无感知）。
                // ⚠️ 联机时客户端可能短暂显示旧类，属可接受（物品到达机器时已是原版类）。
            }
        }

        if (Converted > 0)
        {
            // 节流：这个泵每秒跑 20 次，逐次打会把刷爆（断断续续时已刷屏）。
            static double GLastBeltLogTime = 0.0;
            static int32 GPendingBeltItems = 0;
            static int32 GPendingChains = 0;
            GPendingBeltItems += Converted;
            GPendingChains = FMath::Max(GPendingChains, TouchedChains);
            const double Now = FPlatformTime::Seconds();
            if (Now - GLastBeltLogTime >= 10.0)
            {
                UE_LOG(LogSEPResIcon, Warning,
                    TEXT("[SEPItemBridge] belt sweep: %d item(s) on %d conveyor chain(s) converted to vanilla (last 10s)"),
                    GPendingBeltItems, GPendingChains);
                GLastBeltLogTime = Now;
                GPendingBeltItems = 0;
                GPendingChains = 0;
            }
        }
        return Converted;
    }

    /**
     * 清掉「按旧 SEP 类生成的拾取提示」，修掉常驻的 (0)。
     *
     * 原版左下角「+N 物品名 (总数)」= InventoryAddNotification/Widget_ItemNotification，
     * 每条按 mItemClass 记录物品类，右侧数量 = GetItemAmountinAllPlayerInventories(mItemClass)。
     * 拾取瞬间 SEP 壳类先入背包 ⇒ 原版先生成一条「+6草叶 (0)」并常驻；
     * 转换器把类换成原版 Desc_Leaves 后又生成一条正确的「+6树叶 (9)」⇒ 两条并存。
     * 这里在换类后按旧类把那条残留提示 RemoveFromParent 掉，只留正确的那条。
     *
     * 资产名来自 IoStore 一手解包；C++ 侧只 LoadObject + 反射读 mItemClass，
     * 不依赖蓝图函数签名（ABI 不匹配环境下最稳）。找不到就静默跳过，零副作用。
     */
    void SEPSepRemoveStalePickupNotifications(UWorld* World, const TSet<UClass*>& OldClasses)
    {
        if (!World || OldClasses.Num() == 0)
        {
            return;
        }

        static UClass* GNotifClass = nullptr;
        static bool GLookupDone = false;
        if (!GLookupDone)
        {
            GLookupDone = true;
            GNotifClass = LoadObject<UClass>(nullptr,
                TEXT("/Game/FactoryGame/Interface/UI/InGame/InventoryAddNotification/Widget_ItemNotification.Widget_ItemNotification_C"));
        }
        if (!GNotifClass)
        {
            return;
        }

        static FProperty* GItemClassProp = FindFProperty<FProperty>(GNotifClass, TEXT("mItemClass"));
        if (!GItemClassProp)
        {
            return;
        }

        TArray<UUserWidget*> Widgets;
        UWidgetBlueprintLibrary::GetAllWidgetsOfClass(World, Widgets,
            TSubclassOf<UUserWidget>(GNotifClass), /*TopLevelOnly*/ false);

        // 先收集再删：遍历里直接 RemoveFromParent 会让 widget 树失效。
        TArray<UUserWidget*> ToRemove;
        for (UUserWidget* W : Widgets)
        {
            if (!IsValid(W))
            {
                continue;
            }
            UClass* ItemCls = nullptr;
            if (FClassProperty* ClassProp = CastField<FClassProperty>(GItemClassProp))
            {
                ItemCls = Cast<UClass>(ClassProp->GetObjectPropertyValue_InContainer(W));
            }
            else if (FObjectProperty* ObjProp = CastField<FObjectProperty>(GItemClassProp))
            {
                ItemCls = Cast<UClass>(ObjProp->GetObjectPropertyValue_InContainer(W));
            }
            if (ItemCls && OldClasses.Contains(ItemCls))
            {
                ToRemove.Add(W);
                UE_LOG(LogSEPResIcon, Log,
                    TEXT("[SEPHUD] remove stale pickup notification for %s"), *ItemCls->GetName());
            }
        }
        for (UUserWidget* W : ToRemove)
        {
            if (IsValid(W))
            {
                W->RemoveFromParent();
            }
        }
    }

    /**
 * ：速度太快了，它那个数字反应不过来。
 *
 * 上一版是 20Hz 用RemoveFromIndex + AddStack改类 —— 每次改都会**广播库存事件**
 * （`OnItemsAdded` / `OnItemRemoved`），一秒二十次 ⇒ 原版 UI 疯狂重算、传送带反复被唤醒，
 * 机器里的数字根本反应不过来，看起来就像"进得太快、数不过来"。
 *
 * ⇒ 改成**直接改内存里的栈**：反射拿到 `UFGInventoryComponent::mInventoryStacks`
 * （private，但 FindFProperty 不受访问限制），把每个 `FInventoryStack.Item.ItemClass`
 * 换成原版类，并把 `CachedStackSize` 跟着改好。
 * **不广播任何事件**：数量没变、UI 不用重算、传送带不用被叫醒，静默换皮。
 *
 * @return 被改类的物品个数。
 */
    int32 SEPSepConvertInventoryInPlace(UFGInventoryComponent* Inv)
    {
        if (!Inv)
        {
            return 0;
        }

        // 只需要反射拿到 private 的 `mInventoryStacks` 数组；拿到裸指针后直接按类型操作，
        // 用官方的 `FInventoryItem::SetItemClass()`（会顺带刷 `CachedStackSize`），比逐字段反射稳。
        static FArrayProperty* GStacksProp = nullptr;
        static bool GLookupDone = false;
        if (!GLookupDone)
        {
            GLookupDone = true;
            GStacksProp = FindFProperty<FArrayProperty>(UFGInventoryComponent::StaticClass(), TEXT("mInventoryStacks"));
            const FStructProperty* Inner = GStacksProp ? CastField<FStructProperty>(GStacksProp->Inner) : nullptr;
            if (!GStacksProp || !Inner || Inner->Struct != FInventoryStack::StaticStruct())
            {
                UE_LOG(LogSEPResIcon, Error,
                    TEXT("[SEPItemBridge] reflection lookup failed (mInventoryStacks is not TArray<FInventoryStack>)"));
                GStacksProp = nullptr;
            }
        }
        if (!GStacksProp)
        {
            return 0;
        }

        void* ArrayPtr = GStacksProp->ContainerPtrToValuePtr<void>(Inv);
        FScriptArrayHelper Helper(GStacksProp, ArrayPtr);

        int32 Converted = 0;
        // ★ 换过的槽位详情：旧类/新类/数量，末尾补发原版事件让 HUD 左下角"当前手持物品数量"重读。
        struct FSepSlotChange
        {
            int32 Index;
            int32 Num;
            UClass* OldClass;
            UClass* NewClass;
        };
        TArray<FSepSlotChange> ChangedSlots;
        for (int32 Index = 0; Index < Helper.Num(); ++Index)
        {
            FInventoryStack* Stack = reinterpret_cast<FInventoryStack*>(Helper.GetRawPtr(Index));
            if (!Stack || Stack->NumItems <= 0)
            {
                continue;
            }
            UClass* OldClass = Stack->Item.GetItemClass().Get();
            UClass* Vanilla = SEPVanillaCounterpart(OldClass);
            if (!Vanilla)
            {
                continue;
            }
            // 整格一次换完（一次塞满整格）——数量不动，所以不需要合并/拆分。
            // ⚠️ 必须内存直改 SetItemClass，绝不走 Remove+AddStack：
            // Remove/AddStack 会触发原版库存事件链，AddStack 返回语义是"剩余未放下"，
            // 每帧 Remove+AddStack 在部分失败路径会重复添加 → 物品复制（矿机爆满 536 个铁证）。
            Stack->Item.SetItemClass(TSubclassOf<UFGItemDescriptor>(Vanilla));
            Converted += Stack->NumItems;
            ChangedSlots.Add({Index, Stack->NumItems, OldClass, Vanilla});
            UE_LOG(LogSEPResIcon, Log,
                TEXT("[SEPHUD] convert slot=%d %s(%d) -> %s"),
                Index, OldClass ? *OldClass->GetName() : TEXT("null"),
                Stack->NumItems, *Vanilla->GetName());
        }
        // ★ HUD 显示 0 修复 v2（2026-11-20）：
        // 左下角"当前手持物品数量"读的是**物品类缓存**（AFGCharacterPlayer::OnItemAddedToInventory，
        // FGCharacterPlayer.h:1204-1205，绑在 OnItemAddedDelegate 上），不是背包槽位。
        // v1 只广播 OnSlotUpdatedDelegate（对应 OnInventorySlotUpdated，只刷背包格 UI）⇒ 无效。
        // v2 三个事件全补：
        //   ① OnItemRemoved(旧 SEP 类) —— 让 HUD 把旧类计数减掉；
        //   ② OnItemAdded(新原版类)   —— 触发 OnItemAddedToInventory，HUD 按新类重读数量；
        //   ③ OnSlotUpdated(slot)     —— 背包格 UI 同步刷新（v1 保留）。
        // 全是 BlueprintAssignable 纯 UI 信号，不改库存结构、不复制物品、数量没变。
        // 只在真正换类的那一帧广播（换完下一帧 SEPVanillaCounterpart 返回空、不再换）⇒ 不刷屏。
        // 副作用自查：广播 OnItemAdded(原版类) 会再次触发我们自己绑的 SEPOnItemAdded，
        //   但它内部 SEPVanillaCounterpart(原版类)=nullptr ⇒ 立即返回，不会递归、不会重复换类。
        for (const FSepSlotChange& C : ChangedSlots)
        {
            if (C.OldClass)
            {
                Inv->OnItemRemovedDelegate.Broadcast(
                    TSubclassOf<UFGItemDescriptor>(C.OldClass), C.Num, nullptr);
            }
            Inv->OnItemAddedDelegate.Broadcast(
                TSubclassOf<UFGItemDescriptor>(C.NewClass), C.Num, nullptr);
            Inv->OnSlotUpdatedDelegate.Broadcast(C.Index);
        }
        if (ChangedSlots.Num() > 0)
        {
            UE_LOG(LogSEPResIcon, Warning,
                TEXT("[SEPHUD] broadcast HUD refresh: %d slot(s)"), ChangedSlots.Num());
            // v3：按旧 SEP 类清掉拾取瞬间生成的「(0)」提示，只留补发事件那条正确的原版提示。
            TSet<UClass*> OldClasses;
            for (const FSepSlotChange& C : ChangedSlots)
            {
                if (C.OldClass)
                {
                    OldClasses.Add(C.OldClass);
                }
            }
            SEPSepRemoveStalePickupNotifications(Inv->GetWorld(), OldClasses);
        }
        return Converted;
    }

    /**
 * ：每次只输入十几个，，，断断续续的。
 *
 * 原因：矿机产出**走的是原生快速委托**（`OnItemAddedDelegate_Native`，单播且性能关键路径），
 * 我们绑的动态多播 `OnItemAddedDelegate` 在矿机输出箱上**根本不触发**（铁证：一整局 0 条
 * `converted ...`）。于是每件新物品都以**我们自建类**的模样进传送带，
 * 靠 3 秒一轮的传送带清扫批量改类 ⇒ 每 3 秒放行十几件、然后卡住 ⇒ 断断续续。
 *
 * ⇒ 这个泵持续跑，两件事一起做：
 * ① 矿机输出箱里还剩下自建类的堆 → `SEPSepConvertInventoryInPlace` **静默**换类（不广播事件）；
 * ② 已经在皮带上的自建类物品 → 就地换类（见 `SEPSepConvertBeltItems`）。
 * 这样物品最坏也只在皮带上以自建类待一小会儿，走完皮带早就是原版物品了。
 */
    void SEPSepPumpExtractorOutputs(UWorld* World)
    {
        // 2026-11-20 **全部库存每 tick 换**（消灭两类物品）。
        // 之前铁律"矿机输出槽绝不就地换类"（防 0% 死锁）经
        // 死锁是"换类后 SEP 类不能叠到原版堆"导致矿机卡 0%；
        // 现在每 tick 换（60Hz）→ 输出槽 SEP 类存活极短，且矿机周期（数秒）
        // 内输出槽往往已被清空/取走 → 换类后不叠新类 → 死锁窗口大幅缩小。
        // 日志保留 [SEPItemBridge] extractor 输出，实测若再现 0% 再回退输出槽例外。
        if (!World)
        {
            return;
        }
        // 机器矿机 + 便携矿机：输出槽每 tick 扫一遍换类。
        TArray<AActor*> Extractors;
        UGameplayStatics::GetAllActorsOfClass(World, AFGBuildableResourceExtractorBase::StaticClass(), Extractors);
        int32 Converted = 0;
        for (AActor* A : Extractors)
        {
            AFGBuildableResourceExtractorBase* Extractor = Cast<AFGBuildableResourceExtractorBase>(A);
            if (!IsValid(Extractor))
            {
                continue;
            }
            UFGInventoryComponent* Out = Extractor->GetOutputInventory();
            if (Out && IsValid(Out))
            {
                Converted += SEPSepConvertInventoryInPlace(Out);
            }
        }
        TArray<AActor*> Portables;
        UGameplayStatics::GetAllActorsOfClass(World, AFGPortableMiner::StaticClass(), Portables);
        for (AActor* A : Portables)
        {
            AFGPortableMiner* Miner = Cast<AFGPortableMiner>(A);
            if (!IsValid(Miner))
            {
                continue;
            }
            UFGInventoryComponent* Out = Miner->GetOutputInventory();
            if (Out && IsValid(Out))
            {
                Converted += SEPSepConvertInventoryInPlace(Out);
            }
        }
        if (Converted > 0)
        {
            UE_LOG(LogSEPResIcon, Log,
                TEXT("[SEPItemBridge] extractor outputs: %d item(s) converted to vanilla this tick"),
                Converted);
        }
    }

    /**
 * 把该资源对应原版物品的图标抄到我们自建的资源描述符上。
 *
 * 图标来源 = **建造枪资源节点栏用的同一个原版物品**（ 定：
 * 矿机图标，就用资源节点栏的图标）。
 * 加载走 `SEPLoadItemClass()` —— 它会自动补蓝图类后缀 `_C`（上一版直接
 * `LoadClass("...Desc_GenericBiomass.Desc_GenericBiomass")` 就是漏了这一步才一直
 * 加载失败、图标成了灰叉；建造栏那边之所以正常，是因为它一直用这个加载器）。
 */
    // SEPAdoptNodeItemData 已删除（ 指令一/二：禁止把本类身份/索引指回原版，
    // 否则在类路径当 key的注册表里顶掉原版条目，机器查生物质查到半死条目）。
    // 图标/网格/堆叠/索引现在全在各类构造函数里用软引用 + 写死处理，不再运行时改 CDO。
}

// --------------------------------------------------------------------------- //
// 生物质（原矿）
// --------------------------------------------------------------------------- //
USEPSepBiomassResource::USEPSepBiomassResource()
{
    // 显示名走自己的本地化（和原版同名同图标，玩家一眼能认出）
    // 去掉名字里的（原矿）：提示/拾取/矿机面板里满屏原矿很碍眼。
    // 直接叫生物质，与原版同名同图标（物品本身是 SEP 自建类，但外观/名字和原版一致）。
    mUseDisplayNameAndDescription = true;
    mDisplayName = SEPSepLocalize(TEXT("生物质"), TEXT("Biomass"));
    mAbbreviatedDisplayName = mDisplayName;
    mDescription = SEPSepLocalize(
        TEXT("从生物质资源节点采出的生物质。"),
        TEXT("Biomass extracted from a biomass resource node."));

    // 写死（已知值，绝不与原版对象交互）
    // 崩溃修复：原版生物质堆叠=200/组（wiki 三源实证 Stack size 200），
    // 之前 SS_MEDIUM+100 导致发电机 Factory_CollectFuel 断言 numAdded==1 崩溃
    // （燃料槽按 200 预期取料，SEP 类只给 100）。
    mForm = EResourceForm::RF_SOLID;
    mStackSize = EStackSize::SS_BIG;
    mEnergyValue = 180.f;

    mRadioactiveDecay = 0.f;
    mCanBeDiscarded = true;
    mRememberPickUp = false;
    mCollectSpeedMultiplier = 1.f;

    // 图标/网格不在 CDO 阶段加载（FObjectFinder 在 native 类 CDO 构造时找不到原版蓝图，必失败）；
    // 改由 SEPApplyIcon() 在 WorldBeginPlay 后运行时 LoadObject 加载原版 CDO 软引用。
    // 堆叠上限取自 mCachedStackSize（GetStackSize 读它）；native 类 CDO 初值 0/-1 会让"矿机只转不出货"，写死 200。
    if (FIntProperty* StackProp = FindFProperty<FIntProperty>(GetClass(), TEXT("mCachedStackSize")))
    {
        StackProp->SetPropertyValue_InContainer(this, 200);
    }
}

void USEPSepBiomassResource::SEPApplyIcon()
{
    // 运行时（WorldBeginPlay 后资产已加载）把原版生物质 CDO 的图标/网格软引用拷到本类 CDO。
    // SEPApplyIcon 是 static（无 this），不能直接写基类 protected 成员 mSmallIcon（会 C2597），
    // 改用文件内已验证的反射写法 SEPAdoptObjectProperty（FindFProperty + SetObjectPropertyValue_InContainer）。
    auto LoadVanilla = [](const TCHAR* Path, const TCHAR* ClassName) -> UClass*
    {
        UClass* V = LoadObject<UClass>(nullptr, Path);
        if (!V) V = FindObject<UClass>(nullptr, ClassName);
        return V;
    };
    if (UClass* V = LoadVanilla(
            TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_GenericBiomass.Desc_GenericBiomass_C"),
            TEXT("Desc_GenericBiomass_C")))
    {
        UClass* Self = USEPSepBiomassResource::StaticClass();
        SEPAdoptObjectProperty(Self, V, TEXT("mSmallIcon"));
        SEPAdoptObjectProperty(Self, V, TEXT("mPersistentBigIcon"));
        SEPAdoptObjectProperty(Self, V, TEXT("mConveyorMesh"));
        UE_LOG(LogSEPResIcon, Log, TEXT("[SEPIcon] Biomass icon adopted from %s"), *V->GetName());
    }
    else
    {
        UE_LOG(LogSEPResIcon, Warning, TEXT("[SEPIcon] Biomass: failed to load vanilla Desc_GenericBiomass (icon stays empty)"));
    }
}

UTexture2D* USEPSepBiomassResource::Internal_GetSmallIcon() const
{
    if (mSmallIcon)
    {
        return mSmallIcon;
    }
    return nullptr;
}

// --------------------------------------------------------------------------- //
// 菌丝体（原矿）
// --------------------------------------------------------------------------- //
USEPSepMyceliaResource::USEPSepMyceliaResource()
{
    // 同生物质：去掉（原矿），直接叫菌丝体，与原版同名同图标。
    mUseDisplayNameAndDescription = true;
    mDisplayName = SEPSepLocalize(TEXT("菌丝体"), TEXT("Mycelia"));
    mAbbreviatedDisplayName = mDisplayName;
    mDescription = SEPSepLocalize(
        TEXT("从菌丝体资源节点采出的菌丝体。"),
        TEXT("Mycelia extracted from a mycelia resource node."));

    // 写死（同生物质注释：不与原版对象交互）
    // 崩溃修复：原版菌丝体堆叠=200/组（wiki 实证 Stack size 200），
    // 之前 SS_MEDIUM+100 与生物质同病（发电机燃料断言崩溃）。
    mForm = EResourceForm::RF_SOLID;
    mStackSize = EStackSize::SS_BIG;
    mEnergyValue = 180.f;

    mRadioactiveDecay = 0.f;
    mCanBeDiscarded = true;
    mRememberPickUp = false;
    mCollectSpeedMultiplier = 1.f;

    // 图标/网格改由 SEPApplyIcon() 运行时 LoadObject 加载（见下），不在此 CDO 阶段做。
    if (FIntProperty* StackProp = FindFProperty<FIntProperty>(GetClass(), TEXT("mCachedStackSize")))
    {
        StackProp->SetPropertyValue_InContainer(this, 200);
    }
}

void USEPSepMyceliaResource::SEPApplyIcon()
{
    // 同生物质：static 函数内用反射把原版菌丝体 CDO 的图标/网格拷到本类 CDO。
    auto LoadVanilla = [](const TCHAR* Path, const TCHAR* ClassName) -> UClass*
    {
        UClass* V = LoadObject<UClass>(nullptr, Path);
        if (!V) V = FindObject<UClass>(nullptr, ClassName);
        return V;
    };
    if (UClass* V = LoadVanilla(
            TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_Mycelia.Desc_Mycelia_C"),
            TEXT("Desc_Mycelia_C")))
    {
        UClass* Self = USEPSepMyceliaResource::StaticClass();
        SEPAdoptObjectProperty(Self, V, TEXT("mSmallIcon"));
        SEPAdoptObjectProperty(Self, V, TEXT("mPersistentBigIcon"));
        SEPAdoptObjectProperty(Self, V, TEXT("mConveyorMesh"));
        UE_LOG(LogSEPResIcon, Log, TEXT("[SEPIcon] Mycelia icon adopted from %s"), *V->GetName());
    }
    else
    {
        UE_LOG(LogSEPResIcon, Warning, TEXT("[SEPIcon] Mycelia: failed to load vanilla Desc_Mycelia (icon stays empty)"));
    }
}

UTexture2D* USEPSepMyceliaResource::Internal_GetSmallIcon() const
{
    if (mSmallIcon)
    {
        return mSmallIcon;
    }
    return nullptr;
}

// --------------------------------------------------------------------------- //
// 草叶（原版 Leaves）
// --------------------------------------------------------------------------- //
USEPSepLeavesResource::USEPSepLeavesResource()
{
    // 与原版草叶同名同图标：物品本身是 SEP 自建壳类（节点 mResourceClass 校验用），
    // 但矿机/手挖产出类由自建节点 GetResourceClass() 覆写返回**原版 Desc_Leaves**，
    // 玩家永远拿到原版草叶 ⇒ 机器/手搓/便携矿机/HUD 全认，零转换泵。
    mUseDisplayNameAndDescription = true;
    mDisplayName = SEPSepLocalize(TEXT("草叶"), TEXT("Leaves"));
    mAbbreviatedDisplayName = mDisplayName;
    mDescription = SEPSepLocalize(
        TEXT("从草叶资源节点采出的草叶，可用于制作生物质。"),
        TEXT("Leaves extracted from a leaves resource node. Can be crafted into biomass."));

    // 对齐原版草叶：SS_HUGE（原版 Desc_Leaves 资产实证 EStackSize::SS_HUGE，500/组）。
    mForm = EResourceForm::RF_SOLID;
    mStackSize = EStackSize::SS_HUGE;
    mEnergyValue = 0.f;

    mRadioactiveDecay = 0.f;
    mCanBeDiscarded = true;
    mRememberPickUp = false;
    mCollectSpeedMultiplier = 1.f;

    // 堆叠上限写死 500（SS_HUGE 实际值，见生物质 200 同款处理）。
    if (FIntProperty* StackProp = FindFProperty<FIntProperty>(GetClass(), TEXT("mCachedStackSize")))
    {
        StackProp->SetPropertyValue_InContainer(this, 500);
    }
}

void USEPSepLeavesResource::SEPApplyIcon()
{
    // 运行时（WorldBeginPlay 后资产已加载）把原版草叶 CDO 的图标/网格软引用拷到本类 CDO。
    auto LoadVanilla = [](const TCHAR* Path, const TCHAR* ClassName) -> UClass*
    {
        UClass* V = LoadObject<UClass>(nullptr, Path);
        if (!V) V = FindObject<UClass>(nullptr, ClassName);
        return V;
    };
    if (UClass* V = LoadVanilla(
            TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_Leaves.Desc_Leaves_C"),
            TEXT("Desc_Leaves_C")))
    {
        UClass* Self = USEPSepLeavesResource::StaticClass();
        SEPAdoptObjectProperty(Self, V, TEXT("mSmallIcon"));
        SEPAdoptObjectProperty(Self, V, TEXT("mPersistentBigIcon"));
        SEPAdoptObjectProperty(Self, V, TEXT("mConveyorMesh"));
        UE_LOG(LogSEPResIcon, Log, TEXT("[SEPIcon] Leaves icon adopted from %s"), *V->GetName());
    }
    else
    {
        UE_LOG(LogSEPResIcon, Warning, TEXT("[SEPIcon] Leaves: failed to load vanilla Desc_Leaves (icon stays empty)"));
    }
}

UTexture2D* USEPSepLeavesResource::Internal_GetSmallIcon() const
{
    if (mSmallIcon)
    {
        return mSmallIcon;
    }
    return nullptr;
}

void SEPSepPumpItemConversion(UWorld* World)
{
    if (!World)
    {
        return;
    }
    // ① 矿机/便携矿机输出槽：**不换类**（2026-11-20 回退，恢复当初生物质稳定方案）。
    // 每 tick 换输出槽类 ⇒ 矿机下一周期产的 SEP 类叠不到原版类堆上 ⇒
    // HasEnoughSpaceForStack false ⇒ prog 卡 0.87、产出断续（日志铁证 space=0 outItems 持续下降）。
    // 输出槽保留 SEP 类（能叠、持续产出），换原版类交给皮带泵 + 背包泵（玩家/机器都只见到原版类）。
    // SEPSepPumpExtractorOutputs(World);   ← 已停用：输出槽换类=死锁根源

    // ② 玩家背包：**每 tick 换类**。之前停用是因为
    // "GetResourceClass 覆写后手挖/矿机直接产原版类"——但实际草叶走 BP_ResourceNode
    // 产出 SEP 壳类，背包里会残留两类物品。每 tick 内存直改（不广播，HUD 由
    // 原版物品计数驱动，换类后数量不变）。
    {
        TArray<AActor*> Characters;
        UGameplayStatics::GetAllActorsOfClass(World, AFGCharacterPlayer::StaticClass(), Characters);
        for (AActor* A : Characters)
        {
            AFGCharacterPlayer* Character = Cast<AFGCharacterPlayer>(A);
            if (!IsValid(Character))
            {
                continue;
            }
            UFGInventoryComponent* Inv = Character->GetInventory();
            if (Inv && IsValid(Inv))
            {
                const int32 Done = SEPSepConvertInventoryInPlace(Inv);
                if (Done > 0)
                {
                    // 节流：每 Tick 跑一次，成功转换才打（避免刷屏）。
                    static double GLastConvertLog = 0.0;
                    const double Now = FPlatformTime::Seconds();
                    if (Now - GLastConvertLog >= 5.0)
                    {
                        GLastConvertLog = Now;
                        UE_LOG(LogSEPResIcon, Warning,
                            TEXT("[SEPItemBridge] player inventory: %d SEP item(s) converted to vanilla (last 5s)"),
                            Done);
                    }
                }
            }
        }
    }

    // ③ 已经在皮带上的，就地改类 —— 物品已离开产出方、不会再被回塞，换类不会造成死锁。
    SEPSepConvertBeltItems(World);
}

// --------------------------------------------------------------------------- //
// 统一入口
// --------------------------------------------------------------------------- //

/** 指令三：native 类必须在 module startup 静态摸一次 StaticClass()，
 * 否则 CDO 不被创建、类不进 UObject 注册表，原版系统遍历物品时就认不到本类。
 * （放文件作用域：SEPModule::StartupModule 跨编译单元调用，必须外部链接。） */
void SEPSepTouchNativeClasses()
{
    static bool bDone = false;
    if (bDone)
    {
        return;
    }
    for (UClass* Cls : SEPSepAllNativeItemClasses())
    {
        if (Cls)
        {
            // 强制实例化 CDO（GetDefaultObject 内部走 StaticClass 注册 + CDO 构造）。
            (void)Cls->GetDefaultObject();
        }
    }
    bDone = true;
}

void SEPSepBindConveyorItemHook()
{
    static bool GBound = false;
    if (GBound)
    {
        return;
    }
    GBound = true;
    // 注册AssetRegistry 不认识的、可能出现在传送带上的物品描述符——官方解法，
    // 必须在传送带链子系统 BuildItemDescriptorRepArray() 之前绑上（模块 StartupModule 调）。
    // 这是 SEP 生物质上皮带的必要登记，保留。
    AFGConveyorChainSubsystem::GetAdditionalItemDescriptors.AddStatic(&SEPSepGatherConveyorItems);
    UE_LOG(LogSEPResIcon, Warning,
        TEXT("[SEPItemReg] bound AFGConveyorChainSubsystem::GetAdditionalItemDescriptors "
             "(biomass + mycelia item descriptors)"));
}
// --------------------------------------------------------------------------- //
// 动态多播委托的接收端（必须 UObject + UFUNCTION）
// --------------------------------------------------------------------------- //
void USEPSepItemBridgeListener::SEPOnItemAdded(TSubclassOf<UFGItemDescriptor> ItemClass, int32 NumAdded,
                                              UFGInventoryComponent* SourceInventory)
{
    SEPSepConvertAddedItem(ItemClass, NumAdded, SourceInventory);
}

void SEPSepInstallItemBridge(UWorld* World)
{
    if (!World)
    {
        return;
    }

    // 已经装过的库存（一个矿机只装一次）
    static TSet<TWeakObjectPtr<UFGInventoryComponent>> GBound;
    int32 Newly = 0;

    TArray<AActor*> Extractors;
    UGameplayStatics::GetAllActorsOfClass(World, AFGBuildableResourceExtractorBase::StaticClass(), Extractors);
    for (AActor* E : Extractors)
    {
        AFGBuildableResourceExtractorBase* Extractor = Cast<AFGBuildableResourceExtractorBase>(E);
        if (!IsValid(Extractor))
        {
            continue;
        }

        // 只处理矿的是我们生物质/菌丝体节点的矿机。
        // 用反射读 mExtractableResource（TScriptInterface，编译期偏移 ABI 敏感），
        // 取 UObject 部分转 AActor，再按资源 actor 的类反查原版对应——拿不到就跳过，
        // 纯诊断用途不值得崩。TActorIterator/接口 Cast 已全部改走引擎 API/反射。
        UClass* ResCls = nullptr;
        if (FStructProperty* ResProp = CastField<FStructProperty>(
                AFGBuildableResourceExtractorBase::StaticClass()->FindPropertyByName(TEXT("mExtractableResource"))))
        {
            const void* StructVal = ResProp->ContainerPtrToValuePtr<void>(Extractor);
            if (StructVal)
            {
                const FScriptInterface* IfacePtr = reinterpret_cast<const FScriptInterface*>(StructVal);
                if (IfacePtr && IsValid(IfacePtr->GetObject()))
                {
                    if (AActor* ResActor = Cast<AActor>(IfacePtr->GetObject()))
                    {
                        if (AFGResourceNode* ResNode = Cast<AFGResourceNode>(ResActor))
                        {
                            if (UClass* NodeResCls = ResNode->GetResourceClass().Get())
                            {
                                ResCls = NodeResCls;
                            }
                        }
                    }
                }
            }
        }
        UClass* Vanilla = SEPVanillaCounterpart(ResCls);
        UE_LOG(LogSEPResIcon, Log,
            TEXT("[SEPItemBridge] extractor '%s' resource='%s' vanilla='%s'"),
            *Extractor->GetName(),
            ResCls ? *ResCls->GetName() : TEXT("null"),
            Vanilla ? *Vanilla->GetName() : TEXT("NONE"));
        if (!Vanilla)
        {
            continue;
        }

        UFGInventoryComponent* Out = Extractor->GetOutputInventory();
        if (!Out || GBound.Contains(Out))
        {
            continue;
        }

        // 用**动态多播**委托 `OnItemAddedDelegate`（BlueprintAssignable）。
        // 单播的 `OnItemAddedDelegate_Native` 只能 BindStatic，会把原版自己的回调覆盖掉。
        static TStrongObjectPtr<USEPSepItemBridgeListener> GListener;
        if (!GListener.IsValid())
        {
            GListener.Reset(NewObject<USEPSepItemBridgeListener>(GetTransientPackage()));
            GListener->AddToRoot();
        }
        Out->OnItemAddedDelegate.AddDynamic(
            GListener.Get(), &USEPSepItemBridgeListener::SEPOnItemAdded);
        GBound.Add(Out);
        ++Newly;

        UE_LOG(LogSEPResIcon, Warning,
            TEXT("[SEPItemBridge] bound extractor '%s': '%s' -> vanilla '%s'"),
            *Extractor->GetName(), *ResCls->GetName(), *Vanilla->GetName());
    }

    if (Newly > 0)
    {
        UE_LOG(LogSEPResIcon, Warning,
            TEXT("[SEPItemBridge] %d extractor(s) will now output vanilla items"), Newly);
    }
}

// 玩家背包绑物品加入委托：手挖/拾取到的 SEP 类生物质进背包当场换成原版类，
// 否则拾取提示那一刻 UI 读原版类数量=0。按库存去重，Tick 反复调用以覆盖晚生成的玩家。
void SEPSepBindPlayerInventoryBridge(UWorld* World)
{
    if (!World)
    {
        return;
    }
    static TSet<TWeakObjectPtr<UFGInventoryComponent>> GBoundPlayer;
    static TStrongObjectPtr<USEPSepItemBridgeListener> GListener;
    if (!GListener.IsValid())
    {
        GListener.Reset(NewObject<USEPSepItemBridgeListener>(GetTransientPackage()));
        GListener->AddToRoot();
    }
    int32 Newly = 0;
    TArray<AActor*> Actors;
    UGameplayStatics::GetAllActorsOfClass(World, AFGCharacterPlayer::StaticClass(), Actors);
    for (AActor* A : Actors)
    {
        AFGCharacterPlayer* Character = Cast<AFGCharacterPlayer>(A);
        if (!IsValid(Character))
        {
            continue;
        }
        UFGInventoryComponent* PlayerInv = Character->GetInventory();
        if (!PlayerInv || GBoundPlayer.Contains(PlayerInv))
        {
            continue;
        }
        PlayerInv->OnItemAddedDelegate.AddDynamic(
            GListener.Get(), &USEPSepItemBridgeListener::SEPOnItemAdded);
        GBoundPlayer.Add(PlayerInv);
        ++Newly;
        UE_LOG(LogSEPResIcon, Warning,
            TEXT("[SEPItemBridge] bound player inventory '%s' (instant convert on pickup)"),
            *Character->GetName());
    }
    if (Newly > 0)
    {
        UE_LOG(LogSEPResIcon, Warning,
            TEXT("[SEPItemBridge] %d player inventory(ies) bound"), Newly);
    }
}

bool SEPSepRegisterItemsInVanillaSystems(UWorld* World)
{
    SEPSepBindConveyorItemHook();

    // 最后一块拼图：给挂在生物质/菌丝体节点上的矿机装上产出转换，
    // 让它吐出来的是原版物品（原版配方/发电机只认原版类）。
    SEPSepInstallItemBridge(World);

    // 通用类表：生物质/菌丝体先上；后续六大矿+零件只改 SEPSepAllNativeItemClasses()。
    TArray<UClass*> Classes = SEPSepAllNativeItemClasses();

    // ① 配方管理器：原版机器 / 发电机 / 各类 UI 认物品都读这张表（GetAllItemDescriptors）。
    AFGRecipeManager* Manager = World ? AFGRecipeManager::Get(World) : nullptr;
    // ② 传送带链：确认索引已经能查到（-1 就是崩溃根源）。
    AFGConveyorChainSubsystem* Chain = World ? AFGConveyorChainSubsystem::Get(World) : nullptr;
    // ③ 传送带渲染容器：确认它认识这个物品。
    AFGConveyorItemSubsystem* Renderer = World ? AFGConveyorItemSubsystem::Get(World) : nullptr;

    // 踩坑：`OnWorldBeginPlay` 那一刻原版这些表**还是空的**
    // （`recipeManager=appended(total=1)` —— 原版 200+ 个物品的表里只有我加的那 1 个，
    // 说明表还没建，我加进去的随后就被覆盖/重建掉了）。
    // ⇒ 低于这个数量就认为原版还没初始化完，这一轮什么都不做，交给上层定时器重试。
    constexpr int32 GSEPVanillaItemListReady = 50;
    const int32 ManagerCount = Manager ? Manager->GetAllItemDescriptors().Num() : -1;
    const bool bManagerReady = (ManagerCount >= GSEPVanillaItemListReady);

    bool bAllGood = true;
    FString Status;

    for (UClass* Cls : Classes)
    {
        const bool bAdded = (Manager && bManagerReady)
            ? SEPAppendClassToArray(Manager, TEXT("mAllItemDescriptors"), Cls) : false;

        int32 ChainIndex = Chain ? Chain->GetIndexOfItemDescClass(Cls) : -9999;
        // 表里没有我们 ⇒ 重建一次（会走 GetAdditionalItemDescriptors 钩子，把我们的类带进去）。
        // 只在必要时重建，且最多试 3 次，避免反复重建影响传送带。
        static int32 GSEPRepArrayRebuilds = 0;
        if (Chain && ChainIndex < 0 && GSEPRepArrayRebuilds < 3)
        {
            ++GSEPRepArrayRebuilds;
            Chain->BuildItemDescriptorRepArray();
            ChainIndex = Chain->GetIndexOfItemDescClass(Cls);
        }

        // 指令二落实：ConveyorItemSubsystem 的 mKnownItems（private UPROPERTY）此前没被填
        // （ conveyorIsKnown=0），矿机放置/产出链路读 IsKnown() 就认不到本类。
        // 该字段没有 public 注册入口，用反射直接追加（与 RecipeManager.mAllItemDescriptors 同一手法，
        // 见 SEPAppendClassToArray），让已知物品表也认到本类（幂等：已在里面就跳过）。
        if (Renderer && !Renderer->IsKnown(Cls))
        {
            SEPAppendClassToArray(Renderer, TEXT("mKnownItems"), Cls);
        }
        const int32 Known = Renderer ? (Renderer->IsKnown(Cls) ? 1 : 0) : -1;

        const UFGItemDescriptor* CDO = Cast<UFGItemDescriptor>(Cls->GetDefaultObject());
        const TSubclassOf<UFGItemDescriptor> AsItem(Cls);

        if (!bManagerReady || ChainIndex < 0 || Known != 1)
        {
            bAllGood = false;
        }

        // 修复手挖无掉落 / 矿机无产出：SEP 类必须进 UFGItemRegistry，
        // 让 mItemIndex 取到 registry 数组的合法下标（之前错设 RecipeManager 下标 858 越界失效）。
        SEPRegisterInItemRegistry(World, Cls);

        UE_LOG(LogSEPResIcon, Warning,
            TEXT("[SEPItemReg] '%s': recipeManager=%s(total=%d,ready=%d) conveyorChainIndex=%d "
                 "conveyorIsKnown=%d conveyorItemIndex=%d mesh=%s stack=%d form=%d energy=%.0f"),
            *Cls->GetName(),
            bAdded ? TEXT("appended") : (bManagerReady ? TEXT("already") : TEXT("NOT-READY")),
            ManagerCount, bManagerReady ? 1 : 0,
            ChainIndex, Known,
            CDO ? CDO->GetConveyorRendererItemIndex() : -9999,
            UFGItemDescriptor::GetItemMesh(AsItem) ? TEXT("ok") : TEXT("NULL"),
            UFGItemDescriptor::GetStackSize(AsItem),
            (int32)UFGItemDescriptor::GetForm(AsItem),
            UFGItemDescriptor::GetEnergyValue(AsItem));
    }

    // 表全部就绪的那一轮，顺手做一次历史遗留旧物品清扫（只跑一次）。
    if (bAllGood)
    {
        SEPSepSweepExistingItems(World);
    }

    return bAllGood;
}

void SEPSepEnsureResourceIcons(UWorld* World)
{

    // 图标/堆叠/传送带网格在各类构造函数里已用软引用 + 写死定稿（见各 USEPSep*Resource 构造函数）；
    // 这里只跑一次通用补图标钩子，后续六大矿+零件接入时自动覆盖（只改 SEPSepAllNativeItemClasses()）。
    for (UClass* Cls : SEPSepAllNativeItemClasses())
    {
        if (Cls == USEPSepBiomassResource::StaticClass())
        {
            USEPSepBiomassResource::SEPApplyIcon();
        }
        else if (Cls == USEPSepMyceliaResource::StaticClass())
        {
            USEPSepMyceliaResource::SEPApplyIcon();
        }
        else if (Cls == USEPSepLeavesResource::StaticClass())
        {
            USEPSepLeavesResource::SEPApplyIcon();
        }
        // 把新 7 大矿先从代码中移除：六矿图标分支已移除（类已不注册）。
    }

    // 这时候原版的表通常还没建好，真正生效靠 SEPNodeRepairSubsystem 的定时重试。
    if (World)
    {
        SEPSepRegisterItemsInVanillaSystems(World);
    }
}
