#pragma once

#include "CoreMinimal.h"
#include "Resources/FGResourceNode.h"
#include "SEPNodeActor.generated.h"

class UStaticMeshComponent;
class UBoxComponent;

/**
 * 我们自己造的资源节点（圆形、可放原版 MK1~MK3 采矿机）。
 *
 * 为什么必须自建：SDK 里 `AFGResourceNode` 的非抽象子类只有
 * * AFGResourceDeposit —— 手采沉积物，矿机放不上
 * * AFGResourceNodeGeyser —— 只能接地热发电机
 * * AFGResourceNodeFrackingCore / Satellite —— 都带 fracking 逻辑，且 abstract
 * 所以这里派生一个**具体**子类。
 *
 * 外观：原版节点是节点 actor + 旁边的 AFGNodeMeshActor 提供网格，
 * 运行时 spawn 没有那个伴生 actor，所以自己建 StaticMeshComponent，
 * 从原版 `<X>NodeData`（UFGResourceNodeData）里取 MT_Node 的网格/材质/偏移套上去。
 *
 * 桶装石油 / 桶装氮气：这两个是**普通物品**（form=RF_SOLID），不是
 * `UFGResourceDescriptor` 子类。但资源节点的 `mResourceClass` 字段类型是
 * `TSubclassOf<UFGResourceDescriptor>` —— 该类型只做**编译期**检查、不校验运行期类型，
 * 所以可以把原版桶装物品的 UClass 直接塞进去：
 * ⇒ 节点"资源"= 桶装石油 ⇒ 矿机每周期产出的就是**原版桶装石油**，
 * 玩家拿到的桶装石油可以直接进原版灌装机拆包（Recipe_UnpackageOil / _Nitrogen）。
 * 这样既满足矿机直接产桶装，又完全不新增/修改任何原版配方。
 */
UCLASS()
class AFGSEPResourceNodeActor : public AFGResourceNode
{
    GENERATED_BODY()

public:
    AFGSEPResourceNodeActor();

    /** 运行时初始化：资源 + 纯度 + 外观。 */
    void SEPInit(FName ResourceKey, EResourcePurity Purity);

    virtual void BeginPlay() override;

    // ----- IFGSignificanceInterface（原版基地图节点靠这个做远近裁剪）-----
    /**
 * 我们建的节点必须**永远可见**：
 * 原版 `AFGResourceNodeBase` 的构造里 `mAddToSignificanceManager = true`，
 * 网格/显隐由 significance 系统按距离裁剪（`LostSignificance` 时可能把 actor 藏起来）。
 * 运行时 spawn 的节点没有被正常注册的话，会一直处于"不显著"状态 ⇒ 看不见。
 * 这里把裁剪范围放到无限大，并且两个回调都不隐藏自己。
 */
    virtual void GainedSignificance_Implementation() override;
    virtual void LostSignificance_Implementation() override;
    virtual float GetSignificanceRange_Implementation() const override;

    /**
 * 改：**必须存盘**（之前 `ShouldSave=false` 导致读档罢工）。
 *
 * 血泪实证：`AFGSEPNodeBuildable::SEPUnderlyingNode` 和矿机的
 * `mExtractResourceNode` 都是 **SaveGame 引用** —— 指向一个不存盘的 actor，
 * 读档后引用全部变 null ⇒ 矿机找不到节点 ⇒ 生物质/菌丝体矿机罢工
 * （ 重进存档后便携矿机/采矿机开采生物质/菌丝体罢工）。
 *
 * 为什么之前设 false：节点是建造物的衍生物，读档时重新生成即可——但那是
 * 在读档后 SEPSpawnUnderlyingNode 会按 SaveGame 引用重建的假设下成立的；
 * 实际引用断裂后重建逻辑找不到旧节点（引用已是 null），矿机仍指着旧地址。
 * ⇒ 节点存盘，引用随存档一起恢复，矿机照常工作。
 */
    virtual bool ShouldSave_Implementation() const override { return true; }

    // ----- IFGUseableInterface 手挖（ 定稿）-----
    // 原版 BP_ResourceNode 的手挖产出物品类 = GetResourceClass()。自建节点用
    // GetResourceClass() 覆写返回**原版类**（裸指针绕 TSubclassOf 校验），
    // 手挖 OnUse → ExtractResourceAndGiveToPlayer 直接给玩家原版类 ⇒
    // 左下角数量正常、可烧/可投 sink/可交费用（原版系统全认）。
    /** 可交互（手挖需要 E 键触发）。 */
    virtual bool IsUseable_Implementation() const override { return true; }
    /** 覆写：强制可用状态。基类对非 UFGResourceDescriptor 子类（原版生物质/
 菌丝体）返回 NonConveyorResource（mIsUsableState=false）⇒ 按 E 无反应。 */
    virtual void UpdateUseState_Implementation(class AFGCharacterPlayer* byCharacter,
                                                const FVector& atLocation,
                                                class UPrimitiveComponent* componentHit,
                                                FUseState& out_useState) override;
    /** 手挖：给玩家资源（产出原版类，见 GetResourceClass 覆写）。 */
    virtual void OnUse_Implementation(class AFGCharacterPlayer* byCharacter,
                                       const FUseState& state) override;

    // 持续手挖（原版逻辑：按住 E 每 tick 掉资源 + 手臂动画）：
    // 原版 BP_ResourceNode 在 OnUse 里启动持续循环、OnUseStop 停止。
    // RegisterInteractingPlayer = 玩家开始持续交互（长按 E）。
    virtual void RegisterInteractingPlayer_Implementation(class AFGCharacterPlayer* player) override;
    /** 玩家松开 E → 停手挖循环。 */
    virtual void OnUseStop_Implementation(class AFGCharacterPlayer* byCharacter,
                                           const FUseState& state) override;
    virtual void UnregisterInteractingPlayer_Implementation(class AFGCharacterPlayer* player) override;

    /** 手挖循环：每 0.5s 给 1 个资源（原版手挖节奏）。 */
    void SEPHandMineTick();

    /** 停止手挖（清 Timer + 玩家引用）。 */
    void StopMining();

    // ----- IFGExtractableResourceInterface 覆写（不依赖基类 stub 行为）-----
    /** 允许在它上面放采矿机（基类默认 false）。 */
    virtual bool CanPlaceResourceExtractor() const override { return true; }
    /** 一台矿机占用一个节点。 */
    virtual bool CanBecomeOccupied() const override { return true; }
    /** 无限资源，永远有得挖。 */
    virtual bool HasAnyResources() const override { return true; }
    /** 无限资源：要多少给多少。 */
    virtual int32 ExtractResource(int32 Amount) override { return Amount; }
    /** 纯度倍率：不纯 0.5 / 普通 1.0 / 纯净 2.0（原版矿机速率规则）。 */
    virtual float GetExtractionSpeedMultiplier() const override;
    /** 覆写：矿机/手挖产出的物品类 = 原版类（绕 TSubclassOf 读时校验死结）。 */
    virtual TSubclassOf<UFGResourceDescriptor> GetResourceClass() const override;

    /**
 * 采矿机吸附时用它决定矿机摆在哪里。
 *
 * 原版节点靠伴生的 `AFGNodeMeshActor`（mMeshActor）定位，我们运行时 spawn 的节点
 * 没有那个伴生 actor，所以把位置/朝向直接交回自己的变换 —— 否则矿机可能被吸附到
 * 世界原点（表现为矿机放不上去 / 放到奇怪的位置）。
 */
    virtual FVector GetPlacementLocation(const FVector& hitLocation) const override;
    virtual FRotator GetPlacementRotation(const FVector& hitLocation) const override;

    /** 当前资源的显示名（/UI 用）。 */
    FString SEPGetResourceName() const;

    /** ：纯度中文文本（非虚，交互提示拼接用）。 */
    FText GetResourcePurityText() const;

    /** ：覆写交互提示文本（原版 stub 返回空 ⇒ 提示显示 RP_Pure 枚举名）。 */
    virtual FText GetLookAtDecription_Implementation(class AFGCharacterPlayer* byCharacter,
                                                      const FUseState& state) const override;

private:
    UPROPERTY()
    TObjectPtr<UStaticMeshComponent> SEPMesh;

    /**
 * 专门给能不能被射线打中用的碰撞盒。
 *
 * 为什么要单独一个盒子：矿机放置时的射线必须**打得到**这个 actor，
 * 而美术网格是否带 simple collision 我们无法保证（原版节点网格靠伴生
 * AFGNodeMeshActor 提供外观，网格本体不一定有可用碰撞）。
 * 自己给一个 BlockAll 的盒子，射线稳定命中 ⇒ 矿机才能识别并放上去。
 *
 * 定稿（手挖走手挖的路，矿机走矿机的路，两个别写一起）：
 * 这个盒是**矿机的路**——物理实体（QueryAndPhysics + 挡世界/Visibility 通道、
 * Pawn/Vehicle/Camera Ignore），采矿机/便携矿机放置射线认它。
 * 手挖走**另一条路**：SEPInteractBox（只留 Visibility，见下），两者不混。
 */
    UPROPERTY()
    TObjectPtr<UBoxComponent> SEPCollision;

    /**
 * 新增：**手挖交互盒**（只留 Visibility，不参物理）。
 * 口径：手挖交互盒只留 Visibility，不参物理，不挡人不挡车。
 * 准星交互 trace（Visibility）命中它 = 看到节点 → UpdateUseState → OnUse → 手挖。
 * 物理通道全 Ignore ⇒ 不参与采矿机放置/建筑放置检测/碰撞（矿机走 SEPCollision）。
 */
    UPROPERTY()
    TObjectPtr<UBoxComponent> SEPInteractBox;

    /** 本节点对应的资源 key。SaveGame：存档恢复后 key 必须保留，否则读档节点
 * key 为空 FName → 交互提示/取名显示 "None"（ 实锤）。 */
    UPROPERTY(SaveGame)
    FName SEPResourceKey;

    /** 本节点的纯度。 */
    UPROPERTY()
    TEnumAsByte<EResourcePurity> SEPPurity = EResourcePurity::RP_Normal;

    /** 按资源套用原版节点的圆形外观。 */
    void SEPApplyVisual(FName ResourceKey);

    // 持续手挖状态
    /** 手挖循环定时器句柄（按住 E 期间每 0.5s 给 1 个）。 */
    FTimerHandle SEPHandMineTimer;
    /** 当前正在手挖的玩家（OnUse 记录，OnUseStop/Unregister 清空）。 */
    UPROPERTY(Transient)
    TObjectPtr<class AFGCharacterPlayer> SEPMiningPlayer;
};
