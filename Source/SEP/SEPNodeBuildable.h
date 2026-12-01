#pragma once

#include "CoreMinimal.h"
#include "Buildables/FGBuildable.h"
#include "Resources/FGResourceNode.h"                    // EResourcePurity
#include "Resources/FGExtractableResourceInterface.h"   // 自己就是矿机能挖的资源节点
#include "Resources/FGResourceDescriptor.h"             // TSubclassOf<UFGResourceDescriptor>
#include "SEPNodeBuildable.generated.h"

/**
 * 节点地面接触基准相对模型最低点的抬高量（uu）。
 *
 * 资源节点网格 = 大石板主体 + 底部一小截突出的尖/柱。这截尖在原版里是埋进地形的，
 * 但 SEP 海图平台是浮在空中的板，没有地可埋。若把最低点当地面，整棵节点（石板主体）
 * 会被那截尖顶在半空（红框标出的悬空）。
 *
 * ⇒ 碰撞盒与贴地基准都排除这截尖：盒底 / 贴地基准抬到石板主体底面，
 * 尖沉进平台被遮住，石板整块平坐在台面上（节点中心落到约 60~75uu）。
 *
 * 尖高按网格总高比例估算（不同矿种占比相近），clamp 在合理区间防止极端值。
 * 若仍悬空 → 调大 0.28；若尖从平台底/侧面露出 → 调小。
 */
inline float SEPNodeContactRaise(float BottomZ, float TopZ, FName ResourceKey = FName())
{
    const float Height = FMath::Max(TopZ - BottomZ, 1.f);
    // ：之前固定下限 43 对矮矿（煤/硫/石油等原版 NodeData 节点，模型偏矮）
    // 过量，整棵埋进平台看不见。改为模型半高、上限 43自适应：
    // 铁矿/铜矿(H≈86→43)、石灰石(H≈152→仍夹 43) 保持已验收值不变；
    // 矮矿按自身半高下沉（底埋=半高、顶露=半高），自然贴地且不再被 43 强制压没。
    // 生物质是 ZScale=0.25 的薄层，再下沉就埋进平台看不见了 → 不沉、平贴台面。
    // 补：菌丝体**复用生物质同一套模型 + 同样 ZScale=0.25**（见 SEPNodeVisuals），
    // 之前漏了这条特判 ⇒ 被按模型半高 43 上限沉 21uu，薄层一半埋进平台（z 坐标不对）。
    // 同一模型必须同一贴地口径：raise=0，底面平贴台面。
    // 草叶同款（薄层模型，平贴台面）。
    if (ResourceKey == FName(TEXT("Biomass")) || ResourceKey == FName(TEXT("Mycelia"))
        || ResourceKey == FName(TEXT("Leaves")))
    {
        return 0.f;
    }
    // 煤/硫看不见、石油正常： Coal/Sulfur bounds = Z[-41..41]
    // （对称模型，无石灰石那种底部长尖）。原 raise=min(43,H/2)=41 把下半截埋进平台、只露半截，
    // 看着就像陷进去看不见。⇒ 煤/硫特判 raise=0：整棵坐平台、底面完整贴台面
    // （符合早先节点底部坐标完整贴合地基平台），不再埋没。
    // 石油/石灰石/铁/铜等不对称模型保持 min(43,H/2) 埋尖露主体（已验收）。
    if (ResourceKey == FName(TEXT("Coal")) || ResourceKey == FName(TEXT("Sulfur")))
    {
        return 0.f;
    }
    // 其它矿（铁/铜/石灰石/石油/菌丝体等）按模型半高下沉（上限 43），
    // 底部那截埋进平台、主体露在台面上，自然贴地。
    return FMath::Min(43.f, Height * 0.5f);
}

class UStaticMeshComponent;
class UBoxComponent;
class UFGRecipe;
class AFGResourceNodeBase;
class AFGNodeMeshActor;

/** 节点储量兜底常数：远超任何实际开采量，等价于无限。见 SEPForceNodeResourcesLeft。 */
constexpr int32 GSEPInfiniteResourcesLeft = 100000000;

/**
 * 产出无效根因补丁（ 定位）：
 * 矿机/手挖/便携矿机转得欢、一个不出= 底层 PlainNode 的 `mResourcesLeft` 一直是 0。
 * 根因：`AFGResourceNode::InitResource(class, amount, purity)` 内部给 `mResourcesLeft` 赋值前
 * 会先判 `if (resourceClass)`；SEP 自建类是 **UFGItemDescriptor 子类、不是 UFGResourceDescriptor
 * 子类**，TSubclassOf 的 `operator bool` 走类型校验返回 false ⇒ 赋值被整段跳过，`mResourcesLeft`
 * 停在默认 0 ⇒ 节点 `HasAnyResources()` 永远 false ⇒ 矿机每周期 `ExtractResource` 取到 0。
 * 这里在 InitResource 之后**直接反射写实例字段**兜底，绕过那道类型校验。
 * （定义见 SEPNodeBuildable.cpp，全局可见，供 Repair 子系统复用。）
 */
void SEPForceNodeResourcesLeft(class AFGResourceNodeBase* Node, int32 Value);

/** ：反射写 mAmount = RA_Infinite（绕过 InitResource 类型校验跳过）。 */
void SEPForceNodeAmountInfinite(class AFGResourceNodeBase* Node);

/**
 * ：反射把底层节点的 mMeshActor 指向 buildable（放置定位锚）。
 * 原版 GetPlacementLocation 靠伴生岩石定位矿机落点，没有它矿机/便携停地基。
 */
void SEPSetNodeMeshActor(class AFGResourceNodeBase* Node, class AActor* MeshHost);

/**
 * （节点依旧是装饰，手挖断链根因）：
 * `AFGNodeMeshActor::SetNodeActor()` 在 SDK 里是**空桩**（FGResourceNodeBase.cpp:17，
 * 函数体 `{ }`）——我们 spawn 岩石后调它，岩石的 `mNodeActor` 永远是 null！
 * 原版手挖链路：准星 Interact trace 命中岩石 mesh → 客户端沿岩石 `mNodeActor`
 * 找到节点 actor → 走节点 IFGUseableInterface → UpdateUseState/OnUse（手挖）。
 * mNodeActor 断了 ⇒ 命中岩石后找不到节点 ⇒ 准星不显示交互、E 无效（装饰）。
 * `mNodeActor` 是 **public** `TSoftObjectPtr<AFGResourceNodeBase>`（FGResourceNodeBase.h:68），
 * 但 SetNodeActor 是空桩 ⇒ 直接反射写（同 SEPSetNodeMeshActor 的 FSoftObjectProperty 写法）。
 */
void SEPSetRockNodeActor(class AActor* RockHost, class AFGResourceNodeBase* Node);

/**
 * （PEP OCR 实证：节点挂进蓝图资产管理器= BP_ResourceNodeManager）：
 * SEP 节点之前**从不进管理器**（游离节点）⇒ 原版交互系统（扫描器/地图/放置校验/部分交互）
 * 不认识它 ⇒ 装饰。PEP 的做法 = spawn 节点后把它和岩石**配对进管理器**。
 * 这里调 `AFGResourceNodeManager::PairNodesWithMeshes(nodeArray, meshArray)`（运行时真 dll
 * 执行，SDK 空桩只是编译占位），把 SEP 节点 + 伴生岩石配对上。
 */
void SEPRegisterNodeToManager(class AFGResourceNodeBase* Node, class AActor* RockHost);

/**
 * （ Step 1）：节点 actor 零碰撞组件是硬伤，优先修。
 * 原版节点虽然 SCS 无组件，但运行时 `ConditionallySetupComponents()` 很可能创建
 * mBoxComponent（交互/放置碰撞盒）——SEP spawn 的节点没走这条初始化 ⇒ 节点上
 * 没有任何可被 TC_Interact trace 命中的组件（NODEDIAG total=0 实证）。
 * 这里确保节点有交互盒：
 * ① 若 mBoxComponent 已存在（原版建过）→ dump 它的 extent/relTransform/profile/通道响应；
 * ② 若为空 → 以**岩石 mesh 的世界 bounds** 自动生成（转到节点局部空间，XY×1.10/Z×1.05
 * 放大，中心对准 mesh bounds 中心）——**不手填全局固定值**（ 19:48 指示）；
 * ③ QueryOnly + 抄原版 ResourceMesh profile + 显式 Interact(GameTraceChannel13)=Block。
 * 反射写回 protected mBoxComponent。
 */
void SEPEnsureNodeInteractBox(class AFGResourceNodeBase* Node, class AActor* RockHost);

/**
 * 建造枪里放下去的资源节点。
 *
 * 架构调整（一次解决 5 个问题）：
 * 旧做法是建造物 + 另一个 AFGResourceNode 子 actor两个东西叠在一起，带来一串麻烦：
 * · 节点 actor 的碰撞盒挡住建造枪射线 → 瞄不到新位置 → **新放的节点全堆在第一个位置**
 * · 拆除射线打到节点 actor（它不是 buildable）→ **拆不掉**
 * · 外观网格在另一个 actor 上、建造物把自己的预览网格隐藏 → **看不见**
 * · 全息图预览用 CDO 的默认网格、实际放置换资源网格 → **预览与实物不一致**
 * 现在改成：**建造物自己实现 `IFGExtractableResourceInterface`**，
 * 它既是可拆的建筑，又是矿机能放上去的资源节点，网格/碰撞都在自己身上。
 *
 * 放下去是哪种资源、哪种纯度不写死在类上（45 条目共用一个建造物类），
 * 而是从建造时用的配方反查：配方的 CDO 是 `USEPSepNodeRecipeBase`，带 SEPResourceKey / SEPPurity。
 */
UCLASS()
class AFGSEPNodeBuildable : public AFGBuildable, public IFGExtractableResourceInterface
{
    GENERATED_BODY()

public:
    AFGSEPNodeBuildable();

    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void Tick(float DeltaSeconds) override;

    /** 节点代表的资源 key（BeginPlay 之后有效）。 */
    UFUNCTION(BlueprintPure, Category = "SEP|Node")
    FName SEPGetResourceKey() const { return SEPNodeResourceKey; }

    /** 节点纯度（BeginPlay 之后有效）。 */
    UFUNCTION(BlueprintPure, Category = "SEP|Node")
    EResourcePurity SEPGetPurity() const { return SEPNodePurity; }

    /**
 * 给 CDO 设默认预览网格。
 * 在 SEPSepConfigureNodeBuildEntries() 里调用 —— 那时才能安全 LoadObject。
 */
    void SEPSetDefaultPreviewMesh();

    // ----- IFGExtractableResourceInterface（矿机放置/采矿全走这些）-----
    virtual void SetIsOccupied(bool occupied) override;
    virtual bool IsOccupied() const override;
    /** 一台矿机占用一个节点。 */
    virtual bool CanBecomeOccupied() const override;
    /** 无限资源。 */
    virtual bool HasAnyResources() const override;
    virtual TSubclassOf<UFGResourceDescriptor> GetResourceClass() const override;
    virtual bool DoesContainResource(TSubclassOf<UFGResourceDescriptor> ResourceClass) const override;
    /** 无限资源：要多少给多少。 */
    virtual int32 ExtractResource(int32 amount) override;
    /** 纯度倍率：不纯 0.5 / 普通 1.0 / 纯净 2.0（原版矿机速率规则）。 */
    virtual float GetExtractionSpeedMultiplier() const override;
    /** 矿机吸附到本节点所在位置。 */
    virtual FVector GetPlacementLocation(const FVector& hitLocation) const override;
    virtual FRotator GetPlacementRotation(const FVector& hitLocation) const override;
    /** 允许在它上面放采矿机。 */
    virtual bool CanPlaceResourceExtractor() const override;

    // ----- IFGSampleInterface（中键 sample 复制节点， 指令）-----
    // 根因（SEP.NodeDiag：ImplementsInterface=YES 但
    // FindFunction(CanSample)=NULL）：mod 的 UHT 不会像原版那样对接口
    // BlueprintNativeEvent 的 `_Implementation` override 自动生成反射声明，
    // 必须显式写 UFUNCTION(BlueprintNativeEvent) 本体声明才会进 generated.h。
    // （原版 FGVehicle 在游戏主 dll 里，UHT 走了另一条路；mod 侧必须显式标注。）
    /** 节点随时可被中键 sample。 */
    UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category = "Sample")
    bool CanSample() const;
    /** 返回同资源+同纯度的建造配方 ⇒ 建造枪直接切到该节点条目。 */
    UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category = "Sample")
    TSubclassOf<UFGRecipe> GetSampledRecipe() const;
    virtual bool CanSample_Implementation() const override;
    virtual TSubclassOf<UFGRecipe> GetSampledRecipe_Implementation() const override;

private:
    /** 从建造时用的配方里读出资源 key + 纯度。 */
    bool SEPResolveFromRecipe();

    /** 解析重试（建造流程里配方可能在 BeginPlay 之后才写上）。 */
    UFUNCTION()
    void SEPResolveRetry();

    /** 把自身网格换成该资源对应的原版节点网格，并校准碰撞盒。 */
    void SEPApplyPreviewMesh(FName ResourceKey);

    /** 按当前网格校准碰撞盒（矿机射线/拆除射线都要打得到它）。 */
    void SEPUpdateCollision();

    // ----- 拆除高亮（ ：拆除颜色做好，不然我没法分辨）-----
    /**
 * 被拆除射线看中时的高亮。
 * （一手源码）：原版 `AFGBuildable::TogglePendingDismantleMaterial()`
 * **不换材质**，唯一动作是 `UFGOutlineComponent::ShowOutline(this, EOutlineColor::OC_DISMANTLE)`
 * —— 即 outline 后处理描边，OC_DISMANTLE 枚举值 = 8（橙红）。
 * 之前我们自作聪明把网格材质换成全息图 invalid 材质 + stencil 6，
 * 而 stencil 6 = `OC_INVALIDHOLOGRAM`（无效全息图，浅红半透明）
 * ⇒ 看到浅红色透明，不是原版那种橙红。现改为直接走 outline 系统。
 */
    virtual void StartIsLookedAtForDismantle_Implementation(
        class AFGCharacterPlayer* byCharacter) override;
    virtual void StopIsLookedAtForDismantle_Implementation(
        class AFGCharacterPlayer* byCharacter) override;

    /** 开/关拆除高亮（走原版 outline 系统，OC_DISMANTLE = 橙红；同时覆盖背后真节点）。 */
    void SEPApplyDismantleHighlight(class AFGCharacterPlayer* ByCharacter, bool bHighlight);

    // ----- 背后那个原版真节点-----
    /**
 * 为什么要再挂一个原版节点（ 定论）：
 * 原版便携矿机的成员是 `TObjectPtr<AFGResourceNode> mExtractResourceNode`
 * —— **硬类型**，不是 `IFGExtractableResourceInterface` 接口。
 * 所以只让建造物实现接口，便携矿机/手动挖永远认不到它（
 * 观赏品，连手动挖都不行）。必须真的存在一个 `AFGResourceNode` 派生实例。
 * 分工：建造物负责外观 / 可拆 / 建造枪判定；这个节点只负责被挖。
 */
    void SEPSpawnUnderlyingNode();
    void SEPDestroyUnderlyingNode();

    /**
 * 把已经在世界里的原版节点恢复成刚建好时的可用状态（读档路径唯一入口）。
 *
 * 为什么必须有它（ 深夜，一手头文件核实）：
 * `AFGResourceNode` 上这些字段**全都不是 `SaveGame` 属性**：
 * · `mResourceClass` `EditAnywhere` （FGResourceNodeBase.h:249）
 * · `mAmount` `EditInstanceOnly`（FGResourceNode.h:174）
 * · `mExtractMultiplier` `EditDefaultsOnly`（FGResourceNode.h:186）
 * · `mCanPlaceResourceExtractor` `EditDefaultsOnly`（FGResourceNode.h:182）
 * · `mPurity` `EditInstanceOnly`（FGResourceNode.h:165）
 * 而 `mResourcesLeft` **是** `SaveGame`（FGResourceNode.h:177）。
 * ⇒ 读档后节点变成资源类为空 + 储量是存档残值 + 不是无限的怪状态：
 * `HasAnyResources()` / `ExtractResource()` 直接给出 0 个
 * ⇒ 矿机照转、动画正常、**每周期取到 0 个物品 = 永远没产出**。
 * 修法：读档时就地重跑一遍 `InitResource(类, RA_Infinite, 纯度)`，
 * 把资源类 / 储量 / 纯度重新写成刚建成的值（和新建路径完全一致）。
 */
    void SEPRestoreNodeRuntimeState(bool bMoveNode);

    /** 氮气读档：补回 mCore / 注册关系 / 卫星状态，**不挪卫星**（挪了抽取器就跑了）。 */
    void SEPRestoreNitrogenRig();

    /**
 * ：氮气的，主节点+4卫星节点是一体的。
 * 氮气在原版只能靠**资源井**采集：1 个核心节点（FrackingCore）
 * + 4 个卫星节点（FrackingSatellite），卫星要注册到核心上，
 * 加压器（FrackingSmasher）放核心、抽取器（FrackingExtractor）放卫星才有效。
 * 这里在放置氮气节点时**一次性**把这 5 个节点都生成出来，
 * 拆除时也一起销毁 —— 对外表现为一个建造物。
 */
    void SEPBuildNitrogenRig(class AFGResourceNodeFrackingCore* Core);

    /**
 * 把一颗卫星修成可用的状态：mCore 指向核心、没有网格就挂一个自己的网格并给碰撞。
 * 新建和读档重建都走这里（两处逻辑必须一致）。
 */
    void SEPFixupNitroSatellite(class AFGResourceNodeFrackingSatellite* Sat,
                                class AFGResourceNodeFrackingCore* Core, int32 Index);

    /** 给真节点挂碰撞探针（覆盖网格上半部；矿机 / 便携矿机 / 手动挖靠它命中）。 */
    void SEPBuildNodeProbe();

    /**
 * 拆不了 / 矿机放不上的真正解法：按玩家当前模式切换碰撞。
 *
 * 矛盾的本质：拆除射线和矿机放置射线走**同一条** ECC_Visibility，
 * 谁挡在前面谁赢 —— 所以单纯Z 分层只能二选一（拆得掉就放不了矿机，
 * 放得了矿机就拆不掉）。两头都报了，说明必须按模式切换。
 *
 * 破法：建造枪有明确的状态机 AFGBuildGun::GetCurrentState()，
 * 拆除态是 UFGBuildGunStateDismantle，可以直接查：
 * · 拆除模式 -> 建造物碰撞盒包住整个节点（射线必打建造物，拆得掉），探针关闭
 * · 其它模式 -> 建造物碰撞盒只占下半部，探针占上半部（矿机射线打得到真节点）
 */
    void SEPApplyCollisionMode(bool bDismantle);

    /** 当前是否有玩家的建造枪处于拆除状态（AFGBuildGun::GetCurrentState() == UFGBuildGunStateDismantle）。 */
    bool SEPIsPlayerInDismantleMode() const;

    /** 建造物碰撞盒两套几何：拆除用全包 / 建造用下半部。 */
    FVector SEPColliderDismantleExtent = FVector(300.f, 300.f, 150.f);
    FVector SEPColliderDismantleLoc = FVector::ZeroVector;
    FVector SEPColliderBuildExtent = FVector(300.f, 300.f, 75.f);
    FVector SEPColliderBuildLoc = FVector::ZeroVector;
    bool SEPDismantleModeActive = false;

    /** 该节点是否是本建造物生成的那个（建造枪判定时放行，避免挡住自己的射线）。 */
    bool SEPOwnsNodeActor(const AActor* Actor) const;

    UPROPERTY()
    TObjectPtr<UStaticMeshComponent> SEPPreviewMesh;

    /**
 * 晚：占用隐藏逻辑已撤除（菌丝体改复用生物质薄层模型 SM_Biomass_01，
 * 与生物质同形、不再穿模）。本字段已弃用，保留声明无害，待清理。
 */
    bool SEPPreviewHiddenForOccupancy = false;

    /** 矿机/拆除射线要打得到的实体（不依赖美术网格是否带 simple collision）。 */
    UPROPERTY()
    TObjectPtr<UBoxComponent> SEPCollision;

    /**
 * 对外声明的资源类。**必须存 UClass*，绝不能存 TSubclassOf<UFGResourceDescriptor>。**
 *
 * 依据（引擎头一手实证，`CoreUObject/Public/Templates/SubclassOf.h`）：
 * L46 `TSubclassOf(UClass* From) : Class(From) {}` —— 构造**不**校验
 * L110 `Get()/operator->/隐式转 UClass*`：
 * `if (!Class || !Class->IsChildOf(T::StaticClass())) return nullptr;` —— **读出来才校验**
 *
 * 生物质(`Desc_GenericBiomass`) / 菌丝体 / 桶装石油 / 桶装氮气 都不是
 * `UFGResourceDescriptor` 的子类，只是普通 `UFGItemDescriptor`
 * ⇒ 存进 `TSubclassOf<UFGResourceDescriptor>` 之后，任何 `if (SEPResourceClass)`
 * 或 `SEPResourceClass->` 都会拿到 nullptr。
 * 症状（ ，直证）：
 * `[SEPNodeBuild] ready: key='Biomass' ... resourceClass=NULL`
 * ⇒ `SEPSpawnUnderlyingNode()` 早退 ⇒ 背后原版节点 + 探针都没建
 * ⇒ 生物质/菌丝体**矿机放不上、也挖不动**。
 * 所以这里只存裸类指针，真正要塞给原版 API 时再用 `SEPWrapResourceClass()` 包一层
 * （包的时候同样不校验，原版内部按 `UFGItemDescriptor` 用，天然成立）。
 */
    UPROPERTY()
    TObjectPtr<UClass> SEPResourceClass;

    /** 是否已被矿机占用。 */
    UPROPERTY()
    bool SEPOccupied = false;

    /** 资源 key（SaveGame：读档还原用）。 */
    UPROPERTY(SaveGame)
    FName SEPNodeResourceKey;

    /** 纯度（SaveGame：读档还原用）。 */
    UPROPERTY(SaveGame)
    TEnumAsByte<EResourcePurity> SEPNodePurity = EResourcePurity::RP_Normal;

    /** 解析重试定时器。 */
    FTimerHandle SEPResolveTimer;

    /** 已重试次数。 */
    int32 SEPResolveTries = 0;

    /**
 * 定：先修全息节点坐标位置，然后全息位置放置的就是实体节点生成的位置。
 *
 * 现状（实证）：`SEPPreviewMesh`（全息网格）是按资产 AABB 手算的 Z 偏移摆位的，
 * 跟实际地基顶面会对不上 ⇒ 看到岩石浮在地基上方；而底层实体节点是按网格中心
 * 放在 buildable 原点上方的，它自己那块原版岩锥（读档后会被原版重新挂出来）就停在半空。
 *
 * 修法：延迟 1 秒起、每秒重试（最多 20 次），做两件事——
 * ① 全息网格贴地：取附近建筑（地基 / 平台）顶面最高的一档当地面，
 * 把 `SEPPreviewMesh` 的相对 Z 整体改成网格最低点正好落在地面上；
 * ② 实体节点与全息重合：把底层节点的可视网格整体挪到全息网格同一位置
 * （口径：全息摆在哪，实体就生成在哪）。
 */
    void SEPAlignHologramAndNode();
    void SEPAlignHologramToGround(float& OutGroundZ);
    bool SEPAlignUnderlyingNodeToHologram(float GroundZ);

    /**
 * 找底层节点那块**岩石**（`AFGNodeMeshActor`，独立 actor）。
 *
 * 血泪教训：原版 `AFGResourceNodeBase::GetMeshActor()` 是**普通 C++ inline 函数**
 * （`FGResourceNodeBase.h:225` `return mMeshActor.Get();`），**不是 UFUNCTION** ——
 * 所以以前 `FindFunction("GetMeshActor")` 永远返回 null，一直是 `nodeMeshActor=none`，
 * 那块停在半空的岩石既没被隐藏、也没被忽略，射线直接打在它身上 ⇒ `ground=450`。
 *
 * 正解：`AFGNodeMeshActor` 上有 **public** 的 `mNodeActor`（`FGResourceNodeBase.h:68`），
 * 遍历所有 `AFGNodeMeshActor` 按它指回的节点匹配即可（XY 近距兜底）。
 */
    AActor* SEPFindNodeMeshActor(const AFGResourceNodeBase* Node) const;

    /**
 * 贴地的唯一可信基准：从 `From` 向下打一条射线，取脚下真实承接面（地基/平台/海图底板）。
 *
 * 为什么不用扫 AFGBuildableFoundation：实证 `ground=450(actorZ)` —— 一块地基都没扫到，
 * 全部回退成 actor 自己的 Z，于是网格贴着半空的 actor，看起来永远悬空。
 * 射线是建造枪自己判能不能建用的同一套判据，且轻量化（合并）地基命中的
 * `AAbstractInstanceManager` 的 `ImpactPoint.Z` 也是真实顶面 Z，不会漏。
 *
 * @return 打到承接面返回 true（OutGroundZ 为命中点 Z）；6000uu 内什么都没打到返回 false。
 */
    bool SEPTraceGroundZ(const FVector& From, float& OutGroundZ) const;

    /** 诊断：把脚下打到了谁 + 玩家真实站立面打进（1 秒一次）。 */
    void SEPLogGroundDiag(FName Src, const FVector& From, float GroundZ, const TArray<FHitResult>& Hits) const;

    /** 诊断节流：上次打印脚下到底是什么的时间（秒）。 */
    mutable double SEPGroundDiagTime = -100.0;

    /** 启动全息贴地 + 实体与全息重合的重试定时器（1 秒起、每秒一次，最多 20 次）。 */
    void SEPStartAlign();

    /** 全息 / 实体对齐的重试定时器与次数。 */
    FTimerHandle SEPAlignTimer;
    int32 SEPAlignTries = 0;

    /**
 * 重考：记住上次成功落到过的地面 Z，作为射线/地基都失效时的兜底。
 * 绝不用半空 actorZ当兜底——那会让 GroundZ 自我锁死到 450 而永久浮空
 * （海图合并地基 AAbstractInstanceManager 的 ImpactPoint.Z 随 XY 乱跳 50/450，
 * 误取最高的 450 后就把 actor 抬高并再也下不来）。
 */
    float SEPLastGroundZ = 50.f;

    /**
 * 背后那个原版资源节点（矿机/便携矿机真正去挖的东西）。
 *
 * 必须 `SaveGame`（ 深夜，实证）：
 * 原来只靠 `Actor->Tags` 里的 `SEPNode:<名字>` 认领，但 **`AActor::Tags` 不是
 * `SaveGame` 属性** ⇒ 运行时 spawn 的节点读档后 tag 全丢 ⇒ `SEPSpawnUnderlyingNode()`
 * 每次读档都找不到旧的、又重建一份（`spawned real node` 14 次、
 * `re-attached existing node` 0 次），于是每读一次档就多一整代孤儿节点
 * （同一次读档里 `[SEPRepair]` 要修 35 个节点，而实际只有 14 个锚点）。
 * 把引用直接写进存档才是可靠做法（原版 `mExtractResourceNode` 就是这么存的）。
 */
    UPROPERTY(SaveGame)
    TObjectPtr<class AFGResourceNodeBase> SEPUnderlyingNode;

    /**
 * ：伴生岩石（放置锚）。原版 GetPlacementLocation 读它定位矿机落点，
 * 必须存在且 SaveGame —— 否则读档后锚丢、矿机落点又乱。
 * 全抄原版（一字不落全抄过来我们也埋到地基）：
 * **不隐藏、开碰撞**——岩石可见可碰（原版视觉），底部按视觉表 Offset 埋入地基。
 * 可见岩石 = 原版 AFGNodeMeshActor（管理器配对的伴生岩石），不再用 SEPPreviewMesh。
 */
    UPROPERTY(SaveGame)
    TObjectPtr<class AFGNodeMeshActor> SEPPlacementRock;

    /** 岩石埋入偏移（视觉表 Offset，含 mPositionOffset 原版埋入量）。
 * spawn 时记录，后续所有 SetActorLocation 同步时叠加，避免被位置重置吃掉。 */
    UPROPERTY()
    FVector SEPRockOffset = FVector::ZeroVector;

    /**
 * 氮气专用：跟随主节点一起生成、一起销毁的 4 个卫星节点。
 * 它们散落在 7×7 个地基的范围内，**建造那一刻随机一次，此后永不再随机**。
 * 同样必须 `SaveGame` —— 否则读档后数组是空的，代码会以为一颗卫星都没有
 * 而重新生成一套全新的（换了随机位置），站在旧卫星上的抽取器看起来就跑了。
 */
    UPROPERTY(SaveGame)
    TArray<TObjectPtr<class AFGResourceNodeFrackingSatellite>> SEPNitroSatellites;

    /**
 * 卫星相对主节点的**未旋转**偏移（= `SEPNitroField::GenerateSatelliteOffsets()` 的原始输出）。
 * 建造时生成一次就存进这里，读档一律照抄 ⇒ 卫星位置恒定。
 */
    UPROPERTY(SaveGame)
    TArray<FVector> SEPNitroSatelliteOffsets;

    /** 交给真节点的碰撞探针（覆盖网格上半部，见 SEPUpdateCollision）。 */
    UPROPERTY()
    TObjectPtr<UBoxComponent> SEPNodeProbe;

    /** Snap 球不在 buildable 上：它挂在**底层节点 actor**（FGResourceNode）上，
 * 由 SEPEnsureNodeInteractBox() find-or-create（名字 SEPSnapSphere，PEP 同款
 * Resource/Interact=Overlap），这里不需要成员——需要时 FindComponentByClass 找。 */

    /**
 * 矿机放不上的解法（定论）：
 * 矿机 hologram 从不询问我们的建造物（里没有任何 GetResourceClass 询问记录），
 * 说明它认的是**硬类型 AFGResourceNodeBase**，只让建造物实现接口永远无效。
 * 而射线只有一条（ECC_Visibility），拆除和矿机放置都走它 —— 谁挡在前面谁赢，
 * 所以之前建造物碰撞盒外扩罩住节点让矿机永远看不到节点。
 * 现在按 **Z 分层**切：建造物碰撞盒只占网格下半部（拆除射线打它），
 * 真节点的探针只占网格上半部（矿机/便携矿机射线打它），两者不重叠。
 */
    UPROPERTY()
    float SEPMeshBottomZ = 0.f;
    UPROPERTY()
    float SEPMeshTopZ = 200.f;
    UPROPERTY()
    float SEPMeshRadiusXY = 200.f;

    /** 网格包围盒中心在 actor 空间里的水平位置（pivot 不在几何中心的网格要用它纠偏）。 */
    UPROPERTY()
    FVector SEPMeshCenterXY = FVector::ZeroVector;
};
