#include "SEPBiomassRecipes.h"

#include "Resources/FGItemDescriptor.h"   // UFGItemDescriptor
#include "ItemAmount.h"            // FItemAmount

// ---------------------------------------------------------------------------
// 配方数据（ ：逆向配方 生物质 → 菌丝体，走原版 Constructor）
// 纯度规则改版：生物质改由节点开采（T0 中纯一档），
// 石灰石→菌丝体→生物质正向链不发放；菌丝体改为生物质逆向出来，
// 供 MAM 研究与六矿菌丝体防护涂层（液体）配方。
// 物品类（原版，零崩溃）：
// 石灰石 /Game/FactoryGame/Resource/RawResources/Stone/Desc_Stone.Desc_Stone_C
// 菌丝体 /Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_Mycelia.Desc_Mycelia_C
// 生物质 /Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_GenericBiomass.Desc_GenericBiomass_C
// 机器（原版）：
// 构筑站（原版手搓台）——生物质/菌丝体这类简单中间物原版就是
// 构筑站手搓的（树叶→生物质同款），不用制造机。
// Workshop /Game/FactoryGame/Buildable/Factory/Workshop/Build_Workshop.Build_Workshop_C
// ---------------------------------------------------------------------------

namespace SEPBiomassRecipePaths
{
    const TCHAR* LimestoneDesc = TEXT("/Game/FactoryGame/Resource/RawResources/Stone/Desc_Stone.Desc_Stone_C");
    const TCHAR* MyceliaDesc   = TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_Mycelia.Desc_Mycelia_C");
    const TCHAR* BiomassDesc   = TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_GenericBiomass.Desc_GenericBiomass_C");
    const TCHAR* Constructor   = TEXT("/Game/FactoryGame/Buildable/Factory/Workshop/Build_Workshop.Build_Workshop_C");
}

/** 石灰石 ×2 → 菌丝体 ×2（老存档兼容：类保留，不注册/发放）。 */
USEPSepRecipe_LimestoneToMycelia::USEPSepRecipe_LimestoneToMycelia()
{
    UClass* LimestoneCls = LoadClass<UFGItemDescriptor>(nullptr, SEPBiomassRecipePaths::LimestoneDesc);
    UClass* MyceliaCls   = LoadClass<UFGItemDescriptor>(nullptr, SEPBiomassRecipePaths::MyceliaDesc);
    if (LimestoneCls && MyceliaCls)
    {
        mIngredients.Add(FItemAmount(LimestoneCls, 2));
        mProduct.Add(FItemAmount(MyceliaCls, 2));
    }
    mManufactoringDuration = 6.f;
    mManualManufacturingMultiplier = 1.f;
    mManufacturingMenuPriority = 1000.f;
    mProducedIn.Add(TSoftClassPtr<UObject>(FSoftObjectPath(SEPBiomassRecipePaths::Constructor)));
}

/** 菌丝体 ×1 → 生物质 ×1（老存档兼容：类保留，不注册/发放）。 */
USEPSepRecipe_MyceliaToBiomass::USEPSepRecipe_MyceliaToBiomass()
{
    UClass* MyceliaCls = LoadClass<UFGItemDescriptor>(nullptr, SEPBiomassRecipePaths::MyceliaDesc);
    UClass* BiomassCls = LoadClass<UFGItemDescriptor>(nullptr, SEPBiomassRecipePaths::BiomassDesc);
    if (MyceliaCls && BiomassCls)
    {
        mIngredients.Add(FItemAmount(MyceliaCls, 1));
        mProduct.Add(FItemAmount(BiomassCls, 1));
    }
    mManufactoringDuration = 3.f;
    mManualManufacturingMultiplier = 1.f;
    mManufacturingMenuPriority = 1000.f;
    mProducedIn.Add(TSoftClassPtr<UObject>(FSoftObjectPath(SEPBiomassRecipePaths::Constructor)));
}

/** 【逆向配方】生物质 ×1 → 菌丝体 ×1，3 秒（Constructor）。 */
USEPSepRecipe_BiomassToMycelia::USEPSepRecipe_BiomassToMycelia()
{
    UClass* BiomassCls = LoadClass<UFGItemDescriptor>(nullptr, SEPBiomassRecipePaths::BiomassDesc);
    UClass* MyceliaCls = LoadClass<UFGItemDescriptor>(nullptr, SEPBiomassRecipePaths::MyceliaDesc);
    if (BiomassCls && MyceliaCls)
    {
        mIngredients.Add(FItemAmount(BiomassCls, 1));
        mProduct.Add(FItemAmount(MyceliaCls, 1));
    }
    mManufactoringDuration = 3.f;
    mManualManufacturingMultiplier = 1.f;
    mManufacturingMenuPriority = 1000.f;   // 沉底，别干扰原版配方排序
    mProducedIn.Add(TSoftClassPtr<UObject>(FSoftObjectPath(SEPBiomassRecipePaths::Constructor)));
}

const TArray<TSubclassOf<UFGRecipe>>& SEPSepBiomassRecipeClasses()
{
    static const TArray<TSubclassOf<UFGRecipe>> List = []()
    {
        TArray<TSubclassOf<UFGRecipe>> T;
        // 只挂逆向配方；两个正向旧配方类保留（老存档兼容），不注册。
        T.Add(USEPSepRecipe_BiomassToMycelia::StaticClass());
        return T;
    }();
    return List;
}
