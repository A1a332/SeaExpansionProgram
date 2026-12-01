#pragma once

// SEP 菌丝体来源（ ：逆向配方）：
// 生物质（节点开采，T0 中纯）→ 菌丝体（Constructor 逆向配方）。
// 菌丝体供 MAM 研究与六矿菌丝体防护涂层（液体）配方使用。
// 旧的石灰石→菌丝体→生物质正向配方不发放：生物质改由节点开采。
// ⚠ 旧配方类（USEPSepRecipe_LimestoneToMycelia / USEPSepRecipe_MyceliaToBiomass）
// **定义保留不删**——老存档 mAvailableRecipes（SaveGame 字段）里引用它们，
// 类没了会导致存档加载出悬空类引用；读档时由 SEPSepRestoreUnlockedRecipes
// 用 RemoveAvailableRecipes 主动清出可用列表。
//
// 配方类直接继承原版 UFGRecipe（mIngredients/mProduct/mProducedIn 等全是
// protected，子类构造函数里可写），物品类全部用原版类（零崩溃风险）。

#include "CoreMinimal.h"
#include "FGRecipe.h"
#include "SEPBiomassRecipes.generated.h"

/** 石灰石 → 菌丝体（老存档兼容：类定义保留，不再注册/发放，见上方说明）。 */
UCLASS()
class USEPSepRecipe_LimestoneToMycelia : public UFGRecipe
{
    GENERATED_BODY()
public:
    USEPSepRecipe_LimestoneToMycelia();
};

/** 菌丝体 → 生物质（老存档兼容：类定义保留，不再注册/发放，见上方说明）。 */
UCLASS()
class USEPSepRecipe_MyceliaToBiomass : public UFGRecipe
{
    GENERATED_BODY()
public:
    USEPSepRecipe_MyceliaToBiomass();
};

/** 【逆向配方】生物质 → 菌丝体（Constructor，3s）。 */
UCLASS()
class USEPSepRecipe_BiomassToMycelia : public UFGRecipe
{
    GENERATED_BODY()
public:
    USEPSepRecipe_BiomassToMycelia();
};

/** SEP 生物质链当前有效的配方类（注册用）：只有逆向配方。 */
const TArray<TSubclassOf<UFGRecipe>>& SEPSepBiomassRecipeClasses();
