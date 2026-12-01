// Copyright Monsue. All Rights Reserved.

#include "SEPSepMineralChain.h"

#include "SEPSixMinerals.h"              // 六矿矿石类（SEP 自建，配方原料）
#include "SEPLocalize.h"                 // SEPSepLocalize
#include "Engine/Texture2D.h"
#include "Engine/StaticMesh.h"           // 自创 3D 网格（mConveyorMesh LoadObject<UStaticMesh>）
#include "UObject/UnrealType.h"          // FindFProperty（mCachedStackSize / 图标反射借成员）
#include "UObject/UObjectGlobals.h"

DEFINE_LOG_CATEGORY_STATIC(LogSEPMineralChain, Log, All);

// ---------------------------------------------------------------------------
// 原版物品路径（构造期 LoadClass；失败仅告警跳槽位，不崩——配方空槽可从定位）
// ---------------------------------------------------------------------------
namespace SEPChain
{
    const TCHAR* IronPlate   = TEXT("/Game/FactoryGame/Resource/Parts/IronPlate/Desc_IronPlate.Desc_IronPlate_C");
    const TCHAR* IronPlateR  = TEXT("/Game/FactoryGame/Resource/Parts/IronPlateReinforced/Desc_IronPlateReinforced.Desc_IronPlateReinforced_C");
    const TCHAR* CopperSheet = TEXT("/Game/FactoryGame/Resource/Parts/CopperSheet/Desc_CopperSheet.Desc_CopperSheet_C");
    const TCHAR* Water       = TEXT("/Game/FactoryGame/Resource/Water/Desc_Water.Desc_Water_C");
    const TCHAR* SulfuricAcid= TEXT("/Game/FactoryGame/Resource/Parts/SulfuricAcid/Desc_SulfuricAcid.Desc_SulfuricAcid_C");
    const TCHAR* Cement      = TEXT("/Game/FactoryGame/Resource/Parts/Cement/Desc_Cement.Desc_Cement_C");
    const TCHAR* DarkMatter  = TEXT("/Game/FactoryGame/Resource/Parts/DarkMatterResidue/Desc_DarkMatterResidue.Desc_DarkMatterResidue_C");
    const TCHAR* UraniumCell = TEXT("/Game/FactoryGame/Resource/Parts/EncasedUraniumCell/Desc_EncasedUraniumCell.Desc_EncasedUraniumCell_C");
    const TCHAR* Mycelia     = TEXT("/Game/FactoryGame/Resource/Parts/GenericBiomass/Desc_Mycelia.Desc_Mycelia_C");

    // 机器
    const TCHAR* Constructor  = TEXT("/Game/FactoryGame/Buildable/Factory/ConstructorMk1/Build_ConstructorMk1.Build_ConstructorMk1_C");
    const TCHAR* Smelter      = TEXT("/Game/FactoryGame/Buildable/Factory/SmelterMk1/Build_SmelterMk1.Build_SmelterMk1_C");
    const TCHAR* Assembler    = TEXT("/Game/FactoryGame/Buildable/Factory/AssemblerMk1/Build_AssemblerMk1.Build_AssemblerMk1_C");
    const TCHAR* Manufacturer = TEXT("/Game/FactoryGame/Buildable/Factory/ManufacturerMk1/Build_ManufacturerMk1.Build_ManufacturerMk1_C");
    const TCHAR* Refinery     = TEXT("/Game/FactoryGame/Buildable/Factory/OilRefinery/Build_OilRefinery.Build_OilRefinery_C");
    const TCHAR* Blender      = TEXT("/Game/FactoryGame/Buildable/Factory/Blender/Build_Blender.Build_Blender_C");

    /** 构造期可安全加载的原版物品类（同 SEPBiomassRecipes 实证）。 */
    UClass* LoadVanillaItem(const TCHAR* Path, const TCHAR* Label)
    {
        UClass* Cls = LoadObject<UClass>(nullptr, Path);
        if (!Cls)
        {
            UE_LOG(LogSEPMineralChain, Warning,
                TEXT("[SEPChain] vanilla item load failed: %s (%s) — 配方对应槽位为空"),
                Label, Path);
        }
        return Cls;
    }
}

// ---------------------------------------------------------------------------
// 物品基类（同 SEPSixMinerals 模式：字段构造期写、图标 WorldModule 后统一借）
// ---------------------------------------------------------------------------
void USEPSepMineralPartBase::SEPInitPart(const TCHAR* Zh, const TCHAR* En,
                                         const TCHAR* DescZh, const TCHAR* DescEn,
                                         const TCHAR* IconDescPath, const TCHAR* IconDescClsName)
{
    mUseDisplayNameAndDescription = true;
    mDisplayName = SEPSepLocalize(Zh, En);
    mAbbreviatedDisplayName = mDisplayName;
    mDescription = SEPSepLocalize(DescZh, DescEn);

    mForm = EResourceForm::RF_SOLID;
    mStackSize = EStackSize::SS_MEDIUM;
    mEnergyValue = 0.f;
    mRadioactiveDecay = 0.f;
    mCanBeDiscarded = true;
    mRememberPickUp = false;

    // GetStackSize 读烘焙缓存，native CDO 初值 -1 会让传送带只转不出货（SEP 实证坑）。
    if (FIntProperty* StackProp = FindFProperty<FIntProperty>(GetClass(), TEXT("mCachedStackSize")))
    {
        StackProp->SetPropertyValue_InContainer(this, 100);
    }

    // 图标路径先记录到（真正借图标在 SEPSepApplyMineralPartIcons，WorldModule 阶段）。
    UE_LOG(LogSEPMineralChain, Log,
        TEXT("[SEPChain] part '%s' init (icon source: %s)"), Zh, IconDescPath);
}

// ---------------------------------------------------------------------------
// 图标表 + 统一借图标（WorldModule 阶段调用，原版资产那时才保证可 LoadObject）
// ---------------------------------------------------------------------------
namespace
{
    /** 图标映射：SEP 物品类 → 借哪个原版描述符（仅 mConveyorMesh 兜底用；图标已自创）。 */
    struct FSEPChainIconMap
    {
        UClass* Part;
        const TCHAR* VanillaPath;   // 原版描述符（仅 mConveyorMesh 兜底）
        const TCHAR* VanillaCls;
        const TCHAR* Label;
        const TCHAR* OwnIconPath;   // 自创图标资产路径（/SEP/UI/Icons/T_Icon_*）；nullptr=借原版
        const TCHAR* OwnMeshPath;   // 自创 3D 网格（/SEP/Meshes/SM_*）；nullptr=借原版网格
    };

    const TArray<FSEPChainIconMap>& SEPChainIconTable()
    {
        static const TArray<FSEPChainIconMap> T = {
            // ---- 锌链（ 自创图标 + 自创 3D 网格）----
            { USEPSepP_WashedZincOre::StaticClass(),        SEPChain::Cement,    TEXT("Desc_Cement_C"),    TEXT("水洗锌矿"), TEXT("/SEP/UI/Icons/T_Icon_WashedZincOre.T_Icon_WashedZincOre"), TEXT("/SEP/Meshes/SM_WashedZincOre.SM_WashedZincOre") },
            { USEPSepP_ZincIngot::StaticClass(),            SEPChain::IronPlate, TEXT("Desc_IronIngot_C"), TEXT("锌锭"),     TEXT("/SEP/UI/Icons/T_Icon_ZincIngot.T_Icon_ZincIngot"), TEXT("/SEP/Meshes/SM_ZincIngot.SM_ZincIngot") },
            { USEPSepP_ZincRod::StaticClass(),              SEPChain::Cement,    TEXT("Desc_IronRod_C"),   TEXT("锌棒"),     TEXT("/SEP/UI/Icons/T_Icon_ZincRod.T_Icon_ZincRod"), TEXT("/SEP/Meshes/SM_ZincRod.SM_ZincRod") },
            { USEPSepP_ZincPlate::StaticClass(),            SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("锌板"),     TEXT("/SEP/UI/Icons/T_Icon_ZincPlate.T_Icon_ZincPlate"), TEXT("/SEP/Meshes/SM_ZincPlate.SM_ZincPlate") },
            { USEPSepP_ZincPowder::StaticClass(),           SEPChain::Cement,    TEXT("Desc_Cement_C"),    TEXT("锌粉"),     TEXT("/SEP/UI/Icons/T_Icon_ZincPowder.T_Icon_ZincPowder"), TEXT("/SEP/Meshes/SM_ZincPowder.SM_ZincPowder") },
            { USEPSepP_ZincWire::StaticClass(),             SEPChain::Cement,    TEXT("Desc_Wire_C"),      TEXT("锌电线"),   TEXT("/SEP/UI/Icons/T_Icon_ZincWire.T_Icon_ZincWire"), TEXT("/SEP/Meshes/SM_ZincWire.SM_ZincWire") },
            { USEPSepP_ZincScrew::StaticClass(),            SEPChain::Cement,    TEXT("Desc_IronScrew_C"), TEXT("锌螺丝"),   TEXT("/SEP/UI/Icons/T_Icon_ZincScrew.T_Icon_ZincScrew"), TEXT("/SEP/Meshes/SM_ZincScrew.SM_ZincScrew") },
            { USEPSepP_GalvanizedIronPlate::StaticClass(),  SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("镀锌铁板"), TEXT("/SEP/UI/Icons/T_Icon_GalvanizedIronPlate.T_Icon_GalvanizedIronPlate"), TEXT("/SEP/Meshes/SM_GalvanizedIronPlate.SM_GalvanizedIronPlate") },
            { USEPSepP_GalvanizedSteelPlate::StaticClass(), SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("镀锌钢板"), TEXT("/SEP/UI/Icons/T_Icon_GalvanizedSteelPlate.T_Icon_GalvanizedSteelPlate"), TEXT("/SEP/Meshes/SM_GalvanizedSteelPlate.SM_GalvanizedSteelPlate") },
            { USEPSepP_ZincComponent::StaticClass(),        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("锌综合零件"), TEXT("/SEP/UI/Icons/T_Icon_ZincComposite.T_Icon_ZincComposite"), TEXT("/SEP/Meshes/SM_ZincComposite.SM_ZincComposite") },
            // ---- 钛链（未测试轮，借原版）----
            { USEPSepP_WashedTitaniumOre::StaticClass(),    SEPChain::Cement,    TEXT("Desc_Cement_C"),    TEXT("水洗钛矿") },
            { USEPSepP_TitaniumSlag::StaticClass(),         SEPChain::Cement,    TEXT("Desc_Cement_C"),    TEXT("钛渣") },
            { USEPSepP_TitaniumIngot::StaticClass(),        SEPChain::IronPlate, TEXT("Desc_IronIngot_C"), TEXT("钛锭") },
            { USEPSepP_TitaniumRod::StaticClass(),          SEPChain::Cement,    TEXT("Desc_IronRod_C"),   TEXT("钛棒") },
            { USEPSepP_TitaniumPlate::StaticClass(),        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("钛板") },
            { USEPSepP_TitaniumScrew::StaticClass(),        SEPChain::Cement,    TEXT("Desc_IronScrew_C"), TEXT("钛螺丝") },
            { USEPSepP_TitaniumAlloyPlate::StaticClass(),   SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("钛合金板") },
            { USEPSepP_TitaniumPipe::StaticClass(),         SEPChain::CopperSheet, TEXT("Desc_CopperSheet_C"), TEXT("钛管") },
            { USEPSepP_TitaniumComponent::StaticClass(),    SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("钛综合零件") },
            // ---- 镁链（未测试轮，借原版）----
            { USEPSepP_MgSlurry::StaticClass(),             SEPChain::Cement,    TEXT("Desc_Cement_C"),    TEXT("氢氧化镁浆液") },
            { USEPSepP_WashedMgSlurry::StaticClass(),       SEPChain::Cement,    TEXT("Desc_Cement_C"),    TEXT("水洗氢氧化镁浆") },
            { USEPSepP_MagnesiumOxidePowder::StaticClass(), SEPChain::Cement,    TEXT("Desc_Cement_C"),    TEXT("氧化镁粉") },
            { USEPSepP_MagnesiumIngot::StaticClass(),       SEPChain::IronPlate, TEXT("Desc_IronIngot_C"), TEXT("镁锭") },
            { USEPSepP_MagnesiumAlloyPlate::StaticClass(),  SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("镁铝合金板") },
            { USEPSepP_MagnesiumHousing::StaticClass(),     SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("镁制外壳") },
            { USEPSepP_GalvanizedMagnesiumPlate::StaticClass(), SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("镀锌镁板") },
            { USEPSepP_MagnesiumComponent::StaticClass(),   SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("镁综合零件") },
            // ---- 镭链（未测试轮，借原版）----
            { USEPSepP_YttriumCore::StaticClass(),          SEPChain::Cement,    TEXT("Desc_Cement_C"),    TEXT("深钇稳定核心") },
            { USEPSepP_RadiumFuelRod::StaticClass(),        SEPChain::UraniumCell, TEXT("Desc_EncasedUraniumCell_C"), TEXT("镭燃料棒") },
            { USEPSepP_AlienPowerMatrix::StaticClass(),     SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("外星强化能源矩阵") },
            { USEPSepP_EncasedRadiumRod::StaticClass(),     SEPChain::UraniumCell, TEXT("Desc_EncasedUraniumCell_C"), TEXT("封装镭棒") },
            { USEPSepP_RadiumComponent::StaticClass(),      SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("镭综合零件") },
            // ---- 深钇 / 星尘 / 防护（未测试轮，借原版）----
            { USEPSepP_DeepYttriumCrystal::StaticClass(),   SEPChain::Cement,    TEXT("Desc_Cement_C"),    TEXT("深钇结晶") },
            { USEPSepP_DeepYttriumComponent::StaticClass(), SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("深钇综合零件") },
            { USEPSepP_StardustComponent::StaticClass(),    SEPChain::IronPlate, TEXT("Desc_IronPlate_C"), TEXT("星尘综合零件") },
            { USEPSepP_MyceliaCoating::StaticClass(),       SEPChain::Cement,    TEXT("Desc_Cement_C"),    TEXT("菌丝防护涂层") },
        };
        return T;
    }
}

void SEPSepApplyMineralPartIcons()
{
    int32 IconOk = 0, MeshOk = 0;
    for (const FSEPChainIconMap& M : SEPChainIconTable())
    {
        if (!M.Part)
        {
            continue;
        }
        UClass* Self = M.Part;

        // 自创图标：OwnIconPath 非空 -> LoadObject 自创 Texture2D。
        // 必须用官方 SetSmallIcon/SetBigIcon API——反射写 mSmallIcon 对 TObjectPtr
        // 布局不生效（ 崩溃根因同 Zinc 资源：icon MISSING -> HUB 渲染 null 崩）。
        if (M.OwnIconPath && *M.OwnIconPath)
        {
            UTexture2D* OwnTex = LoadObject<UTexture2D>(nullptr, M.OwnIconPath);
            if (OwnTex)
            {
                UFGItemDescriptor::SetSmallIcon(Self, OwnTex);
                UFGItemDescriptor::SetBigIcon(Self, OwnTex);
                ++IconOk;
            }
            else
            {
                UE_LOG(LogSEPMineralChain, Warning,
                    TEXT("[SEPChain] own icon missing for %s: %s (fallback vanilla)"), M.Label, M.OwnIconPath);
            }
        }

        // mConveyorMesh（3D 实体网格）：自创网格优先（OwnMeshPath），失败回退借原版。
        bool bMeshSet = false;
        if (M.OwnMeshPath && *M.OwnMeshPath)
        {
            if (UStaticMesh* OwnMesh = LoadObject<UStaticMesh>(nullptr, M.OwnMeshPath))
            {
                UObject* SelfCDO = Self->GetDefaultObject();
                if (FObjectProperty* P = FindFProperty<FObjectProperty>(Self, TEXT("mConveyorMesh")))
                {
                    P->SetObjectPropertyValue_InContainer(SelfCDO, OwnMesh);
                }
                bMeshSet = true;
                ++MeshOk;
            }
            else
            {
                UE_LOG(LogSEPMineralChain, Warning,
                    TEXT("[SEPChain] own mesh missing for %s: %s (fallback vanilla)"), M.Label, M.OwnMeshPath);
            }
        }
        if (!bMeshSet)
        {
            UClass* V = LoadObject<UClass>(nullptr, M.VanillaPath);
            if (!V)
            {
                V = FindObject<UClass>(nullptr, M.VanillaCls);
            }
            if (V)
            {
                UObject* SelfCDO = Self->GetDefaultObject();
                if (FObjectProperty* P = FindFProperty<FObjectProperty>(Self, TEXT("mConveyorMesh")))
                {
                    UObject* SrcCDO = V->GetDefaultObject();
                    FObjectProperty* SP = FindFProperty<FObjectProperty>(V, TEXT("mConveyorMesh"));
                    if (SP && SrcCDO)
                    {
                        P->SetObjectPropertyValue_InContainer(SelfCDO, SP->GetObjectPropertyValue_InContainer(SrcCDO));
                    }
                }
                ++MeshOk;
            }
            else
            {
                UE_LOG(LogSEPMineralChain, Warning,
                    TEXT("[SEPChain] conveyor mesh source missing for %s: %s"), M.Label, M.VanillaPath);
            }
        }
    }
    UE_LOG(LogSEPMineralChain, Warning,
        TEXT("[SEPChain] mineral part icons(own) applied: %d / %d, meshes(vanilla) applied: %d / %d"),
        IconOk, SEPChainIconTable().Num(), MeshOk, SEPChainIconTable().Num());
}

// ---------------------------------------------------------------------------
// 物品构造（名字/材料全部唯一，无重复）
// ---------------------------------------------------------------------------
USEPSepP_WashedZincOre::USEPSepP_WashedZincOre()
{
    SEPInitPart(TEXT("水洗锌矿"), TEXT("Washed Zinc Ore"),
        TEXT("锌矿经精炼厂水洗后的产物，替代原矿进冶炼站。"),
        TEXT("Zinc ore washed in a refinery; feeds the smelter instead of raw ore."),
        SEPChain::Cement, TEXT("Desc_Cement_C"));
}
USEPSepP_ZincIngot::USEPSepP_ZincIngot()
{
    SEPInitPart(TEXT("锌锭"), TEXT("Zinc Ingot"),
        TEXT("冶炼站产出的锌锭，锌加工链的基础中间产物。"),
        TEXT("Zinc ingot smelted from washed zinc ore."), SEPChain::IronPlate, TEXT("Desc_IronIngot_C"));
}
USEPSepP_ZincRod::USEPSepP_ZincRod()
{
    SEPInitPart(TEXT("锌棒"), TEXT("Zinc Rod"),
        TEXT("锌锭在构筑站压制出的棒材。"), TEXT("Zinc rod pressed from zinc ingots."),
        SEPChain::Cement, TEXT("Desc_IronRod_C"));
}
USEPSepP_ZincPlate::USEPSepP_ZincPlate()
{
    SEPInitPart(TEXT("锌板"), TEXT("Zinc Plate"),
        TEXT("锌锭轧制的板材，镀锌件与综合零件的原料。"),
        TEXT("Zinc plate rolled from zinc ingots."), SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_ZincPowder::USEPSepP_ZincPowder()
{
    SEPInitPart(TEXT("锌粉"), TEXT("Zinc Powder"),
        TEXT("锌锭粉碎得到的粉末。"), TEXT("Powder ground from zinc ingots."),
        SEPChain::Cement, TEXT("Desc_Cement_C"));
}
USEPSepP_ZincWire::USEPSepP_ZincWire()
{
    SEPInitPart(TEXT("锌电线"), TEXT("Zinc Wire"),
        TEXT("锌锭拉制的线材。"), TEXT("Wire drawn from zinc ingots."),
        SEPChain::Cement, TEXT("Desc_Wire_C"));
}
USEPSepP_ZincScrew::USEPSepP_ZincScrew()
{
    SEPInitPart(TEXT("锌螺丝"), TEXT("Zinc Screw"),
        TEXT("锌棒车削的紧固件。"), TEXT("Screws machined from zinc rods."),
        SEPChain::Cement, TEXT("Desc_IronScrew_C"));
}
USEPSepP_GalvanizedIronPlate::USEPSepP_GalvanizedIronPlate()
{
    SEPInitPart(TEXT("镀锌铁板"), TEXT("Galvanized Iron Plate"),
        TEXT("锌板与铁板在装配站复合的防腐板材。"),
        TEXT("Corrosion-resistant plate combining zinc and iron plates."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_GalvanizedSteelPlate::USEPSepP_GalvanizedSteelPlate()
{
    SEPInitPart(TEXT("镀锌钢板"), TEXT("Galvanized Steel Plate"),
        TEXT("锌板与强化钢板复合的高强度防腐板材。"),
        TEXT("High-strength galvanized plate combining zinc and reinforced iron plates."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_ZincComponent::USEPSepP_ZincComponent()
{
    SEPInitPart(TEXT("锌综合零件"), TEXT("Zinc Component"),
        TEXT("太空电梯交付用锌综合零件。"), TEXT("Space-elevator zinc component."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_WashedTitaniumOre::USEPSepP_WashedTitaniumOre()
{
    SEPInitPart(TEXT("水洗钛矿"), TEXT("Washed Titanium Ore"),
        TEXT("钛矿经精炼厂水洗后的产物，进搅拌机制钛渣。"),
        TEXT("Washed titanium ore for the blender."), SEPChain::Cement, TEXT("Desc_Cement_C"));
}
USEPSepP_TitaniumSlag::USEPSepP_TitaniumSlag()
{
    SEPInitPart(TEXT("钛渣"), TEXT("Titanium Slag"),
        TEXT("搅拌机产出的钛渣粉末，进冶炼站提纯。"),
        TEXT("Titanium slag powder from the blender."), SEPChain::Cement, TEXT("Desc_Cement_C"));
}
USEPSepP_TitaniumIngot::USEPSepP_TitaniumIngot()
{
    SEPInitPart(TEXT("钛锭"), TEXT("Titanium Ingot"),
        TEXT("钛渣冶炼出的钛锭。"), TEXT("Titanium ingot smelted from slag."),
        SEPChain::IronPlate, TEXT("Desc_IronIngot_C"));
}
USEPSepP_TitaniumRod::USEPSepP_TitaniumRod()
{
    SEPInitPart(TEXT("钛棒"), TEXT("Titanium Rod"),
        TEXT("钛锭压制的棒材。"), TEXT("Titanium rod pressed from ingots."),
        SEPChain::Cement, TEXT("Desc_IronRod_C"));
}
USEPSepP_TitaniumPlate::USEPSepP_TitaniumPlate()
{
    SEPInitPart(TEXT("钛板"), TEXT("Titanium Plate"),
        TEXT("钛锭轧制的板材。"), TEXT("Titanium plate rolled from ingots."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_TitaniumScrew::USEPSepP_TitaniumScrew()
{
    SEPInitPart(TEXT("钛螺丝"), TEXT("Titanium Screw"),
        TEXT("钛棒车削的紧固件。"), TEXT("Screws machined from titanium rods."),
        SEPChain::Cement, TEXT("Desc_IronScrew_C"));
}
USEPSepP_TitaniumAlloyPlate::USEPSepP_TitaniumAlloyPlate()
{
    SEPInitPart(TEXT("钛合金板"), TEXT("Titanium Alloy Plate"),
        TEXT("钛锭与镀锌铁板复合的合金板。"), TEXT("Titanium alloy plate."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_TitaniumPipe::USEPSepP_TitaniumPipe()
{
    SEPInitPart(TEXT("钛管"), TEXT("Titanium Pipe"),
        TEXT("钛板与铜板卷制的管材。"), TEXT("Titanium pipe from plates and copper sheets."),
        SEPChain::CopperSheet, TEXT("Desc_CopperSheet_C"));
}
USEPSepP_TitaniumComponent::USEPSepP_TitaniumComponent()
{
    SEPInitPart(TEXT("钛综合零件"), TEXT("Titanium Component"),
        TEXT("太空电梯交付用钛综合零件。"), TEXT("Space-elevator titanium component."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_MgSlurry::USEPSepP_MgSlurry()
{
    SEPInitPart(TEXT("氢氧化镁浆液"), TEXT("Magnesium Hydroxide Slurry"),
        TEXT("镁矿与水在精炼厂制得的浆液。"), TEXT("Slurry from magnesium ore and water."),
        SEPChain::Cement, TEXT("Desc_Cement_C"));
}
USEPSepP_WashedMgSlurry::USEPSepP_WashedMgSlurry()
{
    SEPInitPart(TEXT("水洗氢氧化镁浆"), TEXT("Washed Magnesium Slurry"),
        TEXT("浆液经搅拌机水洗提纯的产物。"), TEXT("Washed and purified slurry."),
        SEPChain::Cement, TEXT("Desc_Cement_C"));
}
USEPSepP_MagnesiumOxidePowder::USEPSepP_MagnesiumOxidePowder()
{
    SEPInitPart(TEXT("氧化镁粉"), TEXT("Magnesium Oxide Powder"),
        TEXT("水洗浆液在精炼厂烧制的氧化镁粉末。"), TEXT("Magnesium oxide powder."),
        SEPChain::Cement, TEXT("Desc_Cement_C"));
}
USEPSepP_MagnesiumIngot::USEPSepP_MagnesiumIngot()
{
    SEPInitPart(TEXT("镁锭"), TEXT("Magnesium Ingot"),
        TEXT("镁矿冶炼出的镁锭。"), TEXT("Magnesium ingot smelted from ore."),
        SEPChain::IronPlate, TEXT("Desc_IronIngot_C"));
}
USEPSepP_MagnesiumAlloyPlate::USEPSepP_MagnesiumAlloyPlate()
{
    SEPInitPart(TEXT("镁铝合金板"), TEXT("Magnesium Alloy Plate"),
        TEXT("镁锭轧制的轻量合金板。"), TEXT("Lightweight magnesium alloy plate."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_MagnesiumHousing::USEPSepP_MagnesiumHousing()
{
    SEPInitPart(TEXT("镁制外壳"), TEXT("Magnesium Housing"),
        TEXT("镁锭冲压的外壳件。"), TEXT("Housing pressed from magnesium ingots."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_GalvanizedMagnesiumPlate::USEPSepP_GalvanizedMagnesiumPlate()
{
    SEPInitPart(TEXT("镀锌镁板"), TEXT("Galvanized Magnesium Plate"),
        TEXT("镁铝合金板与锌板复合的防腐板材。"), TEXT("Galvanized magnesium plate."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_MagnesiumComponent::USEPSepP_MagnesiumComponent()
{
    SEPInitPart(TEXT("镁综合零件"), TEXT("Magnesium Component"),
        TEXT("太空电梯交付用镁综合零件。"), TEXT("Space-elevator magnesium component."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_YttriumCore::USEPSepP_YttriumCore()
{
    SEPInitPart(TEXT("深钇稳定核心"), TEXT("Deep Yttrium Stabilized Core"),
        TEXT("镭系加工的稳定核心组件。"), TEXT("Stabilized core for radium processing."),
        SEPChain::Cement, TEXT("Desc_Cement_C"));
}
USEPSepP_RadiumFuelRod::USEPSepP_RadiumFuelRod()
{
    SEPInitPart(TEXT("镭燃料棒"), TEXT("Radium Fuel Rod"),
        TEXT("封装镭燃料棒，高阶能源产物。"), TEXT("Encapsulated radium fuel rod."),
        SEPChain::UraniumCell, TEXT("Desc_EncasedUraniumCell_C"));
}
USEPSepP_AlienPowerMatrix::USEPSepP_AlienPowerMatrix()
{
    SEPInitPart(TEXT("外星强化能源矩阵"), TEXT("Alien Power Matrix"),
        TEXT("外星能源矩阵，终局产物之一。"), TEXT("Alien power matrix, an endgame product."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_EncasedRadiumRod::USEPSepP_EncasedRadiumRod()
{
    SEPInitPart(TEXT("封装镭棒"), TEXT("Encased Radium Rod"),
        TEXT("封装完毕的镭棒。"), TEXT("Encased radium rod."),
        SEPChain::UraniumCell, TEXT("Desc_EncasedUraniumCell_C"));
}
USEPSepP_RadiumComponent::USEPSepP_RadiumComponent()
{
    SEPInitPart(TEXT("镭综合零件"), TEXT("Radium Component"),
        TEXT("太空电梯交付用镭综合零件。"), TEXT("Space-elevator radium component."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_DeepYttriumCrystal::USEPSepP_DeepYttriumCrystal()
{
    SEPInitPart(TEXT("深钇结晶"), TEXT("Deep Yttrium Crystal"),
        TEXT("深钇矿构筑站结晶产物（仅 Mk.4 采矿机可采原矿）。"),
        TEXT("Deep yttrium crystal (ore requires Mk.4 miner)."),
        SEPChain::Cement, TEXT("Desc_Cement_C"));
}
USEPSepP_DeepYttriumComponent::USEPSepP_DeepYttriumComponent()
{
    SEPInitPart(TEXT("深钇综合零件"), TEXT("Deep Yttrium Component"),
        TEXT("太空电梯 P5 交付用深钇综合零件。"), TEXT("Space-elevator P5 deep yttrium component."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_StardustComponent::USEPSepP_StardustComponent()
{
    SEPInitPart(TEXT("星尘综合零件"), TEXT("Stardust Component"),
        TEXT("太空电梯 P5 交付用星尘综合零件，终局交付项。"),
        TEXT("Space-elevator P5 stardust component, endgame item."),
        SEPChain::IronPlate, TEXT("Desc_IronPlate_C"));
}
USEPSepP_MyceliaCoating::USEPSepP_MyceliaCoating()
{
    SEPInitPart(TEXT("菌丝防护涂层"), TEXT("Mycelia Protective Coating"),
        TEXT("菌丝体制成的防护涂层，深钇/星尘综合零件原料。"),
        TEXT("Protective coating made from mycelia."),
        SEPChain::Cement, TEXT("Desc_Cement_C"));
}

// ---------------------------------------------------------------------------
// 配方基类
// ---------------------------------------------------------------------------
void USEPSepMineralRecipeBase::SEPInitRecipe(const TCHAR* Zh, const TCHAR* En, float Seconds,
                                             const TCHAR* ProducerPath,
                                             UClass* In1, int32 N1,
                                             UClass* In2, int32 N2,
                                             UClass* In3, int32 N3,
                                             UClass* Out, int32 NOut)
{
    mDisplayNameOverride = true;
    mDisplayName = SEPSepLocalize(Zh, En);
    mManufactoringDuration = Seconds;
    mManualManufacturingMultiplier = 1.f;
    mManufacturingMenuPriority = 1000.f;   // 沉底，不干扰原版配方排序

    if (UClass* Producer = LoadObject<UClass>(nullptr, ProducerPath))
    {
        mProducedIn.Reset();
        mProducedIn.Add(TSoftClassPtr<UObject>(FSoftObjectPath(Producer)));
    }
    else
    {
        UE_LOG(LogSEPMineralChain, Error,
            TEXT("[SEPChain] recipe '%s': producer load failed: %s"), Zh, ProducerPath);
    }

    mIngredients.Reset();
    UClass* Inputs[3] = { In1, In2, In3 };
    int32 Amounts[3] = { N1, N2, N3 };
    for (int32 i = 0; i < 3; ++i)
    {
        if (Inputs[i] && Amounts[i] > 0)
        {
            mIngredients.Add(FItemAmount(Inputs[i], Amounts[i]));
        }
    }
    mProduct.Reset();
    if (Out && NOut > 0)
    {
        mProduct.Add(FItemAmount(Out, NOut));
    }
    else
    {
        UE_LOG(LogSEPMineralChain, Error,
            TEXT("[SEPChain] recipe '%s': empty product (vanilla item load failed?)"), Zh);
    }
}

// ---------------------------------------------------------------------------
// 配方构造（33 条，唯一配方，无硬盘/替代；名字=产物名）
// ---------------------------------------------------------------------------
#define O(Cls) (Cls::StaticClass())

// ---- 锌链 ----
USEPSepR_WashedZincOre::USEPSepR_WashedZincOre()
{
    SEPInitRecipe(TEXT("水洗锌矿"), TEXT("Washed Zinc Ore"), 8.f, SEPChain::Refinery,
        O(USEPSepZincResource), 1, SEPChain::LoadVanillaItem(SEPChain::Water, TEXT("Water")), 20,
        nullptr, 0, O(USEPSepP_WashedZincOre), 1);
}
USEPSepR_ZincIngot::USEPSepR_ZincIngot()
{
    SEPInitRecipe(TEXT("锌锭"), TEXT("Zinc Ingot"), 2.f, SEPChain::Smelter,
        O(USEPSepZincResource), 1, nullptr, 0, nullptr, 0, O(USEPSepP_ZincIngot), 1);
}
USEPSepR_ZincRod::USEPSepR_ZincRod()
{
    SEPInitRecipe(TEXT("锌棒"), TEXT("Zinc Rod"), 4.f, SEPChain::Constructor,
        O(USEPSepP_ZincIngot), 2, nullptr, 0, nullptr, 0, O(USEPSepP_ZincRod), 1);
}
USEPSepR_ZincPlate::USEPSepR_ZincPlate()
{
    SEPInitRecipe(TEXT("锌板"), TEXT("Zinc Plate"), 6.f, SEPChain::Constructor,
        O(USEPSepP_ZincIngot), 4, nullptr, 0, nullptr, 0, O(USEPSepP_ZincPlate), 2);
}
USEPSepR_ZincPowder::USEPSepR_ZincPowder()
{
    SEPInitRecipe(TEXT("锌粉"), TEXT("Zinc Powder"), 4.f, SEPChain::Constructor,
        O(USEPSepP_ZincIngot), 1, nullptr, 0, nullptr, 0, O(USEPSepP_ZincPowder), 2);
}
USEPSepR_ZincWire::USEPSepR_ZincWire()
{
    SEPInitRecipe(TEXT("锌电线"), TEXT("Zinc Wire"), 4.f, SEPChain::Constructor,
        O(USEPSepP_ZincIngot), 1, nullptr, 0, nullptr, 0, O(USEPSepP_ZincWire), 2);
}
USEPSepR_ZincScrew::USEPSepR_ZincScrew()
{
    SEPInitRecipe(TEXT("锌螺丝"), TEXT("Zinc Screw"), 4.f, SEPChain::Constructor,
        O(USEPSepP_ZincRod), 1, nullptr, 0, nullptr, 0, O(USEPSepP_ZincScrew), 4);
}
USEPSepR_GalvanizedIronPlate::USEPSepR_GalvanizedIronPlate()
{
    SEPInitRecipe(TEXT("镀锌铁板"), TEXT("Galvanized Iron Plate"), 15.f, SEPChain::Assembler,
        O(USEPSepP_ZincPlate), 4, SEPChain::LoadVanillaItem(SEPChain::IronPlate, TEXT("IronPlate")), 2,
        nullptr, 0, O(USEPSepP_GalvanizedIronPlate), 2);
}
USEPSepR_GalvanizedSteelPlate::USEPSepR_GalvanizedSteelPlate()
{
    SEPInitRecipe(TEXT("镀锌钢板"), TEXT("Galvanized Steel Plate"), 15.f, SEPChain::Assembler,
        O(USEPSepP_ZincPlate), 4, SEPChain::LoadVanillaItem(SEPChain::IronPlateR, TEXT("ReinforcedPlate")), 2,
        nullptr, 0, O(USEPSepP_GalvanizedSteelPlate), 2);
}
USEPSepR_ZincComponent::USEPSepR_ZincComponent()
{
    SEPInitRecipe(TEXT("锌综合零件"), TEXT("Zinc Component"), 90.f, SEPChain::Assembler,
        O(USEPSepP_ZincPlate), 30, O(USEPSepP_ZincWire), 15,
        nullptr, 0, O(USEPSepP_ZincComponent), 1);
}

// ---- 钛链 ----
USEPSepR_WashedTitaniumOre::USEPSepR_WashedTitaniumOre()
{
    SEPInitRecipe(TEXT("水洗钛矿"), TEXT("Washed Titanium Ore"), 8.f, SEPChain::Refinery,
        O(USEPSepTitaniumResource), 1, SEPChain::LoadVanillaItem(SEPChain::Water, TEXT("Water")), 25,
        nullptr, 0, O(USEPSepP_WashedTitaniumOre), 4);
}
USEPSepR_TitaniumSlag::USEPSepR_TitaniumSlag()
{
    SEPInitRecipe(TEXT("钛渣"), TEXT("Titanium Slag"), 16.f, SEPChain::Blender,
        O(USEPSepP_WashedTitaniumOre), 5, SEPChain::LoadVanillaItem(SEPChain::SulfuricAcid, TEXT("SulfuricAcid")), 40,
        nullptr, 0, O(USEPSepP_TitaniumSlag), 10);
}
USEPSepR_TitaniumIngot::USEPSepR_TitaniumIngot()
{
    SEPInitRecipe(TEXT("钛锭"), TEXT("Titanium Ingot"), 2.f, SEPChain::Smelter,
        O(USEPSepP_TitaniumSlag), 5, nullptr, 0, nullptr, 0, O(USEPSepP_TitaniumIngot), 1);
}
USEPSepR_TitaniumRod::USEPSepR_TitaniumRod()
{
    SEPInitRecipe(TEXT("钛棒"), TEXT("Titanium Rod"), 4.f, SEPChain::Constructor,
        O(USEPSepP_TitaniumIngot), 3, nullptr, 0, nullptr, 0, O(USEPSepP_TitaniumRod), 2);
}
USEPSepR_TitaniumPlate::USEPSepR_TitaniumPlate()
{
    SEPInitRecipe(TEXT("钛板"), TEXT("Titanium Plate"), 6.f, SEPChain::Constructor,
        O(USEPSepP_TitaniumIngot), 4, nullptr, 0, nullptr, 0, O(USEPSepP_TitaniumPlate), 2);
}
USEPSepR_TitaniumScrew::USEPSepR_TitaniumScrew()
{
    SEPInitRecipe(TEXT("钛螺丝"), TEXT("Titanium Screw"), 4.f, SEPChain::Constructor,
        O(USEPSepP_TitaniumRod), 1, nullptr, 0, nullptr, 0, O(USEPSepP_TitaniumScrew), 4);
}
USEPSepR_TitaniumAlloyPlate::USEPSepR_TitaniumAlloyPlate()
{
    SEPInitRecipe(TEXT("钛合金板"), TEXT("Titanium Alloy Plate"), 15.f, SEPChain::Constructor,
        O(USEPSepP_TitaniumIngot), 5, O(USEPSepP_GalvanizedIronPlate), 5,
        nullptr, 0, O(USEPSepP_TitaniumAlloyPlate), 2);
}
USEPSepR_TitaniumPipe::USEPSepR_TitaniumPipe()
{
    SEPInitRecipe(TEXT("钛管"), TEXT("Titanium Pipe"), 10.f, SEPChain::Constructor,
        O(USEPSepP_TitaniumPlate), 2, SEPChain::LoadVanillaItem(SEPChain::CopperSheet, TEXT("CopperSheet")), 1,
        nullptr, 0, O(USEPSepP_TitaniumPipe), 2);
}
USEPSepR_TitaniumComponent::USEPSepR_TitaniumComponent()
{
    SEPInitRecipe(TEXT("钛综合零件"), TEXT("Titanium Component"), 120.f, SEPChain::Manufacturer,
        O(USEPSepP_GalvanizedMagnesiumPlate), 30, O(USEPSepP_ZincScrew), 50,
        nullptr, 0, O(USEPSepP_TitaniumComponent), 1);
}

// ---- 镁链 ----
USEPSepR_MgSlurry::USEPSepR_MgSlurry()
{
    SEPInitRecipe(TEXT("氢氧化镁浆液"), TEXT("Magnesium Hydroxide Slurry"), 16.f, SEPChain::Refinery,
        O(USEPSepMagnesiumResource), 15, SEPChain::LoadVanillaItem(SEPChain::Water, TEXT("Water")), 30,
        nullptr, 0, O(USEPSepP_MgSlurry), 10);
}
USEPSepR_WashedMgSlurry::USEPSepR_WashedMgSlurry()
{
    SEPInitRecipe(TEXT("水洗氢氧化镁浆"), TEXT("Washed Magnesium Slurry"), 8.f, SEPChain::Blender,
        O(USEPSepP_MgSlurry), 30, SEPChain::LoadVanillaItem(SEPChain::Water, TEXT("Water")), 30,
        nullptr, 0, O(USEPSepP_WashedMgSlurry), 1);
}
USEPSepR_MagnesiumOxidePowder::USEPSepR_MagnesiumOxidePowder()
{
    SEPInitRecipe(TEXT("氧化镁粉"), TEXT("Magnesium Oxide Powder"), 4.f, SEPChain::Refinery,
        O(USEPSepP_WashedMgSlurry), 10, nullptr, 0, nullptr, 0, O(USEPSepP_MagnesiumOxidePowder), 1);
}
USEPSepR_MagnesiumIngot::USEPSepR_MagnesiumIngot()
{
    SEPInitRecipe(TEXT("镁锭"), TEXT("Magnesium Ingot"), 2.f, SEPChain::Smelter,
        O(USEPSepMagnesiumResource), 1, nullptr, 0, nullptr, 0, O(USEPSepP_MagnesiumIngot), 1);
}
USEPSepR_MagnesiumAlloyPlate::USEPSepR_MagnesiumAlloyPlate()
{
    SEPInitRecipe(TEXT("镁铝合金板"), TEXT("Magnesium Alloy Plate"), 15.f, SEPChain::Constructor,
        O(USEPSepP_MagnesiumIngot), 4, nullptr, 0, nullptr, 0, O(USEPSepP_MagnesiumAlloyPlate), 2);
}
USEPSepR_MagnesiumHousing::USEPSepR_MagnesiumHousing()
{
    SEPInitRecipe(TEXT("镁制外壳"), TEXT("Magnesium Housing"), 15.f, SEPChain::Constructor,
        O(USEPSepP_MagnesiumIngot), 4, nullptr, 0, nullptr, 0, O(USEPSepP_MagnesiumHousing), 2);
}
USEPSepR_GalvanizedMgPlate::USEPSepR_GalvanizedMgPlate()
{
    SEPInitRecipe(TEXT("镀锌镁板"), TEXT("Galvanized Magnesium Plate"), 15.f, SEPChain::Assembler,
        O(USEPSepP_MagnesiumAlloyPlate), 2, O(USEPSepP_ZincPlate), 4,
        nullptr, 0, O(USEPSepP_GalvanizedMagnesiumPlate), 2);
}
USEPSepR_MagnesiumComponent::USEPSepR_MagnesiumComponent()
{
    SEPInitRecipe(TEXT("镁综合零件"), TEXT("Magnesium Component"), 120.f, SEPChain::Manufacturer,
        O(USEPSepP_GalvanizedMagnesiumPlate), 15, O(USEPSepP_MagnesiumHousing), 10,
        O(USEPSepP_ZincScrew), 30, O(USEPSepP_MagnesiumComponent), 1);
}

// ---- 镭链 ----
USEPSepR_YttriumCore::USEPSepR_YttriumCore()
{
    SEPInitRecipe(TEXT("深钇稳定核心"), TEXT("Deep Yttrium Stabilized Core"), 16.f, SEPChain::Blender,
        O(USEPSepRadiumResource), 5, SEPChain::LoadVanillaItem(SEPChain::SulfuricAcid, TEXT("SulfuricAcid")), 40,
        SEPChain::LoadVanillaItem(SEPChain::Cement, TEXT("Cement")), 5, O(USEPSepP_YttriumCore), 1);
}
USEPSepR_EncasedRadiumRod::USEPSepR_EncasedRadiumRod()
{
    SEPInitRecipe(TEXT("封装镭棒"), TEXT("Encased Radium Rod"), 120.f, SEPChain::Manufacturer,
        O(USEPSepRadiumResource), 1, SEPChain::LoadVanillaItem(SEPChain::DarkMatter, TEXT("DarkMatterResidue")), 50,
        nullptr, 0, O(USEPSepP_EncasedRadiumRod), 1);
}
USEPSepR_RadiumFuelRod::USEPSepR_RadiumFuelRod()
{
    SEPInitRecipe(TEXT("镭燃料棒"), TEXT("Radium Fuel Rod"), 120.f, SEPChain::Manufacturer,
        O(USEPSepP_YttriumCore), 2, O(USEPSepP_EncasedRadiumRod), 1,
        SEPChain::LoadVanillaItem(SEPChain::DarkMatter, TEXT("DarkMatterResidue")), 40, O(USEPSepP_RadiumFuelRod), 1);
}
USEPSepR_AlienPowerMatrix::USEPSepR_AlienPowerMatrix()
{
    SEPInitRecipe(TEXT("外星强化能源矩阵"), TEXT("Alien Power Matrix"), 180.f, SEPChain::Manufacturer,
        O(USEPSepRadiumResource), 4, O(USEPSepP_YttriumCore), 2,
        nullptr, 0, O(USEPSepP_AlienPowerMatrix), 1);
}
USEPSepR_RadiumComponent::USEPSepR_RadiumComponent()
{
    SEPInitRecipe(TEXT("镭综合零件"), TEXT("Radium Component"), 180.f, SEPChain::Manufacturer,
        O(USEPSepRadiumResource), 25, O(USEPSepP_MagnesiumAlloyPlate), 16,
        O(USEPSepP_MagnesiumHousing), 24, O(USEPSepP_RadiumComponent), 1);
}

// ---- 深钇 / 星尘 / 防护 ----
USEPSepR_DeepYttriumCrystal::USEPSepR_DeepYttriumCrystal()
{
    SEPInitRecipe(TEXT("深钇结晶"), TEXT("Deep Yttrium Crystal"), 30.f, SEPChain::Constructor,
        O(USEPSepDeepYttriumResource), 1, nullptr, 0, nullptr, 0, O(USEPSepP_DeepYttriumCrystal), 1);
}
USEPSepR_DeepYttriumComponent::USEPSepR_DeepYttriumComponent()
{
    SEPInitRecipe(TEXT("深钇综合零件"), TEXT("Deep Yttrium Component"), 240.f, SEPChain::Manufacturer,
        O(USEPSepP_DeepYttriumCrystal), 30, O(USEPSepP_TitaniumPlate), 10,
        O(USEPSepStardustResource), 5, O(USEPSepP_DeepYttriumComponent), 1);
}
USEPSepR_StardustComponent::USEPSepR_StardustComponent()
{
    SEPInitRecipe(TEXT("星尘综合零件"), TEXT("Stardust Component"), 240.f, SEPChain::Manufacturer,
        O(USEPSepStardustResource), 10, O(USEPSepP_DeepYttriumCrystal), 5,
        O(USEPSepP_AlienPowerMatrix), 2, O(USEPSepP_StardustComponent), 1);
}
USEPSepR_MyceliaCoating::USEPSepR_MyceliaCoating()
{
    SEPInitRecipe(TEXT("菌丝防护涂层"), TEXT("Mycelia Protective Coating"), 12.f, SEPChain::Refinery,
        SEPChain::LoadVanillaItem(SEPChain::Mycelia, TEXT("Mycelia")), 4,
        nullptr, 0, nullptr, 0, O(USEPSepP_MyceliaCoating), 30);
}

// ---------------------------------------------------------------------------
// 清单（里程碑挂载：六矿里程碑恢复注册后按 MilestoneKey 挂奖励区）
// ---------------------------------------------------------------------------
const TArray<FSEPSepMineralRecipeDef>& SEPSepMineralRecipeDefs()
{
    static const TArray<FSEPSepMineralRecipeDef> T = {
        // ---- 锌：Zinc 里程碑（T1，冶炼站/构筑站 T0-T1 机器）----
        { USEPSepR_WashedZincOre::StaticClass(),        FName(TEXT("Zinc")), 1 },
        { USEPSepR_ZincIngot::StaticClass(),            FName(TEXT("Zinc")), 1 },
        { USEPSepR_ZincPlate::StaticClass(),            FName(TEXT("Zinc")), 1 },
        { USEPSepR_ZincPowder::StaticClass(),           FName(TEXT("Zinc")), 1 },
        { USEPSepR_ZincWire::StaticClass(),             FName(TEXT("Zinc")), 1 },
        { USEPSepR_ZincRod::StaticClass(),              FName(TEXT("Zinc")), 1 },
        // ---- 锌：ZincT2 里程碑（T2，装配站 T2 机器：锌螺丝/镀锌铁板/镀锌钢板/锌综合零件）----
        // ：按原版建筑解锁来——装配站配方挂 T2，不塞 T1。
        { USEPSepR_ZincScrew::StaticClass(),            FName(TEXT("ZincT2")), 2 },
        { USEPSepR_GalvanizedIronPlate::StaticClass(),  FName(TEXT("ZincT2")), 2 },
        { USEPSepR_GalvanizedSteelPlate::StaticClass(), FName(TEXT("ZincT2")), 2 },
        { USEPSepR_ZincComponent::StaticClass(),        FName(TEXT("ZincT2")), 2 },
        // ---- 钛：Titanium 里程碑（T3）----
        { USEPSepR_WashedTitaniumOre::StaticClass(),    FName(TEXT("Titanium")), 3 },
        { USEPSepR_TitaniumIngot::StaticClass(),        FName(TEXT("Titanium")), 3 },
        { USEPSepR_TitaniumPlate::StaticClass(),        FName(TEXT("Titanium")), 3 },
        { USEPSepR_TitaniumAlloyPlate::StaticClass(),   FName(TEXT("Titanium")), 3 },
        { USEPSepR_TitaniumPipe::StaticClass(),         FName(TEXT("Titanium")), 3 },
        { USEPSepR_TitaniumComponent::StaticClass(),    FName(TEXT("Titanium")), 3 },
        { USEPSepR_TitaniumSlag::StaticClass(),         FName(TEXT("Titanium")), 3 },
        { USEPSepR_TitaniumRod::StaticClass(),          FName(TEXT("Titanium")), 3 },
        { USEPSepR_TitaniumScrew::StaticClass(),        FName(TEXT("Titanium")), 3 },
        // ---- 镁：Magnesium 里程碑（T4）----
        { USEPSepR_MgSlurry::StaticClass(),             FName(TEXT("Magnesium")), 4 },
        { USEPSepR_WashedMgSlurry::StaticClass(),       FName(TEXT("Magnesium")), 4 },
        { USEPSepR_MagnesiumOxidePowder::StaticClass(), FName(TEXT("Magnesium")), 4 },
        { USEPSepR_MagnesiumIngot::StaticClass(),       FName(TEXT("Magnesium")), 4 },
        { USEPSepR_MagnesiumAlloyPlate::StaticClass(),  FName(TEXT("Magnesium")), 4 },
        { USEPSepR_MagnesiumHousing::StaticClass(),     FName(TEXT("Magnesium")), 4 },
        { USEPSepR_GalvanizedMgPlate::StaticClass(),    FName(TEXT("Magnesium")), 4 },
        { USEPSepR_MagnesiumComponent::StaticClass(),   FName(TEXT("Magnesium")), 4 },
        // ---- 菌丝防护涂层：挂石英里程碑（T3，逆向链下游）----
        { USEPSepR_MyceliaCoating::StaticClass(),       FName(TEXT("Quartz")), 2 },
        // ---- 镭：Radium 里程碑（T8）----
        { USEPSepR_EncasedRadiumRod::StaticClass(),     FName(TEXT("Radium")), 8 },
        { USEPSepR_YttriumCore::StaticClass(),          FName(TEXT("Radium")), 8 },
        { USEPSepR_RadiumFuelRod::StaticClass(),        FName(TEXT("Radium")), 8 },
        { USEPSepR_AlienPowerMatrix::StaticClass(),     FName(TEXT("Radium")), 8 },
        { USEPSepR_RadiumComponent::StaticClass(),      FName(TEXT("Radium")), 8 },
        // ---- 深钇 / 星尘（T9）----
        { USEPSepR_DeepYttriumCrystal::StaticClass(),   FName(TEXT("DeepYttrium")), 9 },
        { USEPSepR_DeepYttriumComponent::StaticClass(), FName(TEXT("DeepYttrium")), 9 },
        { USEPSepR_StardustComponent::StaticClass(),    FName(TEXT("Stardust")), 9 },
    };
    return T;
}

