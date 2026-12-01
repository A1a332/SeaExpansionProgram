#pragma once

#include "CoreMinimal.h"
#include "Module/GameWorldModule.h"
#include "SEPWorldModule.generated.h"

/**
 * SEP 的 GameWorld 根模块。
 *
 * 只做一件事：把本 mod 自己造的**次要内容**注册给 SML。
 * * 商店（AWESOME 商店）的SEP分栏及其商品。
 *
 * ⚠ 明确：**MAM 研究 / 太空电梯 / 所有机器配方 / 硬盘替代配方
 * 一个都不动，全部走原版**。所以这里绝不注册 mResearchTrees，也不注册任何
 * 会影响原版配方的 Schematic / Recipe。
 *
 * 为什么用原生 C++ 类而不是蓝图资产：SML 的 FPluginModuleLoader 会同时扫描
 * 原生类(FindNativeClassesByType) 和带 bRootModule 标签的蓝图资产，
 * 所以 C++ 类只要构造期把 bRootModule 置 true 就能被自动发现，无需编辑器资产。
 */
UCLASS()
class USEPWorldModule : public UGameWorldModule
{
    GENERATED_BODY()

public:
    USEPWorldModule();

    virtual void DispatchLifecycleEvent(ELifecyclePhase Phase) override;
};
