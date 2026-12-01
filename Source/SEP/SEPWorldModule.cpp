#include "SEPWorldModule.h"

#include "Engine/World.h"
#include "SEPShop.h"
#include "SEPMilestones.h"
#include "SEPNodeBuildData.h"      // 建造枪条目（45 descriptor + 45 recipe 的 CDO 配置）
#include "FGSchematic.h"
#include "SEPSixMinerals.h"        // 六矿 SEPApplyIcon（里程碑配置前补图标，问题4）
#include "SEPSepMineralChain.h"    // 加工链物品借图标 SEPSepApplyMineralPartIcons
#include "SEPResourceNodes.h"      // USEPResourceNodeSubsystem::IsSepWorld（SEP 海图判定）

DEFINE_LOG_CATEGORY_STATIC(LogSEPWorld, Log, All);

USEPWorldModule::USEPWorldModule()
{
    // SML 的模块发现依赖它：只有 CDO 上 bRootModule == true 的类才算根模块
    //（见 PluginModuleLoader.cpp: 55 行的二次校验）。
    bRootModule = true;
}

void USEPWorldModule::DispatchLifecycleEvent(ELifecyclePhase Phase)
{
    if (Phase == ELifecyclePhase::CONSTRUCTION)
    {
        // ★2026-11-22 SEP 海图和原版图在里程碑上完全隔离。
        // SML 生命周期（WorldModuleManager.cpp）：CONSTRUCTION 在 OnActorsInitialized
        // 回调里派发（World 已完整、地图名可用），INITIALIZATION 才把 mSchematics
        // 逐条 RegisterSchematic 进原版清单。
        // ⇒ 这里若判定不是 SEP 海图，就**整个跳过**下面的配置与填充：
        //   mSchematics 保持空 ⇒ 原版世界零污染（不注册任何 SEP 里程碑 / 商店条目）。
        UWorld* World = GetWorld();
        if (!World || !USEPResourceNodeSubsystem::IsSepWorld(*World))
        {
            UE_LOG(LogSEPWorld, Warning,
                TEXT("[SEPWorld] non-SEP world '%s' -> skipping SEP milestone/shop schematic registration"),
                World ? *World->GetMapName() : TEXT("(no world)"));
            Super::DispatchLifecycleEvent(Phase);
            return;
        }

        // ★2026-11-29 15:0x 六矿整体从代码中移除（源码保留，不删文件）。
        //   已摘掉的活入口：
        //     · 六矿资源类 SEPApplyIcon（锌/钛/镁/镭/深钇/星尘）
        //     · 加工链 36 物品的图标/传送带网格补丁 SEPSepApplyMineralPartIcons()
        //   连带已确认不含六矿的位置：SEPNodeBuildEntries.*（生成表 0 命中）、
        //   SEPSepMilestoneClasses()（只有原版资源 + T0 + PureNodes）、
        //   SEPSepAllNativeItemClasses()（只有生物质/菌丝体/草叶）。
        //   ⇒ 六矿在游戏里不再有任何注册/可见入口；类定义仍在 dll 内但无人引用。
        //   恢复办法：取消下面 #if 0 的注释，把六矿里程碑重新加回 SEPSepMilestoneClasses()，
        //   并重跑 gen_sep_build_entries.py 生成六矿建造条目。
#if 0
        // 0) 修六矿里程碑不显示 / 奖励区费用区无资源图（问题4）：
        // `SEPConfigureMilestone` 里取图标走 `UFGItemDescriptor::GetSmallIcon(ItemCls)`，
        // 它直接读 CDO 的 mSmallIcon。六矿图标由 SEPApplyIcon 在 WorldBeginPlay 才补
        // （SEPSepEnsureResourceIcons），但里程碑配置在 CONSTRUCTION（更早）⇒ 图标空。
        // ⇒ 这里先补一遍：六矿借原版矿物图标（LoadObject 在 CONSTRUCTION 阶段可用）。
        USEPSepZincResource::SEPApplyIcon();
        USEPSepTitaniumResource::SEPApplyIcon();
        USEPSepMagnesiumResource::SEPApplyIcon();
        USEPSepRadiumResource::SEPApplyIcon();
        USEPSepDeepYttriumResource::SEPApplyIcon();
        USEPSepStardustResource::SEPApplyIcon();

        // 0.5) 六矿加工链 36 物品借原版图标/传送带网格（同阶段，同原理）。
        SEPSepApplyMineralPartIcons();
#endif

        // 1.5) 建造枪条目：45 描述符 + 45 配方（15 资源 x 3 纯度）的 CDO 配置。
        // 必须先于 SEPSepConfigureMilestones()：里程碑奖励区组装
        // （PureNodes 高纯列表）会读配方 CDO 的产物/原料做非空过滤——顺序反了
        // 读到的全是未配置的空 CDO ⇒ 高纯节点里程碑奖励区整个为空。
        // 注意：**不**把它们塞进 mSchematics —— 它们不是 schematic，
        // 而是在里程碑购买时通过 AFGRecipeManager::AddAvailableRecipe 解锁。
        const int32 BuildEntries = SEPSepConfigureNodeBuildEntries();

        // 1) 先把商品类 CDO 的数据填好（构造期不能 LoadClass，只能在这里做）。
        const int32 Configured = SEPSepConfigureShopSchematics();
        const int32 Milestones = SEPSepConfigureMilestones();

        // 2) 再把它们交给 SML 注册 —— Super 里的 RegisterDefaultContent() 会把
        // mSchematics 逐条 RegisterSchematic()，SML 会在 AFGSchematicManager
        // spawn 后通过 PopulateSchematicListDelegate 把它们并进原版清单。
        for (const TSubclassOf<UFGSchematic>& Cls : SEPSepShopSchematicClasses())
        {
            if (Cls)
            {
                mSchematics.AddUnique(Cls);
            }
        }
        for (const TSubclassOf<UFGSchematic>& Cls : SEPSepMilestoneClasses())
        {
            if (Cls)
            {
                mSchematics.AddUnique(Cls);
            }
        }

        UE_LOG(LogSEPWorld, Warning,
            TEXT("[SEPWorld] construction: %d shop product(s), %d milestone(s), %d build entr(ies) configured; %d schematic(s) queued"),
            Configured, Milestones, BuildEntries, mSchematics.Num());
    }

    Super::DispatchLifecycleEvent(Phase);
}
