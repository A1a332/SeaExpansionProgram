// Copyright Monsue. All Rights Reserved.

#include "SEPSixMinerals.h"

#include "Engine/Texture2D.h"
#include "Engine/StaticMesh.h"           // 自创 3D 网格（mConveyorMesh LoadObject<UStaticMesh>）
#include "UObject/UnrealType.h"          // FindFProperty（写死 mCachedStackSize，坑见下）
#include "UObject/UObjectGlobals.h"
#include "SEPLocalize.h"                 // SEPSepLocalize（中英双语）

DEFINE_LOG_CATEGORY_STATIC(LogSEPSixMinerals, Log, All);

// 与生物质/菌丝体同一套落地模式（SEPNodeResourceDescriptors.cpp）：
// ① mCachedStackSize 必须写死 100 —— `GetStackSize()` 读的是烘焙缓存，
// native 类 CDO 初值 -1 会让矿机只转不出货（实证）。
// ② 图标不在构造期加载（FObjectFinder 在 native CDO 构造时找不到原版资产，必失败）；
// 由 SEPApplyIcon() 在 WorldBeginPlay 后用 LoadObject 借原版描述符的
// mSmallIcon / mPersistentBigIcon / mConveyorMesh（反射写法，静态函数不能点 protected 成员）。
// ③ mItemIndex 由 SML 在 mod 加载时合法分配（生物质已实证），传送带钩子
// GetAdditionalItemDescriptors 走 SEPSepAllNativeItemClasses() 通用表自动覆盖。
// ④ 字段全部在**各构造函数内**直接写（成员函数访问 protected 合法）。
// 权限核实（FGItemDescriptor.h / FGResourceDescriptor.h，）：
// mUseDisplayNameAndDescription/mDisplayName/mDescription 是 public（369-385 段），
// 但 mAbbreviatedDisplayName(389)/mStackSize(393)/mCanBeDiscarded(397)/
// mRememberPickUp(401)/mEnergyValue(405)/mRadioactiveDecay(413)/mForm(417)
// 与 mCollectSpeedMultiplier(FGResourceDescriptor.h:100) 全在 protected 段
// ⇒ 绝不能抽自由函数 CommonSetup来写字段，会 C2248。
// ⑤ SEPAdoptObjectProperty 在 SEPNodeResourceDescriptors.cpp 的匿名命名空间里，
// 跨编译单元不可见 ⇒ 本文件自带等价实现（SEPSepAdoptIconMember），不引它。

namespace
{
    /**
 * 反射把 SrcCls CDO 上的对象属性拷到 DstCls CDO（与 SEPNodeResourceDescriptors.cpp
 * 里的 SEPAdoptObjectProperty 同一手法，本地复制一份避免跨匿名命名空间引符号）。
 */
    void SEPSepAdoptIconMember(UClass* DstCls, UClass* SrcCls, const TCHAR* PropName)
    {
        FObjectProperty* DstProp = FindFProperty<FObjectProperty>(DstCls, PropName);
        FObjectProperty* SrcProp = FindFProperty<FObjectProperty>(SrcCls, PropName);
        UObject* DstCDO = DstCls ? DstCls->GetDefaultObject() : nullptr;
        UObject* SrcCDO = SrcCls ? SrcCls->GetDefaultObject() : nullptr;
        if (!DstProp || !SrcProp || !DstCDO || !SrcCDO)
        {
            return;
        }
        UObject* Value = SrcProp->GetObjectPropertyValue_InContainer(SrcCDO);
        DstProp->SetObjectPropertyValue_InContainer(DstCDO, Value);
    }

    /**
 * 六矿共用的借图标套路（同生物质 SEPApplyIcon 的反射写法）。
 * 只拷 mSmallIcon / mPersistentBigIcon / mConveyorMesh 三个成员，不改原版 CDO 身份。
 */
    void SEPSepSixMineralAdoptIcon(UClass* SelfCls, const TCHAR* VanillaDescPath,
                                   const TCHAR* VanillaClassName, const TCHAR* Label)
    {
        auto LoadVanilla = [](const TCHAR* Path, const TCHAR* ClassName) -> UClass*
        {
            UClass* V = LoadObject<UClass>(nullptr, Path);
            if (!V)
            {
                V = FindObject<UClass>(nullptr, ClassName);
            }
            return V;
        };
        if (UClass* V = LoadVanilla(VanillaDescPath, VanillaClassName))
        {
            SEPSepAdoptIconMember(SelfCls, V, TEXT("mSmallIcon"));
            SEPSepAdoptIconMember(SelfCls, V, TEXT("mPersistentBigIcon"));
            SEPSepAdoptIconMember(SelfCls, V, TEXT("mConveyorMesh"));
            UE_LOG(LogSEPSixMinerals, Log,
                TEXT("[SEPIcon] %s icon adopted from %s"), Label, *V->GetName());
        }
        else
        {
            UE_LOG(LogSEPSixMinerals, Warning,
                TEXT("[SEPIcon] %s: failed to load %s (icon stays empty)"), Label, VanillaDescPath);
        }
    }

    /** 写死 mCachedStackSize=100（坑：GetStackSize 读烘焙缓存，见文件头①）。 */
    void SEPSepSixMineralFixStackSize(UObject* Self)
    {
        if (FIntProperty* StackProp =
            FindFProperty<FIntProperty>(Self->GetClass(), TEXT("mCachedStackSize")))
        {
            StackProp->SetPropertyValue_InContainer(Self, 100);
        }
    }
}

// --------------------------------------------------------------------------- //
// 锌（T1）—— 闪锌矿：黑至红黑，半金属-玻璃光泽。占位图标：煤。
// --------------------------------------------------------------------------- //
USEPSepZincResource::USEPSepZincResource()
{
    mUseDisplayNameAndDescription = true;
    mDisplayName = SEPSepLocalize(TEXT("锌矿石"), TEXT("Zinc Ore"));
    mAbbreviatedDisplayName = mDisplayName;
    mDescription = SEPSepLocalize(
        TEXT("从海图锌资源节点采出的锌矿石。闪锌矿，黑至红黑，半金属光泽。"),
        TEXT("Zinc ore extracted from a sea-map zinc resource node."));

    mForm = EResourceForm::RF_SOLID;
    mStackSize = EStackSize::SS_MEDIUM;
    mEnergyValue = 0.f;

    mRadioactiveDecay = 0.f;
    mCanBeDiscarded = true;
    mRememberPickUp = false;
    mCollectSpeedMultiplier = 1.f;

    SEPSepSixMineralFixStackSize(this);
}

void USEPSepZincResource::SEPApplyIcon()
{
    UClass* SelfCls = USEPSepZincResource::StaticClass();

    // 自创图标优先：/SEP/UI/Icons/T_Icon_ZincOre（sep_import_icons.py 导入）。
    // 必须用官方 SetSmallIcon/SetBigIcon API（反射写 mSmallIcon 对 TObjectPtr 布局
    // 不生效—— 崩溃根因：icon MISSING for 'Zinc'，HUB 渲染 null 图标崩）。
    // 3D 网格 mConveyorMesh 仍借原版煤（正式建模阶段再换）。
    bool bOwnIcon = false;
    if (UTexture2D* OwnTex = LoadObject<UTexture2D>(nullptr,
            TEXT("/SEP/UI/Icons/T_Icon_ZincOre.T_Icon_ZincOre")))
    {
        UFGItemDescriptor::SetSmallIcon(SelfCls, OwnTex);
        UFGItemDescriptor::SetBigIcon(SelfCls, OwnTex);
        bOwnIcon = true;
        // 写后读回验证（GetSmallIcon 直接读 CDO mSmallIcon）
        UTexture2D* Back = UFGItemDescriptor::GetSmallIcon(SelfCls);
        UE_LOG(LogSEPSixMinerals, Log,
            TEXT("[SEPIcon] Zinc own icon applied (T_Icon_ZincOre), readback=%s"),
            Back ? *Back->GetName() : TEXT("NULL!"));
    }

    // 3D 网格（mConveyorMesh）：自创 SM_ZincOre 优先（sep_import_meshes.py 导入），
    // 失败回退借原版煤；图标只在自创失败时回退借原版。
    bool bMeshSet = false;
    if (UStaticMesh* OwnMesh = LoadObject<UStaticMesh>(nullptr,
            TEXT("/SEP/Meshes/SM_ZincOre.SM_ZincOre")))
    {
        if (FObjectProperty* DstP = FindFProperty<FObjectProperty>(SelfCls, TEXT("mConveyorMesh")))
        {
            DstP->SetObjectPropertyValue_InContainer(SelfCls->GetDefaultObject(), OwnMesh);
        }
        bMeshSet = true;
        UE_LOG(LogSEPSixMinerals, Log, TEXT("[SEPIcon] Zinc own mesh applied (SM_ZincOre)"));
    }
    UClass* V = LoadObject<UClass>(nullptr,
        TEXT("/Game/FactoryGame/Resource/RawResources/Coal/Desc_Coal.Desc_Coal_C"));
    if (!V)
    {
        V = FindObject<UClass>(nullptr, TEXT("Desc_Coal_C"));
    }
    if (V)
    {
        if (!bMeshSet)
        {
            if (FObjectProperty* DstP = FindFProperty<FObjectProperty>(SelfCls, TEXT("mConveyorMesh")))
            {
                FObjectProperty* SrcP = FindFProperty<FObjectProperty>(V, TEXT("mConveyorMesh"));
                UObject* SrcCDO = V->GetDefaultObject();
                if (SrcP && SrcCDO)
                {
                    DstP->SetObjectPropertyValue_InContainer(SelfCls->GetDefaultObject(),
                        SrcP->GetObjectPropertyValue_InContainer(SrcCDO));
                }
            }
        }
        if (!bOwnIcon)
        {
            SEPSepAdoptIconMember(SelfCls, V, TEXT("mSmallIcon"));
            SEPSepAdoptIconMember(SelfCls, V, TEXT("mPersistentBigIcon"));
        }
        UE_LOG(LogSEPSixMinerals, Log, TEXT("[SEPIcon] Zinc mesh adopted from %s"), *V->GetName());
    }
    else
    {
        UE_LOG(LogSEPSixMinerals, Warning, TEXT("[SEPIcon] Zinc: failed to load Desc_Coal (mesh stays empty)"));
    }
}

UTexture2D* USEPSepZincResource::Internal_GetSmallIcon() const
{
    return mSmallIcon;
}

// --------------------------------------------------------------------------- //
// 钛（T3）—— 钛铁矿/金红石：暗灰黑，金属光泽。占位图标：铁矿石。
// --------------------------------------------------------------------------- //
USEPSepTitaniumResource::USEPSepTitaniumResource()
{
    mUseDisplayNameAndDescription = true;
    mDisplayName = SEPSepLocalize(TEXT("钛矿石"), TEXT("Titanium Ore"));
    mAbbreviatedDisplayName = mDisplayName;
    mDescription = SEPSepLocalize(
        TEXT("从海图钛资源节点采出的钛矿石。钛铁矿，暗灰黑，金属光泽。"),
        TEXT("Titanium ore extracted from a sea-map titanium resource node."));

    mForm = EResourceForm::RF_SOLID;
    mStackSize = EStackSize::SS_MEDIUM;
    mEnergyValue = 0.f;

    mRadioactiveDecay = 0.f;
    mCanBeDiscarded = true;
    mRememberPickUp = false;
    mCollectSpeedMultiplier = 1.f;

    SEPSepSixMineralFixStackSize(this);
}

void USEPSepTitaniumResource::SEPApplyIcon()
{
    SEPSepSixMineralAdoptIcon(USEPSepTitaniumResource::StaticClass(),
        TEXT("/Game/FactoryGame/Resource/RawResources/OreIron/Desc_OreIron.Desc_OreIron_C"),
        TEXT("Desc_OreIron_C"), TEXT("Titanium"));
}

UTexture2D* USEPSepTitaniumResource::Internal_GetSmallIcon() const
{
    return mSmallIcon;
}

// --------------------------------------------------------------------------- //
// 镁（T4）—— 菱镁矿：奶白至浅黄，哑光。占位图标：石灰石。
// --------------------------------------------------------------------------- //
USEPSepMagnesiumResource::USEPSepMagnesiumResource()
{
    mUseDisplayNameAndDescription = true;
    mDisplayName = SEPSepLocalize(TEXT("镁矿石"), TEXT("Magnesium Ore"));
    mAbbreviatedDisplayName = mDisplayName;
    mDescription = SEPSepLocalize(
        TEXT("从海图镁资源节点采出的镁矿石。菱镁矿，奶白至浅黄，哑光。"),
        TEXT("Magnesium ore extracted from a sea-map magnesium resource node."));

    mForm = EResourceForm::RF_SOLID;
    mStackSize = EStackSize::SS_MEDIUM;
    mEnergyValue = 0.f;

    mRadioactiveDecay = 0.f;
    mCanBeDiscarded = true;
    mRememberPickUp = false;
    mCollectSpeedMultiplier = 1.f;

    SEPSepSixMineralFixStackSize(this);
}

void USEPSepMagnesiumResource::SEPApplyIcon()
{
    SEPSepSixMineralAdoptIcon(USEPSepMagnesiumResource::StaticClass(),
        TEXT("/Game/FactoryGame/Resource/RawResources/Stone/Desc_Stone.Desc_Stone_C"),
        TEXT("Desc_Stone_C"), TEXT("Magnesium"));
}

UTexture2D* USEPSepMagnesiumResource::Internal_GetSmallIcon() const
{
    return mSmallIcon;
}

// --------------------------------------------------------------------------- //
// 镭（T8）—— 设计表 ：T8 = 镭（此前铬/钯均为旧稿）。
// 占位图标：铀。mRadioactiveDecay 暂 0（设计表未写辐射；要加只改本构造函数）。
// --------------------------------------------------------------------------- //
USEPSepRadiumResource::USEPSepRadiumResource()
{
    mUseDisplayNameAndDescription = true;
    mDisplayName = SEPSepLocalize(TEXT("镭矿石"), TEXT("Radium Ore"));
    mAbbreviatedDisplayName = mDisplayName;
    mDescription = SEPSepLocalize(
        TEXT("从海图镭资源节点采出的镭矿石。铁黑至棕黑，块状晶。"),
        TEXT("Radium ore extracted from a sea-map radium resource node."));

    mForm = EResourceForm::RF_SOLID;
    mStackSize = EStackSize::SS_MEDIUM;
    mEnergyValue = 0.f;

    mRadioactiveDecay = 0.f;
    mCanBeDiscarded = true;
    mRememberPickUp = false;
    mCollectSpeedMultiplier = 1.f;

    SEPSepSixMineralFixStackSize(this);
}

void USEPSepRadiumResource::SEPApplyIcon()
{
    SEPSepSixMineralAdoptIcon(USEPSepRadiumResource::StaticClass(),
        TEXT("/Game/FactoryGame/Resource/RawResources/OreUranium/Desc_OreUranium.Desc_OreUranium_C"),
        TEXT("Desc_OreUranium_C"), TEXT("Radium"));
}

UTexture2D* USEPSepRadiumResource::Internal_GetSmallIcon() const
{
    return mSmallIcon;
}

// --------------------------------------------------------------------------- //
// 深钇（终局）—— 自创：近黑深灰底，内部一条条绿荧光脉纹。占位图标：SAM。
// --------------------------------------------------------------------------- //
USEPSepDeepYttriumResource::USEPSepDeepYttriumResource()
{
    mUseDisplayNameAndDescription = true;
    mDisplayName = SEPSepLocalize(TEXT("深钇矿"), TEXT("Deep Yttrium"));
    mAbbreviatedDisplayName = mDisplayName;
    mDescription = SEPSepLocalize(
        TEXT("从海图深钇资源节点采出的深钇矿。近黑深灰，内部有绿荧光脉纹。只有 Mk.4 采矿机挖得动。"),
        TEXT("Deep yttrium extracted from a sea-map deep-yttrium resource node. "
             "Only a Mk.4 miner can cut it."));

    mForm = EResourceForm::RF_SOLID;
    mStackSize = EStackSize::SS_MEDIUM;
    mEnergyValue = 0.f;

    mRadioactiveDecay = 0.f;
    mCanBeDiscarded = true;
    mRememberPickUp = false;
    mCollectSpeedMultiplier = 1.f;

    SEPSepSixMineralFixStackSize(this);
}

void USEPSepDeepYttriumResource::SEPApplyIcon()
{
    SEPSepSixMineralAdoptIcon(USEPSepDeepYttriumResource::StaticClass(),
        TEXT("/Game/FactoryGame/Resource/RawResources/SAM/Desc_SAM.Desc_SAM_C"),
        TEXT("Desc_SAM_C"), TEXT("DeepYttrium"));
}

UTexture2D* USEPSepDeepYttriumResource::Internal_GetSmallIcon() const
{
    return mSmallIcon;
}

// --------------------------------------------------------------------------- //
// 星尘（终局）—— 自创：深蓝紫底，碎晶面布满细小亮点，像星空。占位图标：钦金。
// --------------------------------------------------------------------------- //
USEPSepStardustResource::USEPSepStardustResource()
{
    mUseDisplayNameAndDescription = true;
    mDisplayName = SEPSepLocalize(TEXT("星尘矿"), TEXT("Stardust"));
    mAbbreviatedDisplayName = mDisplayName;
    mDescription = SEPSepLocalize(
        TEXT("从海图星尘资源节点采出的星尘矿。深蓝紫底，碎晶面布满亮点，像星空。只有 Mk.4 采矿机挖得动。"),
        TEXT("Stardust extracted from a sea-map stardust resource node. "
             "Only a Mk.4 miner can cut it."));

    mForm = EResourceForm::RF_SOLID;
    mStackSize = EStackSize::SS_MEDIUM;
    mEnergyValue = 0.f;

    mRadioactiveDecay = 0.f;
    mCanBeDiscarded = true;
    mRememberPickUp = false;
    mCollectSpeedMultiplier = 1.f;

    SEPSepSixMineralFixStackSize(this);
}

void USEPSepStardustResource::SEPApplyIcon()
{
    SEPSepSixMineralAdoptIcon(USEPSepStardustResource::StaticClass(),
        TEXT("/Game/FactoryGame/Resource/RawResources/OreGold/Desc_OreGold.Desc_OreGold_C"),
        TEXT("Desc_OreGold_C"), TEXT("Stardust"));
}

UTexture2D* USEPSepStardustResource::Internal_GetSmallIcon() const
{
    return mSmallIcon;
}
