#pragma once

// ★本文件由 gen_sep_build_entries.py 生成，不要手改。
//   数据源：SEPResourceNodes.cpp 的 GetTable()（资源清单）。
//   改资源 -> 重跑脚本；改数值 -> 改 SEPNodeBuildData.cpp 的表。

#include "CoreMinimal.h"
#include "SEPNodeBuildData.h"
#include "SEPNodeBuildEntries.generated.h"

// --------------------------------------------------------------------------- //
// 每个资源一个建造子分栏
// --------------------------------------------------------------------------- //
/** 「石灰石」的子分栏。 */
UCLASS()
class USEPSepSubCat_Limestone : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Limestone();
};

/** 「草叶」的子分栏。 */
UCLASS()
class USEPSepSubCat_Leaves : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Leaves();
};

/** 「铁矿石」的子分栏。 */
UCLASS()
class USEPSepSubCat_Iron : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Iron();
};

/** 「铜矿石」的子分栏。 */
UCLASS()
class USEPSepSubCat_Copper : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Copper();
};

/** 「SAM」的子分栏。 */
UCLASS()
class USEPSepSubCat_SAM : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_SAM();
};

/** 「石英」的子分栏。 */
UCLASS()
class USEPSepSubCat_Quartz : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Quartz();
};

/** 「钦金」的子分栏。 */
UCLASS()
class USEPSepSubCat_Caterium : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Caterium();
};

/** 「煤」的子分栏。 */
UCLASS()
class USEPSepSubCat_Coal : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Coal();
};

/** 「硫」的子分栏。 */
UCLASS()
class USEPSepSubCat_Sulfur : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Sulfur();
};

/** 「石油」的子分栏。 */
UCLASS()
class USEPSepSubCat_Oil : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Oil();
};

/** 「间歇泉」的子分栏。 */
UCLASS()
class USEPSepSubCat_Geyser : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Geyser();
};

/** 「铝土」的子分栏。 */
UCLASS()
class USEPSepSubCat_Bauxite : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Bauxite();
};

/** 「铀」的子分栏。 */
UCLASS()
class USEPSepSubCat_Uranium : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Uranium();
};

/** 「氮气」的子分栏。 */
UCLASS()
class USEPSepSubCat_Nitrogen : public UFGBuildSubCategory
{
	GENERATED_BODY()
public:
	USEPSepSubCat_Nitrogen();
};

/** 按资源 key 取它的建造子分栏类；找不到返回 nullptr。 */
UClass* SEPSepBuildSubCategoryClass(FName Key);

UCLASS()
class USEPSepNodeDesc_Limestone_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Limestone_Impure();
};

UCLASS()
class USEPSepNodeDesc_Limestone_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Limestone_Normal();
};

UCLASS()
class USEPSepNodeDesc_Limestone_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Limestone_Pure();
};

UCLASS()
class USEPSepNodeDesc_Leaves_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Leaves_Impure();
};

UCLASS()
class USEPSepNodeDesc_Leaves_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Leaves_Normal();
};

UCLASS()
class USEPSepNodeDesc_Leaves_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Leaves_Pure();
};

UCLASS()
class USEPSepNodeDesc_Iron_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Iron_Impure();
};

UCLASS()
class USEPSepNodeDesc_Iron_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Iron_Normal();
};

UCLASS()
class USEPSepNodeDesc_Iron_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Iron_Pure();
};

UCLASS()
class USEPSepNodeDesc_Copper_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Copper_Impure();
};

UCLASS()
class USEPSepNodeDesc_Copper_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Copper_Normal();
};

UCLASS()
class USEPSepNodeDesc_Copper_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Copper_Pure();
};

UCLASS()
class USEPSepNodeDesc_SAM_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_SAM_Impure();
};

UCLASS()
class USEPSepNodeDesc_SAM_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_SAM_Normal();
};

UCLASS()
class USEPSepNodeDesc_SAM_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_SAM_Pure();
};

UCLASS()
class USEPSepNodeDesc_Quartz_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Quartz_Impure();
};

UCLASS()
class USEPSepNodeDesc_Quartz_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Quartz_Normal();
};

UCLASS()
class USEPSepNodeDesc_Quartz_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Quartz_Pure();
};

UCLASS()
class USEPSepNodeDesc_Caterium_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Caterium_Impure();
};

UCLASS()
class USEPSepNodeDesc_Caterium_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Caterium_Normal();
};

UCLASS()
class USEPSepNodeDesc_Caterium_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Caterium_Pure();
};

UCLASS()
class USEPSepNodeDesc_Coal_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Coal_Impure();
};

UCLASS()
class USEPSepNodeDesc_Coal_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Coal_Normal();
};

UCLASS()
class USEPSepNodeDesc_Coal_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Coal_Pure();
};

UCLASS()
class USEPSepNodeDesc_Sulfur_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Sulfur_Impure();
};

UCLASS()
class USEPSepNodeDesc_Sulfur_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Sulfur_Normal();
};

UCLASS()
class USEPSepNodeDesc_Sulfur_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Sulfur_Pure();
};

UCLASS()
class USEPSepNodeDesc_Oil_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Oil_Impure();
};

UCLASS()
class USEPSepNodeDesc_Oil_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Oil_Normal();
};

UCLASS()
class USEPSepNodeDesc_Oil_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Oil_Pure();
};

UCLASS()
class USEPSepNodeDesc_Geyser_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Geyser_Impure();
};

UCLASS()
class USEPSepNodeDesc_Geyser_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Geyser_Normal();
};

UCLASS()
class USEPSepNodeDesc_Geyser_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Geyser_Pure();
};

UCLASS()
class USEPSepNodeDesc_Bauxite_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Bauxite_Impure();
};

UCLASS()
class USEPSepNodeDesc_Bauxite_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Bauxite_Normal();
};

UCLASS()
class USEPSepNodeDesc_Bauxite_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Bauxite_Pure();
};

UCLASS()
class USEPSepNodeDesc_Uranium_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Uranium_Impure();
};

UCLASS()
class USEPSepNodeDesc_Uranium_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Uranium_Normal();
};

UCLASS()
class USEPSepNodeDesc_Uranium_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Uranium_Pure();
};

UCLASS()
class USEPSepNodeDesc_Nitrogen_Impure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Nitrogen_Impure();
};

UCLASS()
class USEPSepNodeDesc_Nitrogen_Normal : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Nitrogen_Normal();
};

UCLASS()
class USEPSepNodeDesc_Nitrogen_Pure : public USEPSepNodeDescriptorBase
{
	GENERATED_BODY()
public:
	USEPSepNodeDesc_Nitrogen_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Limestone_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Limestone_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Limestone_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Limestone_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Limestone_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Limestone_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Leaves_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Leaves_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Leaves_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Leaves_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Leaves_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Leaves_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Iron_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Iron_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Iron_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Iron_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Iron_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Iron_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Copper_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Copper_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Copper_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Copper_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Copper_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Copper_Pure();
};

UCLASS()
class USEPSepNodeRecipe_SAM_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_SAM_Impure();
};

UCLASS()
class USEPSepNodeRecipe_SAM_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_SAM_Normal();
};

UCLASS()
class USEPSepNodeRecipe_SAM_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_SAM_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Quartz_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Quartz_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Quartz_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Quartz_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Quartz_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Quartz_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Caterium_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Caterium_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Caterium_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Caterium_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Caterium_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Caterium_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Coal_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Coal_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Coal_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Coal_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Coal_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Coal_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Sulfur_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Sulfur_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Sulfur_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Sulfur_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Sulfur_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Sulfur_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Oil_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Oil_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Oil_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Oil_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Oil_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Oil_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Geyser_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Geyser_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Geyser_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Geyser_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Geyser_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Geyser_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Bauxite_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Bauxite_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Bauxite_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Bauxite_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Bauxite_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Bauxite_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Uranium_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Uranium_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Uranium_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Uranium_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Uranium_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Uranium_Pure();
};

UCLASS()
class USEPSepNodeRecipe_Nitrogen_Impure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Nitrogen_Impure();
};

UCLASS()
class USEPSepNodeRecipe_Nitrogen_Normal : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Nitrogen_Normal();
};

UCLASS()
class USEPSepNodeRecipe_Nitrogen_Pure : public USEPSepNodeRecipeBase
{
	GENERATED_BODY()
public:
	USEPSepNodeRecipe_Nitrogen_Pure();
};

/** 42 个建造描述符类（顺序与 SEPSepNodeBuildEntries() 一致）。 */
const TArray<TSubclassOf<UFGBuildingDescriptor>>& SEPSepNodeDescriptorClasses();

/** 42 个配方类（顺序与描述符一一对应）。 */
const TArray<TSubclassOf<UFGRecipe>>& SEPSepNodeRecipeClasses();
