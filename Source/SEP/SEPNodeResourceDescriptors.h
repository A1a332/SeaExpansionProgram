// Copyright Monsue. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Resources/FGResourceDescriptor.h"
#include "SEPNodeResourceDescriptors.generated.h"

/**
 * ：生物质/菌丝体节点无法放置矿机，界面显示 N/A（纯），
 * 并参考 PEP（Platform Expansion Program）是怎么做生物质资源节点的。
 *
 * ── 根因（引擎契约，直证）────────────────────────────────────────────
 * `TSubclassOf<T>` 的 `Get()` / `operator->` / 隐式转 `UClass*` 都会做**运行期类型校验**
 * （CoreUObject/Public/Templates/SubclassOf.h L110：`Class->IsChildOf(T::StaticClass())`）。
 * 原版资源节点里 `mResourceClass` 的类型是 `TSubclassOf<UFGResourceDescriptor>`：
 * · `Desc_GenericBiomass` / `Desc_Mycelia` 只是普通 `UFGItemDescriptor`
 * ⇒ 存进去之后所有读取都变成 nullptr
 * · 于是：矿机放置检查（读 `mForm`）判不合格 → 放不上；
 * 界面读 `GetResourceName()` → 显示 **N/A（纯）**；
 * 手挖 / 便携矿机（`CanBeHandMined`）同样读不到 → 全废。
 *
 * ── 结论 ────────────────────────────────────────────────────────────────
 * 要让原版矿机认，节点资源类**必须真的是 `UFGResourceDescriptor` 的子类**。
 * 世上不存在"生物质/菌丝体"的资源描述符资产 ⇒ 只能**自建**（PEP 的做法也是自建：
 * 它的生物质节点产出的是自己的 Raw Biomass 资源）。
 *
 * ── 这两个类做什么 ──────────────────────────────────────────────────────
 * 纯 CDO 配置，零资产依赖：外形/名称/堆叠/能量值全部对齐原版物品，
 * 只是"物品类"是 SEP 自己的（原版配方按类匹配，认不到 ⇒ 需要在配方层做桥，另议）。
 *
 * ── 图标（ 第二次修）──────────────────────────────────────────
 * `UFGItemDescriptor::GetSmallIcon(TSubclassOf)` 的实现是
 * `return inClass.GetDefaultObject()->mSmallIcon;`（FGItemDescriptor.cpp:44-46）
 * —— **静态函数直接读成员，不走虚函数**。所以只覆写 `Internal_GetSmallIcon()` 时
 * 矿机界面显示灰叉。必须由 `SEPSepEnsureResourceIcons()` 把 `mSmallIcon` 填上。
 */
UCLASS()
class USEPSepBiomassResource : public UFGResourceDescriptor
{
    GENERATED_BODY()

public:
    USEPSepBiomassResource();

    /** 把原版生物质的图标复制到本类 CDO 的 `mSmallIcon`（UI 只认这个成员）。 */
    static void SEPApplyIcon();

protected:
    // 兜底：某些路径走 GetSmallIconFromInstance()，仍需要这个覆写。
    virtual UTexture2D* Internal_GetSmallIcon() const override;
};

UCLASS()
class USEPSepMyceliaResource : public UFGResourceDescriptor
{
    GENERATED_BODY()

public:
    USEPSepMyceliaResource();

    /** 把原版菌丝体的图标复制到本类 CDO 的 `mSmallIcon`。 */
    static void SEPApplyIcon();

protected:
    virtual UTexture2D* Internal_GetSmallIcon() const override;
};

/**
 * 草叶（原版 Leaves）资源壳类。
 *
 * 为什么要有这个类：草叶 `Desc_Leaves` 和生物质 `Desc_GenericBiomass` 一样是
 * 普通 `UFGItemDescriptor`（非 `UFGResourceDescriptor` 子类）。原版资源节点的
 * `mResourceClass` 是 `TSubclassOf<UFGResourceDescriptor>`，直接塞原版草叶类会被
 * 读时类型校验清空 → `FGResourceNode.cpp:235 check(GetResourceClass())` assert 崩档。
 * ⇒ 节点内部存本类（校验恒过），矿机/手挖产出类走自建节点的 `GetResourceClass()`
 * 覆写返回**原版 Desc_Leaves**（裸指针绕校验）⇒ 玩家拿到手的就是原版草叶，
 * 机器/手搓/便携矿机/HUD 全认，零转换泵。
 */
UCLASS()
class USEPSepLeavesResource : public UFGResourceDescriptor
{
    GENERATED_BODY()

public:
    USEPSepLeavesResource();

    /** 把原版草叶的图标复制到本类 CDO 的 `mSmallIcon`。 */
    static void SEPApplyIcon();

protected:
    virtual UTexture2D* Internal_GetSmallIcon() const override;
};

/**
 * 物品加入库存时的转换监听器。
 * 为什么要有这个类：库存的物品加入有两个委托，单播的 `OnItemAddedDelegate_Native`
 * 只能 `BindStatic`（会把原版自己的回调覆盖掉），所以走**动态多播** `OnItemAddedDelegate`，
 * 而动态委托处理函数必须是 UObject 上的 UFUNCTION。
 */
UCLASS()
class USEPSepItemBridgeListener : public UObject
{
    GENERATED_BODY()

public:
    UFUNCTION()
    void SEPOnItemAdded(TSubclassOf<UFGItemDescriptor> ItemClass, int32 NumAdded,
                        class UFGInventoryComponent* SourceInventory);
};

/**
 * 给上面两个 CDO 补图标，并把两只物品登记进原版各系统。**必须在游戏资产就绪之后调用**
 * （本机由 `USEPResourceNodeSubsystem::OnWorldBeginPlay` 触发，早于任何 UI 打开）。
 */
void SEPSepEnsureResourceIcons(UWorld* World);

/**
 * （崩溃后）：原版传送带/机器/容器/发电机要认这两只物品。
 *
 * 崩溃原文：`Array index out of bounds: -1 into an array of size 227`，
 * 栈顶在 `AFGConveyorItemSubsystem::Update` —— 运行时自建的 UCLASS 不在 AssetRegistry 里，
 * 原版永远不会给它分配传送带渲染索引（`mItemIndex` 默认 INDEX_NONE），拿 -1 当下标就炸。
 *
 * 这里补三处登记：
 * ① `AFGConveyorChainSubsystem::GetAdditionalItemDescriptors`（官方为运行时物品准备的钩子）
 * ② `AFGRecipeManager::mAllItemDescriptors`（原版机器/发电机/UI 认物品的来源）
 * ③ CDO 的 `mItemIndex` / `mConveyorMesh`（传送带渲染容器；现由各类构造函数软引用 +
 * `AFGConveyorItemSubsystem::LazyAddConveyorItemOfClass` 处理，不再改原版 CDO 身份）
 * @return true = 三张表都已认到这两只物品；false = 原版还没初始化完，调用方应稍后重试
 * （`OnWorldBeginPlay` 时配方管理器物品表还是空的，见实现里的说明）。
 */
bool SEPSepRegisterItemsInVanillaSystems(UWorld* World);

/**
 * 只绑传送带链的额外物品钩子，不碰世界。
 * 必须在传送带链子系统 `BuildItemDescriptorRepArray()` 之前调用 ⇒ 由模块 StartupModule 调。
 */
void SEPSepBindConveyorItemHook();

/**
 * 指令三：所有 SEP 自建 native 物品/资源描述符类，
 * 必须在模块 StartupModule 里静态摸一次 StaticClass()（强制 CDO 实例化并注册进 UObject 注册表），
 * 否则原版系统在启动时遍历物品认不到本类 ⇒ 机器不认、产出无效、图标丢失。
 * 由 SEPModule::StartupModule 调。
 */
void SEPSepTouchNativeClasses();

/**
 * （每次只输入十几个，，，断断续续的）：
 * 物品转换泵——需要高频调用（现在 20 次/秒）。
 *
 * 为什么不能靠委托：矿机产出走的是原生快速委托 `OnItemAddedDelegate_Native`（单播），
 * 我们绑的动态多播 `OnItemAddedDelegate` 在矿机输出箱上**根本不触发**（一局 0 条 converted ）。
 * 于是每件新物品都以自建类进传送带 ⇒ 原来 3 秒一轮的批量改类就变成每 3 秒放行十几件然后卡住。
 *
 * 这个泵每次做两件事：
 * ① 矿机输出箱里剩下的自建类堆 → 就地换成原版类；
 * ② 传送带上已经在跑的自建类物品 → 就地换类（`FConveyorBeltItem::Item`，索引/偏移都不动）。
 */
void SEPSepPumpItemConversion(UWorld* World);

/**
 * （生物质无法供生物质发电机燃烧构造器里的原版配方不认我们的材料）：
 * 给挖生物质/菌丝体节点的矿机装上产出转换 —— 矿机吐出的自建原矿类**当场换成原版物品类**，
 * 这样原版配方、发电机、容器、传送带全都只见到原版物品，不需要它们认识我们的自建类。
 * 幂等，可反复调用（内部按输出库存去重）。
 */
void SEPSepInstallItemBridge(UWorld* World);

/** 给玩家背包绑物品加入委托，SEP 生物质进背包即换原版类（修拾取数量闪 0）。幂等。 */
void SEPSepBindPlayerInventoryBridge(UWorld* World);
