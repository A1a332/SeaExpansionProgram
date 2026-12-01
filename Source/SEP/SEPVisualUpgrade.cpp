// SEP 视觉升级（2026-11-23）：给 SEP 海图运行时补原版体积云 + 给海面换原版水面材质。
// 设计约束（血泪）：
//  - 不改任何 .h 类成员（本机 UHT 过时，改 .h 触发 C2143）——纯自由函数 + extern 声明。
//  - 不依赖 UE Water 插件（本机精简引擎没编 Water 模块）——原版 OceanWater_Inst
//    在游戏本体 pak 里已烘焙好，运行时 LoadObject 直接拿，绕过 cook 工程的编译问题。
//  - 不依赖 SDK 里的 AVolumetricCloud 类（SDK 只公开 FactoryGame 类）——用 UClass*
//    + SpawnActor + 反射设置组件材质。
//  - 全部失败都只打日志、不崩、不影响原海图功能。

#include "CoreMinimal.h"
#include "Engine/World.h"
#include "EngineUtils.h"                       // TActorIterator
#include "GameFramework/Actor.h"
#include "Components/ActorComponent.h"
#include "Components/MeshComponent.h"           // UMeshComponent::GetNumMaterials/SetMaterial
#include "Components/StaticMeshComponent.h"     // 云板 StaticMeshComponent
#include "Engine/StaticMesh.h"                  // Plane 网格
#include "Engine/StaticMeshActor.h"             // 云板 actor
#include "Components/SceneComponent.h"          // 分块海面
#include "Components/InstancedStaticMeshComponent.h"  // ISM 铺满海面（10000实例）
#include "Kismet/GameplayStatics.h"             // GetAllActorsWithTag
#include "AssetRegistry/AssetRegistryModule.h"  // 运行时按名字搜云材质（不猜路径）
#include "AssetRegistry/AssetData.h"
#include "Materials/MaterialInterface.h"
#include "HAL/ConsoleManager.h"                       // IConsoleManager（r.VolumetricCloud 强制开）
#include "Containers/Ticker.h"                        // ★11-27 原版MI平面跟随
#include "Camera/PlayerCameraManager.h"               // ★11-27 相机位置
#include "GameFramework/Pawn.h"                       // ★11-27 Pawn兜底
#include "HAL/PlatformTime.h"                         // FPlatformTime（云 MPC 动画时间）
#include "Components/ExponentialHeightFogComponent.h" // bEnableVolumetricFog（云 raymarch 依赖）
#include "Engine/ExponentialHeightFog.h"              // ★修白海：运行时降雾密度
#include "Components/DirectionalLightComponent.h"     // bAtmosphereSunLight
#include "Kismet/KismetMaterialLibrary.h"             // SetScalarParameterValue（驱动云 MPC）
#include "Materials/MaterialParameterCollection.h"    // MPC_Weather 参数枚举
#include "Materials/MaterialInstance.h"               // 云材质实例参数 dump
#include "Materials/MaterialInstanceDynamic.h"        // 云材质 MID（运行时调厚度/天气参数）
#include "Engine/SphereReflectionCapture.h"            // ★反射球（水面反射，防死蓝）
#include "Components/SphereReflectionCaptureComponent.h"
#include "UObject/UObjectGlobals.h"            // LoadObject / LoadClass
#include "UObject/UnrealType.h"                // FindFProperty / 反射

DEFINE_LOG_CATEGORY_STATIC(LogSEPVisual, Log, All);

namespace
{
    // 云 actor 类（引擎内置）
    const TCHAR* GCloudActorClass = TEXT("/Script/Engine.VolumetricCloud");

    // ★2026-11-25 05:44 统一天气系统的云量 MID（文件级 static，不进 .h 避开 UHT C2143）。
    //   只由 SEPSetCloudIntensity 写 WeatherCloudIntensity 一个参数，别处不碰。
    static TWeakObjectPtr<UMaterialInstanceDynamic> GCloudMID;

    // 体积云材质候选。★★2026-11-24 一手修正：从游戏本体 AssetRegistry.bin 解析出，
    // 原版云材质真实路径是 /Game/FactoryGame/Prototype/SkyRework/MI_Vol_Clouds_01
    // （之前写的 /World/Environment/Sky/ 是错的 ⇒ 一直加载失败没云）。
    // 原版菜单图 Map_Menu_1_02 里就有 VolumetricCloud_1 actor 用这套。
    const TCHAR* GCloudMaterialCandidates[] = {
        // ★2026-11-24 回退到 02（原版菜单图用的，全默认参数能正常显示蓬松云）。
        // 之前换 01 + MID 调参导致马赛克，先回到已知稳定的原版组合。
        TEXT("/Game/FactoryGame/Prototype/SkyRework/MI_Vol_Clouds_02.MI_Vol_Clouds_02"),
        TEXT("/Game/FactoryGame/Prototype/SkyRework/MI_Vol_Clouds_01.MI_Vol_Clouds_01"),
        TEXT("/Game/FactoryGame/Prototype/SkyRework/MM_Vol_Clouds.MM_Vol_Clouds"),
        TEXT("/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst.m_SimpleVolumetricCloud_Inst"),
    };

    // 原版海面材质候选（★2026-11-24 从游戏本体 AssetRegistry.bin 一手解析的真实路径）。
    // 顺序很关键：
    //  ①MI_Ocean_Static = Prototype/Art/WaterOverhaul/River 下的**静态**海洋材质，
    //    给河流用（河流没有动态 WaterZone）⇒ 最可能不依赖 WaterInfoTexture、不会黑。
    //  ②MI_SLW_River_Lake-OceanBlend = SingleLayerWater 河湖材质，第 2 兜底。
    //  ③OceanWater_Inst = 之前实测换上去**全黑**的那个，放最后仅诊断用（默认不会选到）。
    const TCHAR* GVanillaOceanMatCandidates[] = {
        // ★2026-11-24 一手修正：真实路径是 /World/Environment/Ocean/OceanWater_Inst（原版海面MI）
        TEXT("/Game/FactoryGame/World/Environment/Ocean/OceanWater_Inst.OceanWater_Inst"),
        TEXT("/Game/FactoryGame/World/Environment/Ocean/OceanWater_Inst"),
        TEXT("/Game/FactoryGame/World/Environment/Water/Ocean/Material/OceanWater_Inst.OceanWater_Inst"),
        TEXT("/Game/FactoryGame/Prototype/Art/WaterOverhaul/River/MI_Ocean_Static.MI_Ocean_Static"),
    };

    // ★云板：原版现成的**滚动云材质实例**（Unlit/半透/自带 UV Panning）。
    // 从游戏本体 AssetRegistry/utoc 确认存在的资产，逐个试加载。
    const TCHAR* GCloudPlaneMatCandidates[] = {
        TEXT("/Game/FactoryGame/Cinematics/DropPod/M_Sky_Panning_Clouds2_Inst.M_Sky_Panning_Clouds2_Inst"),
        TEXT("/Game/FactoryGame/World/Environment/Sky/Material/Cumulus_Clouds.Cumulus_Clouds"),
        TEXT("/Game/FactoryGame/World/Environment/Sky/Material/CoverClouds_clouds.CoverClouds_clouds"),
        TEXT("/Game/FactoryGame/World/Environment/DayNight/Materials/M_Sky_Panning_Clouds.M_Sky_Panning_Clouds"),
    };

    // ★2026-11-24 动态云关键：原版天气系统 actor（BP_Weather_*）每帧驱动 MPC_Weather，
    // 云材质读它才有正确的密度/覆盖/动画。SEP 自建图没有这个 actor ⇒ 云模糊静止。
    // 从游戏本体 AssetRegistry/utoc 一手确认路径。
    const TCHAR* GWeatherActorClass = TEXT("/Game/FactoryGame/World/Environment/Weather/BP_Weather_Default.BP_Weather_Default_C");
}

// ★2026-11-24 云 MPC 驱动：MPC_Weather 里控制云动画/密度的标量参数。
// 天气 actor 方案崩溃（AFGWeatherReaction::BeginPlay 缺依赖），改为直接每帧写这些参数。
namespace CloudMPC
{
    static UMaterialParameterCollection* Collection = nullptr;
    // ★2026-11-24 修正：之前把 Wind* 参数当"动画参数"每帧写世界时间(0→几千)是**错的**——
    // WindSpeed/Strength/FlowScale 是速度/尺度，材质内部乘引擎自带 Time 自己驱动动画。
    // 写坏这些值反而让云糊、不动。正解：恢复 Wind* 全部默认值 + 只把 Cloudiness 提上去。
    static TArray<FCollectionScalarParameter> DefaultParams;  // 所有参数的原版默认值（用于恢复）
    static bool bInitialized = false;
    // ★2026-11-24 回退到原版默认 0.3：调高云量 + MID 调参组合导致马赛克，
    // 先回到全默认稳定态（原版菜单图 = 全默认参数 + 完整天气环境 = 正常云）。
    static constexpr float SEPCloudiness = 0.30f;  // 原版默认值
}

/**
 * 初始化云 MPC：加载 MPC_Weather，记录所有参数默认值，恢复 Wind* 到默认，
 * 并把 Cloudiness 提到 SEPCloudiness（云从薄雾变成成片）。
 */
static void SEPInitCloudMPC(UWorld* World)
{
    if (CloudMPC::bInitialized || !World)
    {
        return;
    }
    CloudMPC::bInitialized = true;

    UMaterialParameterCollection* MPC = LoadObject<UMaterialParameterCollection>(
        nullptr, TEXT("/Game/FactoryGame/-Shared/Collections/WeatherSystem/MPC_Weather.MPC_Weather"));
    if (!MPC)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloudMPC] MPC_Weather load FAILED"));
        return;
    }
    CloudMPC::Collection = MPC;
    CloudMPC::DefaultParams = MPC->ScalarParameters;

    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloudMPC] applying cloud params (%d scalar):"),
        MPC->ScalarParameters.Num());
    for (const FCollectionScalarParameter& P : MPC->ScalarParameters)
    {
        const FString Name = P.ParameterName.ToString();
        float Value = P.DefaultValue;
        if (Name == TEXT("Cloudiness"))
        {
            Value = CloudMPC::SEPCloudiness;  // 提高云量
        }
        // 其余参数（含 Wind*）全部恢复默认值——云动画由材质引擎 Time 驱动，不靠外部写
        UKismetMaterialLibrary::SetScalarParameterValue(World, MPC, P.ParameterName, Value);
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloudMPC]   %s = %.3f"), *Name, Value);
    }

    // ★诊断：dump 体积云材质实例自身的标量参数覆盖（coverage/density 可能在这，不在 MPC）。
    // 沿父链列出所有参数名，看云材质到底读哪些参数——据此判断"云少"该调哪个。
    UMaterialInterface* CloudMat = LoadObject<UMaterialInterface>(
        nullptr, TEXT("/Game/FactoryGame/Prototype/SkyRework/MI_Vol_Clouds_01.MI_Vol_Clouds_01"));
    const UMaterialInstance* MI = Cast<UMaterialInstance>(CloudMat);
    int32 Hops = 0;
    while (MI && Hops++ < 8)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloudMPC] MI '%s' scalar overrides:"), *MI->GetName());
        for (const FScalarParameterValue& SV : MI->ScalarParameterValues)
        {
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloudMPC]   %s = %.3f"),
                *SV.ParameterInfo.Name.ToString(), SV.ParameterValue);
        }
        MI = MI->Parent ? Cast<UMaterialInstance>(MI->Parent) : nullptr;
    }
}

/**
 * 每 0.1s 维持云参数（防止被其它世界事件改回薄雾）。不再推进时间。
 */
void SEPDriveCloudMPC(UWorld* World)
{
    if (!CloudMPC::Collection || CloudMPC::DefaultParams.Num() == 0 || !World)
    {
        return;
    }
    for (const FCollectionScalarParameter& P : CloudMPC::DefaultParams)
    {
        const FString Name = P.ParameterName.ToString();
        const float Value = (Name == TEXT("Cloudiness")) ? CloudMPC::SEPCloudiness : P.DefaultValue;
        UKismetMaterialLibrary::SetScalarParameterValue(World, CloudMPC::Collection, P.ParameterName, Value);
    }
}

// ★★★2026-11-25 05:44 统一天气系统的唯一云量入口：
//   内部只写 MID 的 WeatherCloudIntensity 一个 setter，逻辑算统一天气、实现是单参数；
//   绝不碰曝光/tonemap/PPM（那些才是马赛克真因）。曲线由调用方（SEPEnvironment）统一给，
//   云和雨粒子共用同一条曲线源，不各调各的。
void SEPSetCloudIntensity(float Intensity)
{
    UMaterialInstanceDynamic* MID = GCloudMID.Get();
    if (!IsValid(MID))
    {
        return;  // MID 还没建（云未 spawn）⇒ 静默跳过，下帧再试
    }
    MID->SetScalarParameterValue(TEXT("WeatherCloudIntensity"), Intensity);
}

/**
 * ★2026-11-24 动态云关键：spawn 原版天气系统 actor（BP_Weather_Default）。
 * 原版地图靠它每帧驱动 MPC_Weather（云的时间/密度/覆盖参数），云才蓬松动态。
 * SEP 自建图没有它 ⇒ 云是一层模糊静止的雾。
 * 不改现有云的任何配置，只追加天气 actor。失败只打日志不崩。
 */
static bool SEPSpawnWeatherActor(UWorld* World)
{
    if (!World)
    {
        return false;
    }
    // 幂等
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* A = *It;
        if (A && IsValid(A) && A->GetClass() &&
            A->GetClass()->GetName().Contains(TEXT("BP_Weather")))
        {
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] weather actor already present: %s"),
                *A->GetClass()->GetName());
            return true;
        }
    }

    UClass* WeatherClass = LoadClass<AActor>(nullptr, GWeatherActorClass);
    if (!WeatherClass)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] weather class load FAILED: %s"), GWeatherActorClass);
        return false;
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] weather class loaded: %s"), *WeatherClass->GetName());

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    AActor* Weather = World->SpawnActor(WeatherClass, &FTransform::Identity, Params);
    if (!Weather || !IsValid(Weather))
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] weather actor spawn FAILED"));
        return false;
    }
    UE_LOG(LogSEPVisual, Warning,
        TEXT("[SEPVisual] weather actor spawned: %s (should drive MPC_Weather -> animated clouds)"),
        *Weather->GetClass()->GetName());
    return true;
}

/**
 * ★2026-11-24 云板方案：
 * 一个大平面 + 原版滚动云材质（Unlit Translucent，自带 UV 平移），放在云底下方一点。
 * 全部条件（体积云材质域/cvar/体积雾）都已验证正确但云仍不显示——体积云这套
 * 在 mod 地图里有看不到的问题，性价比太低，改用这个自主可控的云层。
 * 失败只打日志、不崩。
 */
static bool SEPSpawnCloudPlane(UWorld* World)
{
    if (!World)
    {
        return false;
    }

    // 幂等
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* A = *It;
        if (A && IsValid(A) && A->GetName().Contains(TEXT("SEPCloudPlane")))
        {
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud plane already exists"));
            return true;
        }
    }

    // 加载滚动云材质（候选逐个试）
    UMaterialInterface* CloudMat = nullptr;
    for (const TCHAR* MatPath : GCloudPlaneMatCandidates)
    {
        CloudMat = LoadObject<UMaterialInterface>(nullptr, MatPath);
        if (CloudMat)
        {
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud plane material: %s"), MatPath);
            break;
        }
    }
    if (!CloudMat)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud plane material all candidates failed"));
        return false;
    }

    UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
    if (!Plane)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud plane mesh (BasicShapes/Plane) not found"));
        return false;
    }

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    Params.Name = FName(TEXT("SEPCloudPlane"));
    AStaticMeshActor* CloudPlane = World->SpawnActor<AStaticMeshActor>(
        AStaticMeshActor::StaticClass(),
        FTransform(FRotator::ZeroRotator, FVector(0.f, 0.f, 120000.f)), // z=1200m，云底(1.5km)下方
        Params);
    if (!CloudPlane || !IsValid(CloudPlane))
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud plane spawn failed"));
        return false;
    }

    UStaticMeshComponent* Comp = CloudPlane->GetStaticMeshComponent();
    if (!Comp)
    {
        return false;
    }
    Comp->SetStaticMesh(Plane);
    // 巨大平面：BasicShapes/Plane 是 100x100cm，放大到覆盖天空（40km x 40km）
    CloudPlane->SetActorScale3D(FVector(40000.f, 40000.f, 1.f));
    Comp->SetMaterial(0, CloudMat);
    Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    CloudPlane->SetActorEnableCollision(false);
    // 云板不投影、不参与距离场
    Comp->SetCastShadow(false);
    Comp->bAffectDistanceFieldLighting = false;
    // Translucent Sort Priority：高于其它半透，确保排在体积云前面画
    Comp->TranslucencySortPriority = 100;
    Comp->MarkRenderStateDirty();

    UE_LOG(LogSEPVisual, Warning,
        TEXT("[SEPVisual] cloud plane spawned @ z=120000, scale=40000, mat=%s"),
        *CloudMat->GetName());
    return true;
}

/**
 * ★2026-11-24 体积云靠 Volumetric Fog 做 raymarch，三件事缺一不可——
 *  ①r.VolumetricCloud=1（运行时强制，防 scalability 覆盖成 0）
 *  ②指数高度雾勾 Volumetric Fog（SEP 的雾从没勾过 ⇒ raymarch 没载体 ⇒ 云不显示）
 *  ③方向光勾 Atmosphere Sun Light（云的平行采光）
 * 全部只打日志、不改 .h。
 */
static void SEPEnsureCloudEnvironment(UWorld* World)
{
    // ① 强制开 cvar
    if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VolumetricCloud")))
    {
        const int32 Before = CVar->GetInt();
        CVar->Set(1, ECVF_SetByCode);
        UE_LOG(LogSEPVisual, Warning,
            TEXT("[SEPVisual] r.VolumetricCloud %d -> %d (forced)"), Before, CVar->GetInt());
    }
    else
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] r.VolumetricCloud cvar NOT FOUND"));
    }

    if (!World)
    {
        return;
    }

    // ② 所有指数高度雾勾 Volumetric Fog
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* A = *It;
        if (!A || !IsValid(A)) continue;
        TInlineComponentArray<UActorComponent*> Comps;
        A->GetComponents(Comps);
        for (UActorComponent* C : Comps)
        {
            if (!C || !IsValid(C) || !C->GetClass()) continue;
            if (FBoolProperty* BF = FindFProperty<FBoolProperty>(C->GetClass(), TEXT("bEnableVolumetricFog")))
            {
                const bool bBefore = BF->GetPropertyValue_InContainer(C);
                BF->SetPropertyValue_InContainer(C, true);
                UE_LOG(LogSEPVisual, Warning,
                    TEXT("[SEPVisual] '%s' bEnableVolumetricFog %d -> 1"),
                    *A->GetName(), bBefore ? 1 : 0);
            }
        }
    }

    // ③ 方向光勾 Atmosphere Sun Light（本来 gen_sea_map.py 设过，这里兜底再确认）
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* A = *It;
        if (!A || !IsValid(A) || !A->GetClass()) continue;
        if (!A->GetClass()->GetName().Contains(TEXT("DirectionalLight"))) continue;
        TInlineComponentArray<UActorComponent*> Comps;
        A->GetComponents(Comps);
        for (UActorComponent* C : Comps)
        {
            if (!C || !IsValid(C) || !C->GetClass()) continue;
            if (FBoolProperty* BF = FindFProperty<FBoolProperty>(C->GetClass(), TEXT("bAtmosphereSunLight")))
            {
                const bool bBefore = BF->GetPropertyValue_InContainer(C);
                BF->SetPropertyValue_InContainer(C, true);
                UE_LOG(LogSEPVisual, Warning,
                    TEXT("[SEPVisual] '%s' bAtmosphereSunLight %d -> 1"),
                    *A->GetName(), bBefore ? 1 : 0);
            }
        }
    }
}

/**
 * 运行时 spawn 一个 VolumetricCloud actor，用引擎自带 m_SimpleVolumetricCloud 材质。
 * 只做一次（世界里已有云就跳过）。返回是否成功。
 */
static bool SEPSpawnVolumetricCloud(UWorld* World)
{
    if (!World)
    {
        return false;
    }

    // 幂等：世界里已有云则不重复 spawn。
    // SDK 没有 AVolumetricCloud 类定义，按类名字符串遍历（GetClass()->GetName()）。
    int32 Existing = 0;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* A = *It;
        if (A && IsValid(A) && A->GetClass() &&
            A->GetClass()->GetName().Contains(TEXT("VolumetricCloud")))
        {
            ++Existing;
        }
    }
    if (Existing > 0)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] volumetric cloud already present (%d)"), Existing);
        return true;
    }

    UClass* CloudClass = LoadClass<AActor>(nullptr, GCloudActorClass);
    if (!CloudClass)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] VolumetricCloud class not found: %s"), GCloudActorClass);
        return false;
    }

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    // ★★2026-11-24 关键：SEP 海图整体抬高 1000m（海平面 Z=100000），
    // 云必须放在这个基准之上。放世界原点(Z=0)=海面以下 1000m ⇒ 云在水下看不见！
    // 原版菜单图没抬高所以云在 Z=0 正常；SEP 图必须 +1000m 基准。
    const FTransform SpawnXf(FRotator::ZeroRotator, FVector(0.0, 0.0, 102000.0));
    // 非模板重载 World.h:3611 SpawnActor(UClass*, FTransform const*, params)——
    // 模板版 <AActor> 会匹配到另一个重载导致 FVector 转换编译失败。
    AActor* Cloud = World->SpawnActor(CloudClass, &SpawnXf, Params);
    if (!Cloud || !IsValid(Cloud))
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] spawn VolumetricCloud failed"));
        return false;
    }

    // 反射设置云组件的材质：遍历组件，找到名字含 VolumetricCloud 的，设其 "Material" 属性。
    // 材质候选逐个试（精简引擎可能没 cook 引擎默认云材质，游戏本体的 MI_Vol_Clouds 兜底）。
    UMaterialInterface* CloudMat = nullptr;
    for (const TCHAR* MatPath : GCloudMaterialCandidates)
    {
        CloudMat = LoadObject<UMaterialInterface>(nullptr, MatPath);
        if (CloudMat)
        {
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud material loaded: %s"), MatPath);
            break;
        }
    }
    // ★兜底：硬编码路径全失败（精简引擎没 cook 引擎默认材质）⇒ 用 AssetRegistry
    // 按资产名搜实际存在于游戏本体的 Volume 云材质（MI_Vol_Clouds / MM_Vol_Clouds），
    // 拿它的 ObjectPath 再 LoadObject。不猜路径，一手从注册表拿。
    if (!CloudMat)
    {
        if (FAssetRegistryModule* ARM = FModuleManager::GetModulePtr<FAssetRegistryModule>("AssetRegistry"))
        {
            const IAssetRegistry& AR = ARM->Get();
            static const TCHAR* Keywords[] = {
                TEXT("MI_Vol_Clouds"), TEXT("MM_Vol_Clouds"), TEXT("m_SimpleVolumetricCloud"),
            };
            for (const TCHAR* Kw : Keywords)
            {
                TArray<FAssetData> Found;
                // 用 GetAllAssets 过滤名字（按资产名匹配，不依赖完整路径）
                AR.GetAllAssets(Found, true);
                for (const FAssetData& AD : Found)
                {
                    const FString Name = AD.AssetName.ToString();
                    if (Name.Contains(Kw))
                    {
                        const FString Path = AD.GetSoftObjectPath().ToString();
                        CloudMat = LoadObject<UMaterialInterface>(nullptr, *Path);
                        if (CloudMat)
                        {
                            UE_LOG(LogSEPVisual, Warning,
                                TEXT("[SEPVisual] cloud material found via registry: %s"), *Path);
                            break;
                        }
                    }
                }
                if (CloudMat) break;
            }
        }
    }
    // ★2026-11-25 05:44 肥鱼"MID 那条路，入口收拢"：云材质做成 MID，只暴露 SEPSetCloudIntensity
    //   一个 setter（内部只写 WeatherCloudIntensity 单参数），不动曝光/tonemap/PPM（避免马赛克真因）。
    if (CloudMat)
    {
        UMaterialInstanceDynamic* CloudMID = UMaterialInstanceDynamic::Create(CloudMat, Cloud);
        if (CloudMID)
        {
            GCloudMID = CloudMID;   // 文件级 static，供 SEPSetCloudIntensity 写
            CloudMat = CloudMID;    // 下面 Material/MaterialLifetimePtr 都设成 MID
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud MID created"));
        }

        // ★★2026-11-24 MID 调参方案全部回退（实测两次马赛克）：
        //   ①WeatherUVScale 0→1.0：激活天气分布图，但 SEP 图没天气 actor 喂数据 ⇒ 采样未初始化贴图 ⇒ 马赛克
        //   ②BaseNoiseScale 0.023→0.012：暴露 3D 噪声纹理平铺格子 ⇒ 马赛克
        // 结论：原版材质参数是一套调好的整体，拆开单项改会破坏平衡。
        // 回退到原版材质全默认参数（原版菜单图用这套能正常显示蓬松云），
        // 云少/薄的根因判断转向"缺原版环境配置"而非参数，下一步从环境入手。
        UE_LOG(LogSEPVisual, Warning,
            TEXT("[SEPVisual] cloud using ORIGINAL material defaults (MID tuning reverted: mosaic)"));

        // 诊断材质域：Volume 域(枚举=3)才对。
        // ★MaterialDomain 属性在 UMaterial 上(Material.h:465)，材质实例(MI_)要沿 Parent 链找到根 UMaterial。
        {
            const UMaterialInterface* CurMat = CloudMat;
            int32 Hops = 0;
            while (CurMat && Hops++ < 8)
            {
                if (FByteProperty* DomainProp =
                        FindFProperty<FByteProperty>(CurMat->GetClass(), TEXT("MaterialDomain")))
                {
                    const int32 Domain = (int32)DomainProp->GetPropertyValue_InContainer(CurMat);
                    UE_LOG(LogSEPVisual, Warning,
                        TEXT("[SEPVisual] cloud MaterialDomain = %d (3=Volume, 0=Surface) via %s"),
                        Domain, *CurMat->GetName());
                    break;
                }
                // 沿 Parent 往上（UMaterialInstance::Parent）
                if (FObjectProperty* ParentProp =
                        FindFProperty<FObjectProperty>(CurMat->GetClass(), TEXT("Parent")))
                {
                    CurMat = Cast<UMaterialInterface>(ParentProp->GetObjectPropertyValue_InContainer(CurMat));
                }
                else
                {
                    break;
                }
            }
        }
        // ★2026-11-24 修复：之前按类名 Contains("VolumetricCloud") 筛选，实测
        // `cloud material set on 0 component(s)` —— 组件类名不含该串（或 spawn 后还没建好）。
        // 改成：dump 所有组件名诊断 + 只要有 "Material" 属性就设（不筛类名）。
        TInlineComponentArray<UActorComponent*> Comps;
        Cloud->GetComponents(Comps);
        int32 Set = 0;
        for (UActorComponent* C : Comps)
        {
            if (!C || !IsValid(C))
            {
                continue;
            }
            const FString CName = C->GetClass() ? C->GetClass()->GetName() : FString();
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud comp: %s"), *CName);
            // ★2026-11-24 根因：VolumetricCloudComponent::Material 是 TSoftObjectPtr<UMaterialInterface>
            // （引擎头 VolumetricCloudComponent.h:71），属性类型是 FSoftObjectProperty 不是 FObjectProperty
            // ⇒ 之前 FindFProperty<FObjectProperty> 找不到，set 0 个。改用 FSoftObjectProperty + FSoftObjectPtr。
            if (FSoftObjectProperty* MatProp =
                    FindFProperty<FSoftObjectProperty>(C->GetClass(), TEXT("Material")))
            {
                const FSoftObjectPtr SoftMat(CloudMat);
                MatProp->SetPropertyValue_InContainer(C, SoftMat);
                ++Set;
                UE_LOG(LogSEPVisual, Warning,
                    TEXT("[SEPVisual] cloud material APPLIED to %s (soft object property)"), *CName);

                // ★★2026-11-24 真正根因（引擎源码 VolumetricCloudComponent.cpp:199-207 铁证）：
                // GetMaterial() 返回的是 MaterialLifetimePtr.Get()，不是 Material 软引用！
                // SetMaterial() 做两件事：Material=NewValue + MaterialLifetimePtr=Material.LoadSynchronous()。
                // 之前只反射设了 Material 软引用，MaterialLifetimePtr 一直是 null ⇒
                // proxy 构造时 CloudVolumeMaterial(InComponent->GetMaterial()) 拿到 null ⇒ 云不渲染。
                // 这里必须把 MaterialLifetimePtr 也设成实际材质对象（FObjectProperty/TObjectPtr）。
                if (FObjectProperty* LifetimeProp =
                        FindFProperty<FObjectProperty>(C->GetClass(), TEXT("MaterialLifetimePtr")))
                {
                    LifetimeProp->SetObjectPropertyValue_InContainer(C, CloudMat);
                    UE_LOG(LogSEPVisual, Warning,
                        TEXT("[SEPVisual] cloud MaterialLifetimePtr SET (proxy will see material)"));
                }
                else
                {
                    UE_LOG(LogSEPVisual, Warning,
                        TEXT("[SEPVisual] MaterialLifetimePtr NOT FOUND (proxy may still be null!)"));
                }

                // ★2026-11-24：材质设上了但云仍不显示 ⇒ 云层参数问题。
                // VolumetricCloudComponent 的 LayerBottomAltitude/LayerHeight 单位是**千米**，
                // 默认可能是行星尺度（底部 5km+），SEP 地图天空只有 ~15km 且天空盒是本地的，
                // 默认层可能渲染在玩家看不到的地方。dump 现值 + 按小地图尺度重设。
                auto SetFloat = [&](const TCHAR* Name, float Value)
                {
                    if (FFloatProperty* P = FindFProperty<FFloatProperty>(C->GetClass(), Name))
                    {
                        const float Old = P->GetPropertyValue_InContainer(C);
                        P->SetPropertyValue_InContainer(C, Value);
                        UE_LOG(LogSEPVisual, Warning,
                            TEXT("[SEPVisual] cloud %s: %.2f -> %.2f"), Name, Old, Value);
                    }
                    else
                    {
                        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud %s NOT FOUND"), Name);
                    }
                };
                // ★★2026-11-24 照抄原版菜单云（SEPCloudProbe 一手实测，能正常渲染）：
                // 之前"自作聪明"改成 1.5km/2km 太低——近地层被指数雾/大气散射淹没，
                // 看不出一片一片的云。原版是云底 5km、厚 10km（5~15km 高空才显形）。
                SetFloat(TEXT("LayerBottomAltitude"), 5.0f);   // 原版=5.0 km
                SetFloat(TEXT("LayerHeight"), 10.0f);          // 原版=10.0 km
                SetFloat(TEXT("TracingStartMaxDistance"), 350.f); // 原版=350 km
                SetFloat(TEXT("TracingMaxDistance"), 50.f);    // 原版=50 km
                // ★2026-11-24：体积云是全局渲染特性，spawn 后纯反射改属性 + MarkRenderStateDirty
                // 不足以让渲染代理用上新材质（组件注册时按空材质建好了代理）。
                // ReregisterComponent 完整重建渲染状态，让云用上新材质/层参数。
                if (C->IsRegistered())
                {
                    C->UnregisterComponent();
                    C->RegisterComponent();
                    UE_LOG(LogSEPVisual, Warning,
                        TEXT("[SEPVisual] cloud component reregistered (render proxy rebuilt)"));
                }
            }
        }
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud material set on %d component(s)"), Set);
    }
    else
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] cloud material load failed (default material used)"));
    }

    UE_LOG(LogSEPVisual, Warning,
        TEXT("[SEPVisual] VolumetricCloud spawned: %s @ %s"),
        *Cloud->GetClass()->GetName(), *Cloud->GetActorLocation().ToCompactString());
    return true;
}

/**
 * 运行时把 SEP 海面材质升级成游戏本体的原版 OceanWater_Inst（带波纹/反射）。
 * 原版材质在游戏本体 pak 里烘焙好，运行时 LoadObject 直接拿 —— 不经过 cook 工程，
 * 因此没有 11-15 那次 "WaterInfoTexture 缺失->噪点" 的问题（那是 cook 时的编译问题）。
 * 找不到材质或海面 actor 只打日志、保持原 SEP 蓝海不变（安全回退）。
 */
/**
 * ★2026-11-24 海面波纹层（不重 cook 方案）：
 * 复用地图里已 cook 的 MI_SEP_Caustics（WorldPosition+Time+Sine 程序化动态波纹，
 * Unlit Translucent，白蓝亮带/暗部透明）。spawn 一个与海面同尺寸的大平面，
 * 放在海面上方 20cm，贴这个材质 ⇒ 蓝海上叠加流动波光。纯运行时，不动地图。
 */
/**
 * ★2026-11-24 肥鱼一手定位：海面"斜亮带楔形"真因 = 一张24顶点小平面 scale 78125倍
 *   铺200km，顶点法线/切线插值崩坏⇒反射光抹成长楔形。
 *   解法：隐藏原大平面，改由 N×N 个**小块**拼接（每块2km，接缝对齐），
 *   每块用原版 MI 材质。纯运行时，不重cook。
 */
static bool SEPSpawnTiledOcean(UWorld* World, UMaterialInterface* OceanMat)
{
    // ★A/B开关：true=单张大平面(1网格零加载开销，待实测有无楔形)；false=ISM小块铺满。
    //   自建材质是 Unlit+WorldPosition 程序化波纹，不吃顶点法线 ⇒ 理论上单平面无楔形。
    // ★11-29 05:49 实测ISM分块海面仍纯色(材质bUsedWithInstancedStaticMeshes未勾⇒引擎降级)。
    //   改单大平面方案：直接给原海面换波纹材质,不用ISM⇒无usage警告。Unlit+WorldPosition不吃法线无楔形。
    static constexpr bool bUseSingleBigPlane = true;
    if (!World) return false;
    static bool bTiled = false;
    if (bTiled) return true;   // 幂等（一次生成永久复用）
    if (!OceanMat)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanTile] no material, skip"));
        return false;
    }

    UStaticMesh* WaterMesh = LoadObject<UStaticMesh>(
        nullptr, TEXT("/Game/FactoryGame/World/Environment/Water/Mesh/WaterPlane.WaterPlane"));
    if (!WaterMesh)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanTile] WaterPlane mesh NOT FOUND"));
        return false;
    }

    // 1) 隐藏地图里那张超大海面（scale 78125），避免楔形+避免重叠z-fighting
    int32 Hidden = 0;
    for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
    {
        AStaticMeshActor* A = *It;
        if (!A || !IsValid(A)) continue;
        UStaticMeshComponent* MC = A->GetStaticMeshComponent();
        if (!MC || !MC->GetStaticMesh()) continue;
        const FString MeshName = MC->GetStaticMesh()->GetName();
        const FVector S = A->GetActorScale3D();
        // 原海面：WaterPlane 网格 + 超大海面 scale（X/Y > 10000）
        if (MeshName.Contains(TEXT("WaterPlane")) && S.X > 10000.f)
        {
            // ★A/B测试：单大平面方案——不隐藏，直接换灰黑波纹材质（1个网格，零加载开销）。
            if (bUseSingleBigPlane)
            {
                const int32 NumMat = MC->GetNumMaterials();
                for (int32 i = 0; i < NumMat; ++i) MC->SetMaterial(i, OceanMat);
                UE_LOG(LogSEPVisual, Warning,
                    TEXT("[SEPOceanTile] A/B: kept giant plane '%s' with gray ripple material (1 mesh)"),
                    *A->GetName());
                continue;
            }
            A->SetActorHiddenInGame(true);
            A->SetActorEnableCollision(false);
            MC->SetVisibility(false, true);
            Hidden++;
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanTile] hid giant plane '%s' scale=%.0f"),
                *A->GetName(), S.X);
        }
    }
    // 单平面A/B方案：大平面已换材质，不铺ISM
    if (bUseSingleBigPlane)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanTile] A/B single-plane mode: skip ISM"));
        return true;
    }

    // 2) ★2026-11-24 ：用 ISM 一个组件装 100×100=10000 个
    //    2km 小块，覆盖 200km×200km（=原海面全范围）。法线/反射与单块一致（楔形不回），
    //    且 1 个 draw call 远好于 10000 个 actor。
    constexpr int32 GridN = 100;                     // 100×100 = 10000 实例
    constexpr float TileMeters = 2000.f;
    constexpr float TileUU = TileMeters * 100.f;      // 米→虚幻单位(2km=200000uu)
    const FVector TileScale(200000.f / 256.f, 200000.f / 256.f, 1.f);  // 网格256cm
    constexpr float SeaSurfaceZ = 100000.f;

    FActorSpawnParameters P;
    P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    P.Name = FName(TEXT("SEPOceanTiledISM"));
    AStaticMeshActor* Host = World->SpawnActor<AStaticMeshActor>(
        AStaticMeshActor::StaticClass(), FTransform::Identity, P);
    if (!Host || !IsValid(Host))
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanTile] ISM host spawn FAILED"));
        return false;
    }
    // 主组件清空（不要默认网格），专用于挂 ISM
    UStaticMeshComponent* HostMesh = Host->GetStaticMeshComponent();
    if (HostMesh) HostMesh->SetStaticMesh(nullptr);

    UInstancedStaticMeshComponent* ISM = NewObject<UInstancedStaticMeshComponent>(
        Host, TEXT("SEPOceanTiledISMComp"));
    if (!ISM)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanTile] ISM component FAILED"));
        return false;
    }
    ISM->SetupAttachment(Host->GetRootComponent());
    ISM->RegisterComponent();
    ISM->SetStaticMesh(WaterMesh);
    ISM->SetMaterial(0, OceanMat);
    ISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    ISM->SetCastShadow(false);
    ISM->bAffectDistanceFieldLighting = false;

    int32 Spawned = 0;
    for (int32 ix = 0; ix < GridN; ++ix)
    {
        for (int32 iy = 0; iy < GridN; ++iy)
        {
            const float X = (ix - (GridN - 1) * 0.5f) * TileUU;
            const float Y = (iy - (GridN - 1) * 0.5f) * TileUU;
            const FTransform Inst(FRotator::ZeroRotator, FVector(X, Y, SeaSurfaceZ), TileScale);
            ISM->AddInstance(Inst, true);
            Spawned++;
        }
    }
    UE_LOG(LogSEPVisual, Warning,
        TEXT("[SEPOceanTile] ISM ocean: %dx%d=%d instances, each 2000m, coverage 200km, hid=%d big planes"),
        GridN, GridN, Spawned, Hidden);
    bTiled = (Spawned > 0);
    return bTiled;
}

/**
 * ★2026-11-24 修白海：地图雾密度0.005太浓+雾色亮蓝白，白天把半透明海面洗成白色
 *   。运行时降雾密度到0.0006，
 *   海面不再被洗白，远处仍留薄雾掩盖边界。不重cook。
 */
static bool SEPReduceFog(UWorld* World)
{
    if (!World) return false;
    int32 Changed = 0;
    for (TActorIterator<AExponentialHeightFog> It(World); It; ++It)
    {
        AExponentialHeightFog* Fog = *It;
        if (!Fog || !IsValid(Fog)) continue;
        UExponentialHeightFogComponent* FC = Fog->GetComponent();
        if (!FC) continue;
        const float Before = FC->FogDensity;
        FC->SetFogDensity(0.0006f);
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPFog] '%s' density %.4f -> %.4f"),
            *Fog->GetName(), Before, FC->FogDensity);
        Changed++;
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPFog] reduced fog on %d actor(s)"), Changed);
    return Changed > 0;
}

/**
 * ★2026-11-24 修⑦⑧：隐藏编译失败的 SEP_SeabedCaustics 平面。
 *   它的 MI_SEP_Caustics 节点连线用错引脚名→编译失败→Default Material，
 *   在200km大平面上用世界坐标噪声渲染出"二维码海床"+近处"大灰丘"。
 *   隐藏后海床露出原本sand材质。识别：Plane网格 + scale>10000 + Z<0(海床-19990uu)。
 */
static bool SEPHideBadCaustics(UWorld* World)
{
    if (!World) return false;
    int32 Hidden = 0;
    for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
    {
        AStaticMeshActor* A = *It;
        if (!A || !IsValid(A)) continue;
        UStaticMeshComponent* MC = A->GetStaticMeshComponent();
        if (!MC || !MC->GetStaticMesh()) continue;
        const FString MeshName = MC->GetStaticMesh()->GetName();
        const FVector S = A->GetActorScale3D();
        const float Z = A->GetActorLocation().Z;
        // ★修正：地图整体上移 Z_OFFSET_M=1000m ⇒ caustics实际 z=+80000uu(不是-19990)。
        //   海面 WaterPlane z=100000 scale78125；caustics 用 /Engine/BasicShapes/Plane
        //   z=80000 scale200000。靠网格名排除海面 + Z<90000 识别caustics。
        if (!MeshName.Contains(TEXT("Plane"))) continue;
        if (MeshName.Contains(TEXT("WaterPlane"))) continue;  // 海面不隐藏
        if (S.X < 10000.f) continue;
        if (Z > 90000.f) continue;   // caustics在 z≈80000
        A->SetActorHiddenInGame(true);
        MC->SetVisibility(false, true);
        Hidden++;
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCaustics] hid bad caustics plane '%s' z=%.0f scale=%.0f"),
            *A->GetName(), Z, S.X);
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCaustics] hid %d bad plane(s)"), Hidden);
    return Hidden > 0;
}

/**
 * ★11-25 19:26 ：
 *   gen_sea_map.py 的 _scatter_seabed_rocks 在平台周围散布 260 个 SM_SeaRock
 *   (标签 SEP_SeaRock_###，缩放0.7~3.3倍)，其中一个巨大到出生点像"土包"。
 *   要直接移除（不替换/不缩小）——运行时按标签 Destroy 全部海蚀岩。
 *   不动地图 pak（不重cook），用 GetAllActorsOfClass 不用 TActorIterator（520140 ABI 铁律）。
 */
static int32 SEPRemoveSeaRocks(UWorld* World)
{
    if (!World) return 0;
    TArray<AActor*> Actors;
    UGameplayStatics::GetAllActorsOfClass(World, AStaticMeshActor::StaticClass(), Actors);
    int32 Removed = 0;
    for (AActor* A : Actors)
    {
        if (!IsValid(A)) continue;
        AStaticMeshActor* SMA = Cast<AStaticMeshActor>(A);
        UStaticMeshComponent* C = SMA ? SMA->GetStaticMeshComponent() : nullptr;
        if (!C) continue;
        // ★11-25 19:50 判据加"网格名"：gen_sea_map.py 是用 set_actor_label 命名，
        //   对象 FName 可能被自动命名成 StaticMeshActor_xx（label 在 cook 里还会被剥掉），
        //   只按 actor 名匹配会漏 ⇒ 同时看静态网格资产名 SM_SeaRock_02/06。
        const FString ActorName = A->GetName();
        UStaticMesh* Mesh = C->GetStaticMesh();
        const FString MeshName = Mesh ? Mesh->GetName() : FString();
        if (!ActorName.Contains(TEXT("SeaRock")) && !MeshName.Contains(TEXT("SeaRock"))) continue;
        // 只清出生平台周围 2km（散布半径 700m），别的区域一律不碰
        const FVector Loc = A->GetActorLocation();
        if (FVector2D(Loc.X, Loc.Y).Size() > 200000.0) continue;
        UE_LOG(LogSEPVisual, Warning,
            TEXT("[SEPRemoveRock] destroy '%s' mesh=%s loc=%s scale=%s"),
            *ActorName, *MeshName, *Loc.ToString(), *A->GetActorScale3D().ToString());
        A->Destroy();
        ++Removed;
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPRemoveRock] static meshes examined=%d, sea rocks removed=%d"),
        Actors.Num(), Removed);

    // ★11-25 19:50 兜底诊断：把出生点 300m 内"大块头"静态网格列出来（最多20条）。
    //   如果土包不是 SeaRock（是别的资产），这份日志能直接指出是谁，下一轮照着删。
    int32 Listed = 0;
    for (AActor* A : Actors)
    {
        if (!IsValid(A) || Listed >= 20) continue;
        const FVector Loc = A->GetActorLocation();
        if (FVector2D(Loc.X, Loc.Y).Size() > 30000.0) continue;      // 300m
        if (A->GetActorScale3D().GetMax() < 2.0f) continue;           // 只报"大块头"
        AStaticMeshActor* SMA = Cast<AStaticMeshActor>(A);
        UStaticMesh* Mesh = (SMA && SMA->GetStaticMeshComponent()) ? SMA->GetStaticMeshComponent()->GetStaticMesh() : nullptr;
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPBigNear] '%s' mesh=%s loc=%s scale=%s"),
            *A->GetName(), Mesh ? *Mesh->GetName() : TEXT("-"),
            *Loc.ToString(), *A->GetActorScale3D().ToString());
        ++Listed;
    }
    return Removed;
}

/**
 * ★2026-11-24 按海面反射球。
 * 原版水材质靠反射才不是"一坨死蓝"；SEP 图没有任何 ReflectionCapture。
 * 运行时 spawn 一个大 SphereReflectionCapture 罩住海面，标脏触发 capture。
 * 幂等（世界里已有 ReflectionCapture 就不重复）。
 */
static bool SEPSpawnOceanReflection(UWorld* World)
{
    if (!World) return false;
    // 幂等：已有任何反射捕获就跳过（避免叠加多个大球互相干扰）
    for (TActorIterator<AReflectionCapture> It(World); It; ++It)
    {
        if (*It && IsValid(*It))
        {
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanRefl] existing capture '%s' found, skip"), *(*It)->GetName());
            return true;
        }
    }
    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    // 海面 z=100000uu(1km)，反射球放海面上方一点，影响半径覆盖整片可见海域
    ASphereReflectionCapture* Cap = World->SpawnActor<ASphereReflectionCapture>(
        ASphereReflectionCapture::StaticClass(),
        FTransform(FRotator::ZeroRotator, FVector(0.f, 0.f, 100200.f)), Params);
    if (!Cap || !IsValid(Cap))
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanRefl] spawn FAILED"));
        return false;
    }
    USphereReflectionCaptureComponent* C = Cast<USphereReflectionCaptureComponent>(Cap->GetComponentByClass(USphereReflectionCaptureComponent::StaticClass()));
    if (C)
    {
        // ★2026-11-24 实测修正：1km半径在海面留下明显梯形边界（球内亮球外深蓝，
        //   截图实证）。海面延伸200km ⇒ 半径拉到200km把边界推到雾里，整片海均匀反射。
        C->InfluenceRadius = 20000000.f;   // 200km（覆盖整个海域，边界在雾外）
        C->Brightness = 1.f;
        C->ReflectionSourceType = EReflectionSourceType::CapturedScene;
        C->MarkDirtyForRecaptureOrUpload();  // 触发运行时 capture
        C->UpdateBounds();
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanRefl] spawned capture at z=100200 radius=20000000 (200km, no visible edge)"));
    return true;
}

/**
 * ★2026-11-24 发布级：把独立 cook 的深墨蓝波纹海面材质（SEP_OceanMat-Windows.pak）
 * 换到海面 actor。pak 放 SEP/Content/Paks/Windows/，资产路径 /Game/SEP/Materials/MI_SEP_Ocean。
 * 纯加载+替换，不改地图；加载失败静默回退原 SEP 蓝海，绝不崩。
 */
// ★★11-27 05:22 深度源验证（肥鱼）：脚边塞一块几百米纯黑 Opaque 平面喂 SceneDepth。
//   材质用 cook 进容器的 MI_SEP_DepthBed（纯黑 Opaque Unlit，写深度、关阴影）。
//   验证目地：深度灰度诊断版如果"白变深"⇒ 证明底能喂进去，再往上加尺寸。
// ★★11-27 07:14 推倒重来第一步：删海平面 + 平台周围清成虚空。
//   隐藏水面三件套（主海面/下表面/caustics），并 dump 全地图大网格找"沙漠基底"是谁。
static void SEPClearForSeabed(UWorld* World)
{
    if (!World) return;
    int32 Destroyed = 0;
    TArray<AActor*> Actors;
    UGameplayStatics::GetAllActorsOfClass(World, AStaticMeshActor::StaticClass(), Actors);
    for (AActor* A : Actors)
    {
        if (!A || !IsValid(A)) continue;
        UStaticMeshComponent* MC = Cast<AStaticMeshActor>(A)->GetStaticMeshComponent();
        if (!MC || !IsValid(MC)) continue;
        UStaticMesh* SM = MC->GetStaticMesh();
        const FString MeshName = SM ? SM->GetName() : FString();
        const FVector L = A->GetActorLocation();
        // ★只删"地基平台以下"的视觉水/地形，按网格+材质明确识别；游戏核心 actor 一个不碰。
        bool bWaterOrSeabed = false;
        // 水面三件套：WaterPlane / WaterPlaneUnderSide / caustics
        if (MeshName.Contains(TEXT("WaterPlane"))) bWaterOrSeabed = true;
        // 海床岩石：SM_SeaRock_02/06
        if (MeshName.Contains(TEXT("SeaRock"))) bWaterOrSeabed = true;
        // 沙漠基底/海床平面/焦散：材质名判定
        for (int32 i = 0; i < MC->GetNumMaterials(); ++i)
        {
            UMaterialInterface* M = MC->GetMaterial(i);
            if (!M) continue;
            const FString Mn = M->GetName();
            if (Mn.Contains(TEXT("MI_SEP_Ocean")) || Mn.Contains(TEXT("MI_SEP_Caustics")) ||
                Mn.Contains(TEXT("MI_SeaRock")) || Mn.Contains(TEXT("MI_SEP_DepthBed"))) bWaterOrSeabed = true;
        }
        if (!bWaterOrSeabed) continue;
        UE_LOG(LogSEPVisual, Warning,
            TEXT("[SEPClear] DESTROY water/seabed '%s' mesh=%s loc=(%.0f,%.0f,%.0f)"),
            *A->GetName(), *MeshName, L.X, L.Y, L.Z);
        A->Destroy();
        ++Destroyed;
    }
    UE_LOG(LogSEPVisual, Warning,
        TEXT("[SEPClear] VOID DONE: destroyed %d water/seabed actors (gameplay actors untouched)"), Destroyed);
}

// ★★11-27 15:13 实测：dump 所有 SeaRock 的真实世界包围盒顶/底 z（不靠算），对比平台 z=100000。
static void SEPDumpSeaRockHeight(UWorld* World)
{
    if (!World) return;
    TArray<AActor*> Actors;
    UGameplayStatics::GetAllActorsOfClass(World, AStaticMeshActor::StaticClass(), Actors);
    int32 N = 0;
    float TopMax = -1e30f, TopMin = 1e30f;
    for (AActor* A : Actors)
    {
        if (!A || !IsValid(A)) continue;
        UStaticMeshComponent* MC = Cast<AStaticMeshActor>(A)->GetStaticMeshComponent();
        if (!MC || !IsValid(MC)) continue;
        UStaticMesh* SM = MC->GetStaticMesh();
        if (!SM || !SM->GetName().Contains(TEXT("SeaRock"))) continue;
        FVector Org, Ext;
        MC->GetLocalBounds(Org, Ext);       // 网格本地包围盒
        const FVector Loc = A->GetActorLocation();
        const FVector Sc = A->GetActorScale3D();
        const float Top = Loc.Z + (Org.Z + Ext.Z) * Sc.Z;
        const float Bot = Loc.Z + (Org.Z - Ext.Z) * Sc.Z;
        TopMax = FMath::Max(TopMax, Top); TopMin = FMath::Min(TopMin, Top);
        if (N < 3)
            UE_LOG(LogSEPVisual, Warning,
                TEXT("[SeaRockH] '%s' loc.Z=%.0f scale=(%.1f,%.1f,%.1f) localOrg.Z=%.0f ext.Z=%.0f -> TOP=%.0f BOT=%.0f"),
                *A->GetName(), Loc.Z, Sc.X, Sc.Y, Sc.Z, Org.Z, Ext.Z, Top, Bot);
        ++N;
    }
    UE_LOG(LogSEPVisual, Warning,
        TEXT("[SeaRockH] count=%d TOP min=%.0f max=%.0f | PLATFORM/WATER z=100000 | seabed datum=80000"),
        N, TopMin, TopMax);
}

// ★★11-27 06:48 诊断：dump 水面附近(z 60000~120000)所有大 actor，定位灰斑块来源。
//   一次只读打印，不改任何东西（上一版搜 SeaRock 名字 lowered 0，说明识别条件错了）。
static void SEPDumpWaterNearby(UWorld* World)
{
    if (!World) return;
    int32 Cnt = 0;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* A = *It;
        if (!A || !IsValid(A)) continue;
        const FVector L = A->GetActorLocation();
        // 水面 z=100000，海床 z=80000 附近；只看这一带的大物件
        if (L.Z < 60000.f || L.Z > 120000.f) continue;
        FString MeshName = TEXT("-"), MatNames;
        float Scale = 0.f;
        if (AStaticMeshActor* SMA = Cast<AStaticMeshActor>(A))
        {
            if (UStaticMeshComponent* MC = SMA->GetStaticMeshComponent())
            {
                if (UStaticMesh* SM = MC->GetStaticMesh()) MeshName = SM->GetName();
                Scale = SMA->GetActorScale3D().X;
                for (int32 i = 0; i < MC->GetNumMaterials(); ++i)
                {
                    UMaterialInterface* M = MC->GetMaterial(i);
                    MatNames += (M ? M->GetName() : FString(TEXT("NULL"))) + TEXT(",");
                }
            }
        }
        if (Scale < 50.f && MeshName == TEXT("-")) continue;   // 过滤小物件/非网格
        ++Cnt;
        UE_LOG(LogSEPVisual, Warning,
            TEXT("[SEPDumpWater] '%s' class=%s loc=(%.0f,%.0f,%.0f) mesh=%s scale=%.0f mats=[%s] hidden=%d"),
            *A->GetName(), *A->GetClass()->GetName(), L.X, L.Y, L.Z, *MeshName, Scale, *MatNames, A->IsHidden() ? 1 : 0);
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPDumpWater] total near-water actors = %d"), Cnt);
}

// ★★11-27 06:38 肥鱼破案：浅灰斑块不是水，是地图原有可见海床网格（MI_SeaRock，有岩石起伏）
//   顶穿水面（离水面太近，起伏戳出来 → 深度排序打架闪烁）。整体压到水面下 150m。
//   （我 spawn 的纯黑床是平的不会顶穿，顶穿的是这个带起伏的地形网格。）
static bool SEPLowerVisibleSeabed(UWorld* World)
{
    if (!World) { return false; }
    static bool bDone = false;
    if (bDone) { return true; }
    int32 Lowered = 0;
    for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
    {
        AStaticMeshActor* A = *It;
        if (!A || !IsValid(A)) continue;
        UStaticMeshComponent* MC = A->GetStaticMeshComponent();
        if (!MC || !IsValid(MC)) continue;
        UStaticMesh* SM = MC->GetStaticMesh();
        if (!SM || !IsValid(SM)) continue;
        // 认可见海床：网格名或材质名含 SeaRock（日志实锤 StaticMeshActor_2 = MI_SeaRock_01_02 scale 40000）
        bool bSeaRock = SM->GetName().Contains(TEXT("SeaRock"));
        const int32 Num = MC->GetNumMaterials();
        for (int32 i = 0; i < Num; ++i)
        {
            UMaterialInterface* M = MC->GetMaterial(i);
            if (M && M->GetName().Contains(TEXT("SeaRock"))) { bSeaRock = true; break; }
        }
        if (!bSeaRock) continue;
        const FVector Old = A->GetActorLocation();
        if (Old.Z <= 85000.f) continue;   // 已经在下面了，别重复压
        MC->SetMobility(EComponentMobility::Movable);   // ★Static 默认挪不动
        const bool bM = A->SetActorLocation(FVector(Old.X, Old.Y, 85000.f), false, nullptr, ETeleportType::TeleportPhysics);
        ++Lowered;
        UE_LOG(LogSEPVisual, Warning,
            TEXT("[SEPLowerBed] '%s' z %.0f -> %.0f moved=%d"), *A->GetName(), Old.Z, 85000.f, bM ? 1 : 0);
    }
    bDone = true;
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPLowerBed] lowered %d visible seabed mesh(es) to z=85000"), Lowered);
    return Lowered > 0;
}

static bool SEPSpawnDepthBedProbe(UWorld* World)
{
    if (!World) { return false; }
    static bool bDone = false;
    if (bDone) { return true; }
    // 纯黑 Opaque 材质（cook 进容器，运行时只 LoadObject，不在运行时建材质）
    UMaterialInterface* BedMat = nullptr;
    const TCHAR* Paths[] = {
        TEXT("/SEP/Materials/MI_SEP_DepthBed.MI_SEP_DepthBed"),
        TEXT("/Game/SEP/Materials/MI_SEP_DepthBed.MI_SEP_DepthBed"),
    };
    for (const TCHAR* P : Paths)
    {
        BedMat = LoadObject<UMaterialInterface>(nullptr, P);
        if (BedMat && IsValid(BedMat)) { break; }
    }
    if (!BedMat || !IsValid(BedMat))
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPDepthBed] MI_SEP_DepthBed NOT FOUND -> skip probe"));
        return false;
    }
    // ★★11-27 10:36 肥鱼方案②：下半球用朝里的静态球壳（Unlit纯黑、不接雾不投影）。
    //   球体整体在平台基准线以下，球顶刚好贴 z=100000 → 低头看到黑球壳(挡住天空散射)，
    //   抬头视线朝上不碰球壳 → 天空保留。地平线自然分界，连接处不加任何过渡几何。
    //   用 Engine BasicShapes/Sphere（一定在），NoCollision 让玩家能掉进去（无限深）。
    UStaticMesh* WaterMesh = LoadObject<UStaticMesh>(nullptr,
        TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    if (!WaterMesh || !IsValid(WaterMesh))
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPDepthBed] Sphere mesh NOT FOUND"));
        return false;
    }
    FActorSpawnParameters P;
    P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    P.Name = FName(TEXT("SEPDepthBedProbe"));
    AStaticMeshActor* Plane = World->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), FTransform::Identity, P);
    if (!Plane || !IsValid(Plane)) { return false; }
    UStaticMeshComponent* MC = Plane->GetStaticMeshComponent();
    MC->SetStaticMesh(WaterMesh);
    MC->SetMaterial(0, BedMat);
    // ★★11-27 05:56 肥鱼破案：AStaticMeshActor 默认 Static mobility，运行时 SetActorLocation
    //   返回 false 根本没挪（床留在 z=0）。必须先 SetMobility(Movable) 再设位置。
    MC->SetMobility(EComponentMobility::Movable);
    // 球心 z=0，半径 100km（BasicShapes/Sphere 半径50cm → scale=200000），球顶 z=100000=基准线
    const float ProbeScale = 200000.f;
    Plane->SetActorScale3D(FVector(ProbeScale, ProbeScale, ProbeScale));
    const bool bMoved = Plane->SetActorLocation(FVector(0.f, 0.f, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
    MC->SetCollisionEnabled(ECollisionEnabled::NoCollision);   // 不挡玩家（虚空无限深，让他掉）
    MC->SetCastShadow(false);
    MC->SetRenderInDepthPass(true);
    bDone = true;
    const FVector RealLoc = Plane->GetActorLocation();
    UE_LOG(LogSEPVisual, Warning,
        TEXT("[SEPDepthBed] VOID SPHERE spawned r=100km ball center z=0 (top=100000 datum) mat=%s moved=%d mobility=%d REAL_LOC=(%.0f,%.0f,%.0f)"),
        *BedMat->GetName(), bMoved ? 1 : 0, (int32)MC->Mobility, RealLoc.X, RealLoc.Y, RealLoc.Z);
    return true;
}

// ★★11-27 06:22 1:1 复刻（肥鱼定案）：直接用游戏本体原版 MI_Water_Translucent，
//   不自建节点（自建参数再准也不是同一套算法）。白线=平面尺寸→缩放+跟随相机；
//   色带/深色带=原版材质自己用厚度算，底下床已喂深度源。
static TWeakObjectPtr<AStaticMeshActor> GVanillaMain;
static TWeakObjectPtr<AStaticMeshActor> GVanillaUnder;
static FTSTicker::FDelegateHandle GVanillaFollowTick;
static constexpr float VANILLA_PLANE_M = 20000.f;   // 2万米（别加20万撞浮点）
static constexpr float VANILLA_GRID_M  = 2000.f;

static bool SEPApplyVanillaMI(UWorld* World)
{
    if (!World) { return false; }
    static bool bDone = false;
    if (bDone) { return true; }
    UMaterialInterface* Vanilla = LoadObject<UMaterialInterface>(nullptr,
        TEXT("/Game/FactoryGame/World/Environment/Water/Material/MI_Water_Translucent.MI_Water_Translucent"));
    if (!Vanilla || !IsValid(Vanilla))
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVanillaMI] vanilla MI NOT FOUND -> keep SEP mat"));
        return false;
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVanillaMI] loaded ORIGINAL %s (1:1)"), *Vanilla->GetName());
    int32 Swapped = 0;
    for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
    {
        AStaticMeshActor* A = *It;
        if (!A || !IsValid(A)) continue;
        UStaticMeshComponent* MC = A->GetStaticMeshComponent();
        if (!MC || !IsValid(MC)) continue;
        UStaticMesh* SM = MC->GetStaticMesh();
        if (!SM || !IsValid(SM)) continue;
        const FString N = SM->GetName();
        const FVector S = A->GetActorScale3D();
        if (S.X < 10000.f) continue;
        if (N == TEXT("WaterPlane"))
        {
            const int32 Num = MC->GetNumMaterials();
            for (int32 i = 0; i < Num; ++i) MC->SetMaterial(i, Vanilla);
            GVanillaMain = A;
            ++Swapped;
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVanillaMI] main '%s' swapped to ORIGINAL"), *A->GetName());
        }
        else if (N.Contains(TEXT("WaterPlaneUnderSide")))
        {
            GVanillaUnder = A;   // 下表面保留（隐藏它反而暴露沙漠地形，斑块是地形不是z-fight）
        }
        // ★★11-27 06:56 诊断破案：灰斑块=半透明水透出地图原生沙漠地形（海床 MI_SeaRock 被隐藏了）。
        //   显示真海床盖住沙漠——这才是原版"水下有底"的那层。
        else
        {
            bool bIsSeaBed = false;
            const int32 MNum = MC->GetNumMaterials();
            for (int32 mi = 0; mi < MNum; ++mi)
            {
                UMaterialInterface* M = MC->GetMaterial(mi);
                if (M && M->GetName().Contains(TEXT("SeaRock"))) { bIsSeaBed = true; break; }
            }
            if (bIsSeaBed && A->IsHidden())
            {
                A->SetActorHiddenInGame(false);
                UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVanillaMI] seabed '%s' SHOWN (cover desert under water)"), *A->GetName());
            }
        }
    }
    bDone = Swapped > 0;
    if (!bDone) return false;

    // 白线治法：平面缩到 2 万米 + 跟随相机（量化网格避免抖动）
    const float NS = VANILLA_PLANE_M * 100.f / 256.f;
    if (GVanillaMain.IsValid()) GVanillaMain->SetActorScale3D(FVector(NS, NS, 1.f));
    if (GVanillaUnder.IsValid()) GVanillaUnder->SetActorScale3D(FVector(NS, NS, 1.f));
    if (!GVanillaFollowTick.IsValid())
    {
        GVanillaFollowTick = FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateLambda([](float Dt) -> bool
            {
                AStaticMeshActor* Main = GVanillaMain.Get();
                if (!IsValid(Main)) return false;
                FVector CamLoc = FVector::ZeroVector;
                UWorld* W = Main->GetWorld();
                if (W)
                {
                    if (APlayerCameraManager* CM = UGameplayStatics::GetPlayerCameraManager(W, 0)) CamLoc = CM->GetCameraLocation();
                    else if (APawn* P = UGameplayStatics::GetPlayerPawn(W, 0)) CamLoc = P->GetActorLocation();
                }
                const float Step = VANILLA_GRID_M * 100.f;
                const float QX = FMath::RoundToFloat(CamLoc.X / Step) * Step;
                const float QY = FMath::RoundToFloat(CamLoc.Y / Step) * Step;
                if (GVanillaMain.IsValid())
                {
                    FVector P = GVanillaMain->GetActorLocation();
                    if (FMath::Abs(P.X - QX) > 1.f || FMath::Abs(P.Y - QY) > 1.f)
                        GVanillaMain->SetActorLocation(FVector(QX, QY, P.Z));
                }
                if (GVanillaUnder.IsValid())
                {
                    FVector P = GVanillaUnder->GetActorLocation();
                    if (FMath::Abs(P.X - QX) > 1.f || FMath::Abs(P.Y - QY) > 1.f)
                        GVanillaUnder->SetActorLocation(FVector(QX, QY, P.Z));
                }
                return true;
            }), 0.f);
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVanillaMI] follow ticker (%.0fm, grid %.0fm)"), VANILLA_PLANE_M, VANILLA_GRID_M);
    }
    return true;
}

static bool SEPApplyProceduralOceanMaterial(UWorld* World)
{
    if (!World)
    {
        return false;
    }
    // ★候选路径：pak 挂载点不同 → 游戏内资产路径不同，逐个试（首个成功即用）
    const TCHAR* OceanMatPaths[] = {
        TEXT("/SEP/Materials/MI_SEP_Ocean.MI_SEP_Ocean"),
        TEXT("/SEP/Content/Materials/MI_SEP_Ocean.MI_SEP_Ocean"),
        TEXT("/SEP/Content/SEP/Materials/MI_SEP_Ocean.MI_SEP_Ocean"),
        TEXT("/Game/SEP/Materials/MI_SEP_Ocean.MI_SEP_Ocean"),
    };
    UMaterialInterface* OceanMat = nullptr;
    for (const TCHAR* P : OceanMatPaths)
    {
        OceanMat = LoadObject<UMaterialInterface>(nullptr, P);
        if (OceanMat && IsValid(OceanMat))
        {
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanMat] loaded via %s"), P);
            break;
        }
    }
    if (!OceanMat || !IsValid(OceanMat))
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanMat] procedural ocean material NOT FOUND (all paths) -> keep SEP blue"));
        return false;
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanMat] loaded %s"), *OceanMat->GetName());

    int32 Swapped = 0;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* A = *It;
        if (!A || !IsValid(A)) continue;
        TInlineComponentArray<UActorComponent*> Comps;
        A->GetComponents(Comps);
        for (UActorComponent* C : Comps)
        {
            UMeshComponent* Mesh = Cast<UMeshComponent>(C);
            if (!Mesh || !IsValid(Mesh)) continue;
            const int32 NumMat = Mesh->GetNumMaterials();
            bool bIsOcean = false;
            for (int32 i = 0; i < NumMat; ++i)
            {
                UMaterialInterface* Cur = Mesh->GetMaterial(i);
                if (Cur && Cur->GetName().Contains(TEXT("MI_SEP_Ocean"))) { bIsOcean = true; break; }
            }
            if (!bIsOcean) continue;
            for (int32 i = 0; i < NumMat; ++i) Mesh->SetMaterial(i, OceanMat);
            Swapped++;
            const FVector Loc = A->GetActorLocation();
            const FVector Scale = A->GetActorScale3D();
            const UStaticMesh* SM = Cast<UStaticMeshComponent>(Mesh) ? Cast<UStaticMeshComponent>(Mesh)->GetStaticMesh() : nullptr;
            UE_LOG(LogSEPVisual, Warning,
                TEXT("[SEPOceanMat] swapped '%s' mesh '%s' staticmesh='%s' loc=(%.0f,%.0f,%.0f) scale=(%.0f,%.0f,%.0f)"),
                *A->GetName(), *Mesh->GetName(), SM ? *SM->GetName() : TEXT("none"),
                Loc.X, Loc.Y, Loc.Z, Scale.X, Scale.Y, Scale.Z);
        }
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanMat] procedural ocean applied to %d mesh(es)"), Swapped);
    return Swapped > 0;
}

static bool SEPSpawnOceanRipples(UWorld* World)
{
    if (!World)
    {
        return false;
    }
    // 幂等
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* A = *It;
        if (A && IsValid(A) && A->GetName().Contains(TEXT("SEPOceanRipple")))
        {
            return true;
        }
    }

    UMaterialInterface* RippleMat = LoadObject<UMaterialInterface>(
        nullptr, TEXT("/SEP/Materials/MI_SEP_Caustics.MI_SEP_Caustics"));
    UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
    if (!RippleMat || !Plane)
    {
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] ripple layer asset missing: mat=%d plane=%d"),
            RippleMat ? 1 : 0, Plane ? 1 : 0);
        return false;
    }

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    Params.Name = FName(TEXT("SEPOceanRippleLayer"));
    // 海面 Z=100000（SeaSurfaceUU），波纹层 +20cm 避免 z-fighting
    AStaticMeshActor* Ripple = World->SpawnActor<AStaticMeshActor>(
        AStaticMeshActor::StaticClass(),
        FTransform(FRotator::ZeroRotator, FVector(0.f, 0.f, 100020.f)),
        Params);
    if (!Ripple || !IsValid(Ripple))
    {
        return false;
    }
    UStaticMeshComponent* RC = Ripple->GetStaticMeshComponent();
    if (!RC)
    {
        return false;
    }
    RC->SetStaticMesh(Plane);
    // 海面是 2km 半 extent（WaterHalfExtentUU），平面放大到 4km 边长覆盖
    Ripple->SetActorScale3D(FVector(40000.f, 40000.f, 1.f));
    RC->SetMaterial(0, RippleMat);
    RC->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Ripple->SetActorEnableCollision(false);
    RC->SetCastShadow(false);
    RC->bAffectDistanceFieldLighting = false;
    RC->TranslucencySortPriority = 10;  // 高于海面本体(0)，低于其它特效
    RC->MarkRenderStateDirty();

    UE_LOG(LogSEPVisual, Warning,
        TEXT("[SEPVisual] ocean ripple layer spawned (MI_SEP_Caustics @ z=100020)"));
    return true;
}

static bool SEPUpgradeOceanMaterial(UWorld* World)
{
    if (!World)
    {
        return false;
    }

    UMaterialInterface* VanillaMat = nullptr;
    for (const TCHAR* MatPath : GVanillaOceanMatCandidates)
    {
        VanillaMat = LoadObject<UMaterialInterface>(nullptr, MatPath);
        if (VanillaMat)
        {
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] ocean material candidate: %s"), MatPath);
            break;
        }
    }
    if (!VanillaMat)
    {
        UE_LOG(LogSEPVisual, Warning,
            TEXT("[SEPVisual] vanilla OceanWater_Inst not loadable -> keep SEP material"));
        return false;
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] vanilla ocean material loaded: %s"),
        *VanillaMat->GetName());

    // 找 SEP 海面 actor：★★2026-11-24 实测修正——SEP 海面 actor 只有 actor LABEL
    // ，**没有 tag**，GetName() 是
    // StaticMeshActor_C_xxx 也不含 Ocean ⇒ 之前 tag + 名字两路全落空，换了 0 个。
    // 正解：遍历世界里所有带 MeshComponent 的 actor，按**当前材质名**识别
    // （海面材质 = MI_SEP_Ocean；下表面 = MI_SEP_Ocean_Under），命中即换。
    int32 Swapped = 0;
    int32 CandidateMeshes = 0;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* A = *It;
        if (!A || !IsValid(A))
        {
            continue;
        }
        TInlineComponentArray<UActorComponent*> Comps;
        A->GetComponents(Comps);
        for (UActorComponent* C : Comps)
        {
            UMeshComponent* Mesh = Cast<UMeshComponent>(C);
            if (!Mesh || !IsValid(Mesh))
            {
                continue;
            }
            const int32 NumMat = Mesh->GetNumMaterials();
            bool bIsOcean = false;
            for (int32 i = 0; i < NumMat; ++i)
            {
                UMaterialInterface* Cur = Mesh->GetMaterial(i);
                if (!Cur)
                {
                    continue;
                }
                const FString MatName = Cur->GetName();
                if (MatName.Contains(TEXT("MI_SEP_Ocean")))
                {
                    bIsOcean = true;
                    break;
                }
            }
            if (!bIsOcean)
            {
                continue;
            }
            ++CandidateMeshes;
            for (int32 i = 0; i < NumMat; ++i)
            {
                Mesh->SetMaterial(i, VanillaMat);
                ++Swapped;
            }
            UE_LOG(LogSEPVisual, Warning,
                TEXT("[SEPVisual] ocean actor '%s' mesh '%s' -> vanilla water"),
                *A->GetName(), *Mesh->GetName());
        }
    }
    UE_LOG(LogSEPVisual, Warning,
        TEXT("[SEPVisual] ocean material swapped on %d slot(s) across %d mesh(es)"),
        Swapped, CandidateMeshes);
    return Swapped > 0;
}

/**
 * 诊断：dump 世界里已有 VolumetricCloud actor 的完整配置（一手，照抄原版用）。
 * 主菜单 Map_Menu_1_02 / 原版图里有正常渲染的云 ⇒ 进那些图能看到它的真实参数。
 * SEP 图里是我们自己 spawn 的云，也能 dump 出来对比。
 */
void SEPProbeVanillaCloud(UWorld* World)
{
    if (!World)
    {
        return;
    }
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* A = *It;
        if (!A || !IsValid(A) || !A->GetClass())
        {
            continue;
        }
        if (!A->GetClass()->GetName().Contains(TEXT("VolumetricCloud")))
        {
            continue;
        }
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloudProbe] actor=%s loc=%s"),
            *A->GetClass()->GetName(), *A->GetActorLocation().ToCompactString());
        TInlineComponentArray<UActorComponent*> Comps;
        A->GetComponents(Comps);
        for (UActorComponent* C : Comps)
        {
            if (!C || !IsValid(C) || !C->GetClass())
            {
                continue;
            }
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloudProbe]   comp=%s"), *C->GetClass()->GetName());
            // dump 所有 float 属性（层高/半径/追踪距离）
            for (TFieldIterator<FFloatProperty> P(C->GetClass()); P; ++P)
            {
                UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloudProbe]     float %s = %.3f"),
                    *P->GetName(), P->GetPropertyValue_InContainer(C));
            }
            // dump 关键 bool
            for (TFieldIterator<FBoolProperty> P(C->GetClass()); P; ++P)
            {
                UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloudProbe]     bool %s = %d"),
                    *P->GetName(), P->GetPropertyValue_InContainer(C) ? 1 : 0);
            }
            // Material 软引用
            if (FSoftObjectProperty* MP = FindFProperty<FSoftObjectProperty>(C->GetClass(), TEXT("Material")))
            {
                const FSoftObjectPtr P = MP->GetPropertyValue_InContainer(C);
                UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloudProbe]     Material = %s"),
                    *P.ToSoftObjectPath().ToString());
            }
        }
    }
}

// ★★11-27 09:58 纯黑虚空：关掉大气/雾/云，让平台外背景变黑（天光/太阳保留照亮平台）。
static void SEPMakeVoidBlack(UWorld* World)
{
    if (!World) return;
    // 关体积云 cvar
    if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VolumetricCloud")))
    {
        CVar->Set(0, ECVF_SetByCode);
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVoid] r.VolumetricCloud -> 0"));
    }
    TArray<AActor*> Actors;
    UGameplayStatics::GetAllActorsOfClass(World, AActor::StaticClass(), Actors);
    int32 N = 0;
    for (AActor* A : Actors)
    {
        if (!A || !IsValid(A)) continue;
        const FString Cn = A->GetClass()->GetName();
        // 大气/雾/云/后处理 全部隐藏（不 Destroy，避免依赖崩）
        if (Cn.Contains(TEXT("SkyAtmosphere")) || Cn.Contains(TEXT("ExponentialHeightFog")) ||
            Cn.Contains(TEXT("VolumetricCloud")) || Cn.Contains(TEXT("PostProcessVolume")) ||
            Cn.Contains(TEXT("SkySphere")) || Cn.Contains(TEXT("BP_Sky")))
        {
            A->SetActorHiddenInGame(true);
            ++N;
            UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVoid] HID '%s' class=%s"), *A->GetName(), *Cn);
        }
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVoid] BLACK VOID: hid %d atmosphere/fog/cloud actors"), N);
}

// ★★11-27 10:15 肥鱼方案①：SkyAtmosphere 下半球是拿 GroundAlbedo 当星球表面画的。
//   拉到纯黑 → 下半球沉下去变黑虚空；上半球天空不受影响；地平线自然分界、不加任何几何。
//   一手：SkyAtmosphereComponent.h:64 FColor GroundAlbedo，注释"Only taken into account when MultiScattering>0"。
static void SEPBlackenAtmosphereGround(UWorld* World)
{
    if (!World) return;
    TArray<AActor*> Actors;
    UGameplayStatics::GetAllActorsOfClass(World, AActor::StaticClass(), Actors);
    int32 N = 0;
    for (AActor* A : Actors)
    {
        if (!A || !IsValid(A)) continue;
        if (!A->GetClass()->GetName().Contains(TEXT("SkyAtmosphere"))) continue;
        // 纯反射找 SkyAtmosphereComponent 的 GroundAlbedo（不 include 头/不 Cast，避老 SDK ABI）
        TInlineComponentArray<USceneComponent*> Comps;
        A->GetComponents(Comps);
        for (USceneComponent* C : Comps)
        {
            if (!C || !C->GetClass()->GetName().Contains(TEXT("SkyAtmosphere"))) continue;
            // FStructProperty -> FColor，直接内存写 {0,0,0,255}
            // ★10:26 GroundAlbedo 只在 MultiScatteringFactor>0 时生效（头文件一手）——确保 >0
            if (FFloatProperty* FP = FindFProperty<FFloatProperty>(C->GetClass(), TEXT("MultiScatteringFactor")))
            {
                float* MS = FP->ContainerPtrToValuePtr<float>(C);
                if (MS)
                {
                    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPAtmo] MultiScatteringFactor %.3f -> 1.0"), *MS);
                    if (*MS <= 0.f) *MS = 1.0f;
                }
            }
            if (FStructProperty* SP = FindFProperty<FStructProperty>(C->GetClass(), TEXT("GroundAlbedo")))
            {
                FColor* Col = SP->ContainerPtrToValuePtr<FColor>(C);
                if (Col)
                {
                    UE_LOG(LogSEPVisual, Warning,
                        TEXT("[SEPAtmo] '%s' GroundAlbedo (%d,%d,%d) -> BLACK"),
                        *A->GetName(), Col->R, Col->G, Col->B);
                    *Col = FColor(0, 0, 0, 255);
                    ++N;
                }
            }
            break;
        }
    }
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPAtmo] blackened ground albedo on %d atmosphere(s)"), N);
}

void SEPApplyVanillaVisuals(UWorld* World)
{
    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPVisual] begin (SEP map detected)"));
    // ★★★11-30 07:50 —— 把云放回来。
    //   上一轮摘云的前提「体积云 = 橙天元凶」已被推翻：真凶是 `RayleighScatteringScale`
    //   被当倍率写成 1.0（= 30 倍地球大气，见 SEPEnvironment.cpp 的说明）。大气回到 1 倍后，
    //   云不会再被超厚大气淹没，因此恢复云。
    //   做法与原逻辑的区别：**不再销毁**地图里 cook 好的那朵云
    //   （原版 MI_Vol_Clouds_02 + LayerBottomAltitude 5km / LayerHeight 10km，参数是原版调好的），
    //   只把它的 actor 位置抬到 SEP 海面基准之上——本图整体抬高 1000m（海平面 Z=100000），
    //   云留在 Z=0 就等于沉在海面以下 1km，永远看不见（这也是当初要补 spawn 第二朵的原因）。
    {
        int32 Kept = 0;
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            AActor* A = *It;
            if (!A || !IsValid(A) || !A->GetClass())
            {
                continue;
            }
            if (!A->GetClass()->GetName().Contains(TEXT("VolumetricCloud")))
            {
                continue;
            }
            const FVector Loc = A->GetActorLocation();
            if (Loc.Z < 102000.0)
            {
                A->SetActorLocation(FVector(Loc.X, Loc.Y, 102000.0));
                UE_LOG(LogSEPVisual, Warning,
                    TEXT("[SEPCloud] '%s' raised Z %.0f -> 102000 (SEP sea level is 100000)"),
                    *A->GetName(), Loc.Z);
            }
            A->SetActorHiddenInGame(false);
            UE_LOG(LogSEPVisual, Warning,
                TEXT("[SEPCloud] keeping '%s' (vanilla cloud material): %s"),
                *A->GetName(), *A->GetActorLocation().ToCompactString());
            ++Kept;
        }
        UE_LOG(LogSEPVisual, Warning, TEXT("[SEPCloud] volumetric clouds kept: %d"), Kept);
    }
    // 地图里没有云时补一朵（幂等：已有云会直接返回，不会叠第二层）。
    static constexpr bool bEnableVolumetricCloudSpawn = true;
    // ★先备好云的三个必要条件（cvar / 体积雾 / 平行光），再 spawn 云组件
    SEPEnsureCloudEnvironment(World);
    // ★初始化云 MPC 驱动（MPC_Weather 参数，替代崩溃的天气 actor 方案）
    SEPInitCloudMPC(World);
    bool bCloud = false;
    if (bEnableVolumetricCloudSpawn)
    {
        bCloud = SEPSpawnVolumetricCloud(World);
    }
    // ★2026-11-24 天气 actor 方案已废：spawn BP_Weather_Default 后其 AFGWeatherReaction::BeginPlay
    // 崩在 FGWeatherReaction.cpp:88（空指针+0x2f8）——它依赖关卡里的其它 actor，运行时 spawn 缺依赖必崩。
    // 改用直接驱动 MPC_Weather 标量参数（见 SEPDriveCloudMPC）。
    static constexpr bool bEnableWeatherActor = false;
    bool bWeather = false;
    if (bEnableWeatherActor)
    {
        bWeather = SEPSpawnWeatherActor(World);
    }
    // ★2026-11-24 云板已撤：，不是一整片大平面。
    // 函数体保留备查，默认不调用。
    static constexpr bool bEnableCloudPlane = false;
    bool bCloudPlane = false;
    if (bEnableCloudPlane)
    {
        bCloudPlane = SEPSpawnCloudPlane(World);
    }
    // ★2026-11-24 按肥鱼指导重试原版海面：单换材质全黑的真因是①材质路径写错
    //   （真实 /World/Environment/Ocean/OceanWater_Inst）②没有反射捕获⇒采样不到环境。
    //   这次先 spawn 反射球，再换原版 MI。失败仍可回退（函数内加载失败只打日志）。
    // ★2026-11-24 （近看正常），只是覆盖20km不够⇒空白太多。
    //   方向正确，扩大到20×20=400块(40km)重开。
    bool bTiledOcean = false;
    // ★11-29 05:05 ⇒重开分块波纹海面(11-24验证过近看正常)。
    static constexpr bool bEnableTiledOcean = true;
    if (bEnableTiledOcean)
    {
        UMaterialInterface* OceanMat = nullptr;
        // ★2026-11-24 首要：自建灰黑波纹材质（SEP_OceanMat-Windows.pak，
        //   WorldPosition双层Sine ⇒ 跨块连续波纹，飞起来无接缝）。
        const TCHAR* TiledMatPaths[] = {
            TEXT("/SEP/Materials/MI_SEP_Ocean.MI_SEP_Ocean"),
            TEXT("/Game/SEP/Materials/MI_SEP_Ocean.MI_SEP_Ocean"),
        };
        for (const TCHAR* Path : TiledMatPaths)
        {
            OceanMat = LoadObject<UMaterialInterface>(nullptr, Path);
            if (OceanMat && IsValid(OceanMat))
            {
                UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanTile] gray ripple material loaded: %s"), Path);
                break;
            }
        }
        // 回退：原版MI（若自建pak没装）
        if (!OceanMat)
        {
            for (const TCHAR* Path : GVanillaOceanMatCandidates)
            {
                OceanMat = LoadObject<UMaterialInterface>(nullptr, Path);
                if (OceanMat && IsValid(OceanMat))
                {
                    UE_LOG(LogSEPVisual, Warning, TEXT("[SEPOceanTile] fallback vanilla material: %s"), Path);
                    break;
                }
            }
        }
        if (OceanMat)
        {
            bTiledOcean = SEPSpawnTiledOcean(World, OceanMat);
        }
    }
    // ★2026-11-24 修白海：降雾密度（0.005→0.0006），海面不再被亮雾洗白
    static constexpr bool bEnableFogFix = true;
    bool bFogFixed = false;
    if (bEnableFogFix)
    {
        bFogFixed = SEPReduceFog(World);
    }
    // ★2026-11-24 修⑦⑧：隐藏编译失败的caustics平面（二维码海床+大灰丘）
    static constexpr bool bEnableCausticsHide = true;
    bool bCausticsHidden = false;
    if (bEnableCausticsHide)
    {
        bCausticsHidden = SEPHideBadCaustics(World);
    }
    // ★★11-27 11:43 海床已在地图源干净生成（VOID_MODE step1），运行时删除逻辑全关：
    //   SEPClearForSeabed 会把刚生成的 260 岩石+海床平面+solid 全删（日志实锤删了262个）。
    // SEPClearForSeabed(World);
    // ★caustics 隐藏也关（海床阶段不需要，且它编译失败）
    // bCausticsHidden = SEPHideBadCaustics(World);
    // ★★11-27 07:08 推倒重来第一步：海床先长出来。
    //   gen_sea_map 散布了 260 块原版 SM_SeaRock 不规则海床（山丘洼地、水下203m、原版不透明材质）。
    //   之前 SEPRemoveSeaRocks 把它们全删了 → 海床空 → 深度喂不进去。现在停止删，保留海床。
    // SEPRemoveSeaRocks(World);
    // 原大平面替换/反射球暂时关闭（分块方案替代）
    static constexpr bool bEnableVanillaOceanSwap = false;
    bool bOcean = false;
    static constexpr bool bEnableOceanReflection = false;
    bool bOceanRefl = false;
    // ★2026-11-24 海面波纹层已撤：MI_SEP_Caustics 是给**海底**的（暗部透明+亮带），
    //   铺到海面上叠蓝天=灰黑迷彩花纹，不是波光。回退干净蓝海。
    //   函数体保留备查，默认不调用。正确波纹需改海面材质本身+重cook，另行处理。
    static constexpr bool bEnableOceanRipple = false;
    bool bRipple = false;
    if (bEnableOceanRipple)
    {
        bRipple = SEPSpawnOceanRipples(World);
    }
    // ★2026-11-24 独立cook方案（发布级）：加载 SEP_OceanMat-Windows.pak 里的深墨蓝波纹材质换海面。
    //   pak 不存在/加载失败会静默回退原 SEP 蓝海，绝不崩。
    // ★2026-11-24 关闭：改用原版MI+反射球方案（肥鱼指导）。自建材质pak保留备查。
    // ★2026-11-24 OPAQUE深蓝近墨黑材质，给原海面换材质（不隐藏/不分块）
    // ★★11-27 07:08 推倒重来：自建海面材质也关掉，水面回地图原始状态，第一步只看海床
    static constexpr bool bEnableProceduralOceanMat = false;
    bool bProcOceanMat = false;
    if (bEnableProceduralOceanMat)
    {
        bProcOceanMat = SEPApplyProceduralOceanMaterial(World);
    }
    // ★★11-27 07:08 推倒重来：水面那套全关，第一步只做海床（先让 260 块原版海床岩石长出来）
    // ★★11-27 15:13 实测 SeaRock 真实高度（不靠算）
    SEPDumpSeaRockHeight(World);
    // SEPDumpWaterNearby(World);
    // bool bVanillaMI = SEPApplyVanillaMI(World);
    // ★★11-27 07:00 禁用纯黑床：它 z=80000 跟真海床/沙漠基底重合 → z-fighting 一直闪。
    //   改用真海床 MI_SeaRock（上面 SHOWN）当深度源，它本就该盖住沙漠、不打架。
    // ★★11-27 11:43 海床阶段：虚空黑球壳关掉（会盖住海床），大气拉黑也关（无效且干扰）
    // bool bDepthBed = SEPSpawnDepthBedProbe(World);
    // dump 我们 spawn 的云参数，与主菜单原版云对比
    SEPProbeVanillaCloud(World);
    UE_LOG(LogSEPVisual, Warning,
        TEXT("[SEPVisual] done: cloud=%d weather=%d cloudPlane=%d oceanMaterial=%d ripple=%d oceanRefl=%d tiledOcean=%d"),
        bCloud ? 1 : 0, bWeather ? 1 : 0, bCloudPlane ? 1 : 0, bOcean ? 1 : 0, bRipple ? 1 : 0, bOceanRefl ? 1 : 0, bTiledOcean ? 1 : 0);
}
