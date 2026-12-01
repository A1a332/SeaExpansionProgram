#include "SEPNodeBuildEntries.h"

// ★由 gen_sep_build_entries.py 生成，不要手改。

USEPSepSubCat_Limestone::USEPSepSubCat_Limestone()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("石灰石"), TEXT("Limestone"));
	mMenuPriority = 100.0f;
}

USEPSepSubCat_Leaves::USEPSepSubCat_Leaves()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("草叶"), TEXT("Leaves"));
	mMenuPriority = 200.0f;
}

USEPSepSubCat_Iron::USEPSepSubCat_Iron()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("铁矿石"), TEXT("Iron Ore"));
	mMenuPriority = 300.0f;
}

USEPSepSubCat_Copper::USEPSepSubCat_Copper()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("铜矿石"), TEXT("Copper Ore"));
	mMenuPriority = 400.0f;
}

USEPSepSubCat_SAM::USEPSepSubCat_SAM()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("SAM"), TEXT("SAM"));
	mMenuPriority = 500.0f;
}

USEPSepSubCat_Quartz::USEPSepSubCat_Quartz()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("石英"), TEXT("Quartz"));
	mMenuPriority = 600.0f;
}

USEPSepSubCat_Caterium::USEPSepSubCat_Caterium()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("钦金"), TEXT("Caterium Ore"));
	mMenuPriority = 700.0f;
}

USEPSepSubCat_Coal::USEPSepSubCat_Coal()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("煤"), TEXT("Coal"));
	mMenuPriority = 800.0f;
}

USEPSepSubCat_Sulfur::USEPSepSubCat_Sulfur()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("硫"), TEXT("Sulfur"));
	mMenuPriority = 900.0f;
}

USEPSepSubCat_Oil::USEPSepSubCat_Oil()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("石油"), TEXT("Crude Oil"));
	mMenuPriority = 1000.0f;
}

USEPSepSubCat_Geyser::USEPSepSubCat_Geyser()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("间歇泉"), TEXT("Geyser"));
	mMenuPriority = 1100.0f;
}

USEPSepSubCat_Bauxite::USEPSepSubCat_Bauxite()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("铝土"), TEXT("Bauxite"));
	mMenuPriority = 1200.0f;
}

USEPSepSubCat_Uranium::USEPSepSubCat_Uranium()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("铀"), TEXT("Uranium"));
	mMenuPriority = 1300.0f;
}

USEPSepSubCat_Nitrogen::USEPSepSubCat_Nitrogen()
{
	// 文案跟随游戏语言（英文环境显示英文名）。
	mDisplayName = SEPSepLocalize(TEXT("氮气"), TEXT("Nitrogen Gas"));
	mMenuPriority = 1400.0f;
}

const TCHAR* SEPSepResourceNameEn(FName Key)
{
	static const TMap<FName, const TCHAR*> Map = []()
	{
		TMap<FName, const TCHAR*> M;
		M.Add(FName(TEXT("Limestone")), TEXT("Limestone"));
		M.Add(FName(TEXT("Leaves")), TEXT("Leaves"));
		M.Add(FName(TEXT("Iron")), TEXT("Iron Ore"));
		M.Add(FName(TEXT("Copper")), TEXT("Copper Ore"));
		M.Add(FName(TEXT("SAM")), TEXT("SAM"));
		M.Add(FName(TEXT("Quartz")), TEXT("Quartz"));
		M.Add(FName(TEXT("Caterium")), TEXT("Caterium Ore"));
		M.Add(FName(TEXT("Coal")), TEXT("Coal"));
		M.Add(FName(TEXT("Sulfur")), TEXT("Sulfur"));
		M.Add(FName(TEXT("Oil")), TEXT("Crude Oil"));
		M.Add(FName(TEXT("Geyser")), TEXT("Geyser"));
		M.Add(FName(TEXT("Bauxite")), TEXT("Bauxite"));
		M.Add(FName(TEXT("Uranium")), TEXT("Uranium"));
		M.Add(FName(TEXT("Nitrogen")), TEXT("Nitrogen Gas"));
		return M;
	}();
	const TCHAR* const* Found = Map.Find(Key);
	return Found ? *Found : nullptr;
}

UClass* SEPSepBuildSubCategoryClass(FName Key)
{
	static const TMap<FName, UClass*> Map = []()
	{
		TMap<FName, UClass*> M;
		M.Add(FName(TEXT("Limestone")), USEPSepSubCat_Limestone::StaticClass());
		M.Add(FName(TEXT("Leaves")), USEPSepSubCat_Leaves::StaticClass());
		M.Add(FName(TEXT("Iron")), USEPSepSubCat_Iron::StaticClass());
		M.Add(FName(TEXT("Copper")), USEPSepSubCat_Copper::StaticClass());
		M.Add(FName(TEXT("SAM")), USEPSepSubCat_SAM::StaticClass());
		M.Add(FName(TEXT("Quartz")), USEPSepSubCat_Quartz::StaticClass());
		M.Add(FName(TEXT("Caterium")), USEPSepSubCat_Caterium::StaticClass());
		M.Add(FName(TEXT("Coal")), USEPSepSubCat_Coal::StaticClass());
		M.Add(FName(TEXT("Sulfur")), USEPSepSubCat_Sulfur::StaticClass());
		M.Add(FName(TEXT("Oil")), USEPSepSubCat_Oil::StaticClass());
		M.Add(FName(TEXT("Geyser")), USEPSepSubCat_Geyser::StaticClass());
		M.Add(FName(TEXT("Bauxite")), USEPSepSubCat_Bauxite::StaticClass());
		M.Add(FName(TEXT("Uranium")), USEPSepSubCat_Uranium::StaticClass());
		M.Add(FName(TEXT("Nitrogen")), USEPSepSubCat_Nitrogen::StaticClass());
		return M;
	}();
	UClass* const* Found = Map.Find(Key);
	return Found ? *Found : nullptr;
}

USEPSepNodeDesc_Limestone_Impure::USEPSepNodeDesc_Limestone_Impure()
{
	SEPResourceKey = FName(TEXT("Limestone"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Limestone_Normal::USEPSepNodeDesc_Limestone_Normal()
{
	SEPResourceKey = FName(TEXT("Limestone"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Limestone_Pure::USEPSepNodeDesc_Limestone_Pure()
{
	SEPResourceKey = FName(TEXT("Limestone"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Leaves_Impure::USEPSepNodeDesc_Leaves_Impure()
{
	SEPResourceKey = FName(TEXT("Leaves"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Leaves_Normal::USEPSepNodeDesc_Leaves_Normal()
{
	SEPResourceKey = FName(TEXT("Leaves"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Leaves_Pure::USEPSepNodeDesc_Leaves_Pure()
{
	SEPResourceKey = FName(TEXT("Leaves"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Iron_Impure::USEPSepNodeDesc_Iron_Impure()
{
	SEPResourceKey = FName(TEXT("Iron"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Iron_Normal::USEPSepNodeDesc_Iron_Normal()
{
	SEPResourceKey = FName(TEXT("Iron"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Iron_Pure::USEPSepNodeDesc_Iron_Pure()
{
	SEPResourceKey = FName(TEXT("Iron"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Copper_Impure::USEPSepNodeDesc_Copper_Impure()
{
	SEPResourceKey = FName(TEXT("Copper"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Copper_Normal::USEPSepNodeDesc_Copper_Normal()
{
	SEPResourceKey = FName(TEXT("Copper"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Copper_Pure::USEPSepNodeDesc_Copper_Pure()
{
	SEPResourceKey = FName(TEXT("Copper"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_SAM_Impure::USEPSepNodeDesc_SAM_Impure()
{
	SEPResourceKey = FName(TEXT("SAM"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_SAM_Normal::USEPSepNodeDesc_SAM_Normal()
{
	SEPResourceKey = FName(TEXT("SAM"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_SAM_Pure::USEPSepNodeDesc_SAM_Pure()
{
	SEPResourceKey = FName(TEXT("SAM"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Quartz_Impure::USEPSepNodeDesc_Quartz_Impure()
{
	SEPResourceKey = FName(TEXT("Quartz"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Quartz_Normal::USEPSepNodeDesc_Quartz_Normal()
{
	SEPResourceKey = FName(TEXT("Quartz"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Quartz_Pure::USEPSepNodeDesc_Quartz_Pure()
{
	SEPResourceKey = FName(TEXT("Quartz"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Caterium_Impure::USEPSepNodeDesc_Caterium_Impure()
{
	SEPResourceKey = FName(TEXT("Caterium"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Caterium_Normal::USEPSepNodeDesc_Caterium_Normal()
{
	SEPResourceKey = FName(TEXT("Caterium"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Caterium_Pure::USEPSepNodeDesc_Caterium_Pure()
{
	SEPResourceKey = FName(TEXT("Caterium"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Coal_Impure::USEPSepNodeDesc_Coal_Impure()
{
	SEPResourceKey = FName(TEXT("Coal"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Coal_Normal::USEPSepNodeDesc_Coal_Normal()
{
	SEPResourceKey = FName(TEXT("Coal"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Coal_Pure::USEPSepNodeDesc_Coal_Pure()
{
	SEPResourceKey = FName(TEXT("Coal"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Sulfur_Impure::USEPSepNodeDesc_Sulfur_Impure()
{
	SEPResourceKey = FName(TEXT("Sulfur"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Sulfur_Normal::USEPSepNodeDesc_Sulfur_Normal()
{
	SEPResourceKey = FName(TEXT("Sulfur"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Sulfur_Pure::USEPSepNodeDesc_Sulfur_Pure()
{
	SEPResourceKey = FName(TEXT("Sulfur"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Oil_Impure::USEPSepNodeDesc_Oil_Impure()
{
	SEPResourceKey = FName(TEXT("Oil"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Oil_Normal::USEPSepNodeDesc_Oil_Normal()
{
	SEPResourceKey = FName(TEXT("Oil"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Oil_Pure::USEPSepNodeDesc_Oil_Pure()
{
	SEPResourceKey = FName(TEXT("Oil"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Geyser_Impure::USEPSepNodeDesc_Geyser_Impure()
{
	SEPResourceKey = FName(TEXT("Geyser"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Geyser_Normal::USEPSepNodeDesc_Geyser_Normal()
{
	SEPResourceKey = FName(TEXT("Geyser"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Geyser_Pure::USEPSepNodeDesc_Geyser_Pure()
{
	SEPResourceKey = FName(TEXT("Geyser"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Bauxite_Impure::USEPSepNodeDesc_Bauxite_Impure()
{
	SEPResourceKey = FName(TEXT("Bauxite"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Bauxite_Normal::USEPSepNodeDesc_Bauxite_Normal()
{
	SEPResourceKey = FName(TEXT("Bauxite"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Bauxite_Pure::USEPSepNodeDesc_Bauxite_Pure()
{
	SEPResourceKey = FName(TEXT("Bauxite"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Uranium_Impure::USEPSepNodeDesc_Uranium_Impure()
{
	SEPResourceKey = FName(TEXT("Uranium"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Uranium_Normal::USEPSepNodeDesc_Uranium_Normal()
{
	SEPResourceKey = FName(TEXT("Uranium"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Uranium_Pure::USEPSepNodeDesc_Uranium_Pure()
{
	SEPResourceKey = FName(TEXT("Uranium"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeDesc_Nitrogen_Impure::USEPSepNodeDesc_Nitrogen_Impure()
{
	SEPResourceKey = FName(TEXT("Nitrogen"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeDesc_Nitrogen_Normal::USEPSepNodeDesc_Nitrogen_Normal()
{
	SEPResourceKey = FName(TEXT("Nitrogen"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeDesc_Nitrogen_Pure::USEPSepNodeDesc_Nitrogen_Pure()
{
	SEPResourceKey = FName(TEXT("Nitrogen"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Limestone_Impure::USEPSepNodeRecipe_Limestone_Impure()
{
	SEPResourceKey = FName(TEXT("Limestone"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Limestone_Normal::USEPSepNodeRecipe_Limestone_Normal()
{
	SEPResourceKey = FName(TEXT("Limestone"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Limestone_Pure::USEPSepNodeRecipe_Limestone_Pure()
{
	SEPResourceKey = FName(TEXT("Limestone"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Leaves_Impure::USEPSepNodeRecipe_Leaves_Impure()
{
	SEPResourceKey = FName(TEXT("Leaves"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Leaves_Normal::USEPSepNodeRecipe_Leaves_Normal()
{
	SEPResourceKey = FName(TEXT("Leaves"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Leaves_Pure::USEPSepNodeRecipe_Leaves_Pure()
{
	SEPResourceKey = FName(TEXT("Leaves"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Iron_Impure::USEPSepNodeRecipe_Iron_Impure()
{
	SEPResourceKey = FName(TEXT("Iron"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Iron_Normal::USEPSepNodeRecipe_Iron_Normal()
{
	SEPResourceKey = FName(TEXT("Iron"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Iron_Pure::USEPSepNodeRecipe_Iron_Pure()
{
	SEPResourceKey = FName(TEXT("Iron"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Copper_Impure::USEPSepNodeRecipe_Copper_Impure()
{
	SEPResourceKey = FName(TEXT("Copper"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Copper_Normal::USEPSepNodeRecipe_Copper_Normal()
{
	SEPResourceKey = FName(TEXT("Copper"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Copper_Pure::USEPSepNodeRecipe_Copper_Pure()
{
	SEPResourceKey = FName(TEXT("Copper"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_SAM_Impure::USEPSepNodeRecipe_SAM_Impure()
{
	SEPResourceKey = FName(TEXT("SAM"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_SAM_Normal::USEPSepNodeRecipe_SAM_Normal()
{
	SEPResourceKey = FName(TEXT("SAM"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_SAM_Pure::USEPSepNodeRecipe_SAM_Pure()
{
	SEPResourceKey = FName(TEXT("SAM"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Quartz_Impure::USEPSepNodeRecipe_Quartz_Impure()
{
	SEPResourceKey = FName(TEXT("Quartz"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Quartz_Normal::USEPSepNodeRecipe_Quartz_Normal()
{
	SEPResourceKey = FName(TEXT("Quartz"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Quartz_Pure::USEPSepNodeRecipe_Quartz_Pure()
{
	SEPResourceKey = FName(TEXT("Quartz"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Caterium_Impure::USEPSepNodeRecipe_Caterium_Impure()
{
	SEPResourceKey = FName(TEXT("Caterium"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Caterium_Normal::USEPSepNodeRecipe_Caterium_Normal()
{
	SEPResourceKey = FName(TEXT("Caterium"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Caterium_Pure::USEPSepNodeRecipe_Caterium_Pure()
{
	SEPResourceKey = FName(TEXT("Caterium"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Coal_Impure::USEPSepNodeRecipe_Coal_Impure()
{
	SEPResourceKey = FName(TEXT("Coal"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Coal_Normal::USEPSepNodeRecipe_Coal_Normal()
{
	SEPResourceKey = FName(TEXT("Coal"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Coal_Pure::USEPSepNodeRecipe_Coal_Pure()
{
	SEPResourceKey = FName(TEXT("Coal"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Sulfur_Impure::USEPSepNodeRecipe_Sulfur_Impure()
{
	SEPResourceKey = FName(TEXT("Sulfur"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Sulfur_Normal::USEPSepNodeRecipe_Sulfur_Normal()
{
	SEPResourceKey = FName(TEXT("Sulfur"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Sulfur_Pure::USEPSepNodeRecipe_Sulfur_Pure()
{
	SEPResourceKey = FName(TEXT("Sulfur"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Oil_Impure::USEPSepNodeRecipe_Oil_Impure()
{
	SEPResourceKey = FName(TEXT("Oil"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Oil_Normal::USEPSepNodeRecipe_Oil_Normal()
{
	SEPResourceKey = FName(TEXT("Oil"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Oil_Pure::USEPSepNodeRecipe_Oil_Pure()
{
	SEPResourceKey = FName(TEXT("Oil"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Geyser_Impure::USEPSepNodeRecipe_Geyser_Impure()
{
	SEPResourceKey = FName(TEXT("Geyser"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Geyser_Normal::USEPSepNodeRecipe_Geyser_Normal()
{
	SEPResourceKey = FName(TEXT("Geyser"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Geyser_Pure::USEPSepNodeRecipe_Geyser_Pure()
{
	SEPResourceKey = FName(TEXT("Geyser"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Bauxite_Impure::USEPSepNodeRecipe_Bauxite_Impure()
{
	SEPResourceKey = FName(TEXT("Bauxite"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Bauxite_Normal::USEPSepNodeRecipe_Bauxite_Normal()
{
	SEPResourceKey = FName(TEXT("Bauxite"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Bauxite_Pure::USEPSepNodeRecipe_Bauxite_Pure()
{
	SEPResourceKey = FName(TEXT("Bauxite"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Uranium_Impure::USEPSepNodeRecipe_Uranium_Impure()
{
	SEPResourceKey = FName(TEXT("Uranium"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Uranium_Normal::USEPSepNodeRecipe_Uranium_Normal()
{
	SEPResourceKey = FName(TEXT("Uranium"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Uranium_Pure::USEPSepNodeRecipe_Uranium_Pure()
{
	SEPResourceKey = FName(TEXT("Uranium"));
	SEPPurity = EResourcePurity::RP_Pure;
}

USEPSepNodeRecipe_Nitrogen_Impure::USEPSepNodeRecipe_Nitrogen_Impure()
{
	SEPResourceKey = FName(TEXT("Nitrogen"));
	SEPPurity = EResourcePurity::RP_Inpure;
}

USEPSepNodeRecipe_Nitrogen_Normal::USEPSepNodeRecipe_Nitrogen_Normal()
{
	SEPResourceKey = FName(TEXT("Nitrogen"));
	SEPPurity = EResourcePurity::RP_Normal;
}

USEPSepNodeRecipe_Nitrogen_Pure::USEPSepNodeRecipe_Nitrogen_Pure()
{
	SEPResourceKey = FName(TEXT("Nitrogen"));
	SEPPurity = EResourcePurity::RP_Pure;
}

const TArray<TSubclassOf<UFGBuildingDescriptor>>& SEPSepNodeDescriptorClasses()
{
	static const TArray<TSubclassOf<UFGBuildingDescriptor>> List = []()
	{
		TArray<TSubclassOf<UFGBuildingDescriptor>> T;
		T.Add(USEPSepNodeDesc_Limestone_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Limestone_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Limestone_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Leaves_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Leaves_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Leaves_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Iron_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Iron_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Iron_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Copper_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Copper_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Copper_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_SAM_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_SAM_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_SAM_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Quartz_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Quartz_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Quartz_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Caterium_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Caterium_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Caterium_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Coal_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Coal_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Coal_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Sulfur_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Sulfur_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Sulfur_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Oil_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Oil_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Oil_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Geyser_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Geyser_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Geyser_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Bauxite_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Bauxite_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Bauxite_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Uranium_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Uranium_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Uranium_Pure::StaticClass());
		T.Add(USEPSepNodeDesc_Nitrogen_Impure::StaticClass());
		T.Add(USEPSepNodeDesc_Nitrogen_Normal::StaticClass());
		T.Add(USEPSepNodeDesc_Nitrogen_Pure::StaticClass());
		return T;
	}();
	return List;
}

const TArray<TSubclassOf<UFGRecipe>>& SEPSepNodeRecipeClasses()
{
	static const TArray<TSubclassOf<UFGRecipe>> List = []()
	{
		TArray<TSubclassOf<UFGRecipe>> T;
		T.Add(USEPSepNodeRecipe_Limestone_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Limestone_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Limestone_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Leaves_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Leaves_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Leaves_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Iron_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Iron_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Iron_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Copper_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Copper_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Copper_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_SAM_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_SAM_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_SAM_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Quartz_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Quartz_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Quartz_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Caterium_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Caterium_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Caterium_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Coal_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Coal_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Coal_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Sulfur_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Sulfur_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Sulfur_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Oil_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Oil_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Oil_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Geyser_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Geyser_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Geyser_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Bauxite_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Bauxite_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Bauxite_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Uranium_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Uranium_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Uranium_Pure::StaticClass());
		T.Add(USEPSepNodeRecipe_Nitrogen_Impure::StaticClass());
		T.Add(USEPSepNodeRecipe_Nitrogen_Normal::StaticClass());
		T.Add(USEPSepNodeRecipe_Nitrogen_Pure::StaticClass());
		return T;
	}();
	return List;
}
