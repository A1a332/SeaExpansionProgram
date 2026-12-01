#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Containers/Ticker.h"    // FTSTicker::FDelegateHandle（每帧物品转换泵驱动）
#include "SEPNodeRepairSubsystem.generated.h"

/**
 * 崩档兜底：读档时修资源类为空的原版资源节点。
 *
 * 为什么必须放在 WorldSubsystem：崩溃点在最普通的 BeginPlay 里 ——
 * `AFGBuildableResourceExtractorBase::BeginPlay()`（FGBuildableResourceExtractorBase.cpp:124）
 * → `OnExtractableResourceSet()` :301
 * → `CalculateProductionCycleTime()` :318
 * → `AFGResourceNode::GetExtractionSpeedMultiplier()` :235 `check(GetResourceClass())`
 * 而 `UWorld::BeginPlay()`（Engine/Private/World.cpp:5912）的顺序是：
 * 5924 SubsystemCollection.ForEachSubsystem(OnWorldBeginPlay) ← 我们在这里修
 * 5931 GameMode->StartPlay() ← 之后才开始逐个 actor 的 BeginPlay
 * 放在 buildable 自己的 BeginPlay/PostInitializeComponents 里都**可能晚于矿机**（actor 顺序不定），
 * 也没有跑到（里一条修复记录都没有），所以必须提前到世界级。
 *
 * 修什么：存档里被遗弃的旧节点（`SEPUnderlyingNode` 读档后为空 ⇒ 上一局留下的节点成了孤儿，
 * 而矿机的 `mExtractResourceNode` 还指着它）。这些节点的 `mResourceClass` 是脏值
 * （旧版写入过 `Desc_GenericBiomass`，不是 UFGResourceDescriptor 子类 ⇒ 读时校验成 nullptr）。
 * 这里按最近的 SEP 建造物把它们认领回来，重设成合法资源类，矿机就不会 assert。
 */
UCLASS()
class USEPNodeRepairSubsystem : public UWorldSubsystem
{
    GENERATED_BODY()

public:
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;
    virtual void Deinitialize() override;

    /** 每帧物品转换泵：由 FTSTicker 驱动（不继承 UTickableWorldSubsystem，规避引擎 ABI 虚表差异）。 */
    bool SEPOnTick(float DeltaTime);

    void SEPLogPortableMinerState();

private:
    FTSTicker::FDelegateHandle SEPTickHandle;
};
