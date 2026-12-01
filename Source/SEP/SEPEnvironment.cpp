#include "SEPEnvironment.h"
#include "SEPAltitudeWidget.h"             // USEPSepAltitudeWidget（实时高度显示）
#include "Kismet/GameplayStatics.h"
#include "Engine/Engine.h"                 // GEngine::AddOnScreenDebugMessage（实时高度显示）
#include "Engine/World.h"
#include "Engine/GameViewportClient.h"   // UGameViewportClient / EngineShowFlags::SetAtmosphere
#include "TimerManager.h"
#include "GameFramework/Pawn.h"
#include "Camera/PlayerCameraManager.h"   // ★11-25 22:35 天体/FX 锚点改用相机位置（肥鱼口径）
#include "Camera/CameraComponent.h"      // ★11-29 06:35 水下相机色（玩家相机组件 PostProcessSettings）
#include "FGSharedPostProcessSettings.h" // ★11-29 06:35 原版水下后处理预设（mPostProcessSettings）
#include "HAL/ConsoleManager.h"   // IConsoleManager / IConsoleVariable
#include "Misc/ConfigCacheIni.h"  // ★11-30 GConfig / GEngineIni（诊断 unversioned 开关）
#include "CoreGlobals.h"           // ★11-30 GEngineIni（在 Core/Public 根目录，不是 Misc/）
#include "HAL/IConsoleManager.h"  // ★11-25 18:44 FAutoConsoleCommand（SEP.TimeScale 加速时间指令）
#include "Math/RandomStream.h"    // ★11-25 22:45 FRandomStream（动态星空每夜重排）
#include "HAL/PlatformTime.h"     // ★11-25 22:45 FPlatformTime::Cycles（SEP.StarShuffle 随机盐）
#include "Templates/TypeHash.h"   // ★11-25 22:45 GetTypeHash / HashCombine（存档种子）
#include "EngineUtils.h"          // TActorIterator（⚠520140 ABI 下不走接口遍历，改 GetAllActorsOfClass）
#include "Engine/PostProcessVolume.h"  // APostProcessVolume / FPostProcessSettings
#include "Engine/DirectionalLight.h"
#include "Components/DirectionalLightComponent.h"
#include "Engine/SkyLight.h"
#include "Components/SkyLightComponent.h"
#include "Engine/ExponentialHeightFog.h"            // ★11-25 21:15 雾按天气驱动（晴天近乎无雾）
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SkyAtmosphereComponent.h"      // ★11-29 16:40 ASkyAtmosphere/USkyAtmosphereComponent（地平线白带）
#include "Engine/PlanarReflection.h"                // ★11-30 16:1x APlanarReflection（海面镜面倒影，引擎类非 AFG*）
#include "Components/PlanarReflectionComponent.h"   // UPlanarReflectionComponent（Scale/ScreenPercentage/Distortion）
#include "Components/BoxComponent.h"      // UBoxComponent -- runtime vehicle air walls
#include "GameFramework/Actor.h"          // AActor::StaticClass (air wall holder)
#include "FGHealthComponent.h"            // UFGHealthComponent -- verified damage fallback
#include "GameFramework/Character.h"      // ACharacter::bPressedJump (underwater ascent)
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PhysicsVolume.h"   // APhysicsVolume -- real water body (swimming)
#include "Materials/MaterialInterface.h"  // UMaterialInterface -- vanilla outline post process
#include "Materials/Material.h"           // ★11-25 22:42 反射读 UMaterial::BlendMode（星点必须 Opaque）
#include "Materials/MaterialInstanceDynamic.h"  // 月壳 MID 压暗
#include "FGWaterVolume.h"                // AFGWaterVolume -- water pump needs the real class
#include "Hologram/FGHologram.h"          // AFGHologram -- 全息图生成检测（水面盒动态开关）
#include "Hologram/FGWaterPumpHologram.h" // AFGWaterPumpHologram -- 抽水站全息图
#include "UObject/UnrealType.h"            // FBoolProperty（反射写 mCanPlaceExtractor）/ FStrProperty（存档session）/ FArrayProperty（草叶禁燃）
#include "Buildables/FGBuildableGeneratorFuel.h"  // 草叶禁燃：反射清 mDefaultFuelClasses/mAvailableFuelClasses
#include "FGGameState.h"                   // ★11-25 19:40 AFGGameState::mReplicatedSessionName（存档标识，反射读）
#include "SEPGC.h"                         // ★共享注册表：谁加载谁上报常驻 MPC（模块统一 AddToRoot）

#include "FGTimeSubsystem.h"               // AFGTimeOfDaySubsystem -- 昼夜时间源（一手 API）
#include "Materials/MaterialParameterCollection.h" // MPC_Weather -- 四季天气参数
#include "Materials/MaterialParameterCollectionInstance.h" // GetParameterCollectionInstance 诊断（完整定义，World.h 只有前向声明）
#include "Kismet/KismetMaterialLibrary.h"  // SetScalarParameterValue（四季天气）
#include "Engine/StaticMeshActor.h"        // 月亮本体/星空球
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"  // ★11-25 星空点阵（ISM，替代整球材质）
#include "Engine/StaticMesh.h"
#include "Misc/FileHelper.h"              // 昼夜/四季/天气状态存档续接
#include "HAL/PlatformFileManager.h"
#include "Particles/ParticleSystem.h"          // ★天气粒子：雨/雪 Cascade 资产
#include "Particles/ParticleSystemComponent.h"
#include "AssetRegistry/AssetRegistryModule.h" // 按名字搜粒子资产（不猜路径）
#include "AssetRegistry/AssetData.h"
#include "Containers/Ticker.h"             // ★11-26 06:30 天气粒子改每帧驱动（主 Update 是 0.1s 定时器）
#include "Buildables/FGBuildable.h"        // ★11-26 23:35 雪线：扫全图建造物取最高顶

DEFINE_LOG_CATEGORY(LogSEPEnv);

// ★2026-11-23 视觉升级：运行时补原版体积云 + 海面换原版水面材质（不碰 .h，自由函数）。
// 定义见 SEPVisualUpgrade.cpp。失败只打日志、安全回退。
void SEPApplyVanillaVisuals(UWorld* World);
// ★2026-11-24 诊断：dump 世界里已有 VolumetricCloud actor 的完整参数（主菜单有原版云）。
void SEPProbeVanillaCloud(UWorld* World);
// ★2026-11-24 云动画：每 0.1s 驱动 MPC_Weather 的时间参数（替代崩溃的天气 actor）。
void SEPDriveCloudMPC(UWorld* World);
void SEPSetCloudIntensity(float Intensity);   // ★统一天气系统云量入口（只写 MID WeatherCloudIntensity）
// ★11-25 21:55 天空天体诊断（定义在文件末尾附近，供 Cycle 初始化时调用一次）
static void SEPDiagCelestial(UWorld* World);

namespace
{
/**
 * ★11-30 13:03 水下后处理可调参数（提前到 namespace 开头，因为控制台命令 SEP.Water
 * 在 5000 行附近注册，必须能看见这些变量）。
 *
 * 默认值已全部对齐原版（Gain 1.0 / Bloom 1.0）：
 *   原版 r.Fog 0 的实测截图证明水下本来就是**暗青绿、看不见底**，颜色由
 *   BP_WaterPostProcess_Lake 的后处理材质给，不需要我们提亮，也不需要满雾。
 *   之前"水下太黑→ColorGain×3"把暗部拉成奶白，方向错了。
 *
 *   GSEPUnderwaterColorGain  —— ColorGain 倍数，1.0 = 原版；最多 2.5（再高必白剪裁）
 *   GSEPUnderwaterBloomScale —— Bloom 缩放，1.0 = 原版
 *   GSEPWaterPPTuningDirty   —— 改完置位，下次应用/进水时从 Raw 重建 settings
 */
static float GSEPUnderwaterColorGain = 1.0f;
static float GSEPUnderwaterBloomScale = 1.0f;
static bool  GSEPWaterPPTuningDirty = false;

    /**
 * Apply continuous environment damage through the vanilla damage pipeline.
 *
 * Path 1 (preferred): UGameplayStatics::ApplyDamage -> AActor::TakeDamage ->
 * AFGCharacterPlayer::ShouldTakeDamage -> UFGHealthComponent, which is what
 * vanilla itself does. This is also what drives the built-in "danger" visual
 * feedback: the health component broadcasts OnHealthChanged / OnTakeAnyDamage
 * and the character raises mDesiredDamageIndicator, which feeds
 * UWidget_TakeDamageIndicator (Interface/UI/InGame/Player/Widget_TakeDamageIndicator)
 * -- i.e. the red screen-edge pulse the player sees when hurt. We do NOT
 * re-implement any of that; it comes for free as long as damage enters the
 * vanilla pipeline.
 *
 * Path 2 (fallback only): if the health value did not change at all, the
 * character refused the damage (e.g. a ShouldTakeDamage guard). Then call
 * the health component's own TakeDamage -- the very callback vanilla binds
 * to OnTakeAnyDamage -- so the bleed-out still happens instead of silently
 * doing nothing.
 */
    void ApplyEnvDamage(APawn* Pawn, float Amount)
    {
        if (!Pawn || Amount <= 0.f)
        {
            return;
        }

        UFGHealthComponent* Health = Pawn->FindComponentByClass<UFGHealthComponent>();
        const float Before = Health ? Health->GetCurrentHealth() : -1.f;

        UGameplayStatics::ApplyDamage(Pawn, Amount, nullptr, nullptr, nullptr);

        if (Health && FMath::IsNearlyEqual(Health->GetCurrentHealth(), Before))
        {
            Health->TakeDamage(Pawn, Amount, nullptr, nullptr, nullptr);
        }
    }

    // ====================================================================== //
    // ★2026-11-24 SEP 环境周期系统（昼夜 + 四季），全文件级 static，不改 .h
    //   时间源 = 原版 AFGTimeOfDaySubsystem::GetTimeOfDayHours()（0-24 游戏小时）；
    //   四季 = 每 SEASON_DAYS 个游戏日循环 春→夏→秋→冬，也可控制台强制切换。
    //   全部驱动 Movable 太阳/天光 + MPC_Weather，安全失败只打日志。
    // ====================================================================== //
    namespace Cycle
    {
        static UMaterialParameterCollection* WeatherMPC = nullptr;
        // ★2026-11-24 21:09 换图铁证：13:08:49 加载 MPC → 13:08:50 LoadMap(/SEP/Maps/SeaLevel)
        //   → 13:09:45 新世界 Tick 里 Collection.IsValid() 崩。static 裸指针跨世界存活，
        //   旧世界的 MPC 对象在新世界失效。必须记录 InitWorld，换世界时重新加载。
        static TWeakObjectPtr<UWorld> CycleMPCInitWorld;
        // ★2026-11-24 21:49 肥鱼指导骨架：SEP 自己的 MPC（/Game/SEP/Collections/SEP_CycleMPC），
        //   时间/昼夜/季节/月相/天气全走这一个口子，云海雾材质用 CollectionParameter 读。
        static UMaterialParameterCollection* CycleMPC = nullptr;
        // ★只报一次：两个 MPC 都是 mod 生命周期常驻资产，上报给 SEPGC 统一 AddToRoot。
        static bool bReportedToGC = false;

        // ★2026-11-25 02:51 回滚 FGCObject guard：文件级 static 实例在 DLL 加载(DllMain)时构造，
        //   早于 UObject 系统初始化 ⇒ GetLastError=1114 DLL_INIT_FAILED ⇒ SEP dll 加载失败连锁崩。
        //   正解须模块级 new（StartupModule）/delete（ShutdownModule），待下一步实施。
        static TArray<FCollectionScalarParameter> WeatherDefaults;
        static bool bInited = false;
        static int32 ForcedSeason = -1;      // -1=自动循环，0春1夏2秋3冬
        static int32 LastSeason = -1;
        // ★2026-11-25 05:57 ：Satisfactory 原版一天=60分钟（wiki 一手：45分昼+15分夜）。
        //   昼夜一轮 3600s（60分钟，原版）；天气一昼夜一轮（3600s）。
        //   ★17:58 ：WEATHER_SEC 60→3600。
        //   ★18:38 ：
        //   季节 3600→21600s（6小时/季，四季一圈=24小时=现实一天）。
        //   一季内经历 6 轮昼夜 + 6 次天气轮换，不再一天换一季。
        // ★★11-30 14:40 ⇒ 根因是**日长太短**，不是光照不够：
        //   实测 14:21 进图（clock aligned 14:21）→ 14:36 已是 h=20.7，**15 分钟走完 6.3 游戏小时**。
        //   1 游戏日=3600s ⇒ 1 真实分钟 = 0.4 游戏小时，玩 1 小时过一整天，玩家永远在赶天黑。
        //   ⇒ **1 游戏日必须 = 6 小时 = 21600s**。
        static constexpr float DAY_CYCLE_SEC = 21600.f;  // 昼夜一轮 = 6 小时（4 倍速，现实1天=游戏4天）
        // ★★11-30 14:40 日长 3600→21600（6 倍），**季节秒数必须同比放大**，否则
        //   季节索引会按新日长提前 6 倍翻页，与天文黄经脱钩。
        //   一手自洽校验（改完必对）：
        //     · 天文驱动 SEP_REAL_DAYS_PER_GAME_DAY=0.25 ⇒ 现实 1 年 = 1461 游戏日
        //     · 朔望月 118.12 游戏日 ⇒ 1461/118.12 = **12.37 个月/年** = 现实 365.24/29.53 ✓
        //     · 一季 = 1461/4 = 365.24 游戏日 = 365.24 × 21600 = **7889184 秒**（91.3 天现实）
        //   ⇒ 四季一圈 1461 游戏日 = 现实 365 天
        static constexpr float SEASON_SEC = 7889184.f;   // 一季 = 365.24 游戏日（一年 1461 游戏日）
        static constexpr float WEATHER_SEC = 3600.f;     // 一昼夜一轮天气（不再60秒重掷）
        // ★11-28 09:31 真实天文：观测纬度(度,北正)与黄赤交角。SEP.Latitude 可现场调。
        // ★11-28 12:48 )。
        //   纬度单独常量传入：高度角=90-|纬度-赤纬|，正午高度/昼夜长短自动对。
        //   SEP.Latitude 可现场调(赤道0=正午66.5~90°/全年昼长12h/四季不明显；20~30°四季明显)。
        static float ObserverLatitude = 40.f;           // 默认北纬40°(不动)
        // ★11-28 12:51 现实海洋坐标=黄海 40°N 123°E(大连外海)。
        //   经度15°=1小时,进时角 H=(Hours-12)×15+经度 ⇒ 日出日落钟点按东八区体感。
        static float ObserverLongitude = 123.f;   // 东经123°(黄海)
        // ★11-28 12:55 时区：游戏时钟 Hours 是东八区北京时间(标准经线120°E)。
        //   真太阳时 = 钟表时 + (经度-标准经线)/15 ⇒ 123°E 只比北京时间早12分钟。
        //   ★时角必须用 (经度-120) 不是经度本身，否则日出被推到夜里(实测h=0点太阳-71°)。
        static constexpr float StandardMeridian = 120.f;   // 东八区中央经线
        // ★11-28 13:07 肥鱼：朔望月天数提成常量，保持1:1(30分钟一轮是日太短的连带结果,不改)。
        //   以后要调月相周期只改这一处，太阳/月亮/星食三处自动同步。
        // ★★11-30 08:36 4:1 口径：朔望月 29.5306 现实天 = 游戏内 118.12 天。
        //   ★月亮黄经现在由 Meeus 算法直接给出（含中心差/出差/二均差），本常量仅作文档与诊断参考，
        //     不再参与位置解算——位置周期由 SEP_REAL_DAYS_PER_GAME_DAY 统一驱动。
        static constexpr float LunationDays = 118.12f;
        // ★★11-30 08:36 近点月 27.5546 现实天 = 游戏内 110.22 天（同上，仅文档用；
        //   视直径已改用真实地月距离公式，不再靠相位截断）。
        static constexpr float AnomalisticDays = 110.22f;
        static constexpr float Obliquity = 23.44f;      // 黄赤交角
        static constexpr float LunarIncl = 5.14f;       // 白道倾角(月轨道对黄道)
        // ★★11-30 08:22 现实日期锚点。
        //   一手对照（40°N 123°E = 黄海，2026-11-30）：
        //     现实：日出 06:48 / 日落 16:24 / 昼长 9h36m
        //           （大连 06:52/16:32，本坐标偏东 1.4° 再早约 4 分钟）
        //     改动前游戏：日出 05:42 / 日落 17:45 / 昼长 12h03m
        //   根因**不是经纬度**（40/123 一直是对的），是**日期**：旧代码太阳黄经从
        //   "游戏第 0 天 = 春分"起算 ⇒ 永赤纬≈0（昼夜等长）；现实 11-30 赤纬 −22°。
        //   现在：黄经 = 现实日期黄经 + 本次会话内的游戏推进（进图即对齐现实季节）。
        static double SkyAnchorElapsed = -1.0;          // 本次进图的天文起点（换图重置）
        // 每帧天文解算结果(SEPUpdateCycle开头算一次,日月两处共用,保证一致)
        static float SunElev = 0.f, SunAziYaw = 0.f;    // 太阳高度角/UE方位yaw
        static float MoonElev = 0.f, MoonAziYaw = 0.f;  // 月亮高度角/UE方位yaw
        // ★★11-30 14:05 黄昏过渡窗口（度）：太阳从 0° 沉到 −NightRampDeg 的这段就是渐变段。
        //   北纬 40° ≈ 11.5°/游戏小时 ⇒ 默认 20° = 1.74 游戏小时。
        //   `SEP.Dusk <小时>` 现场改（内部换算成度），1.5h≈17°、2h≈23°。
        static float NightRampDeg = 20.f;
        // ★★11-30 08:27 太阳黄经（度，春分=0）。星空自转要用它实现恒星时（星座随季节移动）。
        static float SunLambdaDeg = 0.f;
        // ★★11-30 08:36 地方恒星时（度）与地月距离比（384400/r），
        //   前者给星空自转用，后者给月亮视直径用（近地点大 5.8%、远地点小 5.2%）。
        static float LocalSiderealDeg = 0.f;
        static float MoonDistRatio = 1.f;
        // ★11-28 13:17 肥鱼诊断：打印 H_moon - H_sun(满月应-180°/新月0)，验Phase减项是否吃到
        static float DebugHourAngleDiff = 0.f;
        static float DebugPhase = 0.f;
        static int32 LastWeather = -1;                   // 当前天气索引（-1=未初始化）
        // ★11-28 12:35 非晴天持续时间随机：天气改按"段"切换(不再是固定3600s槽)。
        static float WeatherSegmentStart = -1.f;         // 当前天气段起始Elapsed
        static float WeatherSegmentDur = 3600.f;         // 当前段时长(晴=一昼夜,非晴=随机2~10分)
        static int32 WeatherSegmentIdx = 0;              // 段序号(做种子,确定性)
        static bool WeatherSegmentWasDay = true;         // ★12:37 当前段归属(白天/夜晚),跨边界强制换段
        static int32 WeatherSegmentValue = 0;            // 当前段的天气索引(roll一次缓存,避免重复roll)
        static int32 WeatherForce = -1;                  // ★SEP.Weather 强制天气（-1=自动）
        // ★11-28 07:56 雨后彩虹：复用游戏本体 BP_Weather_Rainbow（雨停时spawn,短时后自毁）。
        static TWeakObjectPtr<AActor> RainbowActor;
        static bool RainbowWasRaining = false;
        static double RainbowHideAtSec = 0.0;

        // ★实时平滑：当前天气参数值（每 tick 向目标插值）+ 目标值
        struct FWeatherValues
        {
            float Cloud, Rain, Snow, Lightning, Wetness, Wind, Aurora;
        };
        static FWeatherValues CurWeather{0.3f, 0.f, -9.f, 0.f, 0.f, 0.3f, 0.f};   // 当前（平滑中）
        static FWeatherValues TgtWeather{0.3f, 0.f, -9.f, 0.f, 0.f, 0.3f, 0.f};   // 目标（每60s更新）
        static FLinearColor CurSunTint = FLinearColor::White;   // 当前太阳色（平滑中）
        static FLinearColor TgtSunTint = FLinearColor::White;   // 目标太阳色（季节）
        static constexpr float WEATHER_LERP_SPEED = 0.4f;  // ★11-28 09:58 放慢6倍(2.5→0.4):雨雪切换约9秒平滑过渡,不再瞬间
        static double LastDiagLog = 0.0;   // 诊断日志节流（每5秒一次）
        // 照抄 SEPEnvironment.h 的 VanillaSunIntensity / VanillaSkyLightIntensity
        // （r.LightUnits=0 无单位光照，必须用个位数强度）
        static constexpr float SunIntensityBase = 3.14159f;
        static constexpr float SkyIntensityBase = 1.0f;

        // 四季的天气参数（Snow/Rain/Cloudiness/Aurora）与光照色温
        struct FSeasonPreset
        {
            const TCHAR* Name;
            float Cloudiness;
            float Rain;
            float Snow;
            float Aurora;
            FLinearColor SunTint;    // 太阳色（正午）
            float SunIntensityScale;
        };
        // ★2026-11-24 太阳色温改为接近纯白：体积云颜色由太阳光决定，
        // 之前秋(1,.78,.52)/冬(.8,.88,1)等强色温把云染成粉色。现在只留极轻微季节感，
        // 云保持纯白。季节差异主要靠天气/云量/光照强度体现。
        static const FSeasonPreset Presets[4] = {
            { TEXT("Spring"), 0.45f, 0.15f, -9.f, 0.f, FLinearColor(1.00f, 1.00f, 1.00f), 1.0f }, // 春：纯白光
            { TEXT("Summer"), 0.35f, 0.00f, -9.f, 0.f, FLinearColor(1.00f, 1.00f, 0.98f), 1.15f },// 夏：近白微暖
            { TEXT("Autumn"), 0.55f, 0.35f, -9.f, 0.f, FLinearColor(1.00f, 0.98f, 0.95f), 0.9f }, // 秋：近白轻暖
            { TEXT("Winter"), 0.60f, 0.00f, 0.6f, 0.3f,FLinearColor(0.97f, 0.98f, 1.00f), 0.75f },// 冬：近白微冷
        };

        // ★随机天气预设：覆盖现实常见天气（写 MPC 的 Rain/Snow/Lightning/Cloudiness/Wetness/Wind）
        // 权重 Weight 用于随机抽样：晴天常见、极端天气罕见。
        struct FWeatherPreset
        {
            const TCHAR* Name;
            float Rain;           // MPC Rain 0=无 1=最大
            float Snow;           // MPC Snow（>-5 才可见雪；-9=无雪）
            float LightningAlpha; // 雷电强度
            float CloudinessAdd;  // 叠加在季节云量之上
            float Wetness;        // 地面湿润度
            float WindScale;      // 风速倍率（相对默认 0.3）
            int32 Weight;         // 随机权重（越大越常见）
        };
        static const FWeatherPreset WeatherPresets[17] = {
            /*0*/  { TEXT("Clear"),          0.00f, -9.f, 0.0f, -0.15f, 0.0f, 0.8f, 20 }, // 晴
            /*1*/  { TEXT("MostlyClear"),    0.00f, -9.f, 0.0f, -0.05f, 0.0f, 1.0f, 14 }, // 少云
            /*2*/  { TEXT("PartlyCloudy"),   0.00f, -9.f, 0.0f,  0.05f, 0.0f, 1.0f, 14 }, // 多云
            /*3*/  { TEXT("Overcast"),       0.00f, -9.f, 0.0f,  0.20f, 0.1f, 0.9f, 10 }, // 阴
            /*4*/  { TEXT("LightRain"),      0.20f, -9.f, 0.0f,  0.15f, 0.4f, 0.8f, 10 }, // 小雨
            /*5*/  { TEXT("MidRain"),        0.45f, -9.f, 0.0f,  0.18f, 0.7f, 1.0f, 8 },  // 中雨
            /*6*/  { TEXT("HeavyRain"),      0.70f, -9.f, 0.0f,  0.22f, 1.0f, 1.3f, 6 },  // 大雨
            /*7*/  { TEXT("Downpour"),       0.95f, -9.f, 0.0f,  0.25f, 1.0f, 1.5f, 3 },  // 暴雨
            // ★11-28 14:03 肥鱼：雷暴该是最猛档，雨量0.85<暴雨0.95反了⇒抬到1.0。
            /*8*/  { TEXT("Thunderstorm"),   1.00f, -9.f, 1.0f,  0.25f, 1.0f, 1.6f, 4 },  // 雷暴（雨1.0最猛）
            /*9*/  { TEXT("LightSnow"),      0.00f, 0.2f,0.0f,  0.15f, 0.5f, 0.6f, 5 },  // 小雪
            /*10*/ { TEXT("Snowfall"),       0.00f, 0.6f,0.0f,  0.25f, 0.9f, 0.7f, 4 },  // 中雪
            /*11*/ { TEXT("Blizzard"),       0.00f, 0.9f,0.0f,  0.30f, 1.0f, 2.5f, 2 },  // 暴风雪
            /*12*/ { TEXT("Sleet"),          0.35f, 0.3f,0.0f,  0.22f, 0.8f, 1.1f, 3 },  // 雨夹雪
            // ★11-28 13:54 肥鱼"雾湿润0.3反了"：雾天满身水汽,湿润该接近饱和(比小雨0.4还高)。
            /*13*/ { TEXT("Fog"),            0.00f, -9.f, 0.0f,  0.10f, 0.85f, 0.2f, 5 },  // 雾（湿润0.85）
            /*14*/ { TEXT("Windy"),          0.00f, -9.f, 0.0f,  0.05f, 0.0f, 3.0f, 5 },  // 大风
            // ★11-28 14:07 肥鱼：极光夜云量给到底但留一点点(全散反而假)。
            //   -0.45 ⇒ 冬季云量(0.60-0.45)×0.55=0.082，比晴夜0.20通透、仍留一丝云。
            /*15*/ { TEXT("AuroraNight"),    0.00f, -9.f, 0.0f, -0.45f, 0.0f, 0.5f, 2 },  // 极光（云量0.08留一丝）
            // ★★11-26 07:50 ：
            //   雾霾 = 静风 + 无降水 + 气溶胶堆积 ⇒ 云量偏高（灰白天）但不下雨，
            //   能见度介于阴天(0.0003)和浓雾(0.0035)之间，风几乎不动（雾霾才积得住）。
            /*16*/ { TEXT("Haze"),           0.00f, -9.f, 0.0f,  0.24f, 0.15f, 0.12f, 4 }, // 雾霾
        };
        static constexpr int32 WEATHER_COUNT = 17;
        static constexpr int32 WEATHER_WEIGHT_SUM = 20+14+14+10+10+8+6+3+4+5+4+2+3+5+5+2+4; // =117

        // ★夜晚：月光 DirectionalLight + 月亮本体 + 星空球（文件级 static 持有，不改 .h）
        static UDirectionalLightComponent* MoonLight = nullptr;
        // ★11-25 21:25 黄昏/黎明补光（俯角70°无阴影暖光，只在日落/日出前后亮）
        static UDirectionalLightComponent* FillLight = nullptr;
        static AActor* MoonBody = nullptr;
        static UMaterialInstanceDynamic* MoonMID = nullptr;  // ★月相材质MID（按Phase改相位）
        // ★★11-26 03:05 日全食日冕：独立 billboard（尺寸=月盘 3 倍、位置比月盘更远），
        //   M_SEP_Corona = ADDITIVE + UNLIT，Emissive = T_Corona.rgb * Glow * 3。
        //   月盘是 Masked（写深度），日冕在它后面 ⇒ 中间那块被月盘自然遮掉，只剩外圈光环。
        static AActor* CoronaBody = nullptr;
        static UStaticMeshComponent* CoronaComp = nullptr;
        static UMaterialInstanceDynamic* CoronaMID = nullptr;
        static UMaterialInterface* CoronaBaseMat = nullptr;
        // ★★11-26 03:15 日食专用黑盘
        //   旧实现拿 MoonBody 兼任日食黑盘 ⇒ 每轮 18 秒演示里月亮要
        //     45km(scale 2500) ⇄ 8km(scale 559) 来回瞬移、尺寸来回缩，
        //   运行中就是"月亮忽大忽小、一闪一闪"；日食结束后位置/缩放还残留。
        //   现在黑盘是独立 actor（同 Plane mesh + 月亮材质 Bright=0 ⇒ Emissive=0 的纯黑剪影），
        //   月亮本体完全不受日食逻辑影响，天生大小恒定。
        static AActor* EclBody = nullptr;
        static UStaticMeshComponent* EclComp = nullptr;
        static UMaterialInstanceDynamic* EclMID = nullptr;
        static AActor* StarSphere = nullptr;
        // ★11-28 14:18 极光彩蛋：独立平面actor(不缝天气流程), SEP.Aurora 指令开关。
        static AActor* AuroraEgg = nullptr;
        // ★11-25 19:50 星空点阵（新实现）：整球材质肉眼看不到星，改 ISM 小亮点。
        //   材质用引擎自带 EmissiveMeshMaterial + "Color" 参数（引擎源码 MaterialRenderProxy.h:304 NAME_Color），
        //   不依赖自定义 cook 材质 / 加色混合 / 雾，是"看得见"这条路上最稳的一条。
        static AActor* StarDots = nullptr;
        static UInstancedStaticMeshComponent* StarDotsISM = nullptr;   // 旧 ISM 路径保留（已停用，材质缺 ISM shader 变体）
        // ★★11-25 21:40 星空改为"同一 actor 下 N 个独立 UStaticMeshComponent"：
        //   游戏日志一手证据 LogMaterial: MID_EmissiveMeshMaterial missing
        //   bUsedWithInstancedStaticMeshes=True -> Default Material will be used in game.
        //   ⇒ 引擎自发光材质的 ISM 变体没 cook，ISM 上永远回落默认材质（黑/灰球）。
        //   独立组件不要求该变体，同一 MID 共享 => 一次材质改动全场生效。
        static UMaterialInstanceDynamic* StarMID = nullptr;            // 星星共用材质（调亮度用）
        // ★11-25 22:42 星点父材质（必须 Opaque：Additive 会被画在体积云之后，云挡不住）
        static UMaterialInterface* StarBaseMat = nullptr;
        static TArray<TWeakObjectPtr<UStaticMeshComponent>> StarComps; // 全部星点组件（换材质/统计用）
        // ★11-25 22:30 星点原始缩放（SEP.StarBright 的兜底手段）。
        //   一手证据：日志里 `[SEPStarDots] scalar param:` 一条都没打过 ⇒ EmissiveMeshMaterial
        //   很可能没有可写的 vector/scalar 参数，SetVectorParameterValue("Color") 是空操作，
        //   所以 22:20 那次 `SEP.StarBright 1 / 20` 。改成同时按比例缩放星点：
        //   亮度感 ∝ 面积 ∝ 缩放²，缩放 ×0.5 ⇒ 视觉亮度约 ×0.25，一定能看出来。
        static TArray<float> StarScaleBase;
        // ★11-25 22:31 星点全局缩放系数（SEP.StarBright 用）。统一在"渐变写缩放"那一步乘进去，
        //   避免两条路各写 SetRelativeScale3D 互相覆盖（改亮度后下一帧被 fade 冲掉）。
        static float StarScaleK = 1.f;
        // ★★11-25 22:45 动态星空
        //   StarShellRadius：星壳半径（500km，云层 6~16km 在它前面 ⇒ 云能遮星）。
        //   提到 namespace 里是因为重排函数也要用（原来是生成函数里的局部 const）。
        static constexpr float StarShellRadius = 50000000.f;           // 500km（1uu=1cm）
        static int32 StarNightIdx = -999999;                           // 已应用的夜序号（按正午切换）
        static uint32 StarSeedSalt = 0u;                               // 手动换天空的盐（SEP.StarShuffle）
        static bool bStarSpin = false;                                 // ★11-28 07:28 →默认关闭自转(固定星空)
        // ★11-28 14:43 北斗七星+北极星彩蛋：默认关闭(不常见), SEP.BigDipper 1 开启
        static bool bBigDipperEgg = false;
        // ★11-25 22:30 云量手动覆盖（SEP.CloudTest 用）：开了就不再被天气每帧写回
        static bool bCloudOverride = false;
        static float CloudOverrideVal = 1.0f;
        static float StarBright = 6.0f;                                // 自发光亮度（SEP.StarBright 可调）
        // ★★11-25 22:31 星空按太阳仰角渐变显隐（"太阳出来很久后才隐藏星空、
        //   月亮升起很久后才出现星空"）。这两个变量只用来做缓存和"切换时刻"日志。
        static float StarFadeState = -1.f;                             // 上次写入的渐变值（-1=需重算）
        static int32 StarHiddenState = -1;                             // 上次隐藏状态（-1=未知）
        // ★★11-25 21:55 默认关闭自建月亮本体。：
        //   东边淡蓝小球 = SEP 自建的 SEPMoonBody（SM_Planet_Moon_01 裸网格，材质 M_SEP_MoonPhase
        //   没进 pak ⇒ 永远是白板球）；西边带光晕的亮白球 = 原版游戏自带天体（原版 AFGSkySphere 有
        //   mMoonLight/mMoonIntensity 曲线 ⇒ 原版本来就有月亮，且带正确材质与 bloom）。
        //   两个月亮必然打一个：留好看的那个（原版），自建这个默认关；需要时可 SEP.Moon 1 打开。
        // ★★11-25 23:05 月亮本体改为默认开启：材质已 cook 进 SEPWeather pak
        //   （M_SEP_MoonPhaseAtlas + T_MoonPhase8），月光那盏灯的"假太阳圆盘"用
        //   SetAtmosphereSunDiskColorScale(0) 关掉（散射保留 ⇒ 夜云照样被月光照亮），
        //   场上只剩这一颗带月相的月亮。
        static bool bMoonEnabled = true;                               // 月亮本体总开关（SEP.Moon 0/1/2）
        static bool bMoonDebugForce = false;                           // ★11-26 SEP.Moon 1：白天也强制显示（验材质）
        // ★★11-25 23:05 星星配色分 4 桶（一颗 MID 只能一个颜色）：
        //   蓝白（年轻热星）/ 纯白 / 淡黄 / 橙红（冷星）。重排时按随机流重新分桶 ⇒ 每晚配色也变。
        static UMaterialInstanceDynamic* StarMIDs[4] = { nullptr, nullptr, nullptr, nullptr };
        static TArray<uint8> StarBucket;      // 每颗星属于哪个色桶
        static TArray<float> StarTwPhase;     // 每颗星的闪烁相位（0~1）
        // 银河带：前 StarBandSlots 颗压到一条倾斜大圆附近（细、暗、密）⇒ 一条银河
        static constexpr int32 StarBandSlots = 170;
        static double LastStarScaleWrite = -999.0;   // 统一写缩放/闪烁的节流时间（秒）
        // ★★11-26 05:15 流星雨系统
        //   要的不是零星单颗，是**流星雨**：夜空里成批、同一个辐射点向外射、持续一段时间。
        //   实现要点：
        //     · 组件池 32 颗（Cube 拉长 + 加法混合材质 M_SEP_Meteor），挂 StarRoot ⇒ 跟星空一起转；
        //     · 每天 roll 一次是否"今天有雨"（0.015%），有雨则当天随机时刻开始，持续 15~20 秒；
        //     · 雨中的流星全部从同一辐射点沿大圆向外射；
        //     · `SEP.Meteor 1` 立刻来一场（调试/观赏），`SEP.Meteor 2` 全部关闭。
        static constexpr int32 MeteorPoolSize = 32;
        static TArray<TWeakObjectPtr<UStaticMeshComponent>> MeteorComps;  // 组件池（weak：换图不悬垂）
        static TArray<double> MeteorBirth;                  // 出生世界秒
        static TArray<double> MeteorLife;                   // 存活秒（0.5~1.4）
        static TArray<FVector> MeteorFrom;                  // 起点（星壳本地坐标）
        static TArray<FVector> MeteorTo;                    // 终点（星壳本地坐标）
        static TArray<float> MeteorWide;                    // 宽度系数（亮度/粗细变异 0.6~1.6）
        static TArray<uint8> MeteorLive;                    // 1=飞行中
        static TArray<UMaterialInstanceDynamic*> MeteorInst; // 每颗一个 MID（单独调 Glow 做亮度渐隐）
        // ★★11-26 05:42 头部光斑
        //   贴图只能让尾巴变细，几何宽度是固定的，做不出"比尾巴粗的圆头"。
        //   所以每颗流星 = 细长尾条（Cube 拉长）+ 一个小方头（Cube 等边、同材质、更亮），
        //   头块尺寸 ≈2.5 倍尾宽，Bloom 之后就是一个明显的大亮球，后面挂一条细流光。
        static TArray<TWeakObjectPtr<UStaticMeshComponent>> MeteorHeadComps;
        static TArray<UMaterialInstanceDynamic*> MeteorHeadInst;
        static UStaticMesh* MeteorMesh = nullptr;
        static int32 MeteorMode = 0;                        // 0=自动 1=立刻来一场 2=关闭
        static bool bMeteorRainTonight = false;             // 今夜是否有雨
        static bool bRainActive = false;                    // 此刻雨是否在下
        static int32 RainNightIdx = -999999;                // 已判定过的夜序号
        static double RainStartSec = 0.0;
        static double RainEndSec = 0.0;
        static double RainNextSpawn = 0.0;
        static float RainRate = 3.0f;                       // 每秒颗数（SEP.MeteorRate）
        // ★11-26 05:54 流星雨每天 roll 一次，触发几率 0.015%（0.00015）。
        static constexpr float RainChancePerDay = 0.00015f;
        // ★★11-26 05:47 三条意见的定稿基准
        //   "你得跟随玩家相机呀" / "玩家看向哪个方向，流星雨就往哪个方向滑动" / "东升西落"
        //   ⇒ RainSide 只在"退化"（正对东西向）时用来定左右；RainTiltDeg 是下压角。
        static int32 RainSide = 1;              // 整场雨朝屏幕右侧(+1)/左侧(-1)，开场定一次
        static float RainTiltDeg = 26.f;        // 下压角度（不做成纯水平，斜下更像流星）

        // 沿球面从方向 D 朝 Axis 的切向推进 Ang 弧度（大圆推进，D/Axis 都必须是单位向量）
        static FVector SEPAdvanceDir(const FVector& D, const FVector& Axis, float Ang)
        {
            FVector T = Axis - D * static_cast<float>(D | Axis);
            if (T.SizeSquared() < 1e-8f) { return D; }
            T = T.GetSafeNormal();
            return (D * FMath::Cos(Ang) + T * FMath::Sin(Ang)).GetSafeNormal();
        }
        static float MeteorFlip = 0.f;                      // 0/1：拖尾头尾方向校正（实测用）
        static float MeteorSize = 1.f;                      // 拖尾尺寸倍率（SEP.MeteorSize）
        static int32 MeteorSpawnedTotal = 0;                // 累计生成数（日志用）
        // ★★11-25 23:05 日月食（0=无 1=全食）
        static float SolarEclipse = 0.f;             // 日食遮挡（日全食=1）
        static float LunarEclipse = 0.f;             // 月食遮挡（月全食=1）
        static int32 EclipseForce = 0;               // 调试：0=自然 1=强制日食 2=强制月食 3=禁止
        static float EclipseLogState = -1.f;         // 上次打日志的食分档位（0/0.5/1）
        // ★11-26 02:24 调试用时间偏移（秒）。SEP.Eclipse 1 会把时间推到正午再触发日食 ——
        //   否则玩家在早上 07:16 按指令时太阳还在东边低空（仰角 20°），既可能被地形挡住，
        //   也完全不像日全食。
        static float TimeOffsetSec = 0.f;
        // ★★11-26 03:20 太阳盘角直径锁定。
        //   引擎里唯一能控制天上那颗太阳大小的入口 = UDirectionalLightComponent::LightSourceAngle
        //   （角直径，度，默认 0.5357）。链路一手证据：
        //     DirectionalLightComponent.cpp:630  GetSunLightHalfApexAngleRadian() = 0.5*LightSourceAngle*PI/180
        //     → SceneRendering.cpp:1449 Cos(该值) 写进 AtmosphereLightDiscCosHalfApexAngle → 大气 shader 画盘
        //     → SkyAtmosphereRendering.cpp:445 盘亮度 = DiskColorScale * OuterSpaceIlluminance / 立体角
        //   ⇒ 放大角径只让**盘变大、单位面积变暗**，总光通量不变，不会把场景照爆。
        //   SkyAtmosphereComponent 上**没有**任何盘尺寸参数（查证过），之前查错组件了。
        static float SunAngleDeg = 0.5357f;      // 当前生效的太阳盘角直径（日食黑盘按它等比定尺寸）
        static float SunAngleForce = 0.f;        // 0=自动（取原值下限 2.0°）；>0=强制（SEP.SunSize <deg>）
        static float SunAngleOriginal = 0.5357f; // 原值（日志/还原用）
        // ★11-26 03:31 月亮角直径：0=自动跟随太阳（×1.06，真实日全食月球略大于太阳的比值）；
        //   >0 = SEP.MoonSize <deg> 强制。⇒ 旧版死写 2500 = 3.18°，
        //   而太阳锁到 2.0° ⇒ 月亮比太阳大 1.59 倍，肉眼一眼就看出来。
        static float MoonAngleForce = 4.f;    // ★11-28 09:56 6太大→4°(2.12太小/10偏大)。SEP.MoonSize可现场覆盖
        // ★★11-26 04:10 月面地照底光（材质 Ambient 参数，纯白常数加在颜色上，不乘 albedo）。
        //   默认 0 —— 一块均匀灰盘查不出是"贴图没采到"还是"底光糊掉了"，
        //   归零后 Emissive 只剩 albedo*lit*Bright：有环形山=贴图正常，全黑=贴图/光照链断了。
        //   `SEP.MoonAmb 0.06` 可现场加回地照微光。
        static float MoonAmbient = 0.f;
        // ★★11-26 04:40 月面诊断直出（材质 Raw 参数）。默认 1 = 绕过相位/光照链，
        //   Emissive 直接 = albedo×1.5（满月亮盘、一定带环形山）。
        //   起因：日志 phase=0.641（该是 82% 亮的凸月）、ambient 归零后整盘却变成**纯黑正圆**
        //   （屏幕实测 32px @ FOV120 ≈ 1.5~2.1°，尺寸与 SEPMoonBody 吻合），
        //   说明 albedo 采样正常（alpha 成圆）但 lit 链在运行时给出 0。
        //   Raw=1 先证明"贴图+采样+cook 链路"没问题；`SEP.MoonRaw 0` 再切回相位。
        // ★11-26 04:45 默认改回 0（真实月相）。lit 链的病灶已定位并修好
        //   —— 材质里的 Sine/Cosine 被折进 preshader 拿到 Phase=0，已改为 C++ 传 Lx/Lz。
        //   `SEP.MoonRaw 1` 仍可现场切满月直出做对照。
        static float MoonRaw = 0.f;
        static bool bSunAngleCaptured = false;
        // ★11-25 19:35 星空材质候选（SEP自造 + 原版MM_Sky系列，运行时 SEP.StarMat <idx> 切换测试）
        static const TCHAR* StarMatPaths[] = {
            TEXT("/Game/SEP/Materials/M_SEP_Starfield.M_SEP_Starfield"),                            // 0
            TEXT("/Game/FactoryGame/World/Environment/DayNight/Materials/MM_Sky_03_Inst.MM_Sky_03_Inst"), // 1
            TEXT("/Game/FactoryGame/World/Environment/DayNight/Materials/MM_Sky_03.MM_Sky_03"),     // 2
            TEXT("/Game/FactoryGame/World/Environment/DayNight/Materials/MM_Sky.MM_Sky"),           // 3
            TEXT("/Game/FactoryGame/World/Environment/DayNight/Materials/MM_Aurora.MM_Aurora"),     // 4
            TEXT("/Game/FactoryGame/World/Environment/DayNight/Materials/C_NightSky_01.C_NightSky_01"), // 5
        };
        static constexpr int32 StarMatCount = sizeof(StarMatPaths) / sizeof(StarMatPaths[0]);
        static bool bNightActorsInited = false;
        // ★2026-11-25 05:33 肥鱼"换图统一重抓"：World 对象（月光/月体/星空）换图后重建，
        //   旧 static 指针指老对象 ⇒ 用 InitWorld 判断，跨世界时清空重抓（照抄 CycleMPCInitWorld 模式）。
        static TWeakObjectPtr<UWorld> NightActorsInitWorld;

        // ★11-25 18:02 写死起点：不读写文件，每次进图从 elapsed=0（春+8点）起
        static double SavedElapsed = 0.0;       // 固定 0
        static double SessionStart = 0.0;       // 本次会话 GetTimeSeconds 基准
        static TWeakObjectPtr<UWorld> SessionWorld; // ★11-25 18:15 换图重置基准（防 Elapsed 负→Season=-1 崩）
        static int32 SkyDiagStep = 0;               // ★11-25 21:55 天空天体诊断已跑次数（每 world 最多 2 次）
        static double SkyDiagNext = 0.0;            // 下次诊断时间
        static double TimeAccum = 0.0;          // ★11-25 18:44 SEP.TimeScale 加速的额外累计秒（正常=不增长）
        static float TimeScale = 1.f;           // 时间倍率：1=正常，10=10倍速（快进到夜晚验星空）
        static bool bStateLoaded = false;
static bool bFreshSave = false; // ★首次建立存档（无状态文件）⇒ 必须从春 08:00 起，不许被"对齐现实时钟"覆盖
        static double LastPersistSec = 0.0;     // 上次写盘的游戏秒
        static double CurrentElapsed = 0.0;     // 最新累计秒数（供退出时补写）
        static float SunBlock = 0.0;            // 天气对日照的遮蔽 0..1（阴雨越大越暗）
        // ★★11-25 21:15 ：雾一直是 SEPVisualUpgrade 一次性写死的 0.0006，
        //   不分天气（晴天也挂着一层底雾）。改成按天气驱动：晴天≈0 / 阴少量 / 雨雪中等 / 雾天浓。
        //   顺带解决"30km 星点被雾洗白"的隐患（晴天雾≈0 ⇒ 星星才看得见）。
        static float TgtFogDensity = 0.00002f;   // 目标雾密度（SEPSetWeatherTargets 按天气写）
        static float CurFogDensity = 0.0006f;    // 当前雾密度（每 tick 向目标平滑）
        // ★11-29 16:45 地平线"白带"真凶：雾的不透明度上限 + 雾色夜间不变。
        //   （定位过程写在 SEPApplyFog 里；这里只放状态）
        static float TgtFogMaxOpacity = 0.10f;
        static float CurFogMaxOpacity = 0.10f;
        static FLinearColor CurFogColor = FLinearColor(0.50f, 0.65f, 0.80f, 1.f);
        // ★11-29 16:58 。
        //   当时判断：水下 z=-200m 处 ExponentialHeightFog 密度被高度衰减放大 ⇒
        //   "原版水下那层浓稠的青绿其实就是满权重雾"，于是水下恢复满雾 1.0。
        //
        // ★★11-30 13:03 **该判断被实测推翻**：在原版地图用 `r.Fog 0` 把雾全关后进水，
        //   水下**依然是均匀暗青绿、看不见底**（截图基准）。⇒ 那层青绿来自
        //   BP_WaterPostProcess_Lake 的后处理材质 / 水体本身，**不是高度雾**。
        //   满雾只是在水下**叠加了第二层青绿**，把画面糊成"青绿一片没层次"。
        //   ⇒ 水下雾权重改成可调量，默认 0（=按天气封顶 0.22），青绿交还原版后处理。
        //   `SEP.WaterFog <0..1>` 现场可切：0=清水+PP青绿，1=旧行为（满雾）。
        static bool bUnderwaterFogBoost = false;      // 仅表示"是否在水下"（aerial/状态用）
        // ★11-30 13:04 ——同一水体，浅处金黄沙底、
        //   深处青绿。这个差异只能来自**水的体积吸收**（红光先被吃掉），不是两套颜色。
        //   原版水体自带吸收材质，所以 r.Fog 0 仍青绿；我们 spawn 的水体不一定有，
        //   所以这里默认仍给满雾（1.0，保持现状），由 SEP.WaterFog 现场做二分：
        //     · 切成 0 仍青绿 ⇒ 我们的水体也有吸收，可以把雾降下来去掉"双层"；
        //     · 切成 0 变清水无色 ⇒ 吸收全靠雾，必须保留满雾，青绿只能靠雾。
        static float UnderwaterFogAmount = 0.15f;     // ★11-30 21:3x 1.0 -> 0.15
        static TWeakObjectPtr<UExponentialHeightFogComponent> FogComp;
        // ★11-25 19:40 ：每个存档独立状态文件。
        //   用 GameState.mReplicatedSessionName（UPROPERTY SaveGame，反射读，不碰FORCEINLINE ABI）作 key。
        static FString SaveKey(UWorld* World)
        {
            if (World)
            {
                if (const AGameStateBase* GS = World->GetGameState())
                {
                    if (const AFGGameState* FGS = Cast<AFGGameState>(GS))
                    {
                        // 反射读 private UPROPERTY mReplicatedSessionName
                        if (const FStrProperty* P = FindFProperty<FStrProperty>(
                                AFGGameState::StaticClass(), TEXT("mReplicatedSessionName")))
                        {
                            const FString Name = P->GetPropertyValue_InContainer(FGS);
                            if (!Name.IsEmpty()) return Name;
                        }
                    }
                }
            }
            return TEXT("default");
        }
        static FString StateFilePath(UWorld* World)
        {
            return FPaths::Combine(FPaths::ProjectSavedDir(),
                FString::Printf(TEXT("SEP_CycleState_%s.txt"), *SaveKey(World)));
        }
    }

    static void SEPSaveCycleState(UWorld* World, double Elapsed);  // 前向声明（Load 里新建档要写盘）

    /** ★11-25 19:40 新档从春8点起、老档续接退出时刻（按存档标识区分）。 */
    static void SEPLoadCycleState(UWorld* World)
    {
        if (Cycle::bStateLoaded)
        {
            return;
        }
        Cycle::bStateLoaded = true;
        const FString Path = Cycle::StateFilePath(World);
        FString Content;
        if (FFileHelper::LoadFileToString(Content, *Path))
        {
            const double V = FCString::Atod(*Content.TrimStartAndEnd());
            if (V >= 0.0)
            {
                Cycle::SavedElapsed = V;
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] save resumed: elapsed=%.1fs (%s)"), V, *Path);
                return;
            }
        }
// 文件不存在/无效 = 新档 → 春8点起点，并写盘建立存档
Cycle::SavedElapsed = 0.0;
Cycle::bFreshSave = true;
UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] fresh save: spring 08:00 (%s)"), *Path);
        SEPSaveCycleState(World, 0.0);
    }

    /** 存档：把当前累计秒数写文件（按存档标识区分，供下次进档续接）。 */
    static void SEPSaveCycleState(UWorld* World, double Elapsed)
    {
        const FString Content = FString::Printf(TEXT("%.2f"), Elapsed);
        FFileHelper::SaveStringToFile(Content, *Cycle::StateFilePath(World));
    }

    /** 初始化天气 MPC（供四季写参数），记录原版默认值。 */
    static void SEPInitCycleWeather(UWorld* World)
    {
        if (!World)
        {
            return;
        }
        // ★换图防线：static 状态跨世界存活，MPC 是旧世界加载的 ⇒ 新世界必须重载。
        //   13:08:49 旧世界加载 → 13:08:50 LoadMap → 13:09:45 新世界 Collection.IsValid() 崩。
        if (Cycle::bInited && Cycle::CycleMPCInitWorld.IsValid() && Cycle::CycleMPCInitWorld.Get() == World)
        {
            return;  // 同一世界，已初始化
        }
        Cycle::bInited = true;
        Cycle::CycleMPCInitWorld = World;
        Cycle::CycleMPC = nullptr;  // 旧世界的引用作废，下面重新加载
        Cycle::WeatherMPC = LoadObject<UMaterialParameterCollection>(
            nullptr, TEXT("/Game/FactoryGame/-Shared/Collections/WeatherSystem/MPC_Weather.MPC_Weather"));
        if (Cycle::WeatherMPC)
        {
            Cycle::WeatherDefaults = Cycle::WeatherMPC->ScalarParameters;
        }
        // ★2026-11-24 肥鱼指导骨架 MPC：SEP 自己的集合，时间/昼夜/季节/月相/天气全走它。
        //   路径与 cook 出的 pak 一致（/SEP/Collections/SEP_CycleMPC）。
        Cycle::CycleMPC = LoadObject<UMaterialParameterCollection>(
            nullptr, TEXT("/SEP/Collections/SEP_CycleMPC.SEP_CycleMPC"));
        if (!Cycle::CycleMPC)
        {
            // 兜底：Mods 挂载点路径（原版 /Game/FactoryGame/Mods/SEP/... 或 /Game/SEP/...）
            Cycle::CycleMPC = LoadObject<UMaterialParameterCollection>(
                nullptr, TEXT("/Game/SEP/Collections/SEP_CycleMPC.SEP_CycleMPC"));
        }
        // ★肥鱼共享注册表：谁加载谁上报（只报常驻资产，不报 World 里的 actor/MID）
        if (!Cycle::bReportedToGC)
        {
            Cycle::bReportedToGC = true;
            SEPGC::Root(Cycle::WeatherMPC);
            SEPGC::Root(Cycle::CycleMPC);
        }
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] weather MPC %s, params=%d | cycle MPC %s"),
            Cycle::WeatherMPC ? TEXT("loaded") : TEXT("FAILED"), Cycle::WeatherDefaults.Num(),
            Cycle::CycleMPC ? TEXT("loaded") : TEXT("FAILED"));

        // ★2026-11-24 大肥鱼两分钟分锅：加载成功立刻打三个值，一眼定位锅在哪。
        //   名字都乱 = 反序列化错；名字对但值乱 = 运行时初始化错；路径包不对 = 命中了同一份的另一副本。
        if (Cycle::CycleMPC)
        {
            const FString PkgPath = Cycle::CycleMPC->GetPathName();
            const int64 FileSize = Cycle::CycleMPC->GetPackage() ? (int64)Cycle::CycleMPC->GetPackage()->GetFileSize() : -1;
            FString P0Name = TEXT("<none>");
            const int32 ScalarNum = Cycle::CycleMPC->ScalarParameters.Num();
            if (ScalarNum > 0 && ScalarNum < 1000)
            {
                P0Name = Cycle::CycleMPC->ScalarParameters[0].ParameterName.ToString();
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[MPCDiag] path=%s filesize=%lld scalarNum=%d p0=%s"),
                *PkgPath, FileSize, ScalarNum, *P0Name);
        }
    }

    /**
     * ★2026-11-24 肥鱼指导：把周期状态写进 SEP_CycleMPC（一个口子）。
     * 云/海面/雾材质用 CollectionParameter 读 Time/DayFactor/Season/Cloud/Rain/...，
     * C++ 每 tick 调一次，全场景一起变。
     */
    static void SEPWriteCycleMPC(UWorld* World, float Hours, float DayFactor, float Season, float MoonPhase)
    {
        if (!Cycle::CycleMPC || !World)
        {
            return;
        }

        // ★2026-11-24 21:44 肥鱼"别急着跳稳路，先抓现行"：每次写前打身份 + 前 0x80 字节，
        //   看 11 落在哪个偏移、与 offsetof(ScalarParameters) 比 —— 一刀分家（悬垂/GC vs 布局）。
        //   只在崩前最后一次的日志里看就行（每 0.1s 一条，崩前几秒的临界变化最关键）。
        {
            // ★肥鱼第2节判别前置：任何 GetName/GetPackage 之前先 LoadObject 比对。
            //   对象被 GC 收走后 NamePrivate 是坏指针，GetName() 自己就崩（0x7800 血泪）。
            //   判别逻辑：LoadObject 成功且指针 == 缓存 ⇒ 对象还活着；否则失效 ⇒ 打判别、不碰坏对象。
            {
                static const TCHAR* CycleMPCPath = TEXT("/Game/SEP/Collections/SEP_CycleMPC.SEP_CycleMPC");
                UMaterialParameterCollection* FreshMPC = LoadObject<UMaterialParameterCollection>(nullptr, CycleMPCPath);
                if (FreshMPC != Cycle::CycleMPC)
                {
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[MPCVerdict] GC-vs-Unload: fresh=%p cached=%p => %s"),
                        FreshMPC, Cycle::CycleMPC,
                        FreshMPC ? TEXT("GC (package alive, reloaded OK)") : TEXT("UNLOAD (container gone, Load failed)"));
                    // ★修：GC 收走旧对象 ⇒ 注册表换钉新对象（Unroot 旧的、Root 新的）
                    if (FreshMPC)
                    {
                        SEPGC::Unroot(Cycle::CycleMPC);
                        Cycle::CycleMPC = FreshMPC;
                        SEPGC::Root(FreshMPC);
                    }
                    return;
                }
            }
            UMaterialParameterCollection* C = Cycle::CycleMPC;
            TWeakObjectPtr<UMaterialParameterCollection> WeakC(C);
            const FString CName = C->GetName();
            const uint32 UniqueID = C->GetUniqueID();
            const int32 DirectNum = C->ScalarParameters.Num();

            // ★21:49 肥鱼"分清 GC 还是卸包"：GC 会置销毁/不可达标志；卸包则包对象/Class 失效。
            const bool bBeginDestroy = C->HasAnyFlags(RF_BeginDestroyed);
            const bool bFinishDestroy = C->HasAnyFlags(RF_FinishDestroyed);
            const bool bUnreachable = C->IsUnreachable();
            const UObject* OuterObj = C->GetOuter();
            const FString OuterName = OuterObj ? OuterObj->GetName() : TEXT("<nullOuter>");
            const UClass* ObjClass = C->GetClass();
            const FString ObjClassName = ObjClass ? ObjClass->GetName() : TEXT("<nullClass>");
            const UPackage* Pkg = C->GetPackage();
            const FString PkgName = Pkg ? Pkg->GetName() : TEXT("<nullPkg>");

            // dump 前 0x80 字节：找值 11(0x0b) / 2(0x02) 落在哪个 4 字节偏移
            FString Hits;
            const uint8* Bytes = reinterpret_cast<const uint8*>(C);
            for (int32 Off = 0; Off + 4 <= 0x80; Off += 4)
            {
                const int32 V = *reinterpret_cast<const int32*>(Bytes + Off);
                if (V == 11) { Hits += FString::Printf(TEXT(" [11@%d]"), Off); }
                else if (V == 2) { Hits += FString::Printf(TEXT(" [2@%d]"), Off); }
            }
            const int32 ScalarOffset = (int32)(reinterpret_cast<const uint8*>(&C->ScalarParameters) - Bytes);
            const int32 VectorOffset = (int32)(reinterpret_cast<const uint8*>(&C->VectorParameters) - Bytes);
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[MPCWatch] ptr=%p valid=%d name=%s uid=%u num=%d beginDest=%d finishDest=%d unreach=%d outer=%s class=%s pkg=%s hits=%s"),
                C, WeakC.IsValid() ? 1 : 0, *CName, UniqueID, DirectNum,
                bBeginDestroy ? 1 : 0, bFinishDestroy ? 1 : 0, bUnreachable ? 1 : 0,
                *OuterName, *ObjClassName, *PkgName, *Hits);

        }

        // ★2026-11-24 肥鱼"先自证对象同不同"：第一次写入前打全套指针/路径/类名。
        //   两边读的不是同一对象 ⇒ 打出来一眼就能分；顺手用反射读 Num 把 ABI 摘出去。
        {
            static bool bDiagOnce = false;
            if (!bDiagOnce)
            {
                bDiagOnce = true;
                UMaterialParameterCollection* C = Cycle::CycleMPC;
                const FString CPath = C->GetPathName();
                const FString CClass = C->GetClass() ? C->GetClass()->GetName() : TEXT("<null>");
                // 反射读 ScalarParameters.Num（绕开直接成员访问，ABI 中立）
                int32 RefScalarNum = -1;
                FArrayProperty* ScalarProp = FindFProperty<FArrayProperty>(
                    UMaterialParameterCollection::StaticClass(), TEXT("ScalarParameters"));
                if (ScalarProp)
                {
                    FScriptArrayHelper_InContainer Helper(ScalarProp, C);
                    RefScalarNum = Helper.Num();
                }
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[MPCWho] Collection ptr=%p path=%s class=%s scalarNumDirect=%d scalarNumReflect=%d"),
                    C, *CPath, *CClass, C->ScalarParameters.Num(), RefScalarNum);

                // ★肥鱼"VectorNum 先打，别跳"：直接读 + 反射读 VectorParameters.Num，
                //   再打 [0] 的 name/id/default。结局 11=对象坏 / 2=instance 路 / 垃圾=inline 偏移。
                int32 RefVectorNum = -1;
                FArrayProperty* VectorProp = FindFProperty<FArrayProperty>(
                    UMaterialParameterCollection::StaticClass(), TEXT("VectorParameters"));
                if (VectorProp)
                {
                    FScriptArrayHelper_InContainer VHelper(VectorProp, C);
                    RefVectorNum = VHelper.Num();
                }
                FString V0Name = TEXT("<none>"), V0Default = TEXT("<none>");
                const int32 VNumDirect = C->VectorParameters.Num();
                if (VNumDirect > 0 && VNumDirect < 1000)
                {
                    const FCollectionVectorParameter& V0 = C->VectorParameters[0];
                    V0Name = V0.ParameterName.ToString();
                    V0Default = FString::Printf(TEXT("(%.3f,%.3f,%.3f,%.3f)"),
                        V0.DefaultValue.R, V0.DefaultValue.G, V0.DefaultValue.B, V0.DefaultValue.A);
                }
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[MPCWho] VectorNumDirect=%d VectorNumReflect=%d V0 name=%s default=%s"),
                    VNumDirect, RefVectorNum, *V0Name, *V0Default);

                // instance 侧：GetParameterCollectionInstance 比对 GetCollection()==Collection，
                // 命中旧实例或新建，把它的指针/路径/instance 持有的 Collection 路径都打出来。
                UMaterialParameterCollectionInstance* Inst = World->GetParameterCollectionInstance(C);
                if (Inst)
                {
                    const UMaterialParameterCollection* InstColl = Inst->GetCollection();
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[MPCWho] Instance ptr=%p path=%s instCollection ptr=%p path=%s"),
                        Inst, *Inst->GetPathName(), InstColl,
                        InstColl ? *InstColl->GetPathName() : TEXT("<null>"));
                }
                else
                {
                    UE_LOG(LogSEPEnv, Warning, TEXT("[MPCWho] Instance NULL"));
                }
            }
        }

        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("Time")), Hours);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("DayFactor")), DayFactor);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("Season")), Season);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("Cloud")), Cycle::CurWeather.Cloud);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("Rain")), Cycle::CurWeather.Rain);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("Snow")), Cycle::CurWeather.Snow);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("Lightning")), Cycle::CurWeather.Lightning);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("WindSpeed")), Cycle::CurWeather.Wind);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("Wetness")), Cycle::CurWeather.Wetness);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("Aurora")), Cycle::CurWeather.Aurora);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("MoonPhase")), MoonPhase);
        UKismetMaterialLibrary::SetVectorParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("SunTint")), Cycle::CurSunTint);
        UKismetMaterialLibrary::SetVectorParameterValue(World, Cycle::CycleMPC,
            FName(TEXT("MoonTint")), FLinearColor(0.62f, 0.74f, 1.0f, 1.0f));
    }

    /**
     * 按权重从"当前季节允许的天气"抽一个（确定性：用 slot 做种子，同一昼夜槽位结果稳定）。
     * ★11-25 18:00 ：
     *   雪类(9小雪/10中雪/11暴风雪/12雨夹雪)仅冬季；雨雷类(4~8)仅春夏秋；其余四季通用。
     */
    // ★11-28 12:36 天气段时长：晴天=一昼夜(3600s)，非晴天=随机2~10分钟(120~600s)。
    //   用段序号做种子保证确定性（同一段序号时长固定，读档可复现）。
    static float SEPWeatherSegmentDuration(int32 WeatherIdx, int32 SegIdx)
    {
        if (WeatherIdx == 0) { return Cycle::WEATHER_SEC; }   // 晴：一整天
        const int32 R = FMath::Abs(SegIdx * 131 + WeatherIdx * 17 + 7) % 481;
        return 120.f + static_cast<float>(R);   // 120~600s（2~10分钟游戏时间）
    }

    static int32 SEPPickWeather(int32 Slot, int32 Season, bool bDay)
    {
        // ★★11-28 12:38 晴天算进同一个roll池(不单独判)：晴权重80，其他天气按比例缩到合计20，
        //   一次加权roll决定 ⇒ 每roll一次都有80%回晴，不会卡在非晴连抽。
        //   白天/夜晚两个独立池(不共用)：白天池出云/雨类，夜晚池出云/雾/极光/雪。
        // 昼夜+季节双过滤
        auto Allowed = [bDay](int32 i, int32 S) -> bool
        {
            if (i == 0) return false;   // 晴天单独处理，不进下面缩放池
            const bool bSnow      = (i >= 9 && i <= 12);  // 小雪/中雪/暴风雪/雨夹雪
            const bool bLightRain = (i == 4);              // ★14:03 夜里留小雨(雨夜最好听,不压黑天)
            const bool bHeavyRain = (i >= 5 && i <= 8);    // 中雨~雷暴：仅白天
            const bool bAurora    = (i == 15);             // 极光(仅夜间)
            if (bSnow) return S == 3;                      // 雪只在冬季(白天夜里都可)
            if (bLightRain) return S != 3;                 // 小雨：春夏秋,昼夜都可 ★14:03
            if (bHeavyRain) return (S != 3) && bDay;       // 中雨以上：春夏秋 + 仅白天(避免压黑夜空)
            if (bAurora) return !bDay;                     // 极光仅夜晚
            return true;                                    // 云/阴/雾/风 通用
        };
        int32 OtherTotal = 0;
        for (int32 i = 1; i < Cycle::WEATHER_COUNT; ++i)
        {
            if (Allowed(i, Season)) OtherTotal += Cycle::WeatherPresets[i].Weight;
        }
        // 晴=80份，其他合计20份 ⇒ 总池100。一次roll。
        constexpr int32 ClearShare = 80;
        const int32 R = FMath::Abs(Slot * 37 + (Slot * Slot) * 11) % 100;
        if (R < ClearShare || OtherTotal <= 0) { return 0; }   // 晴天(在池内)
        // 剩下20份在非晴里按原权重比例分配
        const int32 ROther = R - ClearShare;
        int32 Acc = 0;
        for (int32 i = 1; i < Cycle::WEATHER_COUNT; ++i)
        {
            if (!Allowed(i, Season)) continue;
            // 该项占的份数 = 原权重 × 20 / 其他总权重
            Acc += FMath::Max(1, Cycle::WeatherPresets[i].Weight * 20 / OtherTotal);
            if (ROther < Acc) { return i; }
        }
        return 0;  // 兜底晴天
    }

    /** 当前季节索引：强制优先，否则**按太阳黄经**取（0=春 1=夏 2=秋 3=冬）。 */
    static int32 SEPGetSeasonIndex(float ElapsedSeconds)
    {
        if (Cycle::ForcedSeason >= 0 && Cycle::ForcedSeason <= 3)
        {
            return Cycle::ForcedSeason;
        }
        // ★★11-30 08:28 季节必须跟太阳同源：太阳黄经 251°(11-30) 就该是深秋，
        //   旧算法从"游戏第 0 秒"起算 ⇒ 天气季节与天上太阳完全脱钩（十一月的太阳能配上夏季天气池）。
        //   黄经 0~90=春 90~180=夏 180~270=秋 270~360=冬，与 Presets 顺序一致。
        //   SunLambdaDeg 每帧由 SEPUpdateCelestial 写入；未初始化时回退旧算法。
        if (Cycle::SunLambdaDeg > 0.f || Cycle::SkyAnchorElapsed >= 0.0)
        {
            const int32 BySun = FMath::FloorToInt(
                FMath::Fmod(Cycle::SunLambdaDeg + 360.f, 360.f) / 90.f);
            return FMath::Clamp(BySun, 0, 3);
        }
        // ★11-25 18:15 越界兜底：负数 % 4 在 C++ 得负值(如 -1%4=-1) ⇒ Presets[-1] 崩。
        //   钳到 0..3，任何来源的异常时间都不会越界。
        const int32 Idx = FMath::FloorToInt(FMath::Max(0.f, ElapsedSeconds) / Cycle::SEASON_SEC) % 4;
        return FMath::Clamp(Idx, 0, 3);
    }

    // ★★11-28 09:32 真实天文解算（1:1 球面天文 + UE 方位映射，肥鱼公式）。
    //   输入赤纬δ(度)、时角H(度,正午=0,向西为正)、观测纬度φ → 输出高度角h(度) + UE方位yaw(度)。
    //   地平坐标向量：East=-cosδ·sinH / North=sinδ·cosφ-cosδ·sinφ·cosH / Up=sinδ·sinφ+cosδ·cosφ·cosH
    //   方位角A=atan2(East,North) (从北顺时针,东=90/南=180/西=270)
    //   ★UE映射实测钉死: yaw = A + 90 (旧公式H=6/12/18→yaw180/270/0 对应东/南/西,完全吻合)
    static void SEPSolveCelestial(float DeclDeg, float HourAngleDeg, float LatitudeDeg,
                                  float& OutElevDeg, float& OutUeYawDeg)
    {
        const float Dec = FMath::DegreesToRadians(DeclDeg);
        const float H   = FMath::DegreesToRadians(HourAngleDeg);
        const float Phi = FMath::DegreesToRadians(LatitudeDeg);
        const float SinD = FMath::Sin(Dec), CosD = FMath::Cos(Dec);
        const float SinP = FMath::Sin(Phi), CosP = FMath::Cos(Phi);
        const float SinH = FMath::Sin(H),  CosH = FMath::Cos(H);
        const float East  = -CosD * SinH;
        const float North = SinD * CosP - CosD * SinP * CosH;
        const float Up    = SinD * SinP + CosD * CosP * CosH;
        OutElevDeg = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(Up, -1.f, 1.f)));
        const float AziNorth = FMath::RadiansToDegrees(FMath::Atan2(East, North)); // -180..180
        OutUeYawDeg = AziNorth + 90.f;   // ★UE方位映射
    }

    // ★★11-30 06:22 。
    //   ⇒ 月亮位置**按真实天象**（时角 = 太阳时角 − 黄经差），不做"永远挂在太阳对面"的假轨迹。
    //   代价：朔望月里约有一半日子，夜里看不到月亮 ——
    //   新月前后月亮与太阳同升同落（整夜在地平线下，黎明才从东方升起、白天挂在天上），
    //   上弦月傍晚在天顶半夜落下，下弦月半夜升起、白天在西边。
    //   这正是现实：**想看到整夜的月亮，就等满月那几天**（月亮游戏内走完一个朔望月 ≈ 29.53 游戏日）。
    //   保留开关只为排查方便：`SEP.MoonRealistic 0` 临时把月亮摆到太阳对面（整夜可见）。
    static bool GSEPMoonRealistic = true;

    // ==========================================================================
    // ★★11-30 08:36 完整低精度天文算法（Meeus《Astronomical Algorithms》简化版）
    //   为什么换掉旧算法（旧版 = 线性黄经 + 手写近似）：
    //     · 太阳没有轨道偏心率 ⇒ 黄经误差 ±1.9°（日出日落差 8 分钟）
    //     · 月亮黄经没有中心差/出差 ⇒ 误差可达 ±6.3°（月出月落差 25 分钟）
    //     · 时角靠手写时差方程拼 ⇒ 与赤经不同源
    //   新算法直接算赤经/赤纬，时角 = **恒星时 − 赤经**，时差方程自动出现；
    //   再叠加地心视差与大气折射。精度：太阳 ~0.01°、月亮 ~0.3°
    //   ⇒ 日出日落 <1 分钟、月出月落 <5 分钟（现实尺度），可直接对天文台数据表。
    // ==========================================================================

    // ★**现实 1 天 = 游戏 4 天**。
    //   ⇒ 每游戏日推进 0.25 现实天。改这一个常量就能整体缩放天文节奏。
    static constexpr double SEP_REAL_DAYS_PER_GAME_DAY = 0.25;

    // 天文时间：自 J2000.0（2000-01-01 12:00）起的天数，锚定进图时的现实时刻。
    static double SEPAstroDays(double Elapsed)
    {
        static double AnchorReal = -1.0e30;
        if (AnchorReal < -1.0e29)
        {
            static const FDateTime J2000(2000, 1, 1, 12, 0, 0);
            AnchorReal = (FDateTime::Now() - J2000).GetTotalDays();
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPSky] Meeus anchor J2000+%.2fd | %.2f real-day/game-day | lat=%.1f lon=%.1f"),
                AnchorReal, SEP_REAL_DAYS_PER_GAME_DAY,
                Cycle::ObserverLatitude, Cycle::ObserverLongitude);
        }
        if (Cycle::SkyAnchorElapsed < 0.0)
        {
            Cycle::SkyAnchorElapsed = Elapsed;
        }
        const double GameDays = (Elapsed - Cycle::SkyAnchorElapsed) / Cycle::DAY_CYCLE_SEC;
        return AnchorReal + GameDays * SEP_REAL_DAYS_PER_GAME_DAY;
    }

    // 大气折射（度），Bennett 1982：地平线 34′、45° 高 1′、天顶 0。
    // 日出/月出比"几何升起"早 2~3 分钟，就是因为这一项。
    static float SEPRefractionDeg(float ElevDeg)
    {
        const float h = FMath::Max(ElevDeg, -1.0f);
        return 1.02f / FMath::Tan(FMath::DegreesToRadians(h + 10.3f / (h + 5.11f))) / 60.0f;
    }

    /** 入夜进度 0(白天) → 1(全黑)。
     *  ★11-30 14:05 。
     *  窗口 = 太阳高度 0° → −NightRampDeg。北纬 40° 地平线附近太阳每游戏小时下沉
     *  15·cos40° = 11.5° ⇒ 20° ≈ **1.74 游戏小时**（1.5~2h 中值），`SEP.Dusk <小时>` 可现场改。
     *  smoothstep 两端导数为 0：日出/日落不会有"开始变暗"和"变黑到顶"的折角。
     *  直射太阳、雾色、星空、黄昏补光全部走这一条曲线 —— 旧版各用各的阈值
     *  （直射 0~−8°、雾 0~−6°、星空 0~−8°、补光 −3° 起）才会出现"太阳一落地平线啪一下黑"。 */
    static float SEPNightK()
    {
        const float Raw = FMath::Clamp(-Cycle::SunElev / FMath::Max(1.f, Cycle::NightRampDeg), 0.f, 1.f);
        return Raw * Raw * (3.f - 2.f * Raw);
    }

    // 每帧解算太阳+月亮位置，写入 Cycle 缓存（SEPUpdateCycle 开头调用，日月共用）
    static void SEPUpdateCelestial(float Hours, float Elapsed)
    {
        const double D2R = 3.14159265358979323846 / 180.0;
        const double n = SEPAstroDays(Elapsed);

        // 黄赤交角（缓变，每世纪 −47″）
        const double EpsDeg = 23.4392911 - 0.0000004 * n;
        const double EpsR = EpsDeg * D2R;
        const double SinEps = FMath::Sin(EpsR), CosEps = FMath::Cos(EpsR);

        // ---- 太阳：平黄经 + 中心差（地球轨道 e=0.0167）----
        const double LSunMean = FMath::Fmod(280.460 + 0.9856474 * n, 360.0);   // 平黄经
        const double gSunDeg  = FMath::Fmod(357.528 + 0.9856003 * n, 360.0);   // 平近点角
        const double gR = gSunDeg * D2R;
        const double LamSun = FMath::Fmod(LSunMean
            + 1.915 * FMath::Sin(gR) + 0.020 * FMath::Sin(2.0 * gR) + 720.0, 360.0);
        const double LamSunR = LamSun * D2R;
        const double RASun = FMath::RadiansToDegrees(
            FMath::Atan2(CosEps * FMath::Sin(LamSunR), FMath::Cos(LamSunR)));
        const double DecSun = FMath::RadiansToDegrees(FMath::Asin(SinEps * FMath::Sin(LamSunR)));
        Cycle::SunLambdaDeg = static_cast<float>(LamSun);

        // ---- 地方恒星时 = 地方平太阳时角 + 平太阳赤经（以平黄经代理）----
        //   游戏时钟是东八区北京时间 ⇒ 平太阳时角 = (Hours−12)×15 + (经度−120)。
        //   加平黄经得恒星时；再减真赤经算时角，**时差方程就自动出现了**，
        //   不再需要手写 EoT 公式。
        // ★★11-30 13:50 **昼夜固定 12 小时 —— 日出日落对齐太阳系统、月出月落对齐月亮系统**。
        //   旧口径 HSun = LST − 真赤经 ⇒ 日长随赤纬变（11-30 北纬 40° 只有 9h30m），
        //   再叠时差方程 ±16 分钟、经度差 3°（12 分钟）：日出落在 06:47、日落 16:23。
        //   玩家下午一点半进图正好撞上黑天（日志 h=17.2 时 sun=0.36、月亮在地平线下 39°）。
        //   新口径：太阳轨道按**春秋分**（赤纬恒 0°）⇒ 时角 ±90° 即地平，
        //   **06:00 日出 / 12:00 正午 / 18:00 日落**，严格 12h 昼 + 12h 夜，与季节、纬度脱钩。
        //   正午时角恒 0 ⇒ 不再加经度差与时差方程。
        //   ★真实黄经 LamSun 照旧：季节配色、星空恒星时、月相全靠它 —— 只是"太阳走哪条弧"
        //     换成等昼夜的轨道。真实赤纬 DecSun 仍算出，仅作季节参考，不进地平日弧。
        const double HMean = (Hours - 12.0) * 15.0;
        const double LST = FMath::Fmod(HMean + LSunMean + 720.0, 360.0);
        Cycle::LocalSiderealDeg = static_cast<float>(LST);

        double HSun = HMean;              // 平太阳时角 15°/h ⇒ 严格 12h 昼夜
        float SunGeo = 0.f, SunYaw = 0.f;
        SEPSolveCelestial(0.f, static_cast<float>(HSun),
            Cycle::ObserverLatitude, SunGeo, SunYaw);
        // 不叠折射：折射会把日落推迟约 11 分钟（0.57° ÷ 15°/h），12h 就不整了；
        // 圆盘位置差 0.5°（不到一个太阳视直径），游戏尺度看不出来。
        Cycle::SunElev = SunGeo;
        Cycle::SunAziYaw = SunYaw;
        (void)RASun; (void)DecSun;   // 真赤经/真赤纬保留给季节与诊断，不进日弧

        // ---- 月亮：平黄经 + 中心差 + 出差 + 二均差 + 年差；黄纬含主要摄动 ----
        const double LpM = FMath::Fmod(218.316 + 13.176396 * n, 360.0);   // 平黄经
        const double MpM = FMath::Fmod(134.963 + 13.064993 * n, 360.0);   // 平近点角
        const double Dm  = FMath::Fmod(297.850 + 12.190749 * n, 360.0);   // 日月平距角
        const double Fm  = FMath::Fmod(93.272 + 13.229350 * n, 360.0);    // 升交点角距
        const double LamMoon = FMath::Fmod(LpM
            + 6.289 * FMath::Sin(MpM * D2R)                       // 中心差（轨道偏心）
            + 1.274 * FMath::Sin((2.0 * Dm - MpM) * D2R)          // 出差 evection
            + 0.658 * FMath::Sin(2.0 * Dm * D2R)                  // 二均差 variation
            + 0.214 * FMath::Sin(2.0 * MpM * D2R)
            - 0.186 * FMath::Sin(gSunDeg * D2R)                   // 年差
            - 0.114 * FMath::Sin(2.0 * Fm * D2R) + 1440.0, 360.0);
        const double BetaMoon = 5.128 * FMath::Sin(Fm * D2R)
            + 0.281 * FMath::Sin((MpM + Fm) * D2R)
            - 0.278 * FMath::Sin((Fm - MpM) * D2R)
            - 0.173 * FMath::Sin((Fm - 2.0 * Dm) * D2R);
        const double LamMR = LamMoon * D2R, BetaR = BetaMoon * D2R;
        const double DecMoon = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(
            FMath::Sin(BetaR) * CosEps + FMath::Cos(BetaR) * SinEps * FMath::Sin(LamMR),
            -1.0, 1.0)));
        const double RAMoon = FMath::RadiansToDegrees(FMath::Atan2(
            FMath::Sin(LamMR) * CosEps - FMath::Tan(BetaR) * SinEps, FMath::Cos(LamMR)));
        double HMoon = FMath::Fmod(LST - RAMoon + 720.0, 360.0);
        if (HMoon > 180.0) { HMoon -= 360.0; }
        if (!GSEPMoonRealistic)
        {
            HMoon = HSun + 180.0;   // 调试开关：把月亮摆到太阳对面（整夜可见）
        }
        float MoonGeo = 0.f, MoonYaw = 0.f;
        SEPSolveCelestial(static_cast<float>(DecMoon), static_cast<float>(HMoon),
            Cycle::ObserverLatitude, MoonGeo, MoonYaw);
        // 地心视差：地平视差 0.9511°，随高度按 cos h 收缩 ⇒ 月出比地心位置晚 2~4 分钟
        const float Parallax = 0.9511f * FMath::Cos(FMath::DegreesToRadians(MoonGeo));
        const float MoonApp = MoonGeo - Parallax;
        Cycle::MoonElev = MoonApp + SEPRefractionDeg(MoonApp);
        Cycle::MoonAziYaw = MoonYaw;

        // ---- 地月距离（近地点 363300 / 远地点 405500 km）⇒ 视直径变化 11.6% ----
        const double DistKm = 385000.56
            - 20905.355 * FMath::Cos(MpM * D2R)
            - 3699.111 * FMath::Cos((2.0 * Dm - MpM) * D2R)
            - 2955.968 * FMath::Cos(2.0 * Dm * D2R);
        Cycle::MoonDistRatio = static_cast<float>(384400.0 / DistKm);

        // ---- 月相 = 黄经差；时角差用于诊断 ----
        const double Elong = FMath::Fmod(LamMoon - LamSun + 720.0, 360.0);
        Cycle::DebugPhase = static_cast<float>(Elong / 360.0);
        Cycle::DebugHourAngleDiff = static_cast<float>(HMoon - HSun);
    }

    /**
     * ★★11-25 23:05 掷一颗星：方向 / 尺寸 / 色桶 / 闪烁相位。
     *   初始生成与"每夜重排"共用同一条路 ⇒ 两边视觉一致（不会首夜一条带、第二夜又变样）。
     *   bBand=true：压到"银道面"附近（垂直于带面的偏移用三角分布，中间密两边稀），
     *              尺寸更小更暗 ⇒ 一片密集碎星 = 银河。
     *   带面法线是写死的倾斜方向（随手取的 (0.34,0.52,0.78)），不跟季节走，够用。
     */
    static void SEPRollStar(FRandomStream& RS, bool bBand, FVector& OutDir, float& OutSize,
        uint8& OutBucket, float& OutTwPhase)
    {
        static const FVector BandN = FVector(0.34f, 0.52f, 0.78f).GetSafeNormal();
        static const FVector BandU = FVector::CrossProduct(BandN, FVector::UpVector).GetSafeNormal();
        static const FVector BandV = FVector::CrossProduct(BandN, BandU).GetSafeNormal();
        if (bBand)
        {
            const float T = RS.FRandRange(0.f, 2.f * PI);
            const float R1 = RS.FRandRange(-1.f, 1.f);
            const float H = FMath::Sign(R1) * (R1 * R1) * 0.16f;    // 带内偏移：±0.16 弧度量级
            OutDir = (FMath::Cos(T) * BandU + FMath::Sin(T) * BandV + H * BandN).GetSafeNormal();
            OutSize = 320.f + 300.f * RS.FRand();                    // 银河碎星：更小更暗
            const float R2 = RS.FRand();
            OutBucket = (R2 < 0.45f) ? 0 : ((R2 < 0.85f) ? 1 : 2);   // 偏蓝白/白
        }
        else
        {
            // 球面均匀：Zc 在 [-1,1] 均匀 ⇒ 球面上等面积，θ 均匀
            const float Zc = RS.FRandRange(-1.f, 1.f);
            const float Th = RS.FRandRange(0.f, 2.f * PI);
            const float Ring = FMath::Sqrt(FMath::Max(0.f, 1.f - Zc * Zc));
            OutDir = FVector(FMath::Cos(Th) * Ring, FMath::Sin(Th) * Ring, Zc);
            OutSize = 700.f + 800.f * RS.FRand();                    // 亮星更大：0.08°~0.17°
            const float R2 = RS.FRand();
            OutBucket = (R2 < 0.22f) ? 0 : ((R2 < 0.72f) ? 1 : ((R2 < 0.92f) ? 2 : 3));
        }
        OutTwPhase = RS.FRand();
    }

    // ★★11-28 14:42 北斗七星(中国传统)：J2000赤经(h)/赤纬(deg) → 天球方向。
    //   i=0..6 天枢/天璇/天玑/天权/玉衡/开阳/摇光；i=7 = 北极星(勾陈一,赤纬+89.3°近北天极)。
    static FVector SEPGetBigDipperDir(int32 i)
    {
        // 北极星：几乎正对北天极，赤经无关(取0)，赤纬+89.26° ⇒ 方向≈(cos89.3, 0, sin89.3)≈正上方偏北
        if (i == 7)
        {
            const float D = FMath::DegreesToRadians(89.26f);
            return FVector(FMath::Cos(D), 0.f, FMath::Sin(D)).GetSafeNormal();
        }
        static const float RA[7]  = { 11.062f, 11.031f, 11.897f, 12.257f, 12.900f, 13.398f, 13.792f };
        static const float Dec[7] = { 61.75f,  56.38f,  53.69f,  57.03f,  55.96f,  54.93f,  49.31f };
        const int32 k = FMath::Clamp(i, 0, 6);
        const float D = FMath::DegreesToRadians(Dec[k]);
        const float A = FMath::DegreesToRadians(RA[k] * 15.f);
        return FVector(FMath::Cos(D) * FMath::Cos(A),
                       FMath::Cos(D) * FMath::Sin(A),
                       FMath::Sin(D)).GetSafeNormal();
    }

    /**
     * ★★11-26 02:59 跨世界缓存作废（**崩档修复的核心函数**）
     *   两次崩在**同一地址** 0x1e3150450，pdb 行号直指 SEPUpdateNight:1330
     *   = `IsLiveWorldObj(Cycle::StarDots)`：
     *     换图/重进存档时旧 UWorld 的 UObject 内存被整体回收，static 裸指针变野指针，
     *     IsValid() 第一步就要读对象头的 GUObjectArray 索引（+0xC）⇒ 直接 AV。
     *   旧 SEPInitNightActors 只清了月光/月亮/星壳/流星，**漏了 StarDots 一整组**，
     *   于是"退出再进图"必崩、而"首次启动"不崩 —— 这也是当初误判成 MPC 写入的原因。
     *   凡是跨世界持有的 UObject 指针，一律走这个函数清空，别再各写各的。
     */
    static void SEPClearWorldCaches()
    {
        Cycle::SkyAnchorElapsed = -1.0;   // ★11-30 08:22 换图后重新按现实日期对齐季节
        Cycle::MoonLight   = nullptr;
        Cycle::FillLight   = nullptr;
        Cycle::MoonBody    = nullptr;
        Cycle::CoronaBody  = nullptr;
        Cycle::CoronaComp  = nullptr;
        Cycle::CoronaMID   = nullptr;
        Cycle::CoronaBaseMat = nullptr;
        Cycle::EclBody     = nullptr;
        Cycle::EclComp     = nullptr;
        Cycle::EclMID      = nullptr;
        Cycle::StarSphere  = nullptr;
        Cycle::MoonMID     = nullptr;
        Cycle::StarDots    = nullptr;
        Cycle::StarDotsISM = nullptr;
        Cycle::StarMID     = nullptr;
        Cycle::StarBaseMat = nullptr;
        Cycle::StarMIDs[0] = nullptr;
        Cycle::StarMIDs[1] = nullptr;
        Cycle::StarMIDs[2] = nullptr;
        Cycle::StarMIDs[3] = nullptr;
        Cycle::StarComps.Reset();
        // 流星雨池（跨世界裸指针，必须一起清，否则换图后 AV）
        Cycle::MeteorComps.Reset();
        Cycle::MeteorBirth.Reset();
        Cycle::MeteorLife.Reset();
        Cycle::MeteorFrom.Reset();
        Cycle::MeteorTo.Reset();
        Cycle::MeteorWide.Reset();
        Cycle::MeteorLive.Reset();
        Cycle::MeteorInst.Reset();
        Cycle::MeteorHeadComps.Reset();
        Cycle::MeteorHeadInst.Reset();
        Cycle::MeteorMesh   = nullptr;
        Cycle::bRainActive  = false;
        Cycle::bMeteorRainTonight = false;
        Cycle::RainNightIdx = -999999;
    }

    /**
     * ★夜晚三件套初始化：月光 DirectionalLight + 月亮本体 + 星空球。
     * 全部夜晚可见/白天隐藏（由 SEPUpdateNight 每 tick 控制），失败只打日志不崩。
     */
    static void SEPInitNightActors(UWorld* World)
    {
        if (!World)
        {
            return;
        }
        // 同一世界已初始化 ⇒ 跳过；跨世界（换图）⇒ 旧指针作废，重新 spawn/抓新对象。
        if (Cycle::bNightActorsInited && Cycle::NightActorsInitWorld.IsValid()
            && Cycle::NightActorsInitWorld.Get() == World)
        {
            return;
        }
        Cycle::bNightActorsInited = true;
        Cycle::NightActorsInitWorld = World;
        // ★★11-26 02:59 统一走 SEPClearWorldCaches()：这里以前漏清 StarDots 一整组，
        //   换图后 SEPUpdateNight 对野指针做 IsValid ⇒ AV。
        SEPClearWorldCaches();
        Cycle::bRainActive = false;
        Cycle::bMeteorRainTonight = false;
        Cycle::RainNightIdx = -999999;
        Cycle::MeteorSpawnedTotal = 0;
        Cycle::RainNextSpawn = 0.0;
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] night actors re-init for new world"));

        // ---- ① 月光：第二个 DirectionalLight，冷蓝低强度，不勾 AtmosphereSunLight ----
        FActorSpawnParameters P;
        P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        P.Name = FName(TEXT("SEPMoonLight"));
        ADirectionalLight* Moon = World->SpawnActor<ADirectionalLight>(
            ADirectionalLight::StaticClass(), FTransform::Identity, P);
        if (Moon)
        {
            UDirectionalLightComponent* MC = Cast<UDirectionalLightComponent>(Moon->GetLightComponent());
            if (MC)
            {
                MC->SetMobility(EComponentMobility::Movable);
                // ★月光改回明显冷蓝：之前接近纯白+高亮，太阳一落就点亮天空，
                // 看起来像"太阳又升起来"。冷蓝色一眼能分辨是月光。
                MC->SetLightColor(FLinearColor(0.62f, 0.74f, 1.0f));
                MC->SetIntensity(0.f);   // 白天=0，夜晚由 SEPUpdateNight 点亮
                MC->SetCastShadows(true);
                // ★月光作为第二大气太阳(Index=1)：这样夜晚体积云/大气会被月光照亮，
                // 否则太阳落下后云全黑看不见。白天月光强度=0，不影响原太阳(Index=0)。
                MC->SetAtmosphereSunLight(true);
                MC->SetAtmosphereSunLightIndex(1);
                // ★★11-25 23:05 只留散射、不要那个"假太阳圆盘"：月光标成第二大气太阳后，
                //   SkyAtmosphere 会沿月光方向画一个带 bloom 的亮盘。
                //   盘的颜色由 AtmosphereSunDiskColorScale 控，压 0 ⇒ 盘消失，散射/云照明照旧。
                //   这样场上就只有 SEP 自建的那颗带月相的月亮。
                MC->SetAtmosphereSunDiskColorScale(FLinearColor(0.f, 0.f, 0.f, 1.f));
                Cycle::MoonLight = MC;
            }
        }
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] moon light %s"), Cycle::MoonLight ? TEXT("OK") : TEXT("FAIL"));

        // ---- ①b 黄昏/黎明补光：一盏"从天上打下来"的无阴影方向光 ----
        // ★★11-25 21:25 根因（离线算过照度曲线）：
        //   日落前后太阳俯角已经贴地平线（sin≈0），强度数字还有 0.9 但**打不到地面**
        //   （地面照度 ≈ 强度×sin(俯角)），18:00 前后地面照度掉到 0.006 ⇒ 全黑；
        //   而月光要 19:00 才满、天光底只有 0.32 ⇒ 17.9~18.4 这段空窗。
        //   解法：加一盏俯角 -70° 的无阴影暖光当"天空散射"，强度跟 DuskGlow/DawnGlow 同曲线，
        //   只在黄昏/黎明 >0，白天/深夜自动 0，不动任何原有时间逻辑。
        {
            P.Name = FName(TEXT("SEPTwilightFill"));
            ADirectionalLight* Fill = World->SpawnActor<ADirectionalLight>(
                ADirectionalLight::StaticClass(), FTransform(FRotator(-70.f, -30.f, 0.f)), P);
            if (Fill)
            {
                UDirectionalLightComponent* FC = Cast<UDirectionalLightComponent>(Fill->GetLightComponent());
                if (FC)
                {
                    FC->SetMobility(EComponentMobility::Movable);
                    FC->SetIntensity(0.f);
                    FC->SetCastShadows(false);          // 只做环境补光，不产生第二个影子
                    FC->SetAtmosphereSunLight(false);   // 不参与大气/体积云的第二光源
                    FC->SetLightColor(FLinearColor(1.0f, 0.62f, 0.42f));
                    Cycle::FillLight = FC;
                }
            }
        }
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] twilight fill %s"), Cycle::FillLight ? TEXT("OK") : TEXT("FAIL"));

        // ---- ② 月亮本体：朝向相机的**平面**（billboard）+ M_SEP_MoonLit 受光材质 ----
        // ★★11-25 23:20 ：
        //   网格仍是 /Engine/BasicShapes/Plane（billboard 最省事、UV 不会绕经度重复），
        //   但材质改成 M_SEP_MoonLit —— UV 在材质里被解释成**球面**（d=(uv-.5)*2, nz=sqrt(1-d²)），
        //   于是平面表现出的就是一颗被太阳照亮的球，相位由 N·L 实时算，不是贴图烘焙的。
        UStaticMesh* MoonMesh = LoadObject<UStaticMesh>(nullptr,
            TEXT("/Engine/BasicShapes/Plane.Plane"));
        if (MoonMesh)
        {
            // 诊断月亮网格真实尺寸（好精确调 scale/距离）
            const FBox MB = MoonMesh->GetBoundingBox();
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] moon mesh bounds size=(%.0f,%.0f,%.0f) uu"),
                MB.GetSize().X, MB.GetSize().Y, MB.GetSize().Z);
            P.Name = FName(TEXT("SEPMoonBody"));
            AStaticMeshActor* MoonActor = World->SpawnActor<AStaticMeshActor>(
                AStaticMeshActor::StaticClass(), FTransform::Identity, P);
            if (MoonActor)
            {
                UStaticMeshComponent* MC2 = MoonActor->GetStaticMeshComponent();
                MC2->SetStaticMesh(MoonMesh);
                // ★★11-25 21:12 ⇒ 定位到这就是**月亮本体**：
                //   AStaticMeshActor 默认 Static mobility，运行时 SetActorLocation 被拒 ⇒ 月亮永远停在
                //   spawn 原点，而 scale 6600 让它成了半径 ~2.97km 的巨球，玩家(1001m)正好在球内部，
                //   看到的就是"褐色坑洼巨物贴脸"。改成 Movable 后每 tick 才会被摆到玩家 +45km 方向。
                //   （同 11-25 19:04 星空球踩过的坑：要运行时 SetActorLocation 的 actor 必须 Movable。）
                MC2->SetMobility(EComponentMobility::Movable);
                // ★★11-25 23:20
                //   ⇒ 旧做法（8 相位长条图 + Emissive 均匀亮）是错的：那是个**发光圆片**，
                //     相位是贴图里画死的，明暗不随光照变化。
                //   新做法 M_SEP_MoonLit：贴图只存**满月表面反照率**（月海/环形山），
                //     相位在材质里用 UV 反推球面法线 N、与太阳方向 L 做 Lambert 点乘实时算出
                //     （N·L 的可见部分 = 月相，物理上就是这么来的），暗面留 0.012 地球反照。
                //   月全食由材质内 Eclipse 参数混成暗红（血月），不再靠 Tint 压色。
                //   加载顺序：MoonLit（正解）→ MoonPhaseAtlas（旧，兜底）→ MoonPhase（最老，兜底）。
                // ★★11-26 02:28 **包路径双写**：
                //   cook 工程 SEPWeather 的 manifest 实证包名是 `/Game/SEP/Materials/...`
                //   （因为资产放在项目 Content/SEP 下，不是 plugin），而代码一直请求 `/SEP/...`
                //   ⇒ LoadObject 命中不了 IoStore 索引，直接 SkipPackage。
                //   两个前缀都试一遍：`/SEP/` 命中"plugin 布局 cook 的容器"（如 SEP_CycleMPC），
                //   `/Game/SEP/` 命中"项目布局 cook 的容器"（SEPWeather）。谁先命中用谁。
                UMaterialInterface* MoonMat = LoadObject<UMaterialInterface>(nullptr,
                    TEXT("/SEP/Materials/M_SEP_MoonLit.M_SEP_MoonLit"));
                if (!MoonMat)
                {
                    MoonMat = LoadObject<UMaterialInterface>(nullptr,
                        TEXT("/Game/SEP/Materials/M_SEP_MoonLit.M_SEP_MoonLit"));
                }
                if (!MoonMat)
                {
                    MoonMat = LoadObject<UMaterialInterface>(nullptr,
                        TEXT("/SEP/Materials/M_SEP_MoonPhaseAtlas.M_SEP_MoonPhaseAtlas"));
                }
                if (!MoonMat)
                {
                    MoonMat = LoadObject<UMaterialInterface>(nullptr,
                        TEXT("/Game/SEP/Materials/M_SEP_MoonPhaseAtlas.M_SEP_MoonPhaseAtlas"));
                }
                if (!MoonMat)
                {
                    MoonMat = LoadObject<UMaterialInterface>(nullptr,
                        TEXT("/SEP/Materials/M_SEP_MoonPhase.M_SEP_MoonPhase"));
                }
                if (!MoonMat)
                {
                    MoonMat = LoadObject<UMaterialInterface>(nullptr,
                        TEXT("/Game/SEP/Materials/M_SEP_MoonPhase.M_SEP_MoonPhase"));
                }
                if (MoonMat)
                {
                    Cycle::MoonMID = UMaterialInstanceDynamic::Create(MoonMat, MC2);
                    MC2->SetMaterial(0, Cycle::MoonMID);
                    UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] moon phase material MID created mat=%s"),
                        *MoonMat->GetName());
                }
                else
                {
                    UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] moon phase material NOT FOUND -> default moon"));
                }
                MC2->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                MoonActor->SetActorEnableCollision(false);
                MC2->SetCastShadow(false);
                MoonActor->SetActorHiddenInGame(true);  // 白天隐藏
                Cycle::MoonBody = MoonActor;
            }
        }
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] moon body %s"), Cycle::MoonBody ? TEXT("OK") : TEXT("FAIL (mesh not found)"));

        // ---- ②-a 日食专用黑盘（★11-26 03:15 从月亮本体拆出来的）----
        //   实现上直接复制月亮那套（同 Plane mesh + 同一个月亮材质），
        //   但把 Bright 写 0 ⇒ 材质里 Emissive = colE * Bright = 0 ⇒
        //   纯黑剪影：不吃光照、不受相位影响、不吃雾的散射色（自身无发射）。
        //   它只在日食时出现，平时 hidden，位置/尺寸完全由日食几何驱动；
        //   月亮本体那边不再有任何日食代码 ⇒ 不可能再"忽大忽小"。
        if (MoonMesh && Cycle::MoonMID)
        {
            UMaterialInterface* EclBase = Cycle::MoonMID->Parent;
            if (EclBase)
            {
                P.Name = FName(TEXT("SEPEclipseBody"));
                AStaticMeshActor* EA = World->SpawnActor<AStaticMeshActor>(
                    AStaticMeshActor::StaticClass(), FTransform::Identity, P);
                if (EA)
                {
                    UStaticMeshComponent* EC = EA->GetStaticMeshComponent();
                    EC->SetStaticMesh(MoonMesh);
                    EC->SetMobility(EComponentMobility::Movable);
                    Cycle::EclMID = UMaterialInstanceDynamic::Create(EclBase, EC);
                    if (Cycle::EclMID)
                    {
                        Cycle::EclMID->SetScalarParameterValue(TEXT("Bright"), 0.f);
                        Cycle::EclMID->SetScalarParameterValue(TEXT("Phase"), 0.f);
                        Cycle::EclMID->SetScalarParameterValue(TEXT("Eclipse"), 0.f);
                        EC->SetMaterial(0, Cycle::EclMID);
                    }
                    EC->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                    EA->SetActorEnableCollision(false);
                    EC->SetCastShadow(false);
                    EA->SetActorHiddenInGame(true);
                    Cycle::EclBody = EA;
                    Cycle::EclComp = EC;
                }
            }
        }
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] eclipse body %s mid=%s"),
            Cycle::EclBody ? TEXT("OK") : TEXT("FAIL"),
            Cycle::EclMID ? TEXT("ok") : TEXT("none"));

        // ---- ②-b 日全食日冕 billboard----
        //   为什么必须单独一个平面：日冕要从月盘**外缘**一直延伸到 1.5 个半径以外，
        //   塞进月盘贴图就得把月盘缩到 UV 的 1/3，平时的月相跟着变小 —— 不值。
        //   所以用 3 倍尺寸的第二个 billboard：
        //     · 位置比月盘再远 2%（Additive 不写深度、只做深度测试 ⇒ 月盘自动挡掉中间那块）
        //     · M_SEP_Corona = ADDITIVE + UNLIT，Emissive = T_Corona.rgb * Glow * 3
        //     · 平时 Glow=0 且 actor 隐藏，只在食分爬到 0.6 以上才亮起来
        if (MoonMesh)
        {
            P.Name = FName(TEXT("SEPCoronaBody"));
            AStaticMeshActor* CoronaActor = World->SpawnActor<AStaticMeshActor>(
                AStaticMeshActor::StaticClass(), FTransform::Identity, P);
            if (CoronaActor)
            {
                UStaticMeshComponent* CC = CoronaActor->GetStaticMeshComponent();
                CC->SetStaticMesh(MoonMesh);
                CC->SetMobility(EComponentMobility::Movable);
                UMaterialInterface* CMat = LoadObject<UMaterialInterface>(nullptr,
                    TEXT("/SEP/Materials/M_SEP_Corona.M_SEP_Corona"));
                if (!CMat)
                {
                    CMat = LoadObject<UMaterialInterface>(nullptr,
                        TEXT("/Game/SEP/Materials/M_SEP_Corona.M_SEP_Corona"));
                }
                if (CMat)
                {
                    Cycle::CoronaBaseMat = CMat;
                    Cycle::CoronaMID = UMaterialInstanceDynamic::Create(CMat, CC);
                    if (Cycle::CoronaMID)
                    {
                        Cycle::CoronaMID->SetScalarParameterValue(TEXT("Glow"), 0.f);
                        CC->SetMaterial(0, Cycle::CoronaMID);
                    }
                    UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] corona material MID created mat=%s"),
                        *CMat->GetName());
                }
                else
                {
                    UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] corona material NOT FOUND (日冕不可用)"));
                }
                CC->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                CoronaActor->SetActorEnableCollision(false);
                CC->SetCastShadow(false);
                CoronaActor->SetActorHiddenInGame(true);
                Cycle::CoronaBody = CoronaActor;
                Cycle::CoronaComp = CC;
            }
        }
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] corona body %s"), Cycle::CoronaBody ? TEXT("OK") : TEXT("FAIL"));

        // ---- ③ 星空：ISM 亮点阵（★11-25 19:50 换实现）----
        //   旧实现 = 整球 + 自造材质 M_SEP_Starfield。StarDiag 证明代码层全部成立
        //   （hidden=0 nightF=1 cloud=0.20 twoSided=1 blend=3 sphereAt==playerAt）却肉眼无星，
        //   最大嫌疑是整球落到 Default Material（不透明灰球：既不出星，还把原版夜空星星一起挡了）。
        //   新实现：420 颗小亮点挂在一个 ISM 上，材质用引擎自带 EmissiveMeshMaterial + Color 参数
        //   （引擎源码 MaterialRenderProxy.h:304 FColoredMaterialRenderProxy 默认参数名 NAME_Color），
        //   自发光、不透明、不吃自定义 shader 库、不受加色混合/曝光影响 —— "看得见"最稳的一条路。
        if (!Cycle::StarDots)
        {
            UStaticMesh* DotMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
            // ★★11-25 21:40 星空"黑球"真因（游戏日志一手证据，不再猜）：
            //   LogMaterial: Warning: Material ...SEPStarDots.InstancedStaticMeshComponent_xxx.
            //     MID_EmissiveMeshMaterial_xxx missing bUsedWithInstancedStaticMeshes=True!
            //     Default Material will be used in game.
            //   ⇒ 引擎自发光材质没有 cook 出 ISM 的 shader 变体，ISM 上永远回落 Default Material，
            //     所以 420 个点是"灰/黑球"。运行时补 usage flag 没用（变体根本没编）。
            //   解法：不用 ISM，改成同一 actor 下 N 个独立 UStaticMeshComponent（普通 mesh 路径）。
            // ★★11-25 22:42 云挡不住星的**确凿根因**（一手：直接读引擎 uasset 二进制）：
            //   /Engine/EngineMaterials/EmissiveMeshMaterial 的 BlendMode = **BLEND_ADDITIVE**（15 字符枚举名）。
            //   加法混合属于 Translucency 阶段，而体积云在 DeferredShadingRenderer.cpp:3040-3052 合成、
            //   RenderTranslucency 在 3302 ⇒ 星永远画在云**之后**，深度上不可能被云挡。
            //   肥鱼口径（22:42）："那球别当天体摆位置，材质走不透明就行"；排序对体积云无效（已确认不改）。
            //   逐个 uasset 验过 blend=BLEND_Opaque + MSM_Unlit 的引擎材质，按可靠性排序：
            //     ① LevelColorationUnlitMaterial（debug 平涂，FColoredMaterialRenderProxy 就是拿它上色，参数名 Color）
            //     ② DebugEditorMaterial
            //     ③ EmissiveTexturedMaterial
            //     ④ EmissiveMeshMaterial
            static const TCHAR* StarMatCandidates[] =
            {
                TEXT("/Engine/EngineDebugMaterials/LevelColorationUnlitMaterial.LevelColorationUnlitMaterial"),
                TEXT("/Engine/EngineDebugMaterials/DebugEditorMaterial.DebugEditorMaterial"),
                TEXT("/Engine/EngineMaterials/EmissiveTexturedMaterial.EmissiveTexturedMaterial"),
                TEXT("/Engine/EngineMaterials/EmissiveMeshMaterial.EmissiveMeshMaterial"),
            };
            UMaterialInterface* EmisMat = nullptr;
            FString EmisPick = TEXT("NONE");
            int32 EmisBlend = -1;
            for (int32 Mi = 0; Mi < UE_ARRAY_COUNT(StarMatCandidates); ++Mi)
            {
                UMaterialInterface* Cand = LoadObject<UMaterialInterface>(nullptr, StarMatCandidates[Mi]);
                if (!Cand)
                {
                    UE_LOG(LogSEPEnv, Warning, TEXT("[SEPStarDots] cand[%d] NOT FOUND %s"), Mi, StarMatCandidates[Mi]);
                    continue;
                }
                // 反射读 UMaterial::BlendMode（EBlendMode: 0=Opaque 1=Masked 2=Translucent 3=Additive）
                int32 Blend = -1;
                if (UMaterial* BaseMat = Cast<UMaterial>(Cand))
                {
                    if (FByteProperty* BlendProp = FindFProperty<FByteProperty>(BaseMat->GetClass(), TEXT("BlendMode")))
                    {
                        Blend = BlendProp->GetPropertyValue_InContainer(BaseMat);
                    }
                }
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPStarDots] cand[%d] %s blend=%d"),
                    Mi, *Cand->GetName(), Blend);
                const bool bOpaque = (Blend == 0);
                if (bOpaque)
                {
                    EmisMat = Cand; EmisPick = Cand->GetName(); EmisBlend = Blend;
                    break;                       // 拿到不透明就停
                }
                if (!EmisMat)                    // 兜底：先记住第一个能加载的
                {
                    EmisMat = Cand; EmisPick = Cand->GetName(); EmisBlend = Blend;
                }
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPStarDots] mesh=%d mat=%s blend=%d (0=Opaque required)"),
                DotMesh ? 1 : 0, *EmisPick, EmisBlend);
            if (EmisMat) { Cycle::StarBaseMat = EmisMat; }
            if (DotMesh && EmisMat)
            {
                FActorSpawnParameters SP; SP.Name = FName(TEXT("SEPStarDots"));
                AActor* DotActor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SP);
                if (DotActor)
                {
                    USceneComponent* StarRoot = NewObject<USceneComponent>(DotActor, TEXT("SEPStarRoot"));
                    StarRoot->SetMobility(EComponentMobility::Movable);
                    DotActor->SetRootComponent(StarRoot);
                    StarRoot->RegisterComponent();
                    DotActor->AddInstanceComponent(StarRoot);

                    // ★★11-25 23:05 星星配色分 4 桶。一颗 MID 只有一个颜色，要"蓝白/纯白/淡黄/橙红"
                    //   混着才像真星空 ⇒ 建 4 个 MID，星点按桶分材质；重排时重新分桶 ⇒ 每晚配色也变。
                    static const FLinearColor StarTints[4] = {
                        FLinearColor(0.62f, 0.74f, 1.00f, 1.f),   // 0 蓝白（年轻热星）
                        FLinearColor(1.00f, 1.00f, 1.00f, 1.f),   // 1 纯白
                        FLinearColor(1.00f, 0.94f, 0.78f, 1.f),   // 2 淡黄
                        FLinearColor(1.00f, 0.70f, 0.46f, 1.f),   // 3 橙红（冷星）
                    };
                    TArray<FMaterialParameterInfo> VecInfos;
                    TArray<FGuid> VecIds;
                    for (int32 bi = 0; bi < 4; ++bi)
                    {
                        UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(EmisMat, DotActor);
                        const FLinearColor Col = StarTints[bi] * Cycle::StarBright;
                        // "Color" 是引擎 FColoredMaterialRenderProxy 的默认参数名（MaterialRenderProxy.h）；
                        // 换 Opaque 材质后参数名不一定还是它（EmissiveTexturedMaterial 可能叫 EmissiveColor），
                        // 所以三个常见名都显式设一遍，最后再遍历全部 vector 参数兜底。
                        M->SetVectorParameterValue(FName(TEXT("Color")), Col);
                        M->SetVectorParameterValue(FName(TEXT("EmissiveColor")), Col);
                        M->SetVectorParameterValue(FName(TEXT("Tint")), Col);
                        if (bi == 0)
                        {
                            M->GetAllVectorParameterInfo(VecInfos, VecIds);
                            for (const FMaterialParameterInfo& Info : VecInfos)
                            {
                                M->SetVectorParameterValue(Info.Name, Col);
                                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPStarDots] vector param: %s"), *Info.Name.ToString());
                            }
                        }
                        Cycle::StarMIDs[bi] = M;
                    }
                    Cycle::StarMID = Cycle::StarMIDs[1];   // 旧诊断口径（取白色那桶）

                    // ★★11-25 21:42 ：**根因是距离排序**。
                    //   30km 的星壳太近：云层在 6~16km 高，但**仰角 5° 的云离你 68km**（6km/tan5°）、
                    //   仰角 1° 的云离你 344km —— 全比 30km 的星更远 ⇒ 星星被画在云"前面"，
                    //   视觉上就是"星在天上贴着、没躲到云后面"。
                    //   解法：把星壳拉到 **500km**（仰角 0.7° 以上的云都更近，云能正常遮星），
                    //   尺寸按距离等比放大保持角直径 = 0.08°~0.17°（1080p/90°FOV 下 1~2 像素，
                    //   真正的"远方小星点"，不再是挂着的球）。亮度靠 SEP.StarBright 压泛光。
                    // ★11-25 22:45 半径提到 Cycle::StarShellRadius（重排函数共用同一值）。
                    // ★★11-25 23:05 前 170 颗压到一条**银道面**附近（更小更密）⇒ 一条银河；
                    //   其余均匀铺满全天，保证"满天星"而不是只剩一条带。
                    const float StarRadius = Cycle::StarShellRadius;
                    // ★11-28 14:43 ⇒1500颗(3倍密度,银河带比例不变)
                    const int32 StarCount = 1500;
                    constexpr int32 BigDipperCount = 8;   // ★14:42 最后8颗=北斗七星+北极星
                    FRandomStream StarRS(0x5E9A13);
                    Cycle::StarComps.Reset();
                    Cycle::StarScaleBase.Reset();
                    Cycle::StarBucket.Reset();
                    Cycle::StarTwPhase.Reset();
                    for (int32 si = 0; si < StarCount; ++si)
                    {
                        FVector Dir;
                        float S = 800.f;
                        uint8 Bucket = 1;
                        float Tw = 0.f;
                        // ★14:42 最后7颗 = 北斗七星(固定方向/更亮/白蓝色)，不参与随机撒点
                        if (si >= StarCount - BigDipperCount)
                        {
                            Dir = SEPGetBigDipperDir(si - (StarCount - BigDipperCount));
                            S = 1500.f;      // 北斗是亮星，比普通亮星(700~1500)偏大
                            Bucket = 1;      // 白
                            Tw = 0.f;
                        }
                        else
                        {
                            SEPRollStar(StarRS, si < Cycle::StarBandSlots, Dir, S, Bucket, Tw);
                        }

                        UStaticMeshComponent* SC3 = NewObject<UStaticMeshComponent>(DotActor);
                        SC3->SetMobility(EComponentMobility::Movable);
                        SC3->SetStaticMesh(DotMesh);
                        SC3->SetMaterial(0, Cycle::StarMIDs[Bucket] ? Cycle::StarMIDs[Bucket] : Cycle::StarMID);
                        SC3->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                        SC3->SetCastShadow(false);
                        SC3->SetGenerateOverlapEvents(false);
                        SC3->SetCanEverAffectNavigation(false);
                        SC3->SetupAttachment(StarRoot);
                        SC3->RegisterComponent();
                        DotActor->AddInstanceComponent(SC3);
                        SC3->SetRelativeLocation(Dir * StarRadius);
                        SC3->SetRelativeScale3D(FVector(S, S, S));
                        Cycle::StarComps.Add(SC3);
                        Cycle::StarScaleBase.Add(S);
                        Cycle::StarBucket.Add(Bucket);
                        Cycle::StarTwPhase.Add(Tw);
                    }
                    DotActor->SetActorHiddenInGame(true);
                    Cycle::StarFadeState = -1.f;    // 强制首帧按当前 fade 重写缩放
                    Cycle::StarHiddenState = -1;
                    Cycle::StarDots = DotActor;

                    // ★★11-26 05:15 流星雨：专用加法混合材质 + 32 颗组件池
                    //   旧版只有 1 颗、用星点材质（纯色球拉长）⇒ 拉出来是"均匀长条"，不像流星。
                    //   新材质 M_SEP_Meteor（Unlit+Additive）带 T_MeteorStreak 拖尾贴图，头亮尾淡。
                    {
                        UMaterialInterface* MetMat = LoadObject<UMaterialInterface>(nullptr,
                            TEXT("/SEP/Materials/M_SEP_Meteor.M_SEP_Meteor"));
                        if (!MetMat)
                        {
                            MetMat = LoadObject<UMaterialInterface>(nullptr,
                                TEXT("/Game/SEP/Materials/M_SEP_Meteor.M_SEP_Meteor"));
                        }
                        UStaticMesh* StreakMesh = LoadObject<UStaticMesh>(nullptr,
                            TEXT("/Engine/BasicShapes/Cube.Cube"));
                        if (!StreakMesh) { StreakMesh = DotMesh; }
                        Cycle::MeteorMesh = StreakMesh;

                        static const FLinearColor MeteorTints[3] = {
                            FLinearColor(1.00f, 0.98f, 0.94f, 1.f),   // 0 白
                            FLinearColor(0.74f, 0.85f, 1.00f, 1.f),   // 1 蓝白
                            FLinearColor(1.00f, 0.92f, 0.72f, 1.f),   // 2 淡黄
                        };

                        if (StreakMesh)
                        {
                            for (int32 ki = 0; ki < Cycle::MeteorPoolSize; ++ki)
                            {
                                UStaticMeshComponent* MComp = NewObject<UStaticMeshComponent>(DotActor);
                                MComp->SetMobility(EComponentMobility::Movable);
                                MComp->SetStaticMesh(StreakMesh);
                                // ★每颗独立 MID：亮度渐隐靠 Glow 参数（共用 MID 只能靠缩几何，观感差）
                                UMaterialInstanceDynamic* MMid = nullptr;
                                if (MetMat)
                                {
                                    MMid = UMaterialInstanceDynamic::Create(MetMat, DotActor);
                                    MMid->SetVectorParameterValue(FName(TEXT("Tint")), MeteorTints[ki % 3]);
                                    MMid->SetScalarParameterValue(FName(TEXT("Glow")), 6.f);
                                }
                                MComp->SetMaterial(0, MMid
                                    ? static_cast<UMaterialInterface*>(MMid)
                                    : static_cast<UMaterialInterface*>(Cycle::StarMIDs[1]));
                                MComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                                MComp->SetCastShadow(false);
                                MComp->SetGenerateOverlapEvents(false);
                                MComp->SetCanEverAffectNavigation(false);
                                MComp->SetupAttachment(StarRoot);
                                MComp->RegisterComponent();
                                DotActor->AddInstanceComponent(MComp);
                                MComp->SetRelativeScale3D(FVector(1.f, 1.f, 1.f));
                                MComp->SetVisibility(false);
                                Cycle::MeteorComps.Add(MComp);
                                Cycle::MeteorInst.Add(MMid);
                                Cycle::MeteorBirth.Add(0.0);
                                Cycle::MeteorLife.Add(1.0);
                                Cycle::MeteorFrom.Add(FVector::ZeroVector);
                                Cycle::MeteorTo.Add(FVector::ZeroVector);
                                Cycle::MeteorWide.Add(1.f);
                                Cycle::MeteorLive.Add(0);

                                // ★11-26 05:42 头块：同网格同材质，
                                //   Cube 每个面 UV 都铺满 0~1，头块很小（≈0.4°）时看到的
                                //   就是贴图前段那块最亮区域 ⇒ 天然是个亮头，不用新建材质。
                                UStaticMeshComponent* HComp = NewObject<UStaticMeshComponent>(DotActor);
                                HComp->SetMobility(EComponentMobility::Movable);
                                HComp->SetStaticMesh(StreakMesh);
                                UMaterialInstanceDynamic* HMid = nullptr;
                                if (MetMat)
                                {
                                    HMid = UMaterialInstanceDynamic::Create(MetMat, DotActor);
                                    HMid->SetVectorParameterValue(FName(TEXT("Tint")), MeteorTints[ki % 3]);
                                    HMid->SetScalarParameterValue(FName(TEXT("Glow")), 9.f);
                                }
                                HComp->SetMaterial(0, HMid
                                    ? static_cast<UMaterialInterface*>(HMid)
                                    : static_cast<UMaterialInterface*>(Cycle::StarMIDs[1]));
                                HComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                                HComp->SetCastShadow(false);
                                HComp->SetGenerateOverlapEvents(false);
                                HComp->SetCanEverAffectNavigation(false);
                                HComp->SetupAttachment(StarRoot);
                                HComp->RegisterComponent();
                                DotActor->AddInstanceComponent(HComp);
                                HComp->SetRelativeScale3D(FVector(1.f, 1.f, 1.f));
                                HComp->SetVisibility(false);
                                Cycle::MeteorHeadComps.Add(HComp);
                                Cycle::MeteorHeadInst.Add(HMid);
                            }
                        }
                        UE_LOG(LogSEPEnv, Warning,
                            TEXT("[SEPMeteor] pool=%d heads=%d mesh=%s mat=%s (fallback=%d)"),
                            Cycle::MeteorComps.Num(), Cycle::MeteorHeadComps.Num(),
                            StreakMesh ? *StreakMesh->GetName() : TEXT("NONE"),
                            MetMat ? *MetMat->GetName() : TEXT("NONE"),
                            MetMat ? 0 : 1);
                    }
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPStarDots] spawned %d components R=%.0f bright=%.1f mat=%s blend=%d vecParams=%d"),
                        Cycle::StarComps.Num(), StarRadius, Cycle::StarBright, *EmisPick,
                        EmisBlend, VecInfos.Num());
                }
            }
        }
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] star dots %s"), Cycle::StarDots ? TEXT("OK") : TEXT("FAIL"));
    }

    /**
     * ★★11-25 22:45 星空重排
     *
     * 做法：种子 = hash(存档标识) ⊕ 夜序号，用 FRandomStream 重新生成均匀球面方向，
     *      只改每颗星点的**相对位置**（球壳半径不变，方向全换）并重洗尺寸（亮星位置也变）。
     * 为什么选正午切换：Hours=12 时太阳最高 ⇒ 星空必然已隐藏，玩家看不到"整片星星瞬移"。
     * 为什么带存档 hash：同一存档的同一夜，重进游戏排布一致（可复现），
     *      不同存档 / 不同夜晚则各不相同 —— 做到"每夜一片新天空"但不随机抖动。
     */
    static void SEPReshuffleStarField(uint32 Seed, int32 NightIdx)
    {
        const int32 CN = FMath::Min(Cycle::StarComps.Num(), Cycle::StarScaleBase.Num());
        if (CN <= 0)
        {
            return;
        }
        FRandomStream RS(static_cast<int32>(Seed | 1u));   // 0 会让 FRandomStream 退化，强制非零
        // ★11-28 14:42 北斗七星每夜也变位置()：
        //   抽一个随机旋转把整勺子刚性转到新方位，形状不变但位置和朝向每晚不同。
        //   ★北极星(第8颗)是转心，不跟勺子转，固定在北天极附近。
        constexpr int32 BigDipperCount = 8;
        const int32 BDStart = CN - BigDipperCount;
        const float BDRoll  = RS.FRandRange(0.f, 2.f * PI);   // 绕Z轴转(方位)
        const float BDPitch = RS.FRandRange(-0.3f, 0.5f);      // 赤纬微调(保持在北天可见范围)
        const FRotator BDRot(FMath::RadiansToDegrees(BDPitch), FMath::RadiansToDegrees(BDRoll), 0.f);
        // ★11-28 14:50 北极星由勺口两星动态算：天璇(1)→天枢(0)连线延长2.5倍=北极星方向。
        //   ——北斗每晚转,北极星必须跟着算,不能固定。
        const FVector BD_Dubhe = BDRot.RotateVector(SEPGetBigDipperDir(0));   // 天枢(勺口外)
        const FVector BD_Merak = BDRot.RotateVector(SEPGetBigDipperDir(1));   // 天璇(勺口内)
        const FVector PolarisDir = (BD_Merak + (BD_Dubhe - BD_Merak) * 2.5f).GetSafeNormal();
        for (int32 i = 0; i < CN; ++i)
        {
            UStaticMeshComponent* C = Cycle::StarComps[i].Get();
            if (!IsValid(C))
            {
                continue;
            }
            FVector Dir;
            float S = 800.f;
            uint8 Bucket = 1;
            float Tw = 0.f;
            if (i >= BDStart)
            {
                const int32 BIdx = i - BDStart;
                // 北斗7颗：刚性旋转(形状不变,整勺子每晚转不同方位)；北极星(7)：天璇→天枢延长5倍
                Dir = (BIdx == 7) ? PolarisDir : BDRot.RotateVector(SEPGetBigDipperDir(BIdx));
                S = (BIdx == 7) ? 1700.f : 1500.f;   // 北极星最亮
                Bucket = 1;
                Tw = 0.f;
            }
            else
            {
                SEPRollStar(RS, i < Cycle::StarBandSlots, Dir, S, Bucket, Tw);
            }
            C->SetRelativeLocation(Dir * Cycle::StarShellRadius);
            // 尺寸重洗（亮星不再固定在同一批位置上）
            Cycle::StarScaleBase[i] = S;
            const float SS = S * Cycle::StarScaleK;
            C->SetRelativeScale3D(FVector(SS, SS, SS));
            // 配色也重洗（只有桶变了才换材质，免得每夜白刷 500 次）
            if (i < Cycle::StarBucket.Num() && Cycle::StarBucket[i] != Bucket)
            {
                Cycle::StarBucket[i] = Bucket;
                C->SetMaterial(0, Cycle::StarMIDs[Bucket] ? Cycle::StarMIDs[Bucket] : Cycle::StarMID);
            }
            if (i < Cycle::StarTwPhase.Num())
            {
                Cycle::StarTwPhase[i] = Tw;
            }
        }
        Cycle::StarNightIdx = NightIdx;
        Cycle::StarFadeState = -1.f;   // 强制下一帧按当前 fade 重写缩放（当晚显示时自动补上）
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPStarSky] reshuffled night=%d seed=%08X comps=%d"),
            NightIdx, static_cast<uint32>(Seed), CN);
    }

    /**
     * ★2026-11-24 天气粒子（现实规律）：雨=雨丝、雪=雪花、雷暴=闪电。
     *   用游戏本体已 cook 的 Cascade 粒子资产（AssetRegistry 按名字搜，不猜路径），
     *   跟随玩家 spawn，每 tick 按 CurWeather.Rain/Snow/Lightning 控制激活。
     *   全部文件级 static 状态，不改 .h（UHT 过时铁律）。
     */
    struct FWeatherFX
    {
        UParticleSystemComponent* Rain = nullptr;
        UParticleSystemComponent* Snow = nullptr;
        UParticleSystemComponent* Lightning = nullptr;
        bool bInited = false;
    };
    static FWeatherFX WX;

    // ★2026-11-25 04:30 原版雨 Actor（BP_RainActor，游戏本体现成，零 Niagara C++ 依赖）
    //   不走 UParticleSystemComponent 那条崩链：spawn 蓝图 Actor，原版逻辑自己下雨。
    //   World 对象铁律：不 root、IsValid+GetWorld 双检、换图靠 OnWorldBeginPlay 重建。
    static AActor* VanillaRainActor = nullptr;
    static TWeakObjectPtr<UClass> VanillaRainClass;
    static bool bVanillaRainInited = false;

    static UParticleSystem* FindParticleByName(const TCHAR* Keyword)
    {
        if (FAssetRegistryModule* ARM = FModuleManager::GetModulePtr<FAssetRegistryModule>("AssetRegistry"))
        {
            const IAssetRegistry& AR = ARM->Get();
            TArray<FAssetData> Found;
            AR.GetAllAssets(Found, true);
            for (const FAssetData& AD : Found)
            {
                const FString Name = AD.AssetName.ToString();
                if (Name.Contains(Keyword))
                {
                    UObject* O = AD.GetAsset();
                    if (UParticleSystem* PS = Cast<UParticleSystem>(O)) return PS;
                }
            }
        }
        return nullptr;
    }

    // ======================================================================
    // ★2026-11-25 04:30 原版雨：spawn /Game/.../BP_RainActor（蓝 class，LoadClass 按名字）
    // ======================================================================
    static void SEPInitVanillaRain(UWorld* World, bool bForce = false)
    {
        if (!World || (bVanillaRainInited && !bForce)) return;
        bVanillaRainInited = true;

        if (!VanillaRainClass.IsValid())
        {
            VanillaRainClass = LoadClass<AActor>(nullptr,
                TEXT("/Game/FactoryGame/VFX/World/Weather/BP_RainActor.BP_RainActor_C"));
        }
        if (!VanillaRainClass.IsValid())
        {
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPRain] BP_RainActor_C NOT FOUND (class path mismatch)"));
            return;
        }
        FActorSpawnParameters P;
        P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        VanillaRainActor = World->SpawnActor<AActor>(VanillaRainClass.Get(), FTransform::Identity, P);
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPRain] spawned=%d class=%s"),
            VanillaRainActor ? 1 : 0, *VanillaRainClass->GetName());
    }

    static void SEPUpdateVanillaRain(float Rain, const FVector& PlayerLoc, UWorld* World)
    {
        if (!IsValid(VanillaRainActor) || !World) return;
        // World 不匹配（换图残留）⇒ 不碰，等 OnWorldBeginPlay 重建
        const UWorld* ActorWorld = VanillaRainActor->GetWorld();
        if (ActorWorld && ActorWorld != World) return;
        // 跟随玩家（Actor 级 SetActorLocation 安全，不碰组件父级变换）
        VanillaRainActor->SetActorLocation(FVector(PlayerLoc.X, PlayerLoc.Y, PlayerLoc.Z + 2000.f));
        // 按雨强度显隐（原版 BP 自己控制 Niagara 播放）
        VanillaRainActor->SetActorHiddenInGame(Rain <= 0.1f);
    }

    // ★2026-11-25 03:56 止血开关：天气粒子反复在悬垂组件上调 SetRelative/Location 崩
    //   。且游戏本体无降雪粒子（P_SnowJumpPad 是跳板误命中）。
    //   天气视觉交给已工作的 MPC 雾/光照。★以后要做真降雪：单独 cook 粒子 + 把此开关改 true。
    static const bool bEnableWeatherFX = false;

    static void SEPInitWeatherFX(UWorld* World, bool bForce = false)
    {
        if (!bEnableWeatherFX || !World) return;
        if (WX.bInited && !bForce) return;
        // ★换图/强制重建：旧组件属于旧 Pawn/World，引用直接丢弃（IsValid 挡 GC，不强清活对象）
        WX.Rain = WX.Snow = WX.Lightning = nullptr;
        WX.bInited = true;
        APawn* Pawn = UGameplayStatics::GetPlayerPawn(World, 0);
        if (!Pawn)
        {
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWeatherFX] no pawn, skip"));
            return;
        }
        // 雨/雪/闪电粒子候选名（游戏本体 utoc 一手确认存在）
        static const TCHAR* RainNames[] = { TEXT("Rain_Light"), TEXT("RainMist"), TEXT("Rain_LAC") };
        static const TCHAR* SnowNames[] = { TEXT("Snowflakes"), TEXT("Snow_Small"), TEXT("P_Snow") };
        static const TCHAR* LightNames[] = { TEXT("Lightning"), TEXT("Weather_Thunderstorm") };

        auto SpawnFX = [&](const TCHAR** Names, int32 Count, const TCHAR* Label) -> UParticleSystemComponent*
        {
            for (int32 i = 0; i < Count; ++i)
            {
                UParticleSystem* PS = FindParticleByName(Names[i]);
                if (!PS) continue;
                // ★天气粒子必须放世界高空、朝下喷，不能挂玩家 Pawn（挂身上=糊脸+跟视角转）。
                //   Outer 用 World 不依赖 Pawn 生命周期（换图 GC 时 IsValid 双检清引用）。
                UParticleSystemComponent* C = NewObject<UParticleSystemComponent>(World);
                C->SetTemplate(PS);
                C->RegisterComponent();
                C->SetAutoActivate(false);
                // 不 attach：世界坐标独立，每帧由 SEPUpdateWeatherFX 摆到玩家上方高空。
                // 旋转 180°绕X：P_SnowJumpPad 之类向上喷的粒子翻转成向下落。
                C->SetRelativeRotation(FRotator(180.f, 0.f, 0.f));  // 无 attach parent，Relative==World
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWeatherFX] %s FX = %s"),
                    Label, *PS->GetName());
                return C;
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWeatherFX] %s FX NOT FOUND"), Label);
            return nullptr;
        };
        WX.Rain = SpawnFX(RainNames, 3, TEXT("rain"));
        WX.Snow = SpawnFX(SnowNames, 3, TEXT("snow"));
        WX.Lightning = SpawnFX(LightNames, 2, TEXT("lightning"));
    }

    /**
     * ★★11-26 06:00 天气粒子 v2（雨 / 雪 / 闪电）——**自建实例池**，不依赖原版资产
     *
     * 为什么不复用原版：
     *   · 原版雨是 Niagara（/Game/FactoryGame/VFX/World/Weather/Niagara/NS_Rain），
     *     要驱动就得引 UNiagaraComponent ⇒ 模块要加 "Niagara" 依赖；本机 UBT 跑不起来
     *     （VS 检测失败），链接 rsp 是旧的不含 Niagara.lib ⇒ 加依赖必 LNK2019。
     *   · 原版 BP_Weather_* 会崩（AFGWeatherReaction::BeginPlay，11-24 已判死刑）。
     *   · 游戏本体也没有降雪资产（是热带星球），只能自己做。
     *
     * 做法：一个跟随玩家的 Actor + 两个 ISM 四边形池 + 一个闪电面片。
     *   雨：700 根细长条（本地 Y 轴拉长），沿"风向下压"方向高速下落，绕视角朝向；
     *   雪：320 个柔光点，慢速飘落 + 横向摆动；
     *   闪电：远方天空一条自建折线闪电贴图，0.5s 内闪几下，配合 Bloom。
     * 强度全部来自 CurWeather（Rain/Snow/Lightning），数量与亮度线性缩放。
     */
    struct FSEPWeatherParticles
    {
        // ★★11-26 11:3x 【崩溃根因】换图后这里留着**上一张图的裸 actor 指针**。
        //   现场证据（FactoryGame.log 03:31:51，EXCEPTION_ACCESS_VIOLATION @ 0xffffffffffffffff）：
        //   进海图 → 退回主菜单 → 再进海图 ⇒ OnWorldBeginPlay → SEPInitWeatherParticles:1713
        //   的 `IsValid(WXP.Root) && WXP.Root->GetWorld()` 直接崩。
        //   原因：AActor 属于 ECS 世界，世界拆掉后对象被 GC，**裸指针既不能解引用、IsValid 也不可靠**
        //   （内存被回收/复用后 IsValid 会假阳性），GetWorld() 里顺着 -1 的 Outer 读就 AV 在 -1。
        //   修法：① 这里全部改 TWeakObjectPtr（GC 后 .Get() 自动返回 null，绝对安全）；
        //        ② 子系统 Deinitialize 里主动清空整池（见 SEPResetWeatherParticles）；
        //        ③ Tick 里只用 .Get() 出来的局部指针。
        TWeakObjectPtr<AActor> Root;                 // 跟随玩家（雨雪用本地坐标）
        TWeakObjectPtr<UWorld> OwnerWorld;           // 这批粒子属于哪个世界（换图判定用）
        UInstancedStaticMeshComponent* RainISM = nullptr;
        UInstancedStaticMeshComponent* SnowISM = nullptr;
        UMaterialInstanceDynamic* RainMID = nullptr;
        UMaterialInstanceDynamic* SnowMID = nullptr;
        TWeakObjectPtr<AActor> BoltActor;            // 闪电面片（世界坐标独立，面向相机）
        UStaticMeshComponent* BoltComp = nullptr;
        UMaterialInstanceDynamic* BoltMID = nullptr;
        // ★11-26 06:2x ：闪电本体在 90~130m 外，常被厂房/地形挡掉，
        //   而且只有 0.5 秒。补一层"贴镜头的天空闪光"（大面片 + 柔和光斑贴图，ADDITIVE）：
        //   镜头前 6m、正对视线、尺寸 60m ⇒ 相当于全屏一次性提亮，隔着建筑也能感知到打雷。
        UStaticMeshComponent* FlashComp = nullptr;
        UMaterialInstanceDynamic* FlashMID = nullptr;
        TArray<FVector> RainPos;                     // 本地偏移
        // ★★11-26 07:0x ：旧水花是**独立随机撒点**，跟雨丝毫无关系
        //   （雨丝还在半空、别处却已经溅起水花）⇒ 必须由**雨丝真的落到地面那一刻**触发。
        //   每条雨丝缓存自己正下方的地面世界 Z（重生/初始化时打一次射线），落下穿过即溅。
        TArray<float> RainGroundZ;                   // 该雨丝正下方地面 Z（仅 RainGroundOK=1 有效）
        TArray<uint8> RainGroundOK;                  // 0 = 没有可用地面（远处/无碰撞）⇒ 落到底重生
        TArray<FVector> SnowPos;
        TArray<float> SnowPhase;
        TArray<float> SnowSize;
        // ★11-26 06:53 落地水花（原版有 `MI_RainSplat` + `TX_RainFlipBook4x4_N` 那一套，我们自建）
        UInstancedStaticMeshComponent* SplashISM = nullptr;
        UMaterialInstanceDynamic* SplashMID = nullptr;
        TArray<FVector> SplashPos;                   // 命中点（世界坐标）
        TArray<float> SplashAge;                     // <0 = 槽位空闲
        TArray<float> SplashSize;                    // 满扩散半径（米）
        int32 SplashCursor = 0;                      // 空闲槽游标（事件驱动后每帧可能溅十几个）
        // ★★11-26 07:40 地面积雪：
        //   雨有落地水花，雪对应的落地表现就是**积雪**。按 3m 网格在玩家周围铺"雪斑"
        //   （Masked 白材质，受光照），按雪强慢慢长满、雪停后慢慢化掉。
        //   网格对齐世界坐标 ⇒ 玩家走动时已铺的斑不会跳；槽位环形复用，旧格自动回收。
        UInstancedStaticMeshComponent* CoverISM = nullptr;
        UMaterialInstanceDynamic* CoverMID = nullptr;
        bool  bCoverLit = false;                     // true = 受光 Masked 材质，false = ADDITIVE 兜底
        TArray<FVector> CoverPos;                    // 雪斑中心（已抬几毫米防 z-fighting）
        TArray<float> CoverAmt;                      // 积累量 0..1（0 = 空槽）
        TArray<float> CoverSize;                     // 满尺寸（米）
        TMap<FIntPoint, int32> CoverCells;           // 格 → 槽
        TArray<FIntPoint> CoverCellOf;               // 槽 → 格（回收时反查）
        int32 CoverNextSlot = 0;                     // 环形推进
        float CoverCleanAcc = 0.f;                   // 远处格清理节流
        bool  bInited = false;
        int32 LastRainN = -1;
        int32 LastSnowN = -1;
        UStaticMesh* Mesh = nullptr;                 // Plane（懒重建闪电时要用）
        float BoltShow = 0.f;                        // >0 = 正在闪（剩余秒）
        float BoltNext = 2.f;                        // 距下一次闪电（首闪快一点）
        float BoltDiag = 0.f;                        // 5 秒一次的状态日志节流
        FVector BoltDir = FVector(1.f, 0.f, 0.f);    // 闪电方位（单位向量，水平）
        float BoltDist = 20000.f;                    // 云内闪水平距离（uu，160~300m）
        float BoltDur  = 0.8f;                       // 本次闪电总时长
        float BoltSeed = 0.f;
    };
    static FSEPWeatherParticles WXP;

    // ★★11-26 06:43 的根因：
    //   旧版 Z 到盒底 **和** XY 出界 都走同一个重生分支 → 全部塞到 `PlayerLoc.Z + WxBoxTop`
    //   这**同一个高度**。于是：
    //     · 玩家一走动（XY 出界）→ 一批雨丝同时被扔回盒顶同一平面 ⇒ 一整片齐刷刷落下；
    //     · 玩家一上下（Z 越界）→ 同样；
    //     · 且这些雨丝之后下落速度/行程完全相同 ⇒ 相位永远锁死，片与片之间就是"间隔时间"。
    //   修法：① XY 出界只做**环回**（挪到对侧，Z 不动）
    //        ② 只有真的落到底才重生到盒顶，各雨丝相位天然独立
    //        ③ Z 重生高度带随机抖动（见 SEPUpdateWeatherParticles）⇒ 同帧重生的也不会齐平
    //   11-26 08:18 进一步按彻底去掉"整池平移"方案。

    // ★★11-26 06:2x ：
    //   旧盒 ±36m / 顶 24m ⇒ 36m 外一滴雨都没有，一眼就能看到"雨幕的圆边界"；
    //   而且雨丝宽 3.5cm，超过 ~25m 就掉到亚像素，被 TAA 抹成闪烁 ⇒ 观感"断断续续"。
    //   新：盒 ±110m / 顶 60m / 脚 14m，数量同比放大，并做**半径偏置撒点**（近密远疏），
    //      远处靠"距离自适应宽/长"补可见度（见 SEPUpdateWeatherParticles）。
    static constexpr int32 WxRainMax = 9000;
    // ★★11-26 08:16 ：旧 6200 ⇒ snow=0.6 只有 3720 颗，
    //   380m 半径摊开就是"稀稀拉拉的小白点"。拉到与雨同量级（9000），密度观感才对得上。
    static constexpr int32 WxSnowMax = 9000;
    // ★★11-26 23:16 ：水平半径扩到 **600m**。
    //   半径从 380→600（面积 2.5 倍），靠近处密度靠半径偏置指数 2.8 保住，远处稀薄覆盖。
    static constexpr float WxBoxBaseR = 60000.f; // 水平半径 600m（× 现场倍率）
    static float WxRangeMul = 1.f;               // 现场旋钮 SEP.WxRange（0.2~3）
    static float WxBoxR() { return WxBoxBaseR * WxRangeMul; }
    static constexpr float WxBoxTop  = 10000.f;  // 雨：头顶 100m（雨 48m/s，2 秒落地）
    // ★★11-26 23:22 雪高度：造景建筑最低 600m ⇒ 雪必须从建筑顶上方落。
    //   700m（比最低建筑高 100m），否则雪会从建筑半腰凭空出现。
    //   （之前误改成 25m 已撤销；雨仍用 WxBoxTop=100m，雨速 48m/s 够快。）
    static constexpr float WxSnowBoxTop = 70000.f; // 雪：头顶 700m
    static constexpr float WxBoxLow  = -2000.f;  // 脚下 20m
    // 半径偏置指数：r = R*u^k。k>1 ⇒ 近处密、远处疏（全均匀的话近处会稀得不真实）
    // ★★11-26 23:42 ：旧 2.8 让 9000 雪花 99% 落在玩家脚下几十米
    //   （pow(u,2.8) 把均匀分布压向 0）⇒ 600m 半径形同虚设，屏幕上成一条竖直白带。
    //   降到 1.2 让粒子铺开；现场旋钮 SEP.WxBias（0.5~3, 默认1.2）。
    static float WxRadBias = 1.2f;

    // ★11-26 06:53 落地水花
    //   原版用 Niagara + `MI_RainSplat` + `TX_RainFlipBook4x4_N`（4×4 序列帧）。
    //   我们自建 ISM，材质直接复用 M_SEP_Snow（柔和径向光斑 = 水花扩散），不需要新 cook 资产。
    //   ★★07:0x 改成**事件驱动**：只有雨丝真落到地面那一帧才在这个落点溅一朵，
    //   不再按 260/s 随机撒。
    static constexpr int32 WxSplashMax = 420;
    static constexpr float WxSplashLife = 0.32f;   // 单个水花寿命
    static constexpr float WxSplashNear = 3500.f;  // 只溅相机 35m 内的（更远的看不清、白占池）
    static constexpr float WxGroundNear = 5000.f;  // 只对玩家 50m 内的雨丝做落地射线（省开销）

    // ★★11-26 07:40 地面积雪
    //   3m 网格铺雪斑（斑比格稍大、边缘轻微重叠），按雪强逐格长出、雪停 12s 化完。
    //   Masked 材质有深度写入 ⇒ 不会像半透明那样排序闪；格对齐世界坐标 ⇒ 走动不闪。
    // ★11-26 23:38 雪斑扩到玩家视野（600m）：格放大到 10m、槽 4000，
    //   半径/尺寸现场旋钮 SEP.WxCoverRad / SEP.WxCoverSize 可调，避免写死。
    static constexpr int32 WxCoverMax  = 4000;
    static float WxCoverRad  = 60000.f;  // 600m（可见窗口与粒子一致）
    static constexpr int32 WxCoverGrid = 1000;    // 格 10m（600m/10m=60²=3600 格 < 4000 槽）
    static float WxCoverSize = 11.0f;    // 单块 11m（比格大 ⇒ 连成片）
    static constexpr float WxCoverGrow = 1.8f;     // 从 0 长满的秒数
    static constexpr float WxCoverMelt = 12.f;     // （旧）雪停后化完秒数——已被日出融化取代
    static constexpr float WxCoverMeltSunrise = 60.f; // ★11-26 日出后缓慢消散：60 秒化完
    static constexpr int32 WxCoverTracePerFrame = 8;  // 每帧最多打几条落地射线

    // ★★11-26 23:35 肥鱼方案：雪线 SnowLineZ 单点（文件级 static，不碰 .h 避开 UHT C2143）
    //   雪线 = 全图最高建造物顶 Z - 350m；只在 SnowLineZ 变化时才重建雪斑候选池。
    static float GSnowLineZ = -1e9f;   // 无效初值，首帧强制算
    static bool  bSnowLineDirty = true;     // 建造/拆除事件置 true（本版靠限频扫描兜底）
    static float GSnowScanAcc = 0.f;        // 限频扫描累加器
    static constexpr float SNOW_SCAN_INTERVAL = 5.f;  // ★11-26 23:43 5 秒扫一次（原2秒重建太频繁）
    static constexpr float SNOW_LINE_BELOW_TOP = 35000.f; // 雪线在最高顶下方 350m
    static constexpr float SNOW_SLOPE_MIN_NZ = 0.55f;     // 法线 Z<0.55（陡面）不积雪

    /** 扫全图所有 AFGBuildable 取最高顶 Z（原版建造物 = 玩家搭的平台）。
     *  ★ABI 铁律：用 GetAllActorsOfClass，不用 TActorIterator（520140 走接口遍历会崩）。 */
    static float SEPFindHighestBuildableTopZ(UWorld* World)
    {
        if (!World) { return -1e9f; }
        TArray<AActor*> Buildables;
        UGameplayStatics::GetAllActorsOfClass(World, AFGBuildable::StaticClass(), Buildables);
        float Highest = -1e9f;
        for (AActor* A : Buildables)
        {
            if (!IsValid(A)) { continue; }
            FVector Origin, Extent;
            A->GetActorBounds(false, Origin, Extent);
            const float TopZ = Origin.Z + Extent.Z;
            if (TopZ > Highest) { Highest = TopZ; }
        }
        return Highest;
    }
    // ★★11-26 06:30 速度回落到真实区间（旧值慢的真正原因是 0.1s 定时器 + 每帧 Dt，见
    // ★★11-26 07:2x + "暴雨的话速度是很快的"：
    //   26 m/s 是真实雨滴终端速度，但游戏里没有透视参照物、人眼又靠**拖影长度**判断速度，
    //   所以看着就是"飘"。现在：① 暴雨基准提到 48 m/s；② 速度跟着雨强走
    //   （小雨 0.55x ≈ 26 m/s 慢慢飘、暴雨 1.0x = 48 m/s 砸下来）；③ 雨丝同步加长到 2.0m。
    //   现场可调 `SEP.WxSpeed <10~110>`（m/s，指暴雨档）。
    static float WxRainSpeed = 4800.f;           // 48 m/s（暴雨档）
    static constexpr float WxRainLen   = 200.f;  // 雨丝长 2.0m（暴雨再 ×1.15）
    static constexpr float WxRainWid   = 3.5f;   // 雨丝宽 3.5cm（5.5 太粗，加法叠起来像光柱）
    // ★★11-26 06:12 现场旋钮（SEP.WxDensity / SEP.WxLen），避免每调一次都要重编译
    static float WxDensity = 1.f;                // 雨/雪数量倍率 0.1~3
    static float WxLenMul  = 1.f;                // 雨丝长度倍率 0.3~3
    // ★★11-26 07:55 ：雪花 10~24cm + Glow 0.72 在**雪天灰白背景**上
    //   几乎加成不出来（ADDITIVE 材质 = 背景 + 光，背景已经亮到 0.7 就白搭），
    //   而且 2200 个撒在 ±110m×74m 的盒子里密到看不出来。⇒ 尺寸/亮度/数量一起提，
    //   并给两个现场旋钮自己调（`SEP.WxSnow` 尺寸、`SEP.WxSnowGlow` 亮度）。
    static float WxSnowSizeMul = 1.f;            // 雪花尺寸倍率 0.3~3
    static float WxSnowGlowMul = 1.f;            // 雪花亮度倍率 0.2~3

    static void SEPInitWeatherParticles(UWorld* World, bool bForce = false)
    {
        if (!World) return;
        if (WXP.bInited && !bForce) return;

        // 换图/强制重建：只销毁**属于当前世界**的自家 actor（别去 Destroy 旧世界的 actor）
        // ★11-26 11:3x 只用弱引用的 .Get()：世界拆掉后这里拿到的是 null，绝不解引用野指针。
        if (AActor* OldRoot = WXP.Root.Get())
        {
            if (IsValid(OldRoot) && OldRoot->GetWorld() == World) { OldRoot->Destroy(); }
        }
        if (AActor* OldBolt = WXP.BoltActor.Get())
        {
            if (IsValid(OldBolt) && OldBolt->GetWorld() == World) { OldBolt->Destroy(); }
        }
        WXP = FSEPWeatherParticles();

        UStaticMesh* Quad = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
        if (!Quad)
        {
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxP] Plane mesh NOT FOUND -> weather particles disabled"));
            return;
        }
        auto LoadMat = [](const TCHAR* Name) -> UMaterialInterface*
        {
            UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr,
                *FString::Printf(TEXT("/SEP/Materials/%s.%s"), Name, Name));
            if (!M)
            {
                M = LoadObject<UMaterialInterface>(nullptr,
                    *FString::Printf(TEXT("/Game/SEP/Materials/%s.%s"), Name, Name));
            }
            return M;
        };
        UMaterialInterface* RainBase = LoadMat(TEXT("M_SEP_Rain"));
        UMaterialInterface* SnowBase = LoadMat(TEXT("M_SEP_Snow"));
        UMaterialInterface* BoltBase = LoadMat(TEXT("M_SEP_Bolt"));

        FActorSpawnParameters P;
        P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

        // ---- 雨雪根（跟随玩家，本地坐标做循环，不碰世界坐标换算）----
        AActor* Root = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, P);
        if (!Root) { UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxP] root spawn FAILED")); return; }
        USceneComponent* RC = NewObject<USceneComponent>(Root, TEXT("SEPWxRoot"));
        RC->SetMobility(EComponentMobility::Movable);
        RC->RegisterComponent();
        Root->SetRootComponent(RC);
        Root->AddInstanceComponent(RC);
        WXP.Root = Root;
        WXP.OwnerWorld = World;   // ★11-26 11:3x 记下归属世界（Deinitialize 只清本世界的那批）

        auto MakeISM = [&](const TCHAR* CompName, UMaterialInterface* Base,
                           UMaterialInstanceDynamic*& OutMID) -> UInstancedStaticMeshComponent*
        {
            if (!Base) { return nullptr; }
            UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(Root, CompName);
            C->SetMobility(EComponentMobility::Movable);
            C->SetStaticMesh(Quad);
            UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Base, Root);
            C->SetMaterial(0, MID);
            C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            C->SetCastShadow(false);
            C->SetGenerateOverlapEvents(false);
            C->SetCanEverAffectNavigation(false);
            C->SetMobility(EComponentMobility::Movable);
            C->SetupAttachment(RC);
            C->RegisterComponent();
            Root->AddInstanceComponent(C);
            OutMID = MID;
            return C;
        };
        WXP.Mesh = Quad;
        WXP.RainISM = MakeISM(TEXT("SEPWxRain"), RainBase, WXP.RainMID);
        WXP.SnowISM = MakeISM(TEXT("SEPWxSnow"), SnowBase, WXP.SnowMID);
        // ★落地水花：复用雪花材质（柔和光斑），贴地水平铺开
        WXP.SplashISM = MakeISM(TEXT("SEPWxSplash"), SnowBase, WXP.SplashMID);
        // ★★11-27 00:55 。
        //   整段地面积雪 ISM 停用（#if 0 保留代码备查，想恢复把 0 改成 1）。
        //   后面所有 `if (WXP.CoverISM && ...)` 段（雪线扫描/铺斑/融化）随之全部跳过。
#if 0
        // ★地面积雪：优先用白色 Masked 受光材质（M_SEP_SnowCover）；
        //   打容器在本机崩了（UnrealPak IoStore 序列化 EXCEPTION_ACCESS_VIOLATION，
        //   单包也崩、换盘/禁压缩/全量重 cook 都无效）⇒ 暂时回落用雪花那套 ADDITIVE 材质，
        //   零新增资产也能"地上一片片泛白"。真材质以后容器修好再切回来。
        if (UMaterialInterface* CoverBase = LoadMat(TEXT("M_SEP_SnowCover")))
        {
            WXP.CoverISM = MakeISM(TEXT("SEPWxCover"), CoverBase, WXP.CoverMID);
            WXP.bCoverLit = true;
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxCover] using lit Masked material"));
        }
        else
        {
            // ★★11-27 00:50 地基没积雪根因：M_SEP_SnowCover 没 cook 进容器，
            //   旧版直接回落 M_SEP_Snow（ADDITIVE 径向光斑=水花材质），亮地面上根本不显。
            //   这里插一级引擎内置受光材质（一定存在、无需 cook），做白色不透明雪斑。
            UMaterialInterface* EngineWhite = nullptr;
            // ① 先按名字搜原版雪/冰材质（游戏本体有雪地群系，一定有受光的白色材质）
            if (FModuleManager::Get().IsModuleLoaded(TEXT("AssetRegistry")))
            {
                FAssetRegistryModule& ARM = FModuleManager::GetModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
                TArray<FAssetData> Assets;
                ARM.Get().GetAllAssets(Assets, true);
                for (const FAssetData& A : Assets)
                {
                    const FString N = A.AssetName.ToString();
                    if ((N.Contains(TEXT("Snow")) || N.Contains(TEXT("snow"))) &&
                        A.AssetClassPath.GetAssetName() == FName(TEXT("MaterialInterface")))
                    {
                        EngineWhite = Cast<UMaterialInterface>(A.GetAsset());
                        if (EngineWhite) break;
                    }
                }
            }
            // ② 兜底引擎内置材质
            if (!EngineWhite)
            {
                EngineWhite = LoadObject<UMaterialInterface>(nullptr,
                    TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
            }
            if (EngineWhite)
            {
                WXP.CoverISM = MakeISM(TEXT("SEPWxCover"), EngineWhite, WXP.CoverMID);
                WXP.bCoverLit = true;
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxCover] using ENGINE lit fallback (white opaque)"));
            }
            else if (SnowBase)
            {
                WXP.CoverISM = MakeISM(TEXT("SEPWxCover"), SnowBase, WXP.CoverMID);
                WXP.bCoverLit = false;
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxCover] all lit materials missing -> additive fallback"));
            }
        }
#endif // 11-27 积雪停用

        // ---- 池初始化（位置随机撒在玩家周围的一个盒子里）----
        // ★11-26 07:0x 旧版固定撒在世界原点：玩家只要不在原点（几乎总是），
        //   重建后要等雨丝落到底、在玩家周围重生才聚过来 ⇒ 前 2~3 秒"没雨/半空才有雨"。
        FVector PoolCenter = FVector::ZeroVector;
        // ★11-26 08:12 撒点基准必须和 Z 锚点同源（锚点用相机 Z）：先用相机，其次 Pawn。
        if (APlayerCameraManager* CM0 = UGameplayStatics::GetPlayerCameraManager(World, 0))
        {
            PoolCenter = CM0->GetCameraLocation();
        }
        if (PoolCenter.IsNearlyZero())
        {
            if (APawn* P0 = UGameplayStatics::GetPlayerPawn(World, 0)) { PoolCenter = P0->GetActorLocation(); }
        }
        // 极坐标 + 半径偏置：近处密、远处疏（远处由距离自适应尺寸补可见度）
        auto RandBox = [](const FVector& Center) -> FVector
        {
            const float Ang = FMath::FRandRange(0.f, 2.f * PI);
            const float R   = WxBoxR() * FMath::Pow(FMath::FRand(), WxRadBias);
            return FVector(Center.X + FMath::Cos(Ang) * R,
                           Center.Y + FMath::Sin(Ang) * R,
                           Center.Z + FMath::FRandRange(WxBoxLow, WxBoxTop));
        };
        // ★11-26 23:18 雪专用初始化：高度上限用 WxSnowBoxTop（25m），避免首帧雪焊在 100m 高空慢慢飘
        auto RandSnowBox = [](const FVector& Center) -> FVector
        {
            const float Ang = FMath::FRandRange(0.f, 2.f * PI);
            const float R   = WxBoxR() * FMath::Pow(FMath::FRand(), WxRadBias);
            return FVector(Center.X + FMath::Cos(Ang) * R,
                           Center.Y + FMath::Sin(Ang) * R,
                           Center.Z + FMath::FRandRange(WxBoxLow, WxSnowBoxTop));
        };
        if (WXP.RainISM)
        {
            for (int32 i = 0; i < WxRainMax; ++i)
            {
                WXP.RainPos.Add(RandBox(PoolCenter));
                WXP.RainGroundZ.Add(0.f);
                WXP.RainGroundOK.Add(0);          // 0 = 还没算过，重生时补算
                WXP.RainISM->AddInstance(FTransform(FRotator::ZeroRotator, WXP.RainPos[i],
                    FVector(0.f, 0.f, 0.f)), /*bWorldSpace*/ false);
            }
        }
        if (WXP.SnowISM)
        {
            for (int32 i = 0; i < WxSnowMax; ++i)
            {
                WXP.SnowPos.Add(RandSnowBox(PoolCenter));
                WXP.SnowPhase.Add(FMath::FRandRange(0.f, 2.f * PI));
                // ★★11-26 08:16 对齐雨粒子：
                //   旧 22~50cm 在 20m 外就剩 2~3px，显示器上看着就是噪点。放大到 35~80cm，
                //   近处能看出是"片"，远处靠透视自然收小（不再整体放大，保住近大远小）。
                WXP.SnowSize.Add(FMath::FRandRange(0.35f, 0.80f));
                WXP.SnowISM->AddInstance(FTransform(FRotator::ZeroRotator, WXP.SnowPos[i],
                    FVector(0.f, 0.f, 0.f)), false);
            }
        }
        // 水花池：全部预建实例、缩放 0 隐藏，靠 Age<0 标记空闲
        if (WXP.SplashISM)
        {
            for (int32 i = 0; i < WxSplashMax; ++i)
            {
                WXP.SplashPos.Add(FVector::ZeroVector);
                WXP.SplashAge.Add(-1.f);
                WXP.SplashSize.Add(0.25f);
                WXP.SplashISM->AddInstance(FTransform(FRotator::ZeroRotator,
                    FVector::ZeroVector, FVector::ZeroVector), false);
            }
        }
        // 积雪池：同样预建实例、缩放 0 隐藏，Amt=0 表示空槽
        if (WXP.CoverISM)
        {
            for (int32 i = 0; i < WxCoverMax; ++i)
            {
                WXP.CoverPos.Add(FVector::ZeroVector);
                WXP.CoverAmt.Add(0.f);
                WXP.CoverSize.Add(WxCoverSize);
                WXP.CoverCellOf.Add(FIntPoint(INT32_MIN, INT32_MIN));
                WXP.CoverISM->AddInstance(FTransform(FRotator::ZeroRotator,
                    FVector::ZeroVector, FVector::ZeroVector), false);
            }
        }

        // ---- 闪电面片（独立 actor，世界坐标，远方天空）----
        AActor* Bolt = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, P);
        if (Bolt)
        {
            USceneComponent* BC = NewObject<USceneComponent>(Bolt, TEXT("SEPWxBoltRoot"));
            BC->SetMobility(EComponentMobility::Movable);
            BC->RegisterComponent();
            Bolt->SetRootComponent(BC);
            Bolt->AddInstanceComponent(BC);

            UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(Bolt, TEXT("SEPWxBolt"));
            Comp->SetMobility(EComponentMobility::Movable);
            Comp->SetStaticMesh(Quad);
            if (BoltBase)
            {
                UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(BoltBase, Bolt);
                Comp->SetMaterial(0, MID);
                WXP.BoltMID = MID;
            }
            Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Comp->SetCastShadow(false);
            Comp->SetGenerateOverlapEvents(false);
            Comp->SetCanEverAffectNavigation(false);
            Comp->SetupAttachment(BC);
            Comp->RegisterComponent();
            Bolt->AddInstanceComponent(Comp);
            Comp->SetVisibility(false);
            WXP.BoltActor = Bolt;
            WXP.BoltComp = Comp;

            // ★11-26 06:2x 天空闪光层：挂在这台 actor 的 root 上会跟着闪电朝向转，
            //   所以单独建组件、每帧用世界变换贴到镜头正前方（见 Update 里的闪段）。
            if (SnowBase)
            {
                UStaticMeshComponent* FC = NewObject<UStaticMeshComponent>(Bolt, TEXT("SEPWxFlash"));
                FC->SetMobility(EComponentMobility::Movable);
                FC->SetStaticMesh(Quad);
                UMaterialInstanceDynamic* FMID = UMaterialInstanceDynamic::Create(SnowBase, Bolt);
                FC->SetMaterial(0, FMID);
                FC->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                FC->SetCastShadow(false);
                FC->SetGenerateOverlapEvents(false);
                FC->SetCanEverAffectNavigation(false);
                FC->SetupAttachment(BC);
                FC->RegisterComponent();
                FC->SetVisibility(false);
                WXP.FlashComp = FC;
                WXP.FlashMID  = FMID;
            }
        }

        WXP.bInited = true;
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPWxP] init rain=%d(%s) snow=%d(%s) bolt=%d(%s)"),
            WxRainMax, RainBase ? *RainBase->GetName() : TEXT("NONE"),
            WxSnowMax, SnowBase ? *SnowBase->GetName() : TEXT("NONE"),
            WXP.BoltComp ? 1 : 0, BoltBase ? *BoltBase->GetName() : TEXT("NONE"));
    }

    // ★★11-26 11:3x 世界被拆掉时主动清空整池（由 Deinitialize 调用）。
    //   粒子 actor 属于正在被拆的世界，交给世界自己回收，这里只把引用清掉：
    //   bInited=false ⇒ Tick 立刻停摆；弱引用清零 ⇒ 下一张图重建时不再摸旧世界的对象。
    static void SEPResetWeatherParticles(UWorld* LeavingWorld)
    {
        UWorld* Owner = WXP.OwnerWorld.Get();
        // 只清"属于正在离开的那个世界"的那批，别把新世界刚建好的清掉
        if (LeavingWorld && Owner && Owner != LeavingWorld) { return; }
        WXP = FSEPWeatherParticles();
    }

    static void SEPUpdateWeatherParticles(UWorld* World, const FVector& PlayerLoc, float Dt,
                                          float Rain, float Snow, float Lightning, float WindScale)
    {
        if (!WXP.bInited || !World) return;
        // ★11-26 11:3x 只用弱引用取一次局部指针：换图后 Root 已被 GC ⇒ Get() 返回 null 直接退出，
        //   不再出现"裸指针 IsValid 假阳性 → GetWorld() 读 -1"那条崩溃路径。
        AActor* RootActor = WXP.Root.Get();
        if (!IsValid(RootActor)) return;
        const UWorld* RootWorld = RootActor->GetWorld();
        if (RootWorld && RootWorld != World) return;   // 旧世界残留，等重建

        Dt = FMath::Clamp(Dt, 0.f, 0.1f);
        // ★★11-26 06:15
        //   旧版每帧 Root->SetActorLocation(PlayerLoc) ⇒ 整片雨跟着玩家平移，
        //   雨点相对玩家速度恒为 0，观感就是"贴在镜头上的一层膜"。
        //   现在粒子一律存**世界坐标**、根 actor 固定在原点：玩家是"穿过雨区"，
        //   跑到哪里，雨本来就在那里下。
        if (!RootActor->GetActorLocation().IsNearlyZero())
        {
            RootActor->SetActorLocation(FVector::ZeroVector);
        }

        // 相机：雨丝/雪花都要面向镜头（否则薄片侧着看就消失了）
        FVector CamLoc = PlayerLoc + FVector(0.f, 0.f, 150.f);
        if (APlayerCameraManager* CM = UGameplayStatics::GetPlayerCameraManager(World, 0))
        {
            CamLoc = CM->GetCameraLocation();
        }

        const float Dens = FMath::Clamp(WxDensity, 0.1f, 3.f);
        const int32 RainN = FMath::Clamp(FMath::RoundToInt(FMath::Max(0.f, Rain) * WxRainMax * Dens),
                                         0, WxRainMax);
        const int32 SnowN = FMath::Clamp(FMath::RoundToInt(FMath::Max(0.f, Snow) * WxSnowMax * Dens),
                                         0, WxSnowMax);

        // ★★★11-26 08:18 ：
        //   彻底删掉"整池随玩家 Z 平移"的锚点方案。理由有两条：
        //     ① 它是"雪焊在头顶 1km"的元凶（锚点被建在 Z=0，之后一次性平移了一个世界基准高度）；
        //     ② 它本身就是把**所有粒子当成一个整体**跟着玩家搬 —— 正是。
        //   现在：粒子一律存**绝对世界坐标、永不整体平移**；玩家上下移动时，
        //   只有真正越界的个别粒子被回收重投到盒内（Z 带随机抖动，不会同一平面齐刷刷落）。
        //   盒中心 Z 只用玩家真实高度做**判定基准**，不移动任何已有粒子。

        // ---- 雨 ----
        if (WXP.RainISM)
        {
            const float RainPos01 = FMath::Clamp(Rain, 0.f, 1.f);
            const float W = FMath::Clamp(WindScale, 0.f, 6.f);
            // ★速度跟雨强走：小雨慢慢飘、暴雨砸下来（真实暴雨雨滴又大又快）
            const float RainSpd = WxRainSpeed * FMath::Lerp(0.55f, 1.0f, RainPos01);
            const FVector Vel(700.f * W, 430.f * W, -RainSpd);
            const float Spd = Vel.Size();
            const FVector FallDir = Vel / FMath::Max(1.f, Spd);

            // ★★11-26 07:05 ：
            //   旧水花是**按 260/s 随机撒点**，位置和时刻跟雨丝毫无关系 —— 雨丝还在半空，
            //   地面别处却已经溅起一圈，所以怎么看都不同步。
            //   现在每条雨丝缓存自己正下方的地面 Z（重生时打一次射线），
            //   下落穿过地面那一帧才**在这个雨丝自己的 XY** 上溅一朵。
            auto TraceRainGround = [&](int32 i, const FVector& From)
            {
                WXP.RainGroundOK[i] = 0;
                if (FVector2D(From.X - PlayerLoc.X, From.Y - PlayerLoc.Y).Size() > WxGroundNear)
                {
                    return;                     // 50m 外的雨丝穿地看不出，省射线
                }
                FCollisionQueryParams QP(NAME_None, false);
                if (APawn* P = UGameplayStatics::GetPlayerPawn(World, 0)) { QP.AddIgnoredActor(P); }
                const FVector S(From.X, From.Y, From.Z - 100.f);
                const FVector E(From.X, From.Y, PlayerLoc.Z - 3000.f);   // 打到脚下 30m
                FHitResult Hit;
                // 先 WorldStatic（地基/平台/岩石），再 Visibility（水面这类只挡视线的）
                const bool bHit = World->LineTraceSingleByChannel(Hit, S, E, ECC_WorldStatic, QP)
                               || World->LineTraceSingleByChannel(Hit, S, E, ECC_Visibility, QP);
                if (!bHit || Hit.ImpactPoint.Z > From.Z + 40.f) { return; }
                WXP.RainGroundZ[i]  = Hit.ImpactPoint.Z;
                WXP.RainGroundOK[i] = 1;
            };

            auto SpawnSplash = [&](const FVector& At)
            {
                if (!WXP.SplashISM) { return; }
                int32 Slot = -1;
                for (int32 k = 0; k < WxSplashMax; ++k)     // 游标轮转找空槽（一帧可能溅十几朵）
                {
                    const int32 Idx = (WXP.SplashCursor + k) % WxSplashMax;
                    if (WXP.SplashAge[Idx] < 0.f)
                    {
                        Slot = Idx;
                        WXP.SplashCursor = (Idx + 1) % WxSplashMax;
                        break;
                    }
                }
                if (Slot < 0) { return; }                   // 池满就丢
                WXP.SplashPos[Slot]  = At + FVector(0.f, 0.f, 5.f);   // 抬 5cm 防 z-fighting
                WXP.SplashAge[Slot]  = 0.f;
                WXP.SplashSize[Slot] = FMath::FRandRange(0.14f, 0.26f) * (0.7f + 0.7f * RainPos01);
            };

            if (WXP.RainMID)
            {
                WXP.RainMID->SetScalarParameterValue(FName(TEXT("Glow")),
                    0.85f * FMath::Clamp(Rain * 1.6f, 0.35f, 1.25f));
            }
            // 复用同一块内存，别每帧 new 一份 6000 条变换
            static TArray<FTransform> Xf; Xf.Reset(); Xf.Reserve(WxRainMax);
            // ★★11-26 06:2x 物理推进**整个池**（不只当前显示的前 RainN 个）：
            //   旧版只推进 RainN 个，雨量一涨、补显出来的那批位置停在很久以前
            //   ⇒ 凭空出现在盒外/扎堆 ⇒ 。
            for (int32 i = 0; i < WxRainMax; ++i)
            {
                FVector& Q = WXP.RainPos[i];            // ★世界坐标（不是相对玩家的偏移）
                Q += Vel * Dt;

                // ---- 落地 / 越界 ----
                bool bRespawn = false;
                if (WXP.RainGroundOK[i] && Q.Z <= WXP.RainGroundZ[i])
                {
                    // ★雨丝真的砸到地面了：就在它自己的落点溅一朵（idx<RainN 才是当前可见的雨丝）
                    if (i < RainN && RainPos01 > 0.02f)
                    {
                        const FVector At(Q.X, Q.Y, WXP.RainGroundZ[i]);
                        if ((At - CamLoc).SizeSquared() < WxSplashNear * WxSplashNear)
                        {
                            SpawnSplash(At);
                        }
                    }
                    bRespawn = true;
                }
                else if (Q.Z < PlayerLoc.Z + WxBoxLow)
                {
                    // 没有地面信息（远处/无碰撞）⇒ 落到盒底才重生，各雨丝相位天然独立
                    bRespawn = true;
                }
                else if (Q.Z > PlayerLoc.Z + WxBoxTop + 2000.f)
                {
                    // ★高位自愈：历史脏池/换图残留的"高空雨丝"，散开重生到盒内随机高度。
                    const float Ang = FMath::FRandRange(0.f, 2.f * PI);
                    const float R   = WxBoxR() * FMath::Pow(FMath::FRand(), WxRadBias);
                    Q = FVector(PlayerLoc.X + FMath::Cos(Ang) * R,
                                PlayerLoc.Y + FMath::Sin(Ang) * R,
                                PlayerLoc.Z + FMath::FRandRange(WxBoxLow + 300.f, WxBoxTop));
                    TraceRainGround(i, Q);
                }

                if (bRespawn)
                {
                    const float Ang = FMath::FRandRange(0.f, 2.f * PI);
                    const float R   = WxBoxR() * FMath::Pow(FMath::FRand(), WxRadBias);
                    Q = FVector(PlayerLoc.X + FMath::Cos(Ang) * R,
                                PlayerLoc.Y + FMath::Sin(Ang) * R,
                                // ★Z 带 0~8m 随机抖动：同帧重生的一批也不会齐平落下
                                PlayerLoc.Z + WxBoxTop + FMath::FRandRange(0.f, 800.f));
                    TraceRainGround(i, Q);              // 新落点重新取地面
                }
                else
                {
                    // ★XY 出界 = **环回**（挪到对侧，Z 保持不动）——绝不能重生到盒顶，
                    //   否则玩家一走就有一整片雨丝被同时扔回同一高度、齐刷刷落下。
                    bool bWrapped = false;
                    if (Q.X - PlayerLoc.X > WxBoxR())       { Q.X -= 2.f * WxBoxR(); bWrapped = true; }
                    else if (Q.X - PlayerLoc.X < -WxBoxR()) { Q.X += 2.f * WxBoxR(); bWrapped = true; }
                    if (Q.Y - PlayerLoc.Y > WxBoxR())       { Q.Y -= 2.f * WxBoxR(); bWrapped = true; }
                    else if (Q.Y - PlayerLoc.Y < -WxBoxR()) { Q.Y += 2.f * WxBoxR(); bWrapped = true; }
                    // 换了 XY ⇒ 旧的地面高度作废（否则会在半空溅出水花）
                    if (bWrapped) { WXP.RainGroundOK[i] = 0; }
                }
                if (i >= RainN) { continue; }           // 只做物理，不画

                const FVector WorldPos = Q;
                // 贴脸的雨丝会糊成一条亮线 ⇒ 1.5m 内不画（世界锚定后玩家会真的撞上雨点）
                if ((WorldPos - CamLoc).SizeSquared() < 150.f * 150.f)
                {
                    Xf.Add(FTransform(FRotator::ZeroRotator, Q, FVector::ZeroVector));
                    continue;
                }
                // ★★11-26 06:2x 远处雨丝按距离加宽/加长：
                //   宽 3.5cm 的雨丝在 25m 外就不到 1px，被 TAA 抹掉 ⇒ 远处雨幕一闪一闪。
                //   每远 1m 加 2.2mm 宽 ⇒ 110m 处 24cm（约 2~3px），长度同步涨到 2.4 倍。
                const float Dist  = (WorldPos - CamLoc).Size();
                const float WidUU = FMath::Max(WxRainWid, Dist * 0.0022f);
                // 暴雨拖影更长，小雨短一点免得糊成一片
                const float LenUU = WxRainLen * WxLenMul * FMath::Lerp(0.75f, 1.15f, RainPos01)
                                    * FMath::Clamp(Dist / 1000.f, 1.f, 2.2f);
                // ★雨丝砸到地面后不该继续往地板里插：把渲染点抬到"下端刚好贴地"
                FVector RPos = WorldPos;
                if (WXP.RainGroundOK[i])
                {
                    const float HalfZ = LenUU * 0.01f * 0.5f * FMath::Max(0.05f, FMath::Abs(FallDir.Z));
                    const float MinZ  = WXP.RainGroundZ[i] + HalfZ + 2.f;
                    if (RPos.Z < MinZ) { RPos.Z = MinZ; }
                }
                // ★雨丝朝向**不跟相机转**：长轴恒等于世界下落方向（含风偏），
                //   只绕自身长轴转到"投影面积最大"的一侧（圆柱 billboard）。
                //   旧版 MakeFromZX(视线, …) 会让每根雨丝永远垂直正对镜头 = 纯贴图感。
                const FVector ToCam = (CamLoc - WorldPos).GetSafeNormal();
                FVector XA = FVector::CrossProduct(FallDir, ToCam);
                if (XA.SizeSquared() < 1e-6f)
                {
                    XA = FVector::CrossProduct(FallDir, FVector::UpVector);
                    if (XA.SizeSquared() < 1e-6f) { XA = FVector::ForwardVector; }
                }
                const FRotator Rot = FRotationMatrix::MakeFromYX(FallDir, XA.GetSafeNormal()).Rotator();
                Xf.Add(FTransform(Rot, RPos, FVector(WidUU * 0.01f, LenUU * 0.01f, 1.f)));
            }
            if (Xf.Num() > 0)
            {
                WXP.RainISM->BatchUpdateInstancesTransforms(0, Xf, false, true, true);
            }
            if (WXP.LastRainN > RainN)
            {
                TArray<FTransform> Hide;
                Hide.Reserve(WXP.LastRainN - RainN);
                for (int32 i = RainN; i < WXP.LastRainN; ++i)
                {
                    Hide.Add(FTransform(FRotator::ZeroRotator, WXP.RainPos[i], FVector::ZeroVector));
                }
                WXP.RainISM->BatchUpdateInstancesTransforms(RainN, Hide, false, true, true);
            }
            WXP.LastRainN = RainN;
            WXP.RainISM->SetVisibility(RainN > 0);
        }

        // ---- 雪 ----
        if (WXP.SnowISM)
        {
            const float T = World->GetTimeSeconds();
            const float W = FMath::Clamp(WindScale, 0.f, 6.f);
            if (WXP.SnowMID)
            {
                // ★★11-26 07:55 ADDITIVE 材质 = 背景 + 光：雪天天空本来就灰白（云量 0.70、
                //   天光保 0.62），Glow 0.72 加上去等于没加 ⇒ 。
                //   现在把亮度抬到 1.35 基准（峰值约 1.8）+ 冷白 Tint，压得住亮背景。
                WXP.SnowMID->SetScalarParameterValue(FName(TEXT("Glow")),
                    1.00f * FMath::Clamp(Snow * 2.2f, 0.60f, 1.35f) * WxSnowGlowMul);
                WXP.SnowMID->SetVectorParameterValue(FName(TEXT("Tint")),
                    FLinearColor(0.94f, 0.97f, 1.00f, 1.f));
            }
            static TArray<FTransform> Xf; Xf.Reset(); Xf.Reserve(WxSnowMax);
            for (int32 i = 0; i < WxSnowMax; ++i)
            {
                FVector& Q = WXP.SnowPos[i];            // ★世界坐标
                const float Ph = WXP.SnowPhase[i];
                // ★★11-26 08:00 2.1 m/s 在"没有地面参照 / 高空俯视"时角速度太低 ⇒ 像焊住不动。
                //   提到 3.2 m/s（真实雪花 1~2m/s 但游戏没有参照物，必须给足运动感）。
                Q.Z -= (320.f + 70.f * FMath::Sin(Ph)) * Dt;
                Q.X += (90.f * W + 45.f * FMath::Sin(T * 0.9f + Ph)) * Dt;
                Q.Y += (55.f * W + 40.f * FMath::Cos(T * 0.7f + Ph * 1.7f)) * Dt;
                // ★同雨：只有落到盒底才重生到盒顶；XY 出界只环回（否则会成片飘下来）
                if (Q.Z < PlayerLoc.Z + WxBoxLow)
                {
                    const float Ang = FMath::FRandRange(0.f, 2.f * PI);
                    const float R   = WxBoxR() * FMath::Pow(FMath::FRand(), WxRadBias);
                    Q = FVector(PlayerLoc.X + FMath::Cos(Ang) * R,
                                PlayerLoc.Y + FMath::Sin(Ang) * R,
                                // Z 抖动 0~6m：同帧重生的雪花不齐平（雪用低高度，见 WxSnowBoxTop）
                                PlayerLoc.Z + WxSnowBoxTop + FMath::FRandRange(0.f, 600.f));
                }
                else if (Q.Z > PlayerLoc.Z + WxSnowBoxTop + 2000.f)
                {
                    // ★高位自愈：历史脏池/换图残留的"焊在天上"的粒子，
                    //   直接散开重生到盒内**随机高度**（不是同一平面，不会成片齐落）。
                    const float Ang = FMath::FRandRange(0.f, 2.f * PI);
                    const float R   = WxBoxR() * FMath::Pow(FMath::FRand(), WxRadBias);
                    Q = FVector(PlayerLoc.X + FMath::Cos(Ang) * R,
                                PlayerLoc.Y + FMath::Sin(Ang) * R,
                                PlayerLoc.Z + FMath::FRandRange(WxBoxLow + 300.f, WxSnowBoxTop));
                }
                else
                {
                    if (Q.X - PlayerLoc.X > WxBoxR())       { Q.X -= 2.f * WxBoxR(); }
                    else if (Q.X - PlayerLoc.X < -WxBoxR()) { Q.X += 2.f * WxBoxR(); }
                    if (Q.Y - PlayerLoc.Y > WxBoxR())       { Q.Y -= 2.f * WxBoxR(); }
                    else if (Q.Y - PlayerLoc.Y < -WxBoxR()) { Q.Y += 2.f * WxBoxR(); }
                }
                if (i >= SnowN) { continue; }           // 只做物理，不画

                const FVector WorldPos = Q;
                if ((WorldPos - CamLoc).SizeSquared() < 60.f * 60.f)
                {
                    Xf.Add(FTransform(FRotator::ZeroRotator, Q, FVector::ZeroVector));
                    continue;
                }
                FVector ZA = (CamLoc - WorldPos).GetSafeNormal();
                FVector XA = FVector::CrossProduct(FVector::UpVector, ZA).GetSafeNormal();
                if (XA.IsNearlyZero()) { XA = FVector::ForwardVector; }
                const FRotator Rot = FRotationMatrix::MakeFromZX(ZA, XA).Rotator();
                // SnowSize 单位是**米**：Plane 是 100uu=1m ⇒ 缩放系数就是米数本身
                // ★★11-26 08:00 ：上一版是**越远越大**（clamp(Dist/600,1,3)），
                //   本意是让远处雪花别掉到亚像素，但它把透视的"近大远小"抹平了 —— 屏幕上
                //   所有雪花一样大 ⇒ 大脑读不出纵深 ⇒ 整片雪看着就是贴在天空上的一层静止噪点。
                //   现在改成**轻微放大**（0.85~1.5 倍），保住近大远小；远处稀靠数量+雾气补。
                const float Dist = (WorldPos - CamLoc).Size();
                const float S = WXP.SnowSize[i]
                              * FMath::Clamp(0.9f + Dist / 3000.f, 0.9f, 2.0f)
                              * WxSnowSizeMul;
                Xf.Add(FTransform(Rot, Q, FVector(S, S, 1.f)));
            }
            if (Xf.Num() > 0)
            {
                WXP.SnowISM->BatchUpdateInstancesTransforms(0, Xf, false, true, true);
            }
            if (WXP.LastSnowN > SnowN)
            {
                TArray<FTransform> Hide;
                Hide.Reserve(WXP.LastSnowN - SnowN);
                for (int32 i = SnowN; i < WXP.LastSnowN; ++i)
                {
                    Hide.Add(FTransform(FRotator::ZeroRotator, WXP.SnowPos[i], FVector::ZeroVector));
                }
                WXP.SnowISM->BatchUpdateInstancesTransforms(SnowN, Hide, false, true, true);
            }
            WXP.LastSnowN = SnowN;
            WXP.SnowISM->SetVisibility(SnowN > 0);

            // ★★11-26 08:10 临时诊断：每 5 秒打一次真实状态。
            //   要判断的是：① SnowN 到底有没有值 ② ISM 上真有多少实例 ③ 第一个实例
            //   离相机多远、缩放多大 ④ Glow 参数真写进去了没。
            static float SnowDbgT = -1e6f;
            if (SnowN > 0 && World->GetTimeSeconds() - SnowDbgT > 5.f)
            {
                SnowDbgT = World->GetTimeSeconds();
                const float G = WXP.SnowMID
                    ? WXP.SnowMID->K2_GetScalarParameterValue(FName(TEXT("Glow"))) : -1.f;
                const FTransform F0 = (Xf.Num() > 0) ? Xf[0] : FTransform::Identity;
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPWxSnowDBG] N=%d inst=%d vis=%d snow=%.2f glow=%.2f p0=%s f0loc=%s f0scl=%s cam=%s d0=%.1fm dz0=%+.1fm"),
                    SnowN, WXP.SnowISM->GetInstanceCount(), WXP.SnowISM->IsVisible() ? 1 : 0,
                    Snow, G,
                    *WXP.SnowPos[0].ToCompactString(),
                    *F0.GetLocation().ToCompactString(),
                    *F0.GetScale3D().ToCompactString(),
                    *CamLoc.ToCompactString(),
                    (WXP.SnowPos[0] - CamLoc).Size() * 0.01f,
                    (WXP.SnowPos[0].Z - PlayerLoc.Z) * 0.01f);
            }
        }

        // ---- 地面积雪（雪落在哪、哪里慢慢变白；雪停后慢慢化掉）----
        // ★★11-26 07:40 ：雨有落地水花，雪对应的
        //   落地表现就是**积雪**。做法：玩家 26m 内按 3m 世界网格逐格铺"雪斑"，
        //   每格向下打一次射线取真实落点（水面/地基/屋顶都对），雪越强长得越快越满。
        //   网格对齐**世界坐标** ⇒ 玩家走动时已铺的斑不会跳、不会重新长。
        if (WXP.CoverISM && WXP.CoverAmt.Num() == WxCoverMax)
        {
            // ★★11-26 23:35 雪线限频扫描（肥鱼方案）：2 秒扫全图取最高建造物顶，
            //   SnowLineZ = 最高顶 - 350m。只有雪线变化才清候选池重建（避免每帧重算）。
            GSnowScanAcc += Dt;
            if (GSnowScanAcc >= SNOW_SCAN_INTERVAL || bSnowLineDirty)
            {
                GSnowScanAcc = 0.f;
                bSnowLineDirty = false;
                const float HighestTop = SEPFindHighestBuildableTopZ(World);
                if (HighestTop > -1e8f)
                {
                    const float NewSnowLine = HighestTop - SNOW_LINE_BELOW_TOP;
                    // ★11-26 23:43 修复"地基没积雪"：旧阈值 100uu(1m) 太敏感，
                    //   建筑动画让最高顶每 2 秒波动几百 uu ⇒ 雪斑刚长出来就被清空。
                    //   放大到 5000uu(50m) 且只在真正跨档时才重建。
                    if (GSnowLineZ < -1e8f || FMath::Abs(NewSnowLine - GSnowLineZ) > 5000.f)
                    {
                        const bool bFirst = GSnowLineZ < -1e8f;
                        GSnowLineZ = NewSnowLine;
                        if (!bFirst)
                        {
                            // 雪线真变了：清掉所有旧雪斑候选，下一轮按新雪线重铺
                            WXP.CoverCells.Empty();
                            for (int32 c = 0; c < WxCoverMax; ++c) { WXP.CoverAmt[c] = 0.f; }
                        }
                        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPSnowLine] rebuilt: highestTop=%.0f snowLineZ=%.0f"),
                               HighestTop, GSnowLineZ);
                    }
                    else
                    {
                        // 小幅波动只更新值、不重建雪斑（避免清掉正在长的积雪）
                        GSnowLineZ = NewSnowLine;
                    }
                }
            }
            const float SnowPos01 = FMath::Clamp(Snow, 0.f, 1.f);
            if (WXP.CoverMID)
            {
                if (WXP.bCoverLit)
                {
                    const FLinearColor SnowWhite(0.93f, 0.95f, 1.00f, 1.f);
                    WXP.CoverMID->SetVectorParameterValue(FName(TEXT("Tint")), SnowWhite);
                    // ★11-27 引擎内置材质（BasicShapeMaterial）参数是 Color 不是 Tint，
                    //   两个都设：哪个存在生效哪个，不存在则静默忽略（不崩）。
                    WXP.CoverMID->SetVectorParameterValue(FName(TEXT("Color")), SnowWhite);
                }
                else
                {
                    // ADDITIVE 兜底：Glow 压很低（0.22），否则一片片白斑会过曝成"地面发光"
                    WXP.CoverMID->SetScalarParameterValue(FName(TEXT("Glow")),
                        0.22f * (0.6f + 0.4f * SnowPos01));
                    WXP.CoverMID->SetVectorParameterValue(FName(TEXT("Tint")),
                        FLinearColor(0.86f, 0.90f, 1.00f, 1.f));
                }
            }

            if (SnowPos01 > 0.02f)
            {
                const int32 RadCells = FMath::CeilToInt(WxCoverRad / (float)WxCoverGrid);
                const FIntPoint Center(FMath::FloorToInt(PlayerLoc.X / (float)WxCoverGrid),
                                       FMath::FloorToInt(PlayerLoc.Y / (float)WxCoverGrid));

                FCollisionQueryParams QP(NAME_None, false);
                if (APawn* PP = UGameplayStatics::GetPlayerPawn(World, 0)) { QP.AddIgnoredActor(PP); }

                int32 Traces = 0;
                for (int32 gy = Center.Y - RadCells; gy <= Center.Y + RadCells; ++gy)
                {
                    for (int32 gx = Center.X - RadCells; gx <= Center.X + RadCells; ++gx)
                    {
                        const FIntPoint Cell(gx, gy);
                        if (WXP.CoverCells.Contains(Cell)) { continue; }
                        // 雪越强越容易长（每帧每格抽样，几帧内铺满）；每帧射线数有上限
                        if (FMath::FRand() > SnowPos01 * 0.22f) { continue; }
                        if (Traces >= WxCoverTracePerFrame) { continue; }

                        int32 Slot = -1;
                        for (int32 k = 0; k < WxCoverMax; ++k)
                        {
                            const int32 Idx = (WXP.CoverNextSlot + k) % WxCoverMax;
                            if (WXP.CoverAmt[Idx] <= 0.f) { Slot = Idx; break; }
                        }
                        if (Slot < 0)
                        {
                            // 池满：强行回收环形游标那一格（最老）
                            const int32 Idx = WXP.CoverNextSlot;
                            if (WXP.CoverCellOf[Idx].X != INT32_MIN)
                            {
                                WXP.CoverCells.Remove(WXP.CoverCellOf[Idx]);
                            }
                            Slot = Idx;
                        }
                        WXP.CoverNextSlot = (Slot + 1) % WxCoverMax;

                        // ★11-26 23:35 雪线：射线必须从雪线上方打下来（高平台上玩家头顶 25m 可能在平台下面）
                        const float TraceTopZ = FMath::Max(PlayerLoc.Z + 2500.f, GSnowLineZ + 5000.f);
                        const FVector Start((gx + 0.5f) * WxCoverGrid + FMath::FRandRange(-70.f, 70.f),
                                            (gy + 0.5f) * WxCoverGrid + FMath::FRandRange(-70.f, 70.f),
                                            TraceTopZ);
                        const FVector End(Start.X, Start.Y, GSnowLineZ - 2000.f);
                        ++Traces;
                        FHitResult Hit;
                        const bool bHit = World->LineTraceSingleByChannel(Hit, Start, End, ECC_WorldStatic, QP)
                                       || World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, QP);
                        if (!bHit) { continue; }
                        // ★雪线判定：落点低于雪线不铺（海面/低处挂不住雪）
                        if (Hit.ImpactPoint.Z <= GSnowLineZ) { continue; }
                        // ★陡面判定：法线 Z 太小（墙面/斜面）挂不住雪
                        if (Hit.ImpactNormal.Z < SNOW_SLOPE_MIN_NZ) { continue; }
                        // 抬 0.6~1.4cm：既防和地面 z-fighting，又让相邻斑块的叠置有稳定层次
                        WXP.CoverPos[Slot] = Hit.ImpactPoint + FVector(0.f, 0.f, 0.6f + 0.8f * FMath::FRand());
                        WXP.CoverAmt[Slot] = 0.05f;      // 刚落下来：从一点点开始长
                        WXP.CoverSize[Slot] = WxCoverSize * FMath::FRandRange(0.85f, 1.15f);
                        WXP.CoverCellOf[Slot] = Cell;
                        WXP.CoverCells.Add(Cell, Slot);
                    }
                }
            }

            // ★★11-26 23:18 积雪积累 / 日出融化：
            //   下雪就长（室内落屋顶、室外落地基，射线落点照旧）；
            //   雪停后**不立刻化**——夜里积雪保持，等日出（太阳升过地平线）才缓慢消散。
            //   日出判定：Hours（0=午夜 6=日出 12=正午 18=日落）算 SunPitch>0 即白天。
            const double CoverCur = Cycle::CurrentElapsed;
            const float CoverHour = FMath::Fmod(
                8.f + (float)(CoverCur + Cycle::TimeOffsetSec) / Cycle::DAY_CYCLE_SEC * 24.f, 24.f);
            // ★11-30 13:58 昼夜已改「固定 12h」（06:00 日出 / 18:00 日落），积雪融化走同一口径：
            //   不再按真实赤纬现算仰角，
            //   直接查钟点，和 SEPUpdateCelestial 的日弧完全一致。
            const bool bSunUp = (CoverHour >= 6.f && CoverHour < 18.f);
            for (int32 i = 0; i < WxCoverMax; ++i)
            {
                if (WXP.CoverAmt[i] <= 0.f) { continue; }
                if (SnowPos01 > WXP.CoverAmt[i])
                {
                    // 下雪：长雪斑
                    WXP.CoverAmt[i] = FMath::Min(WXP.CoverAmt[i] + Dt / WxCoverGrow, SnowPos01);
                }
                else if (bSunUp)
                {
                    // 日出后：缓慢融化消散（60 秒化完，不再是雪停 12 秒）
                    WXP.CoverAmt[i] = FMath::Max(WXP.CoverAmt[i] - Dt / WxCoverMeltSunrise, 0.f);
                }
                // 夜里雪停：什么都不做，积雪原样保留到日出
                if (WXP.CoverAmt[i] <= 0.001f) { WXP.CoverAmt[i] = 0.f; }
            }

            // 远处格回收（玩家走开 40m 以外就别占槽），每 2 秒一次
            WXP.CoverCleanAcc += Dt;
            if (WXP.CoverCleanAcc >= 2.f)
            {
                WXP.CoverCleanAcc = 0.f;
                const float KeepSq = FMath::Square(WxCoverRad * 1.55f);
                for (auto It = WXP.CoverCells.CreateIterator(); It; ++It)
                {
                    const FIntPoint C = It->Key;
                    const FVector CP((C.X + 0.5f) * WxCoverGrid, (C.Y + 0.5f) * WxCoverGrid, PlayerLoc.Z);
                    if (FVector::DistSquared2D(CP, PlayerLoc) > KeepSq)
                    {
                        const int32 Slot = It->Value;
                        if (WXP.CoverAmt.IsValidIndex(Slot)) { WXP.CoverAmt[Slot] = 0.f; }
                        if (WXP.CoverCellOf.IsValidIndex(Slot))
                        {
                            WXP.CoverCellOf[Slot] = FIntPoint(INT32_MIN, INT32_MIN);
                        }
                        It.RemoveCurrent();
                    }
                }
            }

            // 写实例：Masked 材质没有 alpha 参数，只能靠**尺寸**表现"长出来 / 化掉"
            static TArray<FTransform> CXf; CXf.Reset(); CXf.Reserve(WxCoverMax);
            for (int32 i = 0; i < WxCoverMax; ++i)
            {
                if (WXP.CoverAmt[i] <= 0.001f)
                {
                    CXf.Add(FTransform(FRotator::ZeroRotator, WXP.CoverPos[i], FVector::ZeroVector));
                    continue;
                }
                const float S = WXP.CoverSize[i] * WXP.CoverAmt[i];
                CXf.Add(FTransform(FRotator::ZeroRotator, WXP.CoverPos[i], FVector(S, S, 1.f)));
            }
            WXP.CoverISM->BatchUpdateInstancesTransforms(0, CXf, false, true, true);
            WXP.CoverISM->SetVisibility(true);
        }

        // ---- 落地水花（雨打到地基/水面/屋顶上溅起的小圈）----
        // ★11-26 06:53 原版是 Niagara + `MI_RainSplat` + `TX_RainFlipBook4x4_N`（4×4 帧序列）。
        // ★★11-26 07:05 生成**不在这里**了：改由雨段在"雨丝穿过地面那一帧"就地触发
        //   （见上面的 SpawnSplash）——随机撒点跟雨丝对不上，就是"感觉不同步"的根源。
        //   这里只负责推进生命周期 + 写实例。
        if (WXP.SplashISM)
        {
            const float RainPos01 = FMath::Clamp(Rain, 0.f, 1.f);
            if (WXP.SplashMID)
            {
                WXP.SplashMID->SetScalarParameterValue(FName(TEXT("Glow")),
                    0.22f * FMath::Clamp(RainPos01 * 1.6f, 0.3f, 1.1f));
                WXP.SplashMID->SetVectorParameterValue(FName(TEXT("Tint")),
                    FLinearColor(0.80f, 0.90f, 1.00f, 1.f));
            }

            // 更新 + 写实例：前 55% 扩散、后 45% 收回
            static TArray<FTransform> SXf; SXf.Reset(); SXf.Reserve(WxSplashMax);
            int32 AliveN = 0;
            for (int32 i = 0; i < WxSplashMax; ++i)
            {
                if (WXP.SplashAge[i] >= 0.f)
                {
                    WXP.SplashAge[i] += Dt;
                    if (WXP.SplashAge[i] >= WxSplashLife) { WXP.SplashAge[i] = -1.f; }
                }
                if (WXP.SplashAge[i] < 0.f)
                {
                    SXf.Add(FTransform(FRotator::ZeroRotator, WXP.SplashPos[i], FVector::ZeroVector));
                    continue;
                }
                ++AliveN;
                const float T = WXP.SplashAge[i] / WxSplashLife;      // 0..1
                const float Grow = (T < 0.55f)
                    ? FMath::Sqrt(T / 0.55f)                           // 快速炸开
                    : FMath::Max(0.f, 1.f - (T - 0.55f) / 0.45f);      // 收回消失
                const float S = WXP.SplashSize[i] * (0.35f + 1.15f * Grow);
                const FVector P = WXP.SplashPos[i] + FVector(0.f, 0.f, 7.f * Grow);
                SXf.Add(FTransform(FRotator::ZeroRotator, P, FVector(S, S, 1.f)));
            }
            WXP.SplashISM->BatchUpdateInstancesTransforms(0, SXf, false, true, true);
            // 雨一停就立刻隐藏会把还在扩散的水圈切掉 ⇒ 有活着的就继续画
            WXP.SplashISM->SetVisibility(AliveN > 0);
        }

        // ---- 闪电 ----
        // ★★11-26 06:18 ：旧版这里整段静默不执行（9 分钟一次没闪，
        //   日志里连 `[SEPWxP] bolt` 都没有）。原因只可能是 IsValid/世界校验把整段挡掉了，
        //   所以改成：① 先懒重建（预创建失败/换图后就地补一个）② 每 5 秒打一次状态
        //   ③ 方位偏向视线前方 ±65°（旧版 0~360 全随机 ⇒ 3/4 概率在背后，闪了也看不见）。
        {
            const float L = FMath::Max(0.f, Lightning);

            // 相机前向（方位与闪光层都要用，先取一次）
            FVector CamFwd = FVector::ForwardVector;
            if (APlayerCameraManager* CMF = UGameplayStatics::GetPlayerCameraManager(World, 0))
            {
                CamFwd = CMF->GetCameraRotation().Vector();
            }

            auto EnsureBolt = [&]() -> bool
            {
                AActor* CurBolt = WXP.BoltActor.Get();   // ★弱引用取值，绝不碰野指针
                if (IsValid(WXP.BoltComp) && IsValid(CurBolt)
                    && CurBolt->GetWorld() == World)
                {
                    return true;
                }
                WXP.BoltActor = nullptr;
                WXP.BoltComp  = nullptr;
                WXP.BoltMID   = nullptr;
                if (!WXP.Mesh) { return false; }
                UMaterialInterface* BoltBase = LoadObject<UMaterialInterface>(nullptr,
                    TEXT("/SEP/Materials/M_SEP_Bolt.M_SEP_Bolt"));
                if (!BoltBase) { return false; }

                FActorSpawnParameters P;
                P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
                AActor* A = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, P);
                if (!A) { return false; }
                USceneComponent* BC = NewObject<USceneComponent>(A, TEXT("SEPWxBoltRoot"));
                BC->SetMobility(EComponentMobility::Movable);
                BC->RegisterComponent();
                A->SetRootComponent(BC);
                A->AddInstanceComponent(BC);
                UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(A, TEXT("SEPWxBolt"));
                C->SetMobility(EComponentMobility::Movable);
                C->SetStaticMesh(WXP.Mesh);
                UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(BoltBase, A);
                C->SetMaterial(0, MID);
                C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                C->SetCastShadow(false);
                C->SetGenerateOverlapEvents(false);
                C->SetCanEverAffectNavigation(false);
                C->SetupAttachment(BC);
                C->RegisterComponent();
                A->AddInstanceComponent(C);
                C->SetVisibility(false);
                WXP.BoltActor = A;
                WXP.BoltComp  = C;
                WXP.BoltMID   = MID;

                // 闪光层跟闪电共用同一台 actor，重建时一起补（否则丢失后永久不恢复）
                WXP.FlashComp = nullptr;
                WXP.FlashMID  = nullptr;
                if (UMaterialInterface* SnowBase2 = LoadObject<UMaterialInterface>(nullptr,
                        TEXT("/SEP/Materials/M_SEP_Snow.M_SEP_Snow")))
                {
                    UStaticMeshComponent* FC2 = NewObject<UStaticMeshComponent>(A, TEXT("SEPWxFlash"));
                    FC2->SetMobility(EComponentMobility::Movable);
                    FC2->SetStaticMesh(WXP.Mesh);
                    UMaterialInstanceDynamic* FMID2 = UMaterialInstanceDynamic::Create(SnowBase2, A);
                    FC2->SetMaterial(0, FMID2);
                    FC2->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                    FC2->SetCastShadow(false);
                    FC2->SetGenerateOverlapEvents(false);
                    FC2->SetCanEverAffectNavigation(false);
                    FC2->SetupAttachment(BC);
                    FC2->RegisterComponent();
                    FC2->SetVisibility(false);
                    WXP.FlashComp = FC2;
                    WXP.FlashMID  = FMID2;
                }
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxBolt] lazy rebuild OK flash=%d"),
                    WXP.FlashComp ? 1 : 0);
                return true;
            };

            // 每 5 秒一次的实际值（排查用，稳定后可删）
            WXP.BoltDiag -= Dt;
            if (WXP.BoltDiag <= 0.f)
            {
                WXP.BoltDiag = 5.f;
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPWxBolt] L=%.2f next=%.2f show=%.2f comp=%d actor=%d"),
                    L, WXP.BoltNext, WXP.BoltShow,
                    IsValid(WXP.BoltComp) ? 1 : 0, IsValid(WXP.BoltActor.Get()) ? 1 : 0);
            }

            // ★★11-26 07:0x ：
            //   真实雷暴里约 3/4 是**云内闪**（intra-cloud）：在云层内部横向铺展，
            //   光把整片云底照亮，根本不落地。旧版是"从地面挑到高空"的竖直接地闪，所以：
            //     ① 位置抬到**云层高度**（玩家上空 140m），水平 160~300m
            //     ② 形状改**横向长条**（220m × 70m）：竖向闪电纹理被水平拉伸，主干横着走
            //        ⇒ 正好是云内电离痕的样子（**别再加 roll**，见下面的踩坑注释）
            //     ③ 更短：0.09~0.17s 单次爆发（云内闪比地闪更快更闷）
            //   另外 Plane 是 1m×1m，缩放就是米数（这个坑之前踩过一次）。
            const float CloudHiM = 140.f;                // 云层底：玩家上空 140m
            const float BoltWidM = 220.f;                // 横向铺展 220m
            const float BoltHiM  = 70.f;                 // 云内闪的垂直厚度 70m

            // ★★11-26 06:29 ：旧包络 0.62~0.95s × sin(21t) ⇒ 像霓虹灯慢慢呼吸。
            //   真实闪电：主闪 ~30ms 爆亮，衰减到 1/3 不到 0.1s，中间隔 ~0.1s 一次回击，
            //   整道 0.16~0.28s 就没了。改成"指数急降 + 一次回击"的双脉冲包络。
            auto BoltFlick = [](float Elapsed, float Dur) -> float
            {
                const float t = FMath::Clamp(Elapsed / FMath::Max(0.01f, Dur), 0.f, 1.5f);
                const float Main = FMath::Exp(-t * 8.5f);                      // 主闪：~30ms 掉到 1/3
                const float Echo = 0.80f * FMath::Exp(-FMath::Square((t - 0.42f) / 0.11f)); // 回击
                return FMath::Clamp(Main + Echo, 0.f, 1.15f);
            };

            if (L > 0.15f && EnsureBolt())
            {
                // 冷却只在"没在闪"的时候走表，否则闪烁那 0.7s 会把 next 扣成负数 ⇒ 连闪不止
                if (WXP.BoltShow <= 0.f)
                {
                    WXP.BoltNext -= Dt;
                }
                if (WXP.BoltShow <= 0.f && WXP.BoltNext <= 0.f)
                {
                    // 方位：以相机朝向为基准 ±70°（雷暴真实感受：抬头就是云）
                    const float BaseAz = FMath::Atan2(CamFwd.Y, CamFwd.X);
                    const float Az   = BaseAz + FMath::DegreesToRadians(FMath::FRandRange(-70.f, 70.f));
                    const float Dist = FMath::FRandRange(16000.f, 30000.f);  // 160~300m 外的一片云
                    WXP.BoltDir  = FVector(FMath::Cos(Az), FMath::Sin(Az), 0.f);
                    WXP.BoltDist = Dist;
                    // 云内闪：0.09~0.17s，一闪就没
                    WXP.BoltDur  = FMath::FRandRange(0.09f, 0.17f);
                    WXP.BoltShow = WXP.BoltDur;
                    WXP.BoltNext = FMath::FRandRange(1.4f, 3.6f);
                    WXP.BoltSeed = FMath::FRandRange(0.f, 10.f);
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPWxP] bolt(cloud) az=%.0fdeg dist=%.0fm hi=%.0fm L=%.2f"),
                        FMath::RadiansToDegrees(Az), Dist * 0.01f, CloudHiM, L);
                }
                if (WXP.BoltShow > 0.f)
                {
                    AActor* BoltA = WXP.BoltActor.Get();   // EnsureBolt 刚保证过非空，再取一次更稳
                    if (!BoltA) { WXP.BoltShow = 0.f; }
                    else
                    {
                    WXP.BoltShow -= Dt;
                    const float Elapsed = WXP.BoltDur - WXP.BoltShow;
                    const float Flick   = BoltFlick(Elapsed, WXP.BoltDur);

                    // ---- 云内闪本体：悬在云层高度、横向铺展，**不接地** ----
                    const FVector Ctr(PlayerLoc.X + WXP.BoltDir.X * WXP.BoltDist,
                                      PlayerLoc.Y + WXP.BoltDir.Y * WXP.BoltDist,
                                      PlayerLoc.Z + CloudHiM * 100.f);
                    BoltA->SetActorLocation(Ctr);
                    const FVector ZA = (CamLoc - Ctr).GetSafeNormal();
                    FVector XA = FVector::CrossProduct(FVector::UpVector, ZA).GetSafeNormal();
                    if (XA.IsNearlyZero()) { XA = FVector::RightVector; }
                    const FRotator BR = FRotationMatrix::MakeFromZX(ZA, XA).Rotator();
                    // ★★★11-26 08:14 —— 那根**竖直光柱**就是这道闪。
                    //   旧版 `BR.Roll += 90` 又把缩放换成 (Hi, Wid)，两个操作叠起来等于
                    //   "矩形转成 220m 竖条"，从地面看就是一根直插天上的光棒（完全不是云内闪）。
                    //   正解：**不要 roll**，矩形直接 220 宽 × 70 高；竖向闪电纹理被水平拉伸，
                    //   主干自然横着走 ⇒ 才是"云层里横向一亮"。
                    BoltA->SetActorRotation(BR);
                    if (WXP.BoltComp)
                    {
                        WXP.BoltComp->SetRelativeScale3D(FVector(BoltWidM, BoltHiM, 1.f));
                        WXP.BoltComp->SetVisibility(true);
                    }
                    if (WXP.BoltMID)
                    {
                        WXP.BoltMID->SetScalarParameterValue(FName(TEXT("Glow")), 11.f * Flick);
                    }

                    // ---- 云层照亮层：**天上**的一团柔光，跟那道闪同一个方位 ----
                    // ★★11-26 07:1x ：
                    //   旧版这层是"贴镜头前 6m 的 40m 光斑"⇒ 玩家一低头看地基，
                    //   它就直接糊在地基/平台上，看着完全就是"闪电打在地基上闪了一下"。
                    //   现在搬到天上：云内闪方位 + 水平 300m、高空 250m（仰角约 40°），
                    //   尺寸 1200m —— 抬头就是"那一片云被照亮"，低头永远看不到它。
                    if (WXP.FlashComp)
                    {
                        const FVector FP(PlayerLoc.X + WXP.BoltDir.X * 30000.f,
                                         PlayerLoc.Y + WXP.BoltDir.Y * 30000.f,
                                         PlayerLoc.Z + 25000.f);
                        WXP.FlashComp->SetWorldLocation(FP);
                        // Plane 默认法线 +Z；翻成朝下，保证从地面往上看是正面
                        WXP.FlashComp->SetWorldRotation(FRotator(0.f, 0.f, 180.f));
                        WXP.FlashComp->SetRelativeScale3D(FVector(1200.f, 1200.f, 1.f));
                        if (WXP.FlashMID)
                        {
                            WXP.FlashMID->SetScalarParameterValue(FName(TEXT("Glow")), 0.55f * Flick);
                        }
                        WXP.FlashComp->SetVisibility(true);
                    }
                    }   // else (!BoltA)
                }
                else
                {
                    if (WXP.BoltComp)  { WXP.BoltComp->SetVisibility(false); }
                    if (WXP.FlashComp) { WXP.FlashComp->SetVisibility(false); }
                }
            }
            else if (WXP.BoltShow > 0.f)
            {
                // 天气转晴但还有一个没播完的闪
                WXP.BoltShow -= Dt;
                const bool bOn = WXP.BoltShow > 0.f;
                if (IsValid(WXP.BoltComp))  { WXP.BoltComp->SetVisibility(bOn); }
                if (IsValid(WXP.FlashComp)) { WXP.FlashComp->SetVisibility(bOn); }
            }
            else
            {
                if (IsValid(WXP.BoltComp))  { WXP.BoltComp->SetVisibility(false); }
                if (IsValid(WXP.FlashComp)) { WXP.FlashComp->SetVisibility(false); }
            }
        }
    }

    // ★★★11-26 06:30 / "跟调速没关系的，你设置的时候没做好" —— 真根因：
    //   主 Update 是 `SetTimer(..., 0.1f, true)`（10Hz 定时器），而粒子推进用的是
    //   `World->GetDeltaSeconds()`（每帧 ~0.0167s）。
    //   ⇒ 每 0.1 秒只推进了"1/6 帧的距离"：设定 21 m/s 实际只有 3.5 m/s（慢 6 倍），
    //     而且位置只有 10Hz 的更新率 ⇒ 雨丝是"一顿一顿地跳"，怎么调速度都不对。
    //   修法：粒子/闪电改由 **FTSTicker 每帧驱动**；天气强度仍由 0.1s 的 Update 写进下面几个变量
    //   （平滑插值本来就在 Update 里做，10Hz 采样足够了）。
    static float GWxRain = 0.f, GWxSnow = 0.f, GWxLightning = 0.f, GWxWind = 0.f;
    static FVector GWxPlayerLoc = FVector::ZeroVector;
    static TWeakObjectPtr<UWorld> GWxWorld;
    static FTSTicker::FDelegateHandle GWxTickHandle;

    static bool SEPWeatherParticlesTick(float DeltaTime)
    {
        UWorld* W = GWxWorld.Get();
        if (!W) { GWxTickHandle.Reset(); return false; }   // 世界没了 ⇒ 停止 ticker
        // ★★★11-26 08:12 "雪焊在头顶 1km" 的元凶就在这一行：
        //   GWxPlayerLoc 默认 ZeroVector，只在 10Hz 的 Update 里被赋值；ticker 是**每帧**且常常
        //   先于第一次 Update 执行 ⇒ 这里把一个 (0,0,0) 喂了进去，锚点建在 Z=0，
        //   下一次 Update 写入真实 Z（本图 ≈100212）后整池被平移了一个"世界基准高度"。
        //   兜底：PL 无效就现取相机（其次 Pawn），都拿不到就本帧不推进（宁可不画，不能建错锚点）。
        FVector PL = GWxPlayerLoc;
        if (PL.IsNearlyZero())
        {
            if (APlayerCameraManager* CM = UGameplayStatics::GetPlayerCameraManager(W, 0))
            {
                PL = CM->GetCameraLocation();
            }
            else if (APawn* P = UGameplayStatics::GetPlayerPawn(W, 0))
            {
                PL = P->GetActorLocation();
            }
            if (PL.IsNearlyZero()) { return true; }
        }
        SEPUpdateWeatherParticles(W, PL, DeltaTime, GWxRain, GWxSnow, GWxLightning, GWxWind);
        return true;
    }

    static void SEPEnsureWeatherTick(UWorld* World)
    {
        GWxWorld = World;
        if (!GWxTickHandle.IsValid())
        {
            GWxTickHandle = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateStatic(&SEPWeatherParticlesTick), 0.f);
        }
    }

    static void SEPStopWeatherTick()
    {
        if (GWxTickHandle.IsValid())
        {
            FTSTicker::GetCoreTicker().RemoveTicker(GWxTickHandle);
            GWxTickHandle.Reset();
        }
    }

    static void SEPUpdateWeatherFX(float Rain, float Snow, float Lightning,
                                   UWorld* World = nullptr, const FVector& PlayerLoc = FVector::ZeroVector)
    {
        if (!bEnableWeatherFX) return;   // ★止血：不碰任何粒子组件
        // ★2026-11-25 03:48 天气从天上下来：粒子组件不挂 Pawn，每帧摆到玩家上方高空。
        //   只靠 IsValid 挡 GC（换图重建交给 OnWorldBeginPlay 的 bForce=true）。
        const bool RainAlive = IsValid(WX.Rain);
        const bool SnowAlive = IsValid(WX.Snow);
        const bool BoltAlive = IsValid(WX.Lightning);
        // ★高空落点：玩家 XY + 高空 Z（30m=3000uu），粒子朝下喷 ⇒ 从视野上方落下，不糊脸。
        static constexpr float FXHeightUU = 3000.f;
        const FVector FXLoc(PlayerLoc.X, PlayerLoc.Y, PlayerLoc.Z + FXHeightUU);
        // ★无 attach parent 的组件用 SetWorldLocation 会读坏父级变换指针（崩 0x1e31f0e48）。
        //   组件不 attach 时 RelativeLocation == 世界坐标，直接用 SetRelativeLocation 即可。
        if (RainAlive) WX.Rain->SetRelativeLocation(FXLoc);
        if (SnowAlive) WX.Snow->SetRelativeLocation(FXLoc);
        if (BoltAlive) WX.Lightning->SetRelativeLocation(FXLoc);
        // 雨：Rain>0.1 激活；雪：Snow>0.05 激活；闪电：Lightning>0.2 激活
        if (RainAlive) WX.Rain->SetActive(Rain > 0.1f, true);
        if (SnowAlive) WX.Snow->SetActive(Snow > 0.05f, true);
        if (BoltAlive) WX.Lightning->SetActive(Lightning > 0.2f, true);
    }

    /**
     * ★11-26 02:24 把游戏内时间跳到指定小时（只往前跳，绝不倒流，避免状态机异常）。
     * 用 TimeOffsetSec 偏移，不改 Elapsed ⇒ 天气/季节/星空重排/月相节奏全不受影响，
     * 只有"太阳月亮的位置和光照"跟着走。供 SEP.Time / SEP.Eclipse 1 使用。
     */
    static void SEPSetHour(float TargetHour)
    {
        TargetHour = FMath::Fmod(FMath::Max(0.f, TargetHour), 24.f);
        const double Cur = Cycle::CurrentElapsed;
        const float CurH = FMath::Fmod(8.f + (Cur + Cycle::TimeOffsetSec) / Cycle::DAY_CYCLE_SEC * 24.f, 24.f);
        float Delta = TargetHour - CurH;
        if (Delta < 0.f)
        {
            Delta += 24.f;
        }
        Cycle::TimeOffsetSec += Delta / 24.f * Cycle::DAY_CYCLE_SEC;
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPTime] %02d:%02d -> %02d:00 (jump %+.1f h, offset=%.0fs)"),
            FMath::FloorToInt(CurH), FMath::RoundToInt((CurH - FMath::FloorToInt(CurH)) * 60.f),
            FMath::FloorToInt(TargetHour), Delta, Cycle::TimeOffsetSec);
    }

    /**
     * 每 tick 更新夜晚三件套：月光强度/月亮位置/星空显隐。
     */
    static void SEPUpdateNight(float Hours, float DayFactor, const FVector& PlayerLoc, UWorld* World = nullptr,
        float Elapsed = 0.f)
    {
        // ★11-28 07:49 肥鱼：全扫世界报真类名，找第二月亮（每帧函数里只打一次）。
        //   不用TActorIterator(520140 ABI必崩)，用GetAllActorsOfClass(AActor)同样扫全部。
        if (World)
        {
            static bool bSkyScanned = false;
            if (!bSkyScanned)
            {
                bSkyScanned = true;
                TArray<AActor*> AllActors;
                UGameplayStatics::GetAllActorsOfClass(World, AActor::StaticClass(), AllActors);
                UE_LOG(LogSEPEnv, Warning, TEXT("[SkyScan] total actors=%d"), AllActors.Num());
                int32 HitN = 0;
                for (AActor* A : AllActors)
                {
                    if (!IsValid(A)) { continue; }
                    const FString ClsPath = A->GetClass() ? A->GetClass()->GetPathName() : FString(TEXT("-"));
                    if (ClsPath.Contains(TEXT("Planet")) || ClsPath.Contains(TEXT("Moon"))
                        || ClsPath.Contains(TEXT("Sky")) || ClsPath.Contains(TEXT("Celest")))
                    {
                        if (++HitN > 30) { break; }
                        UE_LOG(LogSEPEnv, Warning, TEXT("[SkyScan] %s actor='%s' hidden=%d loc=%s"),
                            *ClsPath, *A->GetName(), A->IsHidden() ? 1 : 0, *A->GetActorLocation().ToString());
                    }
                }
            }
        }
        // ★2026-11-25 03:29 肥鱼"World 对象不 root、用前双检"：
        //   PDB 定位崩点 0x2cf15 = MoonLight->SetIntensity 虚调用，static 裸指针跨世界被 GC。
        //   IsValid 挡 GC，GetWorld()==当前World 挡旧世界残留（换图后不能拿旧组件调虚函数）。
        auto IsLiveWorldObj = [World](const UObject* Obj) -> bool
        {
            if (!IsValid(Obj)) return false;
            const UWorld* ObjWorld = Obj->GetWorld();
            return !World || !ObjWorld || ObjWorld == World;  // World 为空时只靠 IsValid
        };
        // ★2026-11-25 06:15 修"黄昏空窗 BUG"：旧月亮门 19.3 才开，但 DayFactor 18 点就归零 ⇒
        //   18→19.3 有 1.3 游戏小时太阳落了月亮没升，阴天只剩天光=暗。
        //   新：月亮门贴日落 17.8→19.0 渐入（黄昏就接棒）；黎明末 4.5→5.5 渐出；跨午夜正确。
        auto MoonGateFn = [](float H) -> float
        {
            if (H >= 17.8f) return FMath::Clamp((H - 17.8f) / 1.2f, 0.f, 1.f);  // 黄昏接棒渐入
            if (H >= 6.4f)  return 0.f;                                          // 天亮无月
            return 1.f - FMath::Clamp((H - 4.6f) / 1.8f, 0.f, 1.f);             // 黎明末渐出(跨午夜正确)
        };
        const float MoonGate = MoonGateFn(Hours);
        if (!IsLiveWorldObj(Cycle::MoonLight) && !IsLiveWorldObj(Cycle::MoonBody)
            && !IsLiveWorldObj(Cycle::StarSphere) && !IsLiveWorldObj(Cycle::StarDots)
            && !IsLiveWorldObj(Cycle::FillLight))
        {
            return;
        }
        // 失效的组件指针清空，防止后续虚调用读坏 vtable
        if (!IsLiveWorldObj(Cycle::MoonLight)) { Cycle::MoonLight = nullptr; }
        if (!IsLiveWorldObj(Cycle::FillLight)) { Cycle::FillLight = nullptr; }
        if (!IsLiveWorldObj(Cycle::MoonBody)) { Cycle::MoonBody = nullptr; }
        if (!IsLiveWorldObj(Cycle::StarSphere)) { Cycle::StarSphere = nullptr; }
        if (!IsLiveWorldObj(Cycle::StarDots)) { Cycle::StarDots = nullptr; Cycle::StarDotsISM = nullptr; }
        if (!IsValid(Cycle::MoonMID)) { Cycle::MoonMID = nullptr; }
        const float NightFactor = 1.f - DayFactor;  // 0=白天 1=深夜

        // ★天气遮蔽：用平滑中的当前雨/雪强度算（跟着 MPC 一起渐变，不跳变）
        const float CloudCover = FMath::Clamp(
            FMath::Max(Cycle::CurWeather.Rain,
                       Cycle::CurWeather.Snow > -5.f ? Cycle::CurWeather.Snow : 0.f), 0.f, 1.f);
        // 月光被云削弱：雨越大越暗（最大削到 12%），但保留微弱月光
        // ★05:52 ：旧 MoonLightScale=1-CloudCover*0.88
        //   雨夜还剩 0.60（月亮亮挂天上）。改：用 SunBlock（含云量+雨+雪，更准）判阴晴，
        //   非晴天(SunBlock>0.4)把月光压到 0.05 弱光，晴天保留完整月光。
        //   ★06:12 ：
        //   晴夜月光基准 1.25（强，仍低于白天太阳 2.22 不会像白天）；阴雨夜 0.28 弱光（看得见但暗）。
        //   天体本体另由 SunBlock>0.4 隐藏（下面 MoonBody），这里只控照明强度。
        //   ★06:18 修"天气切换月光硬跳变"：SunBlock>0.4 硬判导致 1.25↔0.28 瞬间跳。
        //   改连续插值：SunBlock 0.3→0.7 平滑从强月光(1.25)过渡到弱月光(0.28)，无闪烁。
        const float OvercastBlend = FMath::Clamp((Cycle::SunBlock - 0.3f) / 0.4f, 0.f, 1.f);
        // ★11-28 12:18 阴雨夜月光0.28太黑：抬到0.50(暴雨夜也能看清)。
        const float MoonBaseIntensity = FMath::Lerp(1.25f, 0.50f, OvercastBlend);
        const float MoonLightScale = 1.f;  // 遮蔽已并入 MoonBaseIntensity

        // ★★11-28 09:32 真实天文解算：太阳/月亮位置全部走球面公式(纬度+赤纬+时角)。
        //   一次算好存 Cycle，本函数(月亮)与 SEPUpdateCycle(太阳)共用同一结果。
        // ★11-28 13:39 月相/时角/画月牙全部同源：SEPUpdateCelestial算黄经差写入Cycle::DebugPhase。
        SEPUpdateCelestial(Hours, Elapsed);
        const float PhaseYaw = Cycle::DebugPhase;   // 与黄经差、时角同源(不再各自Elaborate算)
        const float MoonYaw = Cycle::MoonAziYaw;   // 真实天文方位(含纬度/赤纬/月龄)

        if (IsLiveWorldObj(Cycle::MoonLight))
        {
            // ★2026-11-25 06:03 ：
            //   旧 16点就渐入月光、17点本体现身=日落前就升月（抢了黄昏）。
            //   新时序：18点日落 → 18~19.5黄昏(只留天光余光，无月) → 19.5~21月亮渐入 → 入夜。
            // ★★11-28 09:27 ：旧 MoonNightF=NightFactor×MoonGate,
            //   黄昏(h≈17.5)太阳没全落⇒NightFactor低⇒月光=0,即使月亮已升起。
            //   按现实：月亮在地平线上就有光，强度看相位亮度 illum=(1-cos(2πPhase))/2
            //   (新月≈0无光、满月=1最强)，不再依赖 NightFactor/MoonGate。
            const float MoonIllumInt = 0.5f * (1.f - FMath::Cos(PhaseYaw * 6.2831853f));
            // ★07:13 月亮在地平线下不投光：用相位绑定的原始 elev 做闸门（跟本体下沉同一条曲线）。
            const float MoonElevInt = Cycle::MoonElev;   // 真实天文高度角(纬度+赤纬+时角)
            // ★11-28 12:57 月出月落渐变(真实天文)：月光按高度角 -6°~+6° 平滑消光。
            // ★11-28 14:38 恢复物理闸门(分母12)：14:34的÷8是拍脑袋抬月光不物理，撤销。
            //   黎明前最暗段改由Fill灯"大气余辉"补，不动月光。
            // ★★11-30 08:12 按真实天文：月亮落到地平线以下就**不再投光**（地球挡住直射月光）。
            //   旧式下限写死 0.35，月亮到 −20° 仍以 0.35 强度照射，而它的方向是
            //   SetWorldRotation(−MoonElev) ⇒ 在地平线下时方向朝下，只照亮物体底面
            //   （船底/平台底面发蓝），现实里不存在这种光。
            //   新窗口：−2° 起有光 → +6° 满额，与本体淡出同一条曲线。
            const float MoonAboveK = FMath::Clamp((MoonElevInt + 2.f) / 8.f, 0.f, 1.f);
            // ★11-25 23:06 月全食：月光跟着掉（现实中本影里几乎没直射月光，只剩一点暗红），
            //   但不给到 0 —— 不然玩家脚下瞬间全黑，体验很差。
            const float LEcl = FMath::Clamp(Cycle::LunarEclipse, 0.f, 1.f);
            // ★★11-30 06:45 **白天月光必须归零**。
            //   真凶：月光是 bAtmosphereSunLight(Index=1) 的**第二颗大气太阳**，
            //   而这里旧算式只有 illum×elev 两个闸门，**没有"白天"闸门** ⇒ 白天仍以 0.42 强度、
            //   贴着地平线(elev≈0°)照射 SkyAtmosphere。贴地光程极长，Rayleigh 把它散射成橙红，
            //   等于在正午的天空里塞了一颗"假日落太阳"，整片天被染橙、地平线一圈橙光晕
            //   （Rayleigh 从 0.12 提到 1.0 后这个贡献放大 ~20 倍，所以从灰青变成橙褐）。
            //   现实比例：阳光≈月光 40 万倍，白天月光对天空颜色的贡献就是 0。
            //   月亮**本体**照旧按天文位置显示（白天也看得见月亮），只有照明/大气散射归零。
            //   闸门按真实太阳高度角：+8° 以上全关、-2° 以下全开，中间 10° 平滑过渡。
            const float MoonDayOff = 1.f - FMath::Clamp((Cycle::SunElev + 2.f) / 10.f, 0.f, 1.f);
            Cycle::MoonLight->SetIntensity(MoonBaseIntensity * MoonIllumInt * MoonAboveK * (1.f - 0.88f * LEcl) * MoonDayOff);
            if (LEcl > 0.01f)
            {
                Cycle::MoonLight->SetLightColor(FMath::Lerp(
                    FLinearColor(0.62f, 0.74f, 1.0f), FLinearColor(0.85f, 0.34f, 0.22f, 1.f), LEcl));
            }
            else
            {
                Cycle::MoonLight->SetLightColor(FLinearColor(0.62f, 0.74f, 1.0f));
            }
            // ★★11-28 09:32 真实天文高度角(含纬度/赤纬/月龄)，地平线下继续沉(强度已按elev掐)
            Cycle::MoonLight->SetWorldRotation(FRotator(-Cycle::MoonElev, MoonYaw, 0.f));
        }
        if (IsLiveWorldObj(Cycle::MoonBody))
        {
            // ★★11-25 23:05 月相节奏改成"现实档"：一个朔望月 = 29.53 个游戏日（≈3 小时现实时间）。
            //   旧版 Phase=Hours/24 ⇒ 一天走完 8 相位，同一个晚上同一时刻永远是同一个月相（很假）。
            //   现在每夜相位只推进 1/29.53，一个通宵内几乎不变，跟天天看月亮的感觉一致。
            // ★11-28 13:39 肥鱼：月相也从黄经差算(与时角同源)，Eliminate"两处改LunationDays"隐患。
            //   画月牙/月光亮度/时角现在全部读 Cycle::DebugPhase=(LambdaMoon-LambdaSun)/360。
            float Phase = Cycle::DebugPhase;
            // ★11-25 23:06 月食只可能发生在满月：食分渐入时把相位并到 0.5，
            //   否则会出现"月牙被地球影子吃掉"这种根本不存在的东西。
            Phase = FMath::Lerp(Phase, 0.5f, FMath::Clamp(Cycle::LunarEclipse, 0.f, 1.f));
            // 亮面占比 illum = (1-cos(2π·Phase))/2：新月 0 / 满月 1。诊断与亮度补偿共用。
            const float Illum = 0.5f * (1.f - FMath::Cos(Phase * 6.2831853f));
            // ★★11-26 04:05 ——盘面是一块**没有任何环形山纹理的
            //   均匀发灰圆盘**。两处叠加把月面细节全糊掉了：
            //   ① Bright 高到 2.2~6.5：Emissive=albedo*lit*Bright 直接顶到 1.0 以上，
            //      高地在亮面整片 clip 成同一个白，月海(暗)只能靠 0.1 白底光勉强拉开 ⇒ 对比度归零；
            //   ② 月亮挂在 45km 外：这段距离的雾/空气透视把剩下的对比再压一遍并染成天空蓝。
            //   现在 Bright 峰值压到 1.15（满月高地刚好不 clip），月牙靠 illum 补偿到 2.4 保证可见。
            const float MoonBright = FMath::Clamp(1.0f + (1.f - Illum) * 1.2f, 1.0f, 2.2f);
            // ★★11-30 08:12 按真实天文：**白天月亮不消失，只是对比度低**。
            //   真实世界太阳 45° 时月亮照样挂在天上，只是月面亮度只有天空的百分之几，
            //   肉眼勉强能看到一个淡白盘。旧代码把它整盘缩到 0，
            //   再叠一层 hidden，那是假的。现在只压亮度、位置与大小全部保留真实。
            //   太阳 +8° 以上 → 0.30（淡白盘，看得出是月亮但绝不抢眼）；
            //   −6° 以下 → 1.0（夜里满亮）；中间 14° 平滑过渡，黎明不会"啪"一下变亮。
            const float MoonDayContrast = FMath::Lerp(0.30f, 1.0f,
                FMath::Clamp((8.f - Cycle::SunElev) / 14.f, 0.f, 1.f));
            // ★★11-26 03:15 **月亮不再兼任日食黑盘**：
            //   旧代码日食期间把月亮相位强归 0、位置搬到太阳前、尺寸缩到 1/9，
            //   每轮演示都要来回一趟 ⇒ 玩家看到月亮忽大忽小、忽隐忽现。
            //   现在黑盘是独立的 Cycle::EclBody，月亮这里一个日食变量都不碰。
            if (Cycle::MoonMID)
            {
                // Phase：0=新月（背光，全暗）/ 0.25=上弦 / 0.5=满月 / 0.75=下弦。
                Cycle::MoonMID->SetScalarParameterValue(TEXT("Phase"), Phase);
                // ★★11-26 04:45 **sin/cos 必须在 C++ 算**。
                //   材质里用 Sine/Cosine 节点会被 UE 折进 preshader（CPU 预计算），
                //   运行期实际取到 Phase=0 ⇒ ndl=-nz≤0 ⇒ lit≡0 ⇒ 月亮整盘纯黑
                //   （证据：dump 出的 BasePassPixelShader.usf 里 sin/cos 取自
                //    Material_PreshaderBuffer[0].x/.y）。改为直接传光照方向分量：
                //     ndl = dx*Lx + nz*Lz，Lx=sin(φ) / Lz=-cos(φ)
                {
                    const float Phi = Phase * 6.2831853f;
                    Cycle::MoonMID->SetScalarParameterValue(TEXT("Lx"), FMath::Sin(Phi));
                    Cycle::MoonMID->SetScalarParameterValue(TEXT("Lz"), -FMath::Cos(Phi));
                }
                // 月全食：材质内把月面混成暗红（大气折射的红色残余光）并压暗，
                //   不是简单染色 —— 暗面/亮面都保留纹理，只是整体落到血月的色域。
                const float LE = FMath::Clamp(Cycle::LunarEclipse, 0.f, 1.f);
                Cycle::MoonMID->SetScalarParameterValue(TEXT("Eclipse"), LE);
                // 旧 Atlas 材质（兜底路径）用 Tint 压色；新材质没有 Tint 参数，写了也无副作用。
                if (LE > 0.01f)
                {
                    Cycle::MoonMID->SetVectorParameterValue(TEXT("Tint"), FMath::Lerp(
                        FLinearColor(1.f, 1.f, 1.f, 1.f),
                        FLinearColor(0.36f, 0.10f, 0.06f, 1.f), LE));
                }
                // ★★11-26 03:50 ——盘面比夜空还暗，没有月面纹理。
                //   诊断结论：UNLIT 材质的亮面完全由 lit=saturate(ndl*7)*limb 决定，
                //   相位靠近新月时全盘 ndl<0 ⇒ lit=0 ⇒ 只剩 0.012 常数底光 ⇒ 一块均匀暗盘。
                //   （真实照片里新月也几乎看不见；但玩家会以为材质坏了。）
                //   两手准备：
                //   ① Bright 随亮面占比反向补偿 —— 月牙越细越亮，保证"有月亮"就一定看得见；
                //      illum = (1-cos(2π·Phase))/2，新月 0 / 满月 1。
                //   ② Ambient（材质新增的地照底光参数）兜住暗面：0.10 ⇒ 暗面也有月海纹理，
                //      不再是死灰一块。旧材质没有该参数，写入无副作用。
                Cycle::MoonMID->SetScalarParameterValue(TEXT("Bright"), MoonBright * MoonDayContrast);
                // 地照底光：默认 0（诊断用，见 Cycle::MoonAmbient 注释）。`SEP.MoonAmb 0.06` 加回。
                // ★11-30 06:20 新月兜底：月亮固定在太阳对面后，新月那晚它整夜在天上，
                //   亮面 illum≈0 ⇒ 只剩底光。给 0.10 的地照（暗面反射地球光），
                //   暗面能显出月海轮廓，不会是一块死黑圆盘。
                const float NewMoonEarthshine = 0.06f
                    * FMath::Clamp((0.12f - Illum) / 0.12f, 0.f, 1.f);
                Cycle::MoonMID->SetScalarParameterValue(TEXT("Ambient"),
                    FMath::Max(Cycle::MoonAmbient, NewMoonEarthshine));
                // 诊断直出：1 = 忽略相位（满月 albedo 直出），0 = 正常相位。
                Cycle::MoonMID->SetScalarParameterValue(TEXT("Raw"), Cycle::MoonRaw);
            }
            // ★★11-25 23:05 月亮本体换了 /Engine/BasicShapes/Plane（100uu 见方），
            //   平时角直径 ~2.1°（跟随太阳 ×1.06）；距离 8km 见下方 Dist，scale 由角径反解。
            // ★06:05 月亮本体用统一 MoonGate（黄昏末渐现、黎明末渐隐，跨午夜正确）
            const float SunsetApproachBody = MoonGate;
            // ★★11-26 07:24 ：
            //   旧判据 SunBlock>0.88 只在暴雨/暴雪才藏月，阴天(≈0.56)月亮照样挂天上。
            //   改成与太阳/星空**同一条曲线**（SunOvercastBlend 口径），
            //   但不用 SetActorHiddenInGame 硬切，
            //   而是把这条系数乘进下面 SetActorScale3D ⇒ 平滑淡出／淡入。
            const float MoonWeatherK = FMath::Clamp((Cycle::SunBlock - 0.3f) / 0.4f, 0.f, 1.f)
                * ((Cycle::LunarEclipse > 0.05f) ? 0.f : 1.f);   // 月食时必须看得见
            // ★★11-28 12:57 月出月落渐变：不再 MoonElev<=0 硬隐藏(会"啪"一下消失)。
            //   高度角 -3°~+3° 用缩放平滑淡入/淡出，落到 -3° 以下才真隐藏。
            //   (大气消光让月亮贴地平线时又暗又扁，缩放淡出正好模拟)
            const bool bMoonDeepBelow = Cycle::MoonElev <= -3.f;
            // ★★11-30 08:12 删除 MoonDayFade。
            //   ：真实白天月亮**就在天上**，只是对比度低到
            //   2~3%，肉眼勉强能看出一个淡白盘。因此白天不再隐藏、也不再缩放，
            //   只按 MoonDayContrast 压亮度（上面 Bright 已乘）。
            //   白天看不见新月/月牙则自然成立：那是 illum 决定的，月面本来就暗，
            //   不需要人为藏起来。
            Cycle::MoonBody->SetActorHiddenInGame(!Cycle::bMoonDebugForce && (
                !Cycle::bMoonEnabled || bMoonDeepBelow));
            const float MoonHorizonFade = FMath::Clamp((Cycle::MoonElev + 3.f) / 6.f, 0.f, 1.f);
            const float YawRad = FMath::DegreesToRadians(MoonYaw);
            const float ElevRad = FMath::DegreesToRadians(FMath::Clamp(Cycle::MoonElev, -80.f, 80.f));
            // ★★11-26 04:05 距离 45km → 8km（和日食黑盘同口径）。
            //   45km 处的大气雾/空气透视会把月面纹理洗成一块均匀灰蓝，
            //   8km 透射率约 0.85，环形山/月海能正常显示；角直径不变（下面按 Dist 反解 scale）。
            const float Dist = 800000.f;
            const FVector MoonOffset(
                FMath::Cos(YawRad) * FMath::Cos(ElevRad) * Dist,
                FMath::Sin(YawRad) * FMath::Cos(ElevRad) * Dist,
                FMath::Sin(ElevRad) * Dist);

            // ---- 月亮本体收尾（★03:15 尺寸恒定，日食一律交给独立的 Cycle::EclBody）----
            const FVector MoonLoc = PlayerLoc + MoonOffset;
            Cycle::MoonBody->SetActorLocation(MoonLoc);
            // ★11-28 14:20 极光彩蛋跟随玩家：挂玩家上空20km、极光平面。
            if (IsLiveWorldObj(Cycle::AuroraEgg))
            {
                // Plane默认法线朝上+Z,挂在玩家头顶时看到的是背面(单面不渲染)。
                // Pitch=180让法线朝下对着玩家。
                Cycle::AuroraEgg->SetActorLocation(PlayerLoc + FVector(0.f, 0.f, 2000000.f));
                Cycle::AuroraEgg->SetActorRotation(FRotator(180.f, 0.f, 0.f));
            }
            // ★★11-26 03:31 月亮角直径改为**跟随太阳**。
            //   旧版死写 2500 = 45km 处 250,000uu ⇒ 视直径 3.18°；太阳现在锁 2.0°
            //   ⇒ 月亮比太阳大 1.59 倍，一眼假。真实天象里月球视直径 ≈ 太阳（略大 2~8%，
            //   所以才会有日全食）。这里取 ×1.06 ⇒ 太阳 2.0° 时月亮 2.12°，肉眼几乎等大。
            //   `SEP.MoonSize <deg>` 可现场调，`SEP.MoonSize 0` 回到跟随太阳。
            const float MoonAngDeg = (Cycle::MoonAngleForce > 0.f)
                ? Cycle::MoonAngleForce
                : FMath::Clamp(Cycle::SunAngleDeg, 0.2f, 12.f) * 1.06f;
            // ★★11-28 09:35 真实地月距离：椭圆轨道近地点363300km/远地点405500km(±5.5%,e=0.0549)。
            //   近点月 anomalistic month=27.55天 → 视直径∝1/距离,近地点月亮大约14%。
            // ★★11-30 08:36 视直径改用**天文算法算出的真实地月距离**（384400/r）：
            //   近地点 363300km ⇒ ×1.058、远地点 405500km ⇒ ×0.948，差 11.6%。
            //   旧版用等角速度的"近点月"截断相位，与真实近点时刻错位；现在与月亮位置同源，
            //   所以"超级月亮"出现的时间点也和黄经、赤纬对得上。
            const float SizeFactor = Cycle::MoonDistRatio;
            // Plane(100uu) 在 Dist 处的角直径 = 2*atan(Scale*100/2/Dist) ⇒ 反解 Scale：
            const float MoonScale = FMath::Tan(FMath::DegreesToRadians(MoonAngDeg * 0.5f))
                * 2.f * Dist / 100.f * SizeFactor;
            // ★非晴天按 MoonWeatherK 平滑缩小（而不是硬隐藏），天气过渡时不会"啪"消失
            // ★★11-30 08:12 不再乘白天淡出：白天月亮的尺寸是真实的，只压亮度（见 MoonDayContrast）
            const float MoonVis = FMath::Max(0.001f, 1.f - MoonWeatherK);
            Cycle::MoonBody->SetActorScale3D(FVector(MoonScale * MoonVis, MoonScale * MoonVis, MoonScale * MoonVis));
            // billboard：平面法线 +Z（引擎 Plane 实测）⇒ 让 +Z 指向玩家，月亮永远正对镜头。
            const FVector ToPlayer = (PlayerLoc - MoonLoc).GetSafeNormal();
            if (!ToPlayer.IsNearlyZero())
            {
                Cycle::MoonBody->SetActorRotation(FRotationMatrix::MakeFromZ(ToPlayer).Rotator());
            }
            // ★11-26 03:50 月亮诊断（每 5 秒一条）：必须能用日志回答。
            //   读回 MID 实际参数值 —— 写入成功/失败、Phase 真实值一目了然。
            static float LastMoonDiagAt = -1000.f;
            if (Elapsed - LastMoonDiagAt > 5.f)
            {
                LastMoonDiagAt = Elapsed;
                float ReadPhase = -99.f, ReadBright = -99.f, ReadAmb = -99.f, ReadRaw = -99.f;
                float ReadLx = -99.f, ReadLz = -99.f;
                const bool bOkPhase = Cycle::MoonMID
                    ? Cycle::MoonMID->GetScalarParameterValue(FName(TEXT("Phase")), ReadPhase) : false;
                const bool bOkBright = Cycle::MoonMID
                    ? Cycle::MoonMID->GetScalarParameterValue(FName(TEXT("Bright")), ReadBright) : false;
                const bool bOkAmb = Cycle::MoonMID
                    ? Cycle::MoonMID->GetScalarParameterValue(FName(TEXT("Ambient")), ReadAmb) : false;
                const bool bOkRaw = Cycle::MoonMID
                    ? Cycle::MoonMID->GetScalarParameterValue(FName(TEXT("Raw")), ReadRaw) : false;
                const bool bOkLx = Cycle::MoonMID
                    ? Cycle::MoonMID->GetScalarParameterValue(FName(TEXT("Lx")), ReadLx) : false;
                const bool bOkLz = Cycle::MoonMID
                    ? Cycle::MoonMID->GetScalarParameterValue(FName(TEXT("Lz")), ReadLz) : false;
                // ★11-26 04:45 月亮到底在不在玩家视野里 —— ，
                //   光有 yaw/elev 数字没用，直接给“相机前向与月亮方向的夹角”(度)：
                //   <45 基本在画面内；>60 一定在视野外（别再去天上找）。
                float ViewAngDeg = -1.f;
                float ViewYawDeg = 0.f, ViewPitchDeg = 0.f;
                if (APlayerCameraManager* CamMgr = UGameplayStatics::GetPlayerCameraManager(World, 0))
                {
                    const FVector CamLoc = CamMgr->GetCameraLocation();
                    const FRotator CamRot = CamMgr->GetCameraRotation();
                    const FVector ToMoonV = (MoonLoc - CamLoc).GetSafeNormal();
                    if (!ToMoonV.IsNearlyZero())
                    {
                        ViewAngDeg = FMath::RadiansToDegrees(FMath::Acos(
                            FMath::Clamp(FVector::DotProduct(CamRot.Vector(), ToMoonV), -1.f, 1.f)));
                        ViewYawDeg = CamRot.Yaw;
                        ViewPitchDeg = CamRot.Pitch;
                    }
                }
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPMoonDiag] phase=%.3f illum=%.2f bright=%.2f angDeg=%.2f scale=%.0f ")
                    TEXT("hidden=%d mid=%d | read phase=%.3f(%d) bright=%.2f(%d) ambient=%.2f(%d) raw=%.2f(%d) ")
                    TEXT("Lx=%.3f(%d) Lz=%.3f(%d) | elev=%.1f lightI=%.3f | cam(yaw=%.1f pitch=%.1f) viewAng=%.1f"),
                    Phase, Illum, MoonBright, MoonAngDeg, MoonScale,
                    Cycle::MoonBody->IsHidden() ? 1 : 0, Cycle::MoonMID ? 1 : 0,
                    ReadPhase, bOkPhase ? 1 : 0, ReadBright, bOkBright ? 1 : 0,
                    ReadAmb, bOkAmb ? 1 : 0, ReadRaw, bOkRaw ? 1 : 0,
                    ReadLx, bOkLx ? 1 : 0, ReadLz, bOkLz ? 1 : 0,
                    Cycle::MoonElev,
                    IsLiveWorldObj(Cycle::MoonLight) ? Cycle::MoonLight->Intensity : -1.f,
                    ViewYawDeg, ViewPitchDeg, ViewAngDeg);
            }
        }

        // ============ 日食：独立黑盘 + 日冕（★11-26 03:15 从月亮块整段拆出）============
        //   尺寸锚点用"眼睛实测"，不用天文真值：
        //   白天截图里那颗太阳的光斑（盘 + bloom）半高宽 156px @1920×1080、水平 FOV 90°
        //   ⇒ 视直径 ≈7.3°。天文真值 0.535° 在这个引擎里只有 6 像素，
        //   照真值做出来的黑盘就是。
        //   所以黑盘取 4.0°（≈85px，盖住太阳核心盘 + 大部分光斑），日冕再向外铺到 6°。
        {
            const float SEcl = FMath::Clamp(Cycle::SolarEclipse, 0.f, 1.f);
            const bool bEclOn = (SEcl > 0.0005f)
                && IsLiveWorldObj(Cycle::EclBody) && IsLiveWorldObj(Cycle::CoronaBody);
            if (!bEclOn)
            {
                if (IsLiveWorldObj(Cycle::EclBody))    { Cycle::EclBody->SetActorHiddenInGame(true); }
                if (IsLiveWorldObj(Cycle::CoronaBody)) { Cycle::CoronaBody->SetActorHiddenInGame(true); }
                if (Cycle::CoronaMID) { Cycle::CoronaMID->SetScalarParameterValue(TEXT("Glow"), 0.f); }
            }
            else
            {
                // ---- 太阳方向：直接读主方向光的 -Forward（与大气 sun disk 严格同源）----
                //   旧式 SunDir=+(cosP·cosY, cosP·sinY, sinP) 与它水平差 180° ⇒ 黑盘被摆到太阳对面。
                const float SunDayPhaseE = (Hours - 6.f) / 24.f * 2.f * PI;
                const float SunPitchE = Cycle::SunElev;      // ★09:32 真实天文
                const float SunYawE = Cycle::SunAziYaw;
                const float SPRadE = FMath::DegreesToRadians(SunPitchE);
                const float SYRadE = FMath::DegreesToRadians(SunYawE);
                FVector SunDir(
                    -FMath::Cos(SPRadE) * FMath::Cos(SYRadE),
                    -FMath::Cos(SPRadE) * FMath::Sin(SYRadE),
                     FMath::Sin(SPRadE));
                TArray<AActor*> EclDirLights;
                UGameplayStatics::GetAllActorsOfClass(World, ADirectionalLight::StaticClass(), EclDirLights);
                for (AActor* LA : EclDirLights)
                {
                    if (!IsValid(LA)) { continue; }
                    const FString DLName = LA->GetName();
                    if (DLName.Contains(TEXT("SEPMoonLight")) || DLName.Contains(TEXT("SEPTwilightFill"))) { continue; }
                    UDirectionalLightComponent* LC = Cast<UDirectionalLightComponent>(
                        LA->GetComponentByClass(UDirectionalLightComponent::StaticClass()));
                    if (!LC || LC->Mobility.GetValue() != EComponentMobility::Movable) { continue; }
                    const FVector Fwd = LC->GetForwardVector();
                    if (!Fwd.IsNearlyZero()) { SunDir = -Fwd; }
                    break;
                }
                FVector SunRight = FVector::CrossProduct(SunDir, FVector::UpVector).GetSafeNormal();
                if (SunRight.IsNearlyZero()) { SunRight = FVector(1.f, 0.f, 0.f); }

                // ---- 黑盘几何 ----
                //   距离 8km：在云层之上（体积云 2~4km），不会被云飘过时挡住而"闪"；
                //   又足够近，指数高度雾透射 ~85%，纯黑盘不会被雾冲成灰蓝。
                const float EclDist = 800000.f;
                // ★★11-26 03:20 黑盘尺寸**不再写死**，按太阳实际角径等比推：
                //   盘角径 = SunAngleDeg（上面太阳段每 tick 锁定的那个值），半径再留 12% 余量
                //   ⇒ 全食时正好盖满太阳实体盘，不会露一圈"亮边"，也不会大得像个黑洞。
                //   plane 网格是 100uu 见方 ⇒ 半宽 50uu，scale = tan(半径角)*距离/50。
                const float SunAngDeg = FMath::Clamp(Cycle::SunAngleDeg, 0.2f, 12.f);
                const float EclAngDeg = SunAngDeg * 1.12f;
                const float EclAngScale = FMath::Tan(FMath::DegreesToRadians(EclAngDeg * 0.5f))
                    * EclDist / 50.f;
                // 滑入距离：黑盘半径 + 太阳半径 ⇒ 起点刚好挨着太阳边缘切进来，
                // 像"从日面边上咬进来"，而不是"一颗黑球在别的天空飞"。
                const float SlideDeg = (1.f - SEcl) * EclAngDeg * 1.10f;
                const FVector EclDir = (SunDir
                    + SunRight * FMath::Tan(FMath::DegreesToRadians(SlideDeg))).GetSafeNormal();
                const FVector EclLoc = PlayerLoc + EclDir * EclDist;
                // 出现过渡 0→0.02（≈0.12 秒）：这段黑盘仍处于隐藏态，
                // 玩家只看到它凭空出现在太阳前，不会看到"大月亮从天上飞过来"。
                const float EclBlend = FMath::SmoothStep(0.f, 0.02f, SEcl);
                Cycle::EclBody->SetActorHiddenInGame(EclBlend <= 0.01f);
                Cycle::EclBody->SetActorLocation(EclLoc);
                Cycle::EclBody->SetActorScale3D(FVector(EclAngScale, EclAngScale, EclAngScale));
                const FVector ToPlayerE = (PlayerLoc - EclLoc).GetSafeNormal();
                if (!ToPlayerE.IsNearlyZero())
                {
                    Cycle::EclBody->SetActorRotation(FRotationMatrix::MakeFromZ(ToPlayerE).Rotator());
                }

                // ---- 日冕（银白光环）----
                //   尺寸 = 黑盘 1.5 倍 ⇒ 贴图内圈半径(外径 1/3)正好落在黑盘边缘，
                //   内圈以里被黑盘（Masked 写深度）遮掉，只剩一圈干净光环（外径 6°≈128px）。
                //   出现曲线 0.55→0.95：偏食阶段天空太亮，日冕本来也看不见。
                const FVector CoronaLoc = PlayerLoc + EclDir * (EclDist * 1.02f);
                Cycle::CoronaBody->SetActorLocation(CoronaLoc);
                const float CoronaScale = EclAngScale * 1.5f;
                Cycle::CoronaBody->SetActorScale3D(FVector(CoronaScale, CoronaScale, CoronaScale));
                const FVector ToPlayerC = (PlayerLoc - CoronaLoc).GetSafeNormal();
                if (!ToPlayerC.IsNearlyZero())
                {
                    Cycle::CoronaBody->SetActorRotation(FRotationMatrix::MakeFromZ(ToPlayerC).Rotator());
                }
                // 上限 0.62：材质 Emissive = tex.rgb * Glow * 3，Glow=1 时等效 3 倍过曝，
                // 配合 TAA + bloom 在亚像素抖动下会"忽亮忽暗"。
                const float CoronaGlow = 0.62f * FMath::SmoothStep(0.55f, 0.95f, SEcl);
                if (Cycle::CoronaMID) { Cycle::CoronaMID->SetScalarParameterValue(TEXT("Glow"), CoronaGlow); }
                Cycle::CoronaBody->SetActorHiddenInGame(CoronaGlow <= 0.01f);

                // ---- 诊断：食分每过 1/4 档打一行，angle 应随食分上升趋近 0° ----
                static int32 EclGeoLogBucket = -1;
                const int32 GeoBucket = FMath::RoundToInt(SEcl * 4.f);
                if (GeoBucket != EclGeoLogBucket)
                {
                    EclGeoLogBucket = GeoBucket;
                    const float AngleDeg = FMath::RadiansToDegrees(FMath::Acos(
                        FMath::Clamp(FVector::DotProduct(SunDir, EclDir), -1.f, 1.f)));
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPEclipse] geo sun=(%.3f,%.3f,%.3f) disk=(%.3f,%.3f,%.3f) angle=%.2fdeg "
                             "sunAng=%.2fdeg diskAng=%.2fdeg scale=%.0f slide=%.2fdeg"),
                        SunDir.X, SunDir.Y, SunDir.Z,
                        EclDir.X, EclDir.Y, EclDir.Z, AngleDeg,
                        SunAngDeg, EclAngDeg, EclAngScale, SlideDeg);
                }
            }
        }
        // ★★11-25 21:49 。
        //   现在云是 3D 体积、星点在 500km 外 ⇒ 云的像素按深度天然挡住星，"云块遮星、云缝见星"自动成立，
        //   不需要（也不应该）再按云量整片隐藏——那会让"少云/多云"的夜晚整片星空消失。
        //   只保留两个硬隐藏：①白天；②极厚天气（暴雨/雷暴/暴风雪 Cloud>=0.85），
        //   避免"乌云压顶还满天星"的违和。
        // ★★11-25 22:31 "星空隐藏和出现的时机不对：太阳出来很久后才隐藏星空，
        //   月亮升起很久后才出现星空"——根因是判据用 NightFactor：
        //   NightFactor = 1 - DayFactor，DayFactor = clamp((SunPitch+8)/30)
        //   ⇒ NightFactor<0.15 等价于 SunPitch>+17.5°，
        //     太阳要升到地平线上 17.5°（约 07:00，日出后一小时）星空才隐藏；
        //     傍晚同理要等太阳落到 17.5° 以下才放星，与真实日出日落完全脱节。
        //   新判据直接绑太阳仰角（一手量，不经过 DayFactor 的宽映射）：
        //     SunPitch > +1°  → 全隐（太阳一出地平线星星立刻没有）
        //     SunPitch < -7°  → 全显（太阳落下去 7°，天足够黑）
        //     中间 8° 线性渐变，用星点几何缩放做"渐亮/渐暗"（材质 Color 参数不生效，
        //     面积∝缩放²，缩放从 0.02→1 就是清晰的淡入淡出）。
        // ★★11-28 12:44 修黎明全黑：星空还在用旧固定公式sin×70(h=6算出太阳0°→星空隐藏)，
        //   但太阳已改真实天文(h=6时真实elev=-13°,天还黑)⇒星星没了+天没亮=全黑。
        //   改用真实 Cycle::SunElev，星空跟着真实日出日落淡出。
        const float StarSunPitch = Cycle::SunElev;
        // ★11-30 14:05 星星按统一入夜曲线淡入（旧 (1-elev)/8 ⇒ 太阳沉到 −7° 就满天星，
        //   而那时天才刚暗 40 分钟，观感上"星和天一起啪地出来"）。现在 1.74h 里逐颗浮出来。
        // ★★11-30 14:26 修「白天满天星」：写成了 1−NightK，而 NightK 是**夜间量**
        //   （夜里=1、白天=0）⇒ 白天算出 1 = 星空满亮、夜里算出 0 = 星星全灭，**语义整个反了**。
        //   StarVis 是"可见度"（1=满天星，0=隐藏，下面 bStarHidden 判 ≤0.02），所以直接用 NightK：
        //   白天 −elev/20 < 0 ⇒ clamp 0 ⇒ 星星彻底隐藏；18:00 后随入夜曲线逐颗浮出。
        const float StarFade = SEPNightK();
        // ★★11-25 23:05 云层改成**连续压暗**（不再是 Cloud>=0.85 一刀切）：
        //   Cloud ≤0.57 完全不压（晴/少云满天星）、0.57→0.92 平滑压到 0，暴雨/暴风雪基本看不到星。
        //   深度遮挡那条照旧（星在 500km 外，云块天然挡在前面），两条合起来才自然。
        const float CloudDim = FMath::Clamp((0.92f - Cycle::CurWeather.Cloud) / 0.35f, 0.f, 1.f);
        float StarVis = StarFade * CloudDim;
        // ★★11-26 07:24 ：
        //   CloudDim 只按**云量**压，阴天(Cloud≈0.55)还剩 0.9 亮星满天的。这里再叠一条
        //   与太阳/月亮**同口径**的 SunBlock 曲线（含雨/雪/云），非晴天星空彻底藏掉。
        const float StarWeatherK = FMath::Clamp((Cycle::SunBlock - 0.3f) / 0.4f, 0.f, 1.f);
        StarVis *= (1.f - StarWeatherK);
        // ★★11-25 23:05 日全食：食甚时天真的会黑到见星 ⇒ 临时把星空放出来
        //   ★11-26 02:20 上限从 0.85 降到 0.62：真实日全食能看到亮星/行星，但天空仍比深夜亮，
        //   满天星 1.0 会显得"直接切到半夜"。0.62 配合太阳仰角平滑曲线，是"星星从暗蓝天里浮出来"。
        if (Cycle::SolarEclipse > 0.f)
        {
            StarVis = FMath::Max(StarVis, FMath::Clamp(Cycle::SolarEclipse * 0.62f, 0.f, 0.62f));
        }
        const bool bStarHidden = (StarVis <= 0.02f);
        if (IsLiveWorldObj(Cycle::StarDots))
        {
            Cycle::StarDots->SetActorHiddenInGame(bStarHidden);
            Cycle::StarDots->SetActorLocation(PlayerLoc);

            // ★★11-25 22:45 动态星空
            //   一个"太阳日"换一套排布。切换点定在正午（Hours=12 ⇔ Elapsed≡600s mod 3600），
            //   此时太阳最高、星空必然已隐藏 ⇒ 玩家看不到"整片星星瞬移"。
            //   种子 = hash(存档标识) ⊕ 夜序号 ⇒ 同档同夜可复现（重进游戏不会乱变），
            //   不同存档 / 不同夜晚各不相同。
            const int32 NightIdx = FMath::FloorToInt((Elapsed - 600.f) / Cycle::DAY_CYCLE_SEC);
            if (NightIdx != Cycle::StarNightIdx)
            {
                const uint32 Seed = HashCombine(
                    HashCombine(GetTypeHash(Cycle::SaveKey(World)), static_cast<uint32>(NightIdx)),
                    Cycle::StarSeedSalt);
                SEPReshuffleStarField(Seed, NightIdx);
            }
            // ★★11-30 08:36 恒星时驱动星空自转：赤经 = 恒星时的天体此刻正在中天。
            //   ⇒ 同一钟点看到的星空，每天提前 3.94 分钟（一年转满一圈），星座随季节更替。
            //   LST 由 SEPUpdateCelestial 每帧写入（= 平太阳时角 + 平黄经）。
            if (Cycle::bStarSpin)
            {
                Cycle::StarDots->SetActorRotation(FRotator(0.f, Cycle::LocalSiderealDeg, 0.f));
            }
            else
            {
                Cycle::StarDots->SetActorRotation(FRotator::ZeroRotator);
            }

            // ★★11-25 23:06 统一写缩放（渐变 × 闪烁）：只在 0.1s 到点 或 渐变变化>0.02 时批量写一次，
            //   不要每帧写 500 个 transform（白烧 CPU，实测每帧写也没更顺滑）。
            //   闪烁用每颗星自己的相位/速度，幅度 ±10%（面积∝缩放² ⇒ 亮度感约 ±20%）。
            const double StarNowSec = World ? World->GetTimeSeconds() : 0.0;
            if (bStarHidden)
            {
                Cycle::StarFadeState = -1.f;   // 下次显示时强制回到满尺寸
            }
            else if (StarNowSec - Cycle::LastStarScaleWrite >= 0.1
                || FMath::Abs(StarVis - Cycle::StarFadeState) >= 0.02f)
            {
                Cycle::LastStarScaleWrite = StarNowSec;
                Cycle::StarFadeState = StarVis;
                const int32 CN = FMath::Min(Cycle::StarComps.Num(), Cycle::StarScaleBase.Num());
                const float TT = static_cast<float>(StarNowSec);
                for (int32 ci = 0; ci < CN; ++ci)
                {
                    if (UStaticMeshComponent* SCg = Cycle::StarComps[ci].Get())
                    {
                        // ★14:43 北斗+北极星彩蛋：最后8颗默认缩0隐藏，SEP.BigDipper 1 才显示
                        constexpr int32 BigDipperCount = 8;
                        const bool bIsBD = (ci >= CN - BigDipperCount);
                        if (bIsBD && !Cycle::bBigDipperEgg)
                        {
                            SCg->SetRelativeScale3D(FVector::ZeroVector);
                            continue;
                        }
                        const float TwP = (ci < Cycle::StarTwPhase.Num()) ? Cycle::StarTwPhase[ci] : 0.f;
                        const float Tw = 1.f + 0.10f * FMath::Sin(TT * (1.1f + 1.3f * TwP) + TwP * 41.f);
                        const float SS = Cycle::StarScaleBase[ci] * Cycle::StarScaleK * StarVis * Tw;
                        SCg->SetRelativeScale3D(FVector(SS, SS, SS));
                    }
                }
            }

            // ★★11-26 05:15 流星雨
            //   ① 每天 roll 一次"今天是否有雨"（0.015%，按日序号只判一次）；
            //   ② 有雨 ⇒ 夜内随机时刻开始，持续 45~100 秒；
            //   ③ 雨中每秒 RainRate 颗，全部从同一辐射点沿大圆向外射（流星雨的同源特征）；
            //   ④ 每颗独立命寿 / 尾长 / 粗细 / 颜色，Glow 按亮度包络渐隐。
            //   只在星星看得清（StarVis>0.55）时下；组件挂 StarRoot ⇒ 跟着星空一起转。
            if (Cycle::MeteorComps.Num() > 0)
            {
                const int32 PoolN = Cycle::MeteorComps.Num();
                const bool bCanRain = !bStarHidden && StarVis > 0.55f && Cycle::MeteorMode != 2;

                // ★★11-26 05:47 每帧基准（全部换算到星壳本地空间，流星是 StarRoot 的子组件）
                //   连续三条意见的合并定稿：
                //     "你得跟随玩家相机呀" / "玩家看向哪个方向，流星雨就往哪个方向滑动" / "东升西落"
                //   ⇒ ① 出现在**玩家正在看的那片天**（天区中心 = 视线方向，仰角夹在 25°~78°）；
                //      ② 走向 = 屏幕上恒定"东→西"（西向投影到垂直视线的水平面，转身跟着转）；
                //      ③ 方向每帧重算 ⇒ 转头时新出的流星立刻换到新视野里，不会"留在原地"。
                FRotator StarRotNow = FRotator::ZeroRotator;
                if (IsLiveWorldObj(Cycle::StarDots))
                {
                    StarRotNow = Cycle::StarDots->GetActorRotation();
                }
                FVector CamFwdW = FVector::ForwardVector;
                if (APlayerCameraManager* CM = UGameplayStatics::GetPlayerCameraManager(World, 0))
                {
                    CamFwdW = CM->GetCameraRotation().Vector();
                }
                // 视线的水平朝向（玩家朝哪边看）；纯垂直朝天时水平分量退化，随便取一个正交向
                FVector HfW(CamFwdW.X, CamFwdW.Y, 0.f);
                if (HfW.SizeSquared() < 1e-4f)
                {
                    HfW = FVector(CamFwdW.Y, -CamFwdW.X, 0.f);
                }
                HfW = HfW.GetSafeNormal();
                const FVector HrW = FVector::CrossProduct(FVector::UpVector, HfW).GetSafeNormal();

                // ★★11-26 05:47 定稿："东升西落" + "看向哪就往哪滑" + "看向天空时从天空中划过"
                //   ① 流向 = **西向(-X) 投影到"垂直于视线的水平面"** ⇒ 屏幕上永远是从东往西横扫；
                //      玩家转身，这个"垂直视线的西向"跟着转 ⇒ 无论朝哪看，都是同一走向从画面扫过。
                //   ② 正对东西向时投影退化，退回"垂直视线的左右"（RainSide 开场随机，整场不变）。
                //   ③ 天区中心 = 视线方向，但**仰角夹在 25°~78°** ⇒ 就算低头看地，流星也在头顶天上，
                //      不会"贴地飞"或飞进地里。
                FVector FlowHW = FVector(-1.f, 0.f, 0.f)
                    - HfW * static_cast<float>(FVector(-1.f, 0.f, 0.f) | HfW);
                if (FlowHW.SizeSquared() < 0.09f)
                {
                    FlowHW = HrW * static_cast<float>(Cycle::RainSide);
                }
                FlowHW = FlowHW.GetSafeNormal();
                const float Tilt = FMath::DegreesToRadians(Cycle::RainTiltDeg);
                const FVector FlowW = (FlowHW * FMath::Cos(Tilt)
                    + FVector(0.f, 0.f, -1.f) * FMath::Sin(Tilt)).GetSafeNormal();
                const FVector FlowL = StarRotNow.UnrotateVector(FlowW).GetSafeNormal();

                const float SkyEl = FMath::Clamp(
                    FMath::Asin(FMath::Clamp(static_cast<float>(CamFwdW.Z), -1.f, 1.f)),
                    FMath::DegreesToRadians(25.f), FMath::DegreesToRadians(78.f));
                const FVector SkyAxisW = (HfW * FMath::Cos(SkyEl)
                    + FVector(0.f, 0.f, 1.f) * FMath::Sin(SkyEl)).GetSafeNormal();
                const FVector SkyAxisL = StarRotNow.UnrotateVector(SkyAxisW).GetSafeNormal();

                // 开场定一次"往左还是往右（退化时用）+ 多陡"，整场雨不变（不然每秒都在翻方向 = 乱）
                auto PickRainStyle = []()
                {
                    Cycle::RainSide    = (FMath::FRand() < 0.5f) ? 1 : -1;
                    Cycle::RainTiltDeg = FMath::FRandRange(12.f, 24.f);
                };

                // ---- 今天有没有雨：每个游戏日 roll 一次（0.015%）----
                //   ★11-26 05:54 。
                //   日序号（Cycle::StarNightIdx）= floor((Elapsed-600)/3600)，切换点在正午（太阳最高、
                //   星空必然隐藏），所以这次 roll 玩家看不到任何跳变；一天只会判一次。
                //   0.00015 ⇒ 平均约 6667 个游戏日一场（≈1.85 万小时）。调试照旧用 SEP.Meteor 1。
                if (Cycle::RainNightIdx != Cycle::StarNightIdx)
                {
                    Cycle::RainNightIdx = Cycle::StarNightIdx;
                    Cycle::bMeteorRainTonight = (FMath::FRand() < Cycle::RainChancePerDay);
                    Cycle::bRainActive = false;
                    Cycle::RainStartSec = -1.0;
                    UE_LOG(LogSEPEnv, Warning, TEXT("[SEPMeteor] day=%d rainToday=%d (p=%.3f%%)"),
                        Cycle::StarNightIdx, Cycle::bMeteorRainTonight ? 1 : 0,
                        Cycle::RainChancePerDay * 100.f);
                }

                // ---- SEP.Meteor 1：立刻来一场（45 秒，一次性）----
                if (Cycle::MeteorMode == 1)
                {
                    Cycle::MeteorMode = 0;
                    if (bCanRain && !Cycle::bRainActive)
                    {
                        PickRainStyle();
                        Cycle::bRainActive = true;
                        Cycle::RainStartSec = StarNowSec;
                        // ★11-26 05:55
                        Cycle::RainEndSec = StarNowSec + 18.0;
                        Cycle::RainNextSpawn = StarNowSec;
                        UE_LOG(LogSEPEnv, Warning,
                            TEXT("[SEPMeteor] forced rain start (18s) side=%d tilt=%.0fdeg"),
                            Cycle::RainSide, Cycle::RainTiltDeg);
                    }
                }

                // ---- 自动排期 ----
                if (Cycle::bMeteorRainTonight && !Cycle::bRainActive && bCanRain)
                {
                    if (Cycle::RainStartSec < 0.0)
                    {
                        Cycle::RainStartSec = StarNowSec + FMath::FRandRange(12.f, 90.f);
                    }
                    else if (StarNowSec >= Cycle::RainStartSec)
                    {
                        PickRainStyle();
                        Cycle::bRainActive = true;
                        // 15~20 秒就够
                        const double Dur = FMath::FRandRange(15.f, 20.f);
                        Cycle::RainEndSec = StarNowSec + Dur;
                        Cycle::RainNextSpawn = StarNowSec;
                        UE_LOG(LogSEPEnv, Warning,
                            TEXT("[SEPMeteor] rain start dur=%.0fs side=%d tilt=%.0fdeg"),
                            Dur, Cycle::RainSide, Cycle::RainTiltDeg);
                    }
                }
                if (Cycle::bRainActive && (!bCanRain || StarNowSec >= Cycle::RainEndSec))
                {
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPMeteor] rain end (spawned total=%d, rate=%.1f/s)"),
                        Cycle::MeteorSpawnedTotal, Cycle::RainRate);
                    Cycle::bRainActive = false;
                }

                // ---- 生成：统一流向的平行流星（划过整个天空）----
                if (Cycle::bRainActive && bCanRain)
                {
                    const double Interval = 1.0 / FMath::Max(0.2f, Cycle::RainRate);
                    int32 Guard = 0;
                    while (StarNowSec >= Cycle::RainNextSpawn && Guard++ < 6)
                    {
                        Cycle::RainNextSpawn += Interval * FMath::FRandRange(0.55f, 1.6f);
                        int32 Slot = INDEX_NONE;
                        for (int32 i = 0; i < PoolN; ++i)
                        {
                            if (!Cycle::MeteorLive[i]) { Slot = i; break; }
                        }
                        if (Slot == INDEX_NONE) { break; }

                        // ★★11-26 05:47 轨迹几何：
                        //   ① 弧心 A：视线正前方 0~42° 锥内取一点，并压到地平线以上（A.Z ≥ 0.10）
                        //      ⇒ 流星永远出现在**你正在看的那片天**里，低头也不会贴地飞；
                        //   ② 滑行方向 = 上面那条"垂直视线的西向"投影到 A 的切平面
                        //      ⇒ 屏幕上所有流星同一走向（东→西），弧心偏一点也不歪；
                        //   ③ 轨迹 = 以 A 为中点、沿该方向正负 HalfArc 的大圆弧
                        //      ⇒ 一条长 50~80° 的弧，从画面一侧划到另一侧。
                        const float ConeRad = FMath::DegreesToRadians(FMath::FRandRange(0.f, 42.f));
                        const float PhiA    = FMath::FRandRange(0.f, 2.f * PI);
                        FVector Uax = FVector::CrossProduct(SkyAxisL, FVector::UpVector);
                        if (Uax.SizeSquared() < 1e-4f)
                        {
                            Uax = FVector::CrossProduct(SkyAxisL, FVector::ForwardVector);
                        }
                        Uax = Uax.GetSafeNormal();
                        const FVector Vax = FVector::CrossProduct(SkyAxisL, Uax).GetSafeNormal();
                        FVector A = (SkyAxisL * FMath::Cos(ConeRad)
                            + (Uax * FMath::Cos(PhiA) + Vax * FMath::Sin(PhiA)) * FMath::Sin(ConeRad))
                            .GetSafeNormal();
                        if (A.Z < 0.10f)                 // 压回地平线以上
                        {
                            A.Z = 0.10f;
                            A = A.GetSafeNormal();
                        }

                        // 沿"西向流"的切向（滑行方向）
                        FVector D = (FlowL - A * static_cast<float>(A | FlowL)).GetSafeNormal();
                        if (D.IsNearlyZero())
                        {
                            D = FVector::CrossProduct(A, Vax).GetSafeNormal();
                        }

                        const float HalfArc = FMath::DegreesToRadians(FMath::FRandRange(25.f, 40.f));
                        const float Rad = Cycle::StarShellRadius * 0.97f;
                        Cycle::MeteorFrom[Slot]  = Cycle::SEPAdvanceDir(A, D, -HalfArc) * Rad;
                        Cycle::MeteorTo[Slot]    = Cycle::SEPAdvanceDir(A, D,  HalfArc) * Rad;
                        Cycle::MeteorBirth[Slot] = StarNowSec;
                        // 划过 50~80° 用 0.9~1.6s：肉眼能看清"一条线横扫过去"
                        Cycle::MeteorLife[Slot]  = FMath::FRandRange(0.9f, 1.6f);
                        Cycle::MeteorWide[Slot]  = FMath::FRandRange(0.65f, 1.55f);
                        Cycle::MeteorLive[Slot]  = 1;
                        ++Cycle::MeteorSpawnedTotal;
                        // 前三颗打点：核对"弧长/寿命/粗细/是否在天上（A.Z 即仰角正弦）"
                        if (Cycle::MeteorSpawnedTotal <= 3)
                        {
                            UE_LOG(LogSEPEnv, Warning,
                                TEXT("[SEPMeteor] spawn#%d az=%.0fdeg arc=%.0fdeg life=%.2fs wide=%.2f"),
                                Cycle::MeteorSpawnedTotal,
                                FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(static_cast<float>(A.Z), -1.f, 1.f))),
                                HalfArc * 2.f * 180.f / PI,
                                Cycle::MeteorLife[Slot], Cycle::MeteorWide[Slot]);
                        }
                    }
                }

                // ---- 推进在飞的流星 ----
                for (int32 i = 0; i < PoolN; ++i)
                {
                    if (!Cycle::MeteorLive[i]) { continue; }
                    UStaticMeshComponent* MC = Cycle::MeteorComps[i].Get();
                    if (!IsValid(MC))
                    {
                        Cycle::MeteorLive[i] = 0;
                        continue;
                    }
                    const float MT = static_cast<float>((StarNowSec - Cycle::MeteorBirth[i])
                        / FMath::Max(0.05, Cycle::MeteorLife[i]));
                    if (MT >= 1.f || bStarHidden || Cycle::MeteorMode == 2)
                    {
                        Cycle::MeteorLive[i] = 0;
                        MC->SetVisibility(false);
                        if (Cycle::MeteorHeadComps.IsValidIndex(i))
                        {
                            if (UStaticMeshComponent* HC = Cycle::MeteorHeadComps[i].Get())
                            {
                                HC->SetVisibility(false);
                            }
                        }
                        continue;
                    }

                    // ★11-26 05:36 轨迹改成 72~105° 的大圆弧后，**位置必须走球面插值**：
                    //   旧版直接 Lerp 两点，跨 90° 时中点会掉到 0.707R（往里缩 145km），
                    //   而且弦方向与切线差 45°，拖尾会歪着连。这里改成
                    //   归一化 Lerp（球面方向）+ 固定半径，再把弦向量投影到该点切平面取切线。
                    const float MetRad = Cycle::MeteorFrom[i].Size();
                    const FVector PosDir = FMath::Lerp(Cycle::MeteorFrom[i], Cycle::MeteorTo[i], MT)
                        .GetSafeNormal();
                    const FVector Pos = PosDir * MetRad;
                    const FVector Chord = Cycle::MeteorTo[i] - Cycle::MeteorFrom[i];
                    FVector Dir = (Chord - PosDir * static_cast<float>(Chord | PosDir)).GetSafeNormal();
                    if (Dir.IsNearlyZero())
                    {
                        Dir = Chord.GetSafeNormal();
                    }

                    const float Wide = Cycle::MeteorWide[i] * Cycle::MeteorSize;
                    // ★★11-26 05:30 **尺寸单位踩坑修正**
                    //   旧值 24000uu 实际只有 240 米，在 485km 的星壳上看是 0.028°、
                    //   宽 850uu = 0.001°（1080p/90°FOV 下 1px≈0.047°）⇒ 整条拖尾不到 1 个像素、
                    //   宽度 0.02 像素，等于完全不可见。旧注释写的"24km"把 24000uu 当成了 24000m，少算 100 倍。
                    //   现按"角直径"反推世界尺寸（r = StarShellRadius*0.97 ≈ 4.85e7 uu）：
                    //     长 4° = 0.0698rad × 4.85e7 ≈ 3.4e6 uu（满月直径才 0.5°，流星拖尾本就该有几度）
                    //     宽 0.12° = 0.00209rad × 4.85e7 ≈ 1.0e5 uu
                    //   Wide(0.65~1.55) 与 MeteorSize 再乘上去 ⇒ 实际 2.6°~6.2° 长、0.08°~0.19° 粗。
                    const float LenUU = 3400000.f * Wide;  // 拖尾长 ≈4°（485km 处 ≈34km）
                    const float WidUU = 150000.f * Wide;   // 尾条宽 ≈0.18°（贴图里尾巴还会再收窄到 6%）
                    // ★11-26 05:42 头块尺寸：约 2.6 倍尾宽 ⇒ "头大尾巴小"。Bloom 后会再胀一圈。
                    const float HeadUU = 390000.f * Wide;
                    const float Sign = (Cycle::MeteorFlip > 0.5f) ? -1.f : 1.f;
                    // 贴图头在 U=0 端 ⇒ 把条带中心往后挪半根尾长，让"头"落在 Pos 上
                    MC->SetRelativeLocation(Pos - Dir * (LenUU * 0.5f * Sign));
                    MC->SetRelativeScale3D(FVector(LenUU * 0.01f, WidUU * 0.01f, WidUU * 0.01f));

                    if (Cycle::MeteorInst.IsValidIndex(i))
                    {
                        if (UMaterialInstanceDynamic* MI = Cycle::MeteorInst[i])
                        {
                            const float FadeIn  = FMath::Clamp(MT / 0.08f, 0.f, 1.f);
                            const float FadeOut = FMath::Clamp((1.f - MT) / 0.18f, 0.f, 1.f);
                            MI->SetScalarParameterValue(FName(TEXT("Glow")), 7.f * FadeIn * FadeOut);
                        }
                    }

                    // 拉长方向对运动方向（父节点在转，每帧按世界方向重算）
                    const FVector TravelWorld = Cycle::StarDots
                        ? Cycle::StarDots->GetActorRotation().RotateVector(Dir) : Dir;
                    const FRotator StreakRot = FRotationMatrix::MakeFromX(TravelWorld * Sign).Rotator();
                    MC->SetWorldRotation(StreakRot);
                    MC->SetVisibility(true);

                    // ★11-26 05:42 头块：贴在轨迹最前端（略前伸 0.35 个身位），等边缩放 ⇒ 圆亮头
                    if (Cycle::MeteorHeadComps.IsValidIndex(i))
                    {
                        if (UStaticMeshComponent* HC = Cycle::MeteorHeadComps[i].Get())
                        {
                            const float FadeIn  = FMath::Clamp(MT / 0.08f, 0.f, 1.f);
                            const float FadeOut = FMath::Clamp((1.f - MT) / 0.18f, 0.f, 1.f);
                            HC->SetRelativeLocation(Pos + Dir * (HeadUU * 0.35f * Sign));
                            HC->SetRelativeScale3D(FVector(HeadUU * 0.01f, HeadUU * 0.01f, HeadUU * 0.01f));
                            HC->SetWorldRotation(StreakRot);
                            if (Cycle::MeteorHeadInst.IsValidIndex(i))
                            {
                                if (UMaterialInstanceDynamic* HMI = Cycle::MeteorHeadInst[i])
                                {
                                    HMI->SetScalarParameterValue(FName(TEXT("Glow")),
                                        9.f * FadeIn * FadeOut);
                                }
                            }
                            HC->SetVisibility(true);
                        }
                    }
                }
            }

            // 状态切换日志：只在"显示↔隐藏"真正翻转时打一行，带游戏内时刻
            const int32 HidNow = bStarHidden ? 1 : 0;
            if (HidNow != Cycle::StarHiddenState)
            {
                Cycle::StarHiddenState = HidNow;
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPStarVis] >> h=%02d:%02d hidden=%d sunPitch=%+.1f fade=%.2f cloud=%.2f"),
                    FMath::FloorToInt(Hours),
                    FMath::RoundToInt((Hours - FMath::FloorToInt(Hours)) * 60.f),
                    HidNow, StarSunPitch, StarVis, Cycle::CurWeather.Cloud);
            }
        }
        if (IsLiveWorldObj(Cycle::StarSphere))
        {
            Cycle::StarSphere->SetActorHiddenInGame(bStarHidden);
            Cycle::StarSphere->SetActorScale3D(FVector(100.f, 100.f, 100.f));
            Cycle::StarSphere->SetActorLocation(PlayerLoc);
        }

        // ★11-25 19:00 星空诊断（每5秒）：确认"条件满足但看不到"是 hidden 还是材质/位置问题
        {
            static double LastStarDiag = -999.0;
            const double NowForStarDiag = World ? World->GetTimeSeconds() : 0.0;
            if (NowForStarDiag - LastStarDiag >= 5.0)
            {
                LastStarDiag = NowForStarDiag;
                int32 InstCount = -1;
                FString MatName = TEXT("none");
                if (IsValid(Cycle::StarMID))
                {
                    MatName = Cycle::StarMID->GetName();
                }
                InstCount = Cycle::StarComps.Num();
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[StarDiag] h=%02d:%02d hidden=%d sunPitch=%+.1f fade=%.2f nightF=%.2f cloud=%.2f moonGate=%.2f comps=%d bright=%.1f mat=%s"),
                    FMath::FloorToInt(Hours),
                    FMath::RoundToInt((Hours - FMath::FloorToInt(Hours)) * 60.f),
                    bStarHidden ? 1 : 0, StarSunPitch, StarFade, NightFactor,
                    Cycle::CurWeather.Cloud, MoonGate, InstCount, Cycle::StarBright, *MatName);
            }
        }
    }

    /**
     * ★实时动态：季节+天气切换时只更新"目标值"，不瞬间写 MPC。
     * 目标由 SEPTickWeather 每 tick 平滑插值逼近后写入 ⇒ 无跳变。
     */
    /**
     * ★11-25 21:15 雾按天气驱动。
     *   旧：SEPVisualUpgrade 一次性把雾密度写死 0.0006 —— 晴天也挂着一层底雾，不分天气。
     *   新：目标密度由 SEPSetWeatherTargets 按天气给，这里每 tick 平滑逼近后写入雾组件。
     *   组件用 GetAllActorsOfClass 抓（TActorIterator 在 520140 ABI 下会崩），换图自动重抓。
     */
    // ★★11-30 20:58 。
    //   一手（引擎 ExponentialHeightFogComponent.cpp:81-82 构造默认值）：
    //     FogDensity = 0.02，FogHeightFalloff = 0.2（每 1/0.2 = **5km** 高度衰减到 1/e）；
    //   我们的地图 SEP_HeightFog 在 gen_sea_map.py:530 设的是 **0.15** ⇒ 高度尺度 6.7km。
    //   ⇒ 飞到 1km 高还剩 86%、2km 剩 74%、5km 剩 47%：从高空往下看就是"一层压在地上的雾"，
    //     并且它盖住整个海面/地形，等于高空永远看不清。
    //   修：Falloff 1.2（高度尺度 833m）—— 1km 高剩 30%、2km 剩 9%、3km 剩 2.7%。
    //   ★只影响**竖直方向**：雾密度 = Density * exp(-Falloff * (z - FogHeight))，
    //     沿水平视线高度不变 ⇒ 远处海面的雾浓度一点没变（60km 外的海床边缘照样被吞），
    //     所以"用雾遮住地图边缘"这个前提不会被这次调整破坏。
    //   现场可调：`SEP.FogFalloff 0.15`（改回原样）/ `1.8`（更干净的高空）。
    static float GSEPFogHeightFalloff = 1.2f;

    // 前向声明：SEPApplyFog 在 4268 行，海面参数刷新在 6800 行之后。
    void SEPApplyOceanSurfaceParams(UWorld* World);

    static void SEPApplyFog(UWorld* World, float Alpha)
    {
        if (!World) return;
        if (!Cycle::FogComp.IsValid() || Cycle::FogComp->GetWorld() != World)
        {
            Cycle::FogComp = nullptr;
            TArray<AActor*> Fogs;
            UGameplayStatics::GetAllActorsOfClass(World, AExponentialHeightFog::StaticClass(), Fogs);
            for (AActor* A : Fogs)
            {
                if (!IsValid(A)) continue;
                if (UExponentialHeightFogComponent* C = Cast<UExponentialHeightFogComponent>(
                        A->GetComponentByClass(UExponentialHeightFogComponent::StaticClass())))
                {
                    Cycle::CurFogDensity = C->FogDensity;   // 以世界当前值为起点，首帧不做硬跳
                    // ★11-29 16:45 同上：opacity/color 也从世界当前值起步，避免第一帧闪一下
                    Cycle::CurFogMaxOpacity = C->FogMaxOpacity;
                    Cycle::CurFogColor = C->FogInscatteringLuminance;
                    Cycle::FogComp = C;
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPFogWx] fog '%s' density=%.5f -> weather-driven"), *A->GetName(), Cycle::CurFogDensity);
                    break;
                }
            }
            if (!Cycle::FogComp.IsValid())
            {
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPFogWx] no ExponentialHeightFog actor found"));
                return;
            }
        }
        Cycle::CurFogDensity = FMath::Lerp(Cycle::CurFogDensity, Cycle::TgtFogDensity, FMath::Clamp(Alpha, 0.f, 1.f));
        Cycle::FogComp->SetFogDensity(Cycle::CurFogDensity);

        // ★11-30 20:58 高空那层雾：只改**高度衰减**（见 GSEPFogHeightFalloff 注释）。
        //   幂等：变了才写，写完不再刷日志（每帧调 Set 会反复 MarkRenderStateDirty）。
        if (!FMath::IsNearlyEqual(Cycle::FogComp->FogHeightFalloff, GSEPFogHeightFalloff, 0.01f))
        {
            const float WasFalloff = Cycle::FogComp->FogHeightFalloff;
            Cycle::FogComp->SetFogHeightFalloff(GSEPFogHeightFalloff);
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPFogWx] FogHeightFalloff %.3f -> %.3f (clear the haze layer at altitude)"),
                WasFalloff, GSEPFogHeightFalloff);
        }

        // ★★★11-29 16:45 地平线那条"白带"的真正来源：**雾**（不是水面、不是大气）。
        //
        //   一手定位（今晚 16:37 血月截图的逐像素扫描）：
        //     · 天空 y≤315 = (30,16,9) 暗红；海面 y≥365 = (31,30,36) 近黑；
        //     · 中间 y=326..363 共 **39px** 恒定 (208,218,225) 青白，横贯全幅，
        //       且中段还有一条 1px 接缝把它们分成两截 —— 说明它是一块"纯色面"，不是渐变；
        //     · **它出现在夜里**：天空是暗红（太阳刚落下）、海面纯黑。太阳/月亮/大气散射
        //       在这时都不可能给出 208 这么亮的青白 ⇒ 只可能是**不受光照的常量色**，
        //       而地图里 SEP_HeightFog 的 `fog_inscattering_luminance = (0.50,0.65,0.80)`
        //       换算成 sRGB 正是 (188,212,232) —— 对上了。
        //     · 为什么密度只有 0.00002 还这么白：UE 的 FogDensity 是**每米**量级，
        //       0.00002 × 100000m = 2 ⇒ exp(-2) = 13.5% 透射 ⇒ 远处海面被染成 ~86% 雾色。
        //       而 10km 处 exp(-0.2)=82% 透射 ⇒ 近处依旧近黑。透视把 30~100km
        //       这 70km 压缩成三十几行像素 ⇒ 看起来就是"一条硬边白带"。
        //   前两次都判断错了（以为是水面反射 / 大气透视），所以调水面材质、cook、
        //   甚至把 AerialPespectiveViewDistanceScale 从 1 拉到 3、6 都毫无变化 —— 因为
        //   雾是在水面上**叠加**的一层，改水面永远改不掉它。
        //
        //   修法两条，缺一不可：
        //   ①**FogMaxOpacity 按天气封顶**：晴天 0.22 ⇒ 远景最多 22% 雾色，
        //     100km 处从 86% 掉到 22%，白带变成几乎看不见的淡蓝灰；雾天/雨雪仍是 1.0。
        //   ②**雾色跟随昼夜**：夜里压到 (0.012,0.020,0.034) 暗蓝 —— 否则夜里那 22%
        //     也还是青白（常量色不吃光照）。白天才是地图里那组海天青白。
        const float FogAlpha = FMath::Clamp(Alpha, 0.f, 1.f);
        Cycle::CurFogMaxOpacity = FMath::Lerp(Cycle::CurFogMaxOpacity, Cycle::TgtFogMaxOpacity, FogAlpha);
        // ★11-29 16:58 水下不封顶：详见 bUnderwaterFogBoost 的注释。
        //   水面上下之间不做插值，直接用状态开关 —— 出水 2m 后相机 PP 都要淡出，
        //   雾同步切回有上限的天气值，这样出水的瞬间远景白带不会闪一下。
        // ★11-30 13:03 水下雾不再强制 1.0：原版 r.Fog 0 实测水下照样青绿 ⇒ 青绿来自后处理
        //   材质/水体，满雾只是叠第二层。UnderwaterFogAmount=0 ⇒ 完全按天气封顶（清水）。
        // ★11-30 13:28 **必须乘水下状态**：上一版漏了这个条件，雾在水上也算满权重
        //   ⇒ 上岸后整屏青绿不退出。
        //   FogAmount 只有在水下才取 UnderwaterFogAmount，出水立刻回天气封顶。
        const float FogAmount = Cycle::bUnderwaterFogBoost
            ? FMath::Clamp(Cycle::UnderwaterFogAmount, 0.f, 1.f) : 0.f;
        // ★玩家在水面游泳时 camZ 每帧在 100000 附近抖（日志实证 99989/100004 反复），
        //   bUnderwaterFogBoost 跟着翻转 ⇒ FogMaxOpacity 在 0.10(水面) 与 1.0(水下) 之间
        //   逐帧硬跳，整片海被白天雾色 (0.5,0.65,0.8) 刷成灰白。这里改成平滑插值，
        //   0.35s 时间常数：短促抖动来不及拉满，真正潜下去 0.35s 后才逐步进满雾。
        static float CurAppliedFogMax = -1.f;
        const float TgtAppliedFogMax = FMath::Lerp(Cycle::CurFogMaxOpacity, 1.0f, FogAmount);
        if (CurAppliedFogMax < 0.f) { CurAppliedFogMax = TgtAppliedFogMax; }
        CurAppliedFogMax = FMath::FInterpTo(CurAppliedFogMax, TgtAppliedFogMax,
            World->GetDeltaSeconds(), 3.f);
        Cycle::FogComp->SetFogMaxOpacity(CurAppliedFogMax);

        // DayK：白天/夜间的雾色插值权重。★11-30 14:05 改走统一的入夜曲线 SEPNightK()
        //   （旧 (elev+6)/24 ⇒ 太阳一落地平线就掉到 0.25，18:36 就全用夜色 ⇒ 雾"瞬间变黑"，
        //    与"黄昏要拉 1.5~2 小时"直接矛盾）。现在雾色跟着 1.74h 的渐变一起褪。
        const float DayK = 1.f - SEPNightK();
        const FLinearColor DayFog(0.50f, 0.65f, 0.80f, 1.f);
        const FLinearColor NightFog(0.012f, 0.020f, 0.034f, 1.f);
        const FLinearColor TgtFogCol = FMath::Lerp(NightFog, DayFog, DayK);
        Cycle::CurFogColor = FMath::Lerp(Cycle::CurFogColor, TgtFogCol, FogAlpha);
        Cycle::FogComp->SetFogInscatteringColor(Cycle::CurFogColor);

        // ★11-30 21:35 天色变了就把海面反射强度重刷一遍 —— 否则白天捕获的 cubemap
        //   会一整夜都糊在海面上。
        //   阈值 0.06：入夜 1.74h 的渐变里只触发十几次，扫一遍 StaticMeshActor 无压力。
        static float LastOceanReflNightK = -1.f;
        const float OceanNK = SEPNightK();
        if (FMath::Abs(OceanNK - LastOceanReflNightK) > 0.06f)
        {
            LastOceanReflNightK = OceanNK;
            SEPApplyOceanSurfaceParams(World);
        }

        // 每 10 秒一条（验证：晴天应压到 ~0.00002，雾天 ~0.0035）
        static double LastFogLog = -999.0;
        const double NowFog = World->GetTimeSeconds();
        if (NowFog - LastFogLog >= 10.0)
        {
            LastFogLog = NowFog;
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPFogWx] density=%.5f target=%.5f max=%.2f(->%.2f) color=(%.3f,%.3f,%.3f) cloud=%.2f rain=%.2f"),
                Cycle::CurFogDensity, Cycle::TgtFogDensity, Cycle::CurFogMaxOpacity, Cycle::TgtFogMaxOpacity,
                Cycle::CurFogColor.R, Cycle::CurFogColor.G, Cycle::CurFogColor.B,
                Cycle::CurWeather.Cloud, Cycle::CurWeather.Rain);
        }
    }

    static void SEPSetWeatherTargets(int32 SeasonIdx, int32 WeatherIdx)
    {
        const Cycle::FSeasonPreset& S = Cycle::Presets[SeasonIdx];
        const Cycle::FWeatherPreset& W = Cycle::WeatherPresets[WeatherIdx];
        // ★11-25 17:21 +"有天空是无云层的"：
        //   Clear 天气必须任何季节都真无云。旧算法 S.Cloudiness+W.CloudinessAdd(-0.15)
        //   ⇒ 秋0.40/冬0.45，经云强度曲线 1+(Cloud-0.3)*35 ⇒ 秋4.5/冬6.25 厚云，
        //   既不算"晴"又会和星空同时出现。
        //   Clear 直接固定 0.20（云强度=1.0 原版晴空），其它天气照旧叠加季节云量。
        // ★11-28 13:01 海洋云量压低：海上视野开阔、不要满天空厚云。
        //   晴天维持0.20；非晴天云量×0.55(阴天0.75→0.41/多云0.45→0.25)，保留相对差异。
        Cycle::TgtWeather.Cloud = (WeatherIdx == 0)
            ? 0.20f
            : FMath::Clamp((S.Cloudiness + W.CloudinessAdd) * 0.55f, 0.f, 1.f);
        Cycle::TgtWeather.Rain = W.Rain;
        // ★11-25 18:00 ：
        //   旧 (W.Snow>-5)?W.Snow:S.Snow ⇒ 冬季 S.Snow=0.6 让所有非雪天气(含晴)常驻下雪。
        //   季节已绑定天气池（雪类只在冬季抽），这里只认天气自带 Snow，不再用季节雪底子兜底。
        Cycle::TgtWeather.Snow = (W.Snow > -5.f) ? W.Snow : -9.f;
        Cycle::TgtWeather.Lightning = W.LightningAlpha;
        Cycle::TgtWeather.Wetness = W.Wetness;
        Cycle::TgtWeather.Wind = 0.3f * W.WindScale;
        Cycle::TgtWeather.Aurora = (WeatherIdx == 15) ? 1.0f : S.Aurora;
        // ★11-25 21:15 雾跟天气走：晴天必须没有雾
        //   索引对照 WeatherPresets：0晴 1少云 2多云 3阴 4~8雨类 9~12雪类 13雾 14大风 15极光夜
        float FogTgt = 0.00002f;                                        // 晴/少云/大风/极光夜：≈0
        if (WeatherIdx == 2)       FogTgt = 0.00010f;                    // 多云
        else if (WeatherIdx == 3)  FogTgt = 0.00030f;                    // 阴
        else if (WeatherIdx == 13) FogTgt = 0.00350f;                    // 雾天（浓雾）
        else if (WeatherIdx == 16) FogTgt = 0.00220f;                    // 雾霾（比雾薄一档，能见度 ~700m）
        else if (WeatherIdx >= 4 && WeatherIdx <= 8)
            FogTgt = 0.00090f + W.Rain * 0.00120f;                       // 雨类 0.0011~0.0020
        else if (WeatherIdx >= 9 && WeatherIdx <= 12)
            FogTgt = 0.00130f + FMath::Max(0.f, W.Snow) * 0.00120f;      // 雪类 0.0015~0.0024
        Cycle::TgtFogDensity = FogTgt;
        // ★11-29 16:45 雾的不透明度上限：密度再低，100km 处也会累积到 e^-2≈13.5% 透射
        //   （density 0.00002 × 1e5 m ≈ 2）⇒ 远处海面被染成 ~86% 的雾色。晴天/少云这种
        //   "本该通透"的天气必须给上限，否则远景永远是一块白布。雾天/雨雪保持 1.0 不变。
        // ★11-30 06:15 。三处一起收：
        //   ① Rayleigh/Mie 再降（大气本身的白）
        //   ② 晴天 FogMaxOpacity 0.22 -> 0.10（100km 视距上那层 22% 的白布）
        //   雾天/雾霾/雨雪的数值不动 —— 那些天气本来就该有雾。
        float FogMax = 0.10f;                                            // 晴/少云/大风/极光夜
        if (WeatherIdx == 2)       FogMax = 0.18f;                       // 多云
        else if (WeatherIdx == 3)  FogMax = 0.30f;                       // 阴
        else if (WeatherIdx == 13) FogMax = 1.00f;                       // 雾天（浓雾）
        else if (WeatherIdx == 16) FogMax = 0.85f;                       // 雾霾
        else if (WeatherIdx >= 4 && WeatherIdx <= 12) FogMax = 0.75f;     // 雨/雪
        Cycle::TgtFogMaxOpacity = FogMax;
        // ★雾霾的"脏"靠色温：太阳压成黄褐色（雾色本机没安全写入通道，先不碰，
        //   密度 + 暖色温已经能把雾霾和"冷灰的雾"区分开）
        Cycle::TgtSunTint = (WeatherIdx == 16)
            ? FLinearColor(1.00f, 0.86f, 0.66f)
            : S.SunTint;
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] season=%s weather=%s -> targets cloud=%.2f rain=%.2f snow=%.2f bolt=%.2f wind=%.2f fog=%.5f"),
            S.Name, W.Name, Cycle::TgtWeather.Cloud, Cycle::TgtWeather.Rain,
            Cycle::TgtWeather.Snow, Cycle::TgtWeather.Lightning, Cycle::TgtWeather.Wind, Cycle::TgtFogDensity);
    }

    /**
     * ★实时动态：每 tick 把当前天气参数向目标平滑插值，写入 MPC。
     * 这样云量/雨/雪/雷电/风/极光/色温都是连续渐变，不是瞬间跳变。
     */
    static void SEPTickWeather(UWorld* World, float DeltaSeconds)
    {
        if (!Cycle::WeatherMPC || !World)
        {
            return;
        }
        const float Alpha = FMath::Clamp(DeltaSeconds * Cycle::WEATHER_LERP_SPEED, 0.f, 1.f);
        Cycle::CurWeather.Cloud = FMath::Lerp(Cycle::CurWeather.Cloud, Cycle::TgtWeather.Cloud, Alpha);
        Cycle::CurWeather.Rain = FMath::Lerp(Cycle::CurWeather.Rain, Cycle::TgtWeather.Rain, Alpha);
        Cycle::CurWeather.Snow = FMath::Lerp(Cycle::CurWeather.Snow, Cycle::TgtWeather.Snow, Alpha);
        Cycle::CurWeather.Lightning = FMath::Lerp(Cycle::CurWeather.Lightning, Cycle::TgtWeather.Lightning, Alpha);
        Cycle::CurWeather.Wetness = FMath::Lerp(Cycle::CurWeather.Wetness, Cycle::TgtWeather.Wetness, Alpha);
        Cycle::CurWeather.Wind = FMath::Lerp(Cycle::CurWeather.Wind, Cycle::TgtWeather.Wind, Alpha);
        Cycle::CurWeather.Aurora = FMath::Lerp(Cycle::CurWeather.Aurora, Cycle::TgtWeather.Aurora, Alpha);
        Cycle::CurSunTint = FMath::Lerp(Cycle::CurSunTint, Cycle::TgtSunTint, Alpha);
        // ★11-25 21:15 雾也走同一条平滑链（晴天压到≈0）
        SEPApplyFog(World, Alpha);

        // ★11-28 09:16 彩虹 spawn 已移除：BP_Weather_Rainbow 派生自 AFGWeatherReaction，
        //   旧SDK+520140 下其 BeginPlay 读错位成员必崩(FGWeatherReaction.cpp:88 AV)。
        //   安全路线：只写云 MPC 的 DoubleRainbow 标量(原版彩虹 shader 读它)，不 spawn actor。

        // ★2026-11-25 05:44 统一天气曲线源：云量 MID 强度从原版默认 1.0（晴）线性抬，
        //   晴 Cloud=0.3→1.0、阴 0.6→2.5、雨 0.85→5.0。WeatherCloudIntensity 是倍率(无量纲默认1.0)，
        //   按倍率拉曲线不会像绝对量那样饱和。云和雨粒子共用这条 Cloud 曲线，不各调各的。
        //   ★只经 SEPSetCloudIntensity 一个 setter 写 MID，绝不碰曝光/tonemap/PPM。
        //   ★05:52 ：晴(0.3)=1.0 保持原版；阴雨/雪(cloud≥0.6)抬到 8.0
        //   （倍率拉高=云层铺满压厚，目标 ~75% 天穹覆盖）。curve: 0.3→1, 0.5→4, 0.6→8(封顶)。
        const float AutoCloudIntensity = FMath::Clamp(
            1.f + (Cycle::CurWeather.Cloud - 0.3f) * 35.f, 1.f, 8.f);
        // ★11-25 22:30 SEP.CloudTest 手动覆盖
        const float CloudIntensity = Cycle::bCloudOverride ? Cycle::CloudOverrideVal : AutoCloudIntensity;
        SEPSetCloudIntensity(CloudIntensity);
        // 覆盖率也按同一条反算（CloudTest 时覆盖，否则跟天气走）
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::WeatherMPC, FName(TEXT("Cloudiness")),
            Cycle::bCloudOverride
                ? FMath::Clamp(0.3f + (Cycle::CloudOverrideVal - 1.f) / 35.f, 0.f, 1.f)
                : Cycle::CurWeather.Cloud);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::WeatherMPC, FName(TEXT("Rain")), Cycle::CurWeather.Rain);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::WeatherMPC, FName(TEXT("LightningAlpha")), Cycle::CurWeather.Lightning);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::WeatherMPC, FName(TEXT("Snow")), Cycle::CurWeather.Snow);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::WeatherMPC, FName(TEXT("WorldWetness")), Cycle::CurWeather.Wetness);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::WeatherMPC, FName(TEXT("WindSpeed")), Cycle::CurWeather.Wind);
        UKismetMaterialLibrary::SetScalarParameterValue(World, Cycle::WeatherMPC, FName(TEXT("Aurora")), Cycle::CurWeather.Aurora);
    }

    /**
     * 每 0.1s 调用：昼夜（60分钟一轮）+ 四季（6小时一季，一圈24小时）+ 天气（一昼夜一轮，按季节过滤）。
     * 时间源固定用 World->GetTimeSeconds()（不依赖原版可变的 dayLength）。
     */
    static void SEPUpdateCycle(UWorld* World, float DeltaSeconds)
    {
        if (!World)
        {
            return;
        }
        SEPInitCycleWeather(World);

        // ★存档续接：按存档标识读回 elapsed（新档春8点、老档续接）
        SEPLoadCycleState(World);
        const double NowSec = World->GetTimeSeconds();
        // ★11-25 18:15 崩溃修复：换图(主菜单→SeaLevel)后新 World 的 GetTimeSeconds 从 0 起，
        //   而 SessionStart 是 static 保留旧值(如80s) ⇒ Elapsed=0+(0-80)=-80 ⇒
        //   SEPGetSeasonIndex(-80)=-1%4=-1 ⇒ Presets[-1] 越界 → 日志 %s 读 0xffffffffffffffff 崩。
        //   检测 World 变化即重置基准；Elapsed 再钳非负兜底。
        if (!Cycle::SessionWorld.IsValid() || Cycle::SessionWorld.Get() != World)
        {
            Cycle::SessionWorld = World;
            Cycle::SessionStart = NowSec;
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCycle] new world session: reset clock base (spring 08:00)"));
            // ★★11-26 23:15 撤销早上误加的 SavedElapsed→0 重置：
            //   原设计（SEPLoadCycleState 注释）= 新档春8点、老档续接退出时刻，按 SaveKey 文件区分。
            //   早上那段把每次换世界都清零 ⇒ 老档二次进入被错误重置成春8点。
            //   真正的新档隔离靠 StateFilePath 按存档名分文件，这里不再干预 SavedElapsed。
            Cycle::SkyDiagStep = 0;
            Cycle::SkyDiagNext = NowSec;   // ★11-25 天空天体诊断重跑
            // ★★11-26 13:25 全黑根因：SEP.TimeScale 是 static，控制台敲过 20x 后
            //   同一进程内换图/读档一直留着 ⇒ 白天只有 180s，进图几分钟就全黑。
            //   每次进新世界强制回 1x（夜测要加速再临时敲命令）。
            if (Cycle::TimeScale != 1.f)
            {
                UE_LOG(LogSEPEnv, Warning, TEXT("[SETimeScale] world changed -> reset 20x debug speed to 1x (was %.1f)"),
                       Cycle::TimeScale);
                Cycle::TimeScale = 1.f;
                Cycle::TimeAccum = 0.0;
            }
        }
        // ★11-25 21:55 天空天体诊断：本 world 第 1 帧 + 8 秒后各跑一次（等原版天体 spawn 完成）
        if (Cycle::SkyDiagStep < 2 && NowSec >= Cycle::SkyDiagNext)
        {
            SEPDiagCelestial(World);
            ++Cycle::SkyDiagStep;
            Cycle::SkyDiagNext = NowSec + 8.0;
        }
        // ★11-25 18:44 SEP.TimeScale 加速时间：每 tick 把超出1倍的部分累进 TimeAccum，
        //   叠到 elapsed ⇒ 平滑快进（黄昏→入夜→星空渐现全程可见，不是瞬间跳）。
        //   TimeScale=1 时 (1-1)=0 ⇒ TimeAccum 不变，完全不影响正常节奏。
        Cycle::TimeAccum += (double)(DeltaSeconds * FMath::Max(0.f, Cycle::TimeScale - 1.f));
        const float Elapsed = (float)FMath::Max(0.0, Cycle::SavedElapsed + (NowSec - Cycle::SessionStart) + Cycle::TimeAccum);
        Cycle::CurrentElapsed = Elapsed;
        // ★11-25 19:40 每30秒写盘（按存档标识，保持退出时刻供下次续接）
        if (Elapsed - Cycle::LastPersistSec >= 30.0)
        {
            Cycle::LastPersistSec = Elapsed;
            SEPSaveCycleState(World, Elapsed);
        }
        // 昼夜：60 分钟一轮 → hours = 秒 / 3600 * 24。
        // ★从早上 8 点起步：否则进图=0点深夜全黑，体验极差。
        float HoursRaw = FMath::Fmod(8.f + (Elapsed + Cycle::TimeOffsetSec) / Cycle::DAY_CYCLE_SEC * 24.f, 24.f);
        // ★★11-26 03:26
        //   ⇒ **取消强制日月食期间的时间冻结**。旧代码 force=1 把 Hours 钉死在 12.0、
        //     force=2 钉在 22.35，整段演示太阳/月亮一动不动，像贴在墙上的一张图。
        //   而且当初冻结的理由是一处**单位算错**：
        //     旧注释写"18 秒 = 18/3600*24 = 0.12 游戏日 = 2.9 游戏小时"，
        //     实际 18/3600 = 0.005 游戏日 = **0.12 游戏小时 = 7.2 分钟**，
        //     太阳只挪 0.12/24*360 = **1.8°**（黑盘每帧跟着实时太阳方向走，不会跑偏）。
        //   ⇒ 根本不用冻时间。现在日月食全程沿真实轨迹移动，观感自然。
        //   （`SEP.Eclipse 1/2` 只在太阳/月亮压根不在天上时才跳一次时间，见指令实现。）
        // ★★11-30 13:58 进图时钟对齐现实北京时间（同一次世界会话只做一次）。
        //   日期已经锚定现实（黄经/赤纬/月相/星空），但**时钟**是存档续接 ⇒ 会漂出几个小时：
        //   实测 13:45 进图，游戏内已经 17:20，太阳刚落 + 月亮 23 点才升 ⇒ 满屏黑。
        //   这里把 TimeOffsetSec 校到现实的小时数，进图即"现在这一刻该有的天色"；
        //   之后仍按 60 分钟/游戏日 推进（会自然漂开，`SEP.Time <小时>` 可随时手动拨）。
        {
            static TWeakObjectPtr<UWorld> ClockSyncedWorld;
            // ★★11-30 21:50 首次建立存档必须停在春 08:00。
            //   13:58 加的"对齐现实时钟"在夜里建新档会直接把时间拨到深夜，与"新档春 8 点"冲突
            //   ⇒ 新档（无状态文件）跳过对齐，只有续接的老档才对现实。
            if (!Cycle::bFreshSave && ClockSyncedWorld.Get() != World)
            {
                ClockSyncedWorld = World;
                const FDateTime NowLocal = FDateTime::Now();
                const float RealHour = static_cast<float>(NowLocal.GetHour())
                    + NowLocal.GetMinute() / 60.f;
                float DeltaH = RealHour - HoursRaw;
                if (DeltaH > 12.f)  { DeltaH -= 24.f; }
                if (DeltaH < -12.f) { DeltaH += 24.f; }
                Cycle::TimeOffsetSec += DeltaH / 24.f * Cycle::DAY_CYCLE_SEC;
                HoursRaw = FMath::Fmod(HoursRaw + DeltaH + 48.f, 24.f);
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPTime] clock aligned to real %02d:%02d (game was %02d:%02d, shift %+.2f h)"),
                    NowLocal.GetHour(), NowLocal.GetMinute(),
                    FMath::FloorToInt(FMath::Fmod(HoursRaw - DeltaH + 48.f, 24.f)),
                    FMath::RoundToInt(FMath::Frac((HoursRaw - DeltaH + 48.f) / 24.f) * 60.f),
                    DeltaH);
            }
        }
        const float Hours = HoursRaw;

        // ---- 季节 + 天气：变化时只更新"目标"，每 tick 平滑逼近（实时动态，无跳变）----
        const int32 Season = SEPGetSeasonIndex(Elapsed);
        // ★★11-28 12:35 天气改按"段"切换：晴天持续一昼夜，非晴天随机5~20分钟就换，不再一直下。
        //   段到期才 roll 新天气(种子=段序号,确定性可复现)；首次(bInited)也 roll 一次。
        // ★12:37 白天/夜晚区分：6<=H<18=白天，其余夜晚。当前昼夜归属与段开始时不同 ⇒ 强制换段。
        const bool bNowDay = (Hours >= 6.f && Hours < 18.f);
        const bool bCrossedDayNight = (Cycle::WeatherSegmentStart >= 0.f)
            && (bNowDay != Cycle::WeatherSegmentWasDay);
        const bool bWeatherExpired = (Cycle::WeatherSegmentStart < 0.f)
            || bCrossedDayNight
            || (Elapsed >= Cycle::WeatherSegmentStart + Cycle::WeatherSegmentDur);
        if (bWeatherExpired)
        {
            ++Cycle::WeatherSegmentIdx;
            Cycle::WeatherSegmentStart = Elapsed;
            Cycle::WeatherSegmentWasDay = bNowDay;
            // 先按段序号 roll 天气
            const int32 Rolled = SEPPickWeather(Cycle::WeatherSegmentIdx, Season, bNowDay);
            Cycle::WeatherSegmentValue = Rolled;   // 缓存,下面直接用
            Cycle::WeatherSegmentDur = SEPWeatherSegmentDuration(Rolled, Cycle::WeatherSegmentIdx);
            // ★段时长截到本昼夜边界：白天段最长到18点，夜晚段最长到次日6点。
            const float ToBoundarySec = bNowDay
                ? (18.f - Hours) / 24.f * Cycle::DAY_CYCLE_SEC
                : ((Hours < 6.f ? 6.f : 30.f) - Hours) / 24.f * Cycle::DAY_CYCLE_SEC;
            Cycle::WeatherSegmentDur = FMath::Max(30.f,
                FMath::Min(Cycle::WeatherSegmentDur, ToBoundarySec - 30.f));
        }
        // ★11-26 06:06 SEP.Weather <0..15> 强制某种天气（-1 交还自动），方便现场看雨/雪/雷
        const int32 Weather = (Cycle::WeatherForce >= 0)
            ? FMath::Clamp(Cycle::WeatherForce, 0, Cycle::WEATHER_COUNT - 1)
            : Cycle::WeatherSegmentValue;   // 用当前段缓存值(roll一次,昼夜池一致)
        if (Season != Cycle::LastSeason || Weather != Cycle::LastWeather || !Cycle::bInited)
        {
            Cycle::LastSeason = Season;
            Cycle::LastWeather = Weather;
            SEPSetWeatherTargets(Season, Weather);
        }
        // ★每 tick 平滑写 MPC（云/雨/雪/雷/风/色温连续渐变）
        SEPTickWeather(World, FMath::Max(0.f, DeltaSeconds));
        // ★★11-26 23:24 天气串联：SunBlock 必须把**雪**也算进去。
        //   旧公式只看 Rain+Cloud ⇒ 雪天 Rain=0、Cloud 不够高时 SunBlock 低 ⇒
        //   太阳/月亮/星空照常显示，出现"雪天挂太阳"割裂。现在 Rain/Snow 一起取最大。
        //
        const float SnowForBlock = FMath::Max(0.f, Cycle::CurWeather.Snow);
        Cycle::SunBlock = FMath::Clamp(
            FMath::Max(FMath::Max(Cycle::CurWeather.Rain, SnowForBlock) * 0.9f,
                       (Cycle::CurWeather.Cloud - 0.2f) * 1.6f), 0.f, 0.92f);

        // ---- 昼夜：太阳角度 + 强度 + 色温 ----
        // hours 0=午夜, 6=日出, 12=正午, 18=日落。太阳俯仰角 = sin 曲线。
        // ★★11-28 09:32 真实天文：太阳高度角+方位角(纬度+黄赤交角+时角)，四季昼长/日出方位自动变化。
        // ★11-28 13:39 肥鱼同源化：Phase由黄经差内部算，调用点不再各自传Phase。
        SEPUpdateCelestial(Hours, Elapsed);   // 解算日月，写入Cycle缓存
        const float DayPhase = (Hours - 6.f) / 24.f * 2.f * PI;   // 保留给黄昏曲线用
        const float SunPitch = Cycle::SunElev;                    // 真实高度角
        const float DayFactor = FMath::Clamp((SunPitch + 8.f) / 30.f, 0.f, 1.f); // 日出日落渐变
        // ★11-30 14:05 渐变专用因子（0=全黑 1=白天），比 DayFactor 拉得长得多：
        //   DayFactor 是**物理**日照量（太阳一沉到 −8° 就归零，0.87 小时），给云/材质用刚好；
        //   但直射光、雾色、星空若也用它，就是"太阳一落地平线啪一下黑"。
        //   DayFade 走 NightRampDeg 窗口（默认 20° ≈ 1.74 游戏小时）⇒ 黄昏是慢慢褪的。
        const float DayFade = 1.f - SEPNightK();

        // ★★11-25 23:06 日月食
        //   "一个存档能触发 1~2 次就够，约 120 小时存档时间触发一次，日食/月食二选一。"
        //   Elapsed 是"游玩秒"（1 游戏日 = 3600s = 1 小时现实）⇒ 120 游戏日 = 120 小时游玩。
        //   周期日偏移 + 触发哪种都由存档 hash 定 ⇒ 同一存档固定可复现，不同存档各不相同。
        //   日食窗口 11.55~12.55（食甚 12.05~12.35）、月食窗口 21.9~23.1（食甚 22.35~22.65）。
        //   调试：SEP.Eclipse 1=强制日食 2=强制月食 3=禁止。
        {
            auto EclipseProfile = [](float H, float A, float B) -> float
            {
                const float Rise = FMath::Clamp((H - A) / 0.22f, 0.f, 1.f);
                const float Fall = FMath::Clamp((B - H) / 0.22f, 0.f, 1.f);
                return FMath::Min(Rise, Fall);
            };
            float SEv = 0.f, LEv = 0.f;
            if (Cycle::EclipseForce == 1)
            {
                // ★★11-26 02:57 强制日食改成"循环播放一遍完整过程"：
                //   旧 force=1 恒定 SEv=1 ⇒ 一按指令就直接满食，黑盘凭空出现，
                //   完全没有 —— 这就是
                //   "只有效果，没有那个轮廓/动态"的另一半原因（另一半是方位 180° 错）。
                //   现在按现实时间 18 秒一轮：滑入 6s → 全食保持 4s → 滑出 6s → 空档 2s。
                const float EclT = static_cast<float>(FMath::Fmod(Elapsed, 18.0));
                if (EclT < 6.f)
                {
                    SEv = EclT / 6.f;
                }
                else if (EclT < 10.f)
                {
                    SEv = 1.f;
                }
                else if (EclT < 16.f)
                {
                    SEv = 1.f - (EclT - 10.f) / 6.f;
                }
                else
                {
                    SEv = 0.f;
                }
            }
            else if (Cycle::EclipseForce == 2)
            {
                // ★★11-26 03:12 强制月食同改"循环播放一遍完整过程"：
                //   旧版 LEv 恒 1 ⇒ 一按就是满血月，没有"由亮转暗、由白转红"的渐变。
                //   22 秒一轮（月食比日食慢）：渐入 8s → 血月保持 5s → 渐出 8s → 空档 1s。
                const float LT = static_cast<float>(FMath::Fmod(Elapsed, 22.0));
                if (LT < 8.f)
                {
                    LEv = LT / 8.f;
                }
                else if (LT < 13.f)
                {
                    LEv = 1.f;
                }
                else if (LT < 21.f)
                {
                    LEv = 1.f - (LT - 13.f) / 8.f;
                }
                else
                {
                    LEv = 0.f;
                }
            }
            else if (Cycle::EclipseForce == 0)
            {
                const int32 DayIdx = FMath::FloorToInt(Elapsed / Cycle::DAY_CYCLE_SEC);
                const uint32 EHash = HashCombine(GetTypeHash(Cycle::SaveKey(World)), 0x5BD1E995u);
                const int32 PeriodDays = 120;
                const int32 Off = static_cast<int32>(EHash % static_cast<uint32>(PeriodDays));
                if (PeriodDays > 0 && (DayIdx % PeriodDays) == Off)
                {
                    if (((EHash >> 5) & 1u) == 0u)
                    {
                        SEv = EclipseProfile(Hours, 11.55f, 12.55f);   // 日食（正午）
                    }
                    else
                    {
                        LEv = EclipseProfile(Hours, 21.9f, 23.1f);     // 月食（午夜前）
                    }
                }
            }
            Cycle::SolarEclipse = SEv;
            Cycle::LunarEclipse = LEv;
            const float EvNow = FMath::Max(SEv, LEv);
            const float EvBucket = (EvNow <= 0.01f) ? 0.f : ((EvNow < 0.9f) ? 0.5f : 1.f);
            if (EvBucket != Cycle::EclipseLogState)
            {
                Cycle::EclipseLogState = EvBucket;
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPEclipse] solar=%.2f lunar=%.2f h=%02d:%02d force=%d day=%d"),
                    SEv, LEv, FMath::FloorToInt(Hours),
                    FMath::RoundToInt((Hours - FMath::FloorToInt(Hours)) * 60.f),
                    Cycle::EclipseForce, FMath::FloorToInt(Elapsed / Cycle::DAY_CYCLE_SEC));
            }
        }
        const Cycle::FSeasonPreset& SP = Cycle::Presets[Season];
        // ★阴雨天日照被云遮挡：SunBlock 越大太阳越弱 → 天空阴沉。
        //   ★05:39 ：线性 (1-SunBlock) 衰减太浅（SunBlock=0.69 还剩 31% 强度
        //   =0.98 太阳圆盘还亮）。改平方衰减：0.69→9.6%(=0.30)、0.92→0.6%(≈0)，阴天太阳真正藏掉；
        //   留 0.08 底防全黑（天光仍给环境照明）。
        //   ★05:52 ：平方后雨天0.096/雪天0.13仍看得见圆盘。
        //   改三段：晴(SunBlock<0.3)平滑保留；阴雨(SunBlock>0.4)压到 0.02~0.03 弱光，
        //   圆盘不可见但天光仍给环境照明（天光是另一条独立计算，不在这里）。
        //   ★06:00 ：SunBlock>0.4 硬判非晴天 ⇒ 太阳 0.01 不可见，
        //   晴天保留原平方曲线。天光(SkyLight)单独给弱照明，不受此限。
        //   ★06:18 修太阳硬跳变：用 OvercastBlend 平滑插值到 0.01，天气过渡不闪。
        const float SunOvercastBlend = FMath::Clamp((Cycle::SunBlock - 0.3f) / 0.4f, 0.f, 1.f);
        // ★11-25 17:20 ：
        //   旧弱光下限 0.01f ⇒ 阴天白天 sun=3.14×0.9×1.0×0.01=0.03（太黑，灰蒙蒙像夜晚）。
        //   改 0.10f ⇒ sun≈0.28≈0.3，恢复一点硬光/立体感。夜晚 DayFactor=0 ⇒ 太阳仍为0，不受影响；
        //   晴天(SunBlock<0.3)走 Lerp 前半段平方曲线，也不受影响。只抬阴天白天。
        // ★11-28 12:17 阴天白天不能黑得像夜晚：旧下限0.10 ⇒ 厚云sunBlock=0.88时
        //   sun=3.14×0.9×0.10×dayF≈0.1~0.3，白天跟夜里一样黑。抬到0.30 ⇒ 阴天白天有可见亮光。
        const float SunVisibility = FMath::Lerp(FMath::Square(1.f - Cycle::SunBlock), 0.30f, SunOvercastBlend);
        // ★11-25 19:06 ：
        //   DayFactor 在 h≈18.5 归零，但月光 MoonGate 到19.0才满 ⇒ 18.3~18.8 无主光变黑。
        //   加独立的黄昏余光（不碰 DayFactor，避免影响 NightFactor/月光/星空）：
        //   18.2~19.3 一条平滑暖光，峰值0.5，接住月光的渐入窗口。
        // ★11-25 19:45 黄昏重做：
        //   旧版 18.2~19.3 峰值 0.5、且太阳此时俯角已到 -17°（从地下往上照，顶面全黑）。
        //   ① 窗口拉宽 17.9~19.7（含日落前后），中段平台；
        //   ② 峰值 0.9（≈正午 3.14 的 29%，拉得出长影暖光）；
        //   ③ ★关键：太阳落到地平线以下时把方向光俯角钳在 -1.5°，余光是"贴地横打"，
        //      而不是从地底下往上照。
        // ★★11-28 12:59 肥鱼三段式昏影：按太阳 elev 查曲线(不是按钟点线性插！)。
        //   0~-6° 民用昏影=天还亮偏橙 / -6~-12° 航海昏影=星星冒头 / -12~-18° 天文昏影=真全黑。
        //   ★曝光是固定的(r.DefaultFeature.AutoExposure=0)，不会被自动曝光拉成白天。
        //   光强按三段曲线：0°=1.0 → -6°=0.55 → -12°=0.18 → -18°=0.0，段内平滑插值。
        const float SElevNow = Cycle::SunElev;   // 真实太阳高度角(度)
        float TwiK = 0.f;
        if (SElevNow >= 0.f)
        {
            // 日出后 0°→+8° 余光渐退
            TwiK = FMath::Clamp((8.f - SElevNow) / 8.f, 0.f, 1.f);
        }
        else if (SElevNow >= -6.f)
        {
            const float T = (SElevNow + 6.f) / 6.f;   // -6°→0 : 0→1
            TwiK = FMath::Lerp(0.55f, 1.0f, T);        // 民用昏影
        }
        else if (SElevNow >= -12.f)
        {
            const float T = (SElevNow + 12.f) / 6.f;  // -12°→-6 : 0→1
            TwiK = FMath::Lerp(0.18f, 0.55f, T);       // 航海昏影
        }
        else if (SElevNow >= -Cycle::NightRampDeg)
        {
            // ★11-30 14:05 尾段跟渐变窗口对齐（不再死在 −18°）：余晖一路拖到全黑那一刻，
            //   否则 −18°~−20° 之间会出现"余光已经 0、直射还剩一点"的断层。
            const float T = (SElevNow + Cycle::NightRampDeg)
                / FMath::Max(1.f, Cycle::NightRampDeg - 12.f);
            TwiK = FMath::Lerp(0.f, 0.18f, FMath::Clamp(T, 0.f, 1.f));   // 天文昏影
        }
        // 上午=黎明，下午=黄昏（都用同一条 elev 曲线，只是配色不同）
        const float DuskGlow = (Hours >= 12.f) ? 0.9f * TwiK : 0.f;
        const float DawnGlow = (Hours < 12.f) ? 1.0f * TwiK : 0.f;
        const float TwilightGlow = FMath::Max(DuskGlow, DawnGlow);
        const float DuskBlend = FMath::Clamp(TwilightGlow / 0.9f, 0.f, 1.f);    // 0..1 归一（色温/天光用）
        const float SunPitchUsed = (DuskBlend > 0.f) ? FMath::Max(SunPitch, -1.5f) : SunPitch;
        // ★11-30 14:05 直射光改走 DayFade（1.74h 渐变），余光按 (1-DayFade) 补进来：
        //   两者此消彼长 ⇒ 日落那一刻光强不会翻倍（旧 DayFactor=1 时已是 3.14，再加 0.9 余光就过曝）。
        //   18:00 起 3.14 一路褪到 19:45 的 0，中途颜色由季节色温渐变为暖橙（DuskBlend）。
        const float TargetIntensity = Cycle::SunIntensityBase * SP.SunIntensityScale
            * DayFade * SunVisibility + TwilightGlow * (1.f - DayFade);
        // 黄昏余光带暖橙色、黎明带淡金色（仅余光段混入，正常时段用季节色温）
        const FLinearColor DuskTint(1.0f, 0.56f, 0.30f);
        const FLinearColor DawnTint(1.0f, 0.78f, 0.60f);
        const FLinearColor TwilightTint = (DawnGlow > DuskGlow) ? DawnTint : DuskTint;
        const FLinearColor FinalSunTint = FMath::Lerp(Cycle::CurSunTint, TwilightTint, DuskBlend * 0.85f);
        // ★东升西落：太阳 yaw 随时间从东(6点)转到西(18点)
        const float SunYaw = Cycle::SunAziYaw;   // ★09:32 真实天文方位(纬度+赤纬+时角)

        // ★2026-11-24 ABI 铁律：TActorIterator 走接口遍历，520140 下必崩。
        //   全部改 UGameplayStatics::GetAllActorsOfClass（引擎 API，不碰接口 vtable）。
        TArray<AActor*> DirLights;
        UGameplayStatics::GetAllActorsOfClass(World, ADirectionalLight::StaticClass(), DirLights);
        for (AActor* LightActor : DirLights)
        {
            if (LightActor && (LightActor->GetName().Contains(TEXT("SEPMoonLight"))
                || LightActor->GetName().Contains(TEXT("SEPTwilightFill"))))
            {
                continue;
            }
            UDirectionalLightComponent* C = Cast<UDirectionalLightComponent>(LightActor->GetComponentByClass(UDirectionalLightComponent::StaticClass()));
            if (!C || C->Mobility.GetValue() != EComponentMobility::Movable)
            {
                continue;
            }
            // ★11-25 23:06 日食：太阳强度按食分衰减（日全食只剩 1.5%），
            //   并把大气画的**太阳圆盘**一起收掉（SetAtmosphereSunDiskColorScale → 0），
            //   否则"太阳黑掉"了天上还挂着一个亮盘。散射照常按强度衰减 ⇒ 食甚天变暗、星星露出来。
            const float SEcl = FMath::Clamp(Cycle::SolarEclipse, 0.f, 1.f);
            // ★11-26 02:20 日全食的光照模型重做（对照真实天象拆成三层）：
            //   ① 直射：全食时只剩**日冕**那点光，方向性几乎消失、偏珍珠白（日冕色温 ~6000K 略偏冷），
            //      所以强度压到 4%，
            //      颜色不往饱和蓝推（旧 0.60,0.66,0.88 太蓝，像夜灯），改近似中性偏冷 (0.74,0.80,1.0) 只混 55%。
            //   ② 天空散射：**这才是"不黑"的主力**，保 58%（旧代码注释写了 58% 但漏改，实际还是压到 18%
            //      ⇒ 这就是的真凶）。真实全食时天顶是暗紫蓝、地平线一圈橙红，
            //      游戏里只能用一个折中的冷紫色调近似（紫蓝 = 高层短波散射 + 地平线长波渐变的混合色）。
            //   ③ 地平线 360° 光照：全食时太阳虽然被遮，但**遮挡锥外的大气仍被照亮**，
            //      360° 地平线像"一圈晚霞"，把地面染成暖橙 —— 用下面那盏 FillLight 在日食时点亮来模拟。
            const FLinearColor EclTint = FMath::Lerp(FinalSunTint,
                FLinearColor(0.74f, 0.80f, 1.0f, 1.f), SEcl * 0.55f);
            const FRotator SunRot(-SunPitchUsed, SunYaw, 0.f);
            C->SetWorldRotation(SunRot);
            // ★11-28 07:34 太阳方位已用 SunCompass 数据钉死(-X升/+X落=东升西落,方向正确),
            //   诊断日志已删。正午 fwd.Y>0 ⇒ -Y=南 ⇒ -X=东(肥鱼判据)。
            C->SetIntensity(TargetIntensity * (1.f - 0.96f * SEcl));
            C->SetLightColor(EclTint);  // 平滑色温 + 黄昏余光暖橙色 + 日食偏冷珍珠白
            // 太阳圆盘：真实全食是"黑月面 + 一圈银白日冕"。大气画的圆盘**没有日冕层**，
            //   所以这里只能把它压到接近黑（0.02，中性色 —— 旧版留暗红 (0.035,0.019,0.016) 像
            //   "太阳还红着"，不符合"被月球挡住"）。日冕要靠单独的 billboard 材质补（见日志待办）。
            // ★11-26 02:56 太阳圆盘衰减曲线改"贴近食甚才掉"（旧 Lerp(1,0.02,SEcl) 全程平掉）：
            //   偏食阶段真实太阳依旧刺眼，被遮的那块是靠**黑盘**咬出来的；
            //   若这时就把整颗太阳盘按食分压暗，玩家看到的是"灰色太阳慢慢变黑"
            //   而不是"亮太阳被黑盘一口口吃掉" —— 形状感全丢，这也是"没有轮廓"的一半原因。
            //   现在：食分 <0.72 太阳盘全亮；0.72→1.0 快速收到 0.02（全食时黑盘已经挡住，
            //   太阳盘本来也看不见，收到黑只是兜住边缘的漏光）。
            // ★★11-26 07:24 ：
            //   太阳**强度**早就按 SunBlock 压到 0.01 了，但大气画的**圆盘**一直没压
            //   ⇒ 阴雨天太阳本体照样挂在天上，这就是"非晴天还看得见太阳"。
            //   这里用与强度**同一条曲线**（SunOvercastBlend）压圆盘，两者一起消失，
            //   不会出现"天很暗但太阳还亮着"的割裂。日食段（DiskK 由 SEcl 控）保持独立。
            // ★11-28 07:55 ：旧圆盘跟 SunVisibility 同曲线(0.3~0.7)，
            //   小雨 sunBlock=0.4 时圆盘还剩75% ⇒ 云缝里挂个白太阳。现实云一厚太阳盘就没了，
            //   圆盘改用更激进的 0.15~0.45 全灭（散射光仍按原曲线保留，天不会黑）。
            const float DiskOvercastK = 1.f - FMath::Clamp((Cycle::SunBlock - 0.15f) / 0.30f, 0.f, 1.f);
            const float DiskK = FMath::Lerp(1.f, 0.02f, FMath::SmoothStep(0.72f, 1.f, SEcl))
                                * DiskOvercastK;
            C->SetAtmosphereSunDiskColorScale(FLinearColor(DiskK, DiskK, DiskK * 1.15f, 1.f));

            // ★★11-26 03:20 **太阳盘尺寸锁定**
            //   原版 source angle = 0.5357°（真太阳角径），在这个引擎里只有 6~11 像素，
            //   平时看到的"大太阳"其实是 bloom 光晕 —— bloom 跟亮度走 ⇒ 低空/黄昏变暗时光晕收缩，
            //   于是观感"升起时小、正午大"。把几何角径钉住并放到 2.0°，太阳就有一个**恒定**的实体盘，
            //   光晕只在外围浮动，主体尺寸不再变。
            //   每 tick 回写一次（值相同则跳过）⇒ 原版昼夜逻辑/蓝图就算改了也会被立刻纠正。
            if (!Cycle::bSunAngleCaptured)
            {
                Cycle::bSunAngleCaptured = true;
                Cycle::SunAngleOriginal = C->LightSourceAngle;
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPSun] LightSourceAngle original=%.4f deg, pinned to %.3f deg "
                         "(SEP.SunSize <0.2-8> to tune, SEP.SunSize 0 = restore original)"),
                    Cycle::SunAngleOriginal, FMath::Max(Cycle::SunAngleOriginal, 2.0f));
            }
            Cycle::SunAngleDeg = (Cycle::SunAngleForce > 0.f)
                ? Cycle::SunAngleForce
                : FMath::Max(Cycle::SunAngleOriginal, 2.0f);
            if (!FMath::IsNearlyEqual(C->LightSourceAngle, Cycle::SunAngleDeg, 0.01f))
            {
                C->SetLightSourceAngle(Cycle::SunAngleDeg);
            }
        }
        // 天光随昼夜渐隐（夜里留一点环境光，不清黑）
        TArray<AActor*> SkyLights;
        UGameplayStatics::GetAllActorsOfClass(World, ASkyLight::StaticClass(), SkyLights);
        for (AActor* SkyActor : SkyLights)
        {
            USkyLightComponent* SC = SkyActor ? Cast<USkyLightComponent>(SkyActor->GetComponentByClass(USkyLightComponent::StaticClass())) : nullptr;
            if (!SC || SC->Mobility.GetValue() != EComponentMobility::Movable)
            {
                continue;
            }
            // 阴雨天进一步压暗天光（但保底不清黑）
            // 夜间天光保底 0.55（原来 0.35 太暗，深夜基地看不见）
            // 夜间天光降到 0.55：原版夜晚地面是暗剪影，0.77 偏亮。
            // 月光1.72负责天空蓝调+月亮，天光只管地面环境光，降它不影响夜空颜色。
            // ★05:59 ：
            //   旧 1-SunBlock*0.5 雨天还剩 0.66（太亮）。改：非晴天(SunBlock>0.4)天光压到 0.28 弱光，
            //   晴天保留完整 1.0。夜间保底 0.35（深夜能看清地面）。
            // ★06:03 夜间天光保底 0.45（看得见地面）；DayFactor 的 sin 尾巴天然给日落余光/黄昏渐变。
            // ★06:08 ：旧 SkyFactor 非晴天硬压 0.45，导致白天阴天(h=17,dayF=0.8)
            //   天光仅 0.40、太阳 0.02、又没月亮 ⇒ 下午像黑夜。修：按昼夜分级——
            //   白天阴天保 0.62（灰亮看得清地面），夜间阴天 0.45（弱光但能走）。太阳仍藏(0.02)。
            // ★06:10 ：旧公式 SkyDay × SkyFactor 双重衰减，傍晚dayF=0.42
            //   两者都低 ⇒ 0.68×0.58=0.39（跟黑夜一样）。修：非晴天直接用单一亮度值，不再叠乘。
            // ★06:12 "晴夜靠月光照明" ⇒ 晴夜天光降到 0.32（月光主导）；晴昼 1.0。
            //   阴雨天：夜 0.6（补弱月光不足）/ 昼 1.0（看得见）。
            // ★11-28 07:57 ：月落空窗月光≈0，0.55天光还不够。
            //   抬到0.72（阴天夜0.60~0.88中值）：保证月落空窗能看清地面，仍明显暗于白天。
            // ★11-28 13:31 修"晴天夜比阴天夜还暗"全黑：旧晴夜0.72 < 阴天夜0.85(之前抬的)，
            //   晴天满天星+月光0.70却全黑。抬晴夜到0.95>阴天0.85，固定曝光下能看清脚下。
            // ★11-28 14:38 撤销星光加成(不物理：星光不可能照亮地面)。黎明前最暗段改用
            //   下方Fill灯的"天文夜大气余辉"(气辉/黄道光)，那才是现实里的真实光源。
            const float ClearSkyLevel = FMath::Lerp(0.95f, 1.f, DayFactor);   // 晴：夜0.95/昼1.0
            // ★★11-26 08:02 截图里是一片纯黑 + 一堆白点：
            //   雪天云量 0.70 把星/月全藏（非晴天隐藏那一套），夜里又没有地面反光，
            //   于是雪的白点悬在黑幕上 = 像贴图。真实雪夜反而**比晴夜更亮**（新雪反照率 0.8+）。
            //   ⇒ 有雪时把夜间阴天保底从 0.60 抬到 0.88（按雪强插值，白天仍是 1.0）。
            // ★11-28 12:18 暴雨夜(无雪)0.60太黑：抬到0.85,任何天气夜里都能看清脚下。
            const float SnowLift = FMath::Clamp(Cycle::CurWeather.Snow / 0.45f, 0.f, 1.f);
            const float OvercastNight = FMath::Lerp(0.85f, 0.92f, SnowLift);
            const float OvercastSkyLevel = FMath::Lerp(OvercastNight, 1.0f, DayFactor); // 阴雨：夜0.6~0.88/昼1.0
            // ★06:18 平滑插值，消除天气切换时 sky 0.32↔0.6 硬跳变。
            const float SkyBlend = FMath::Clamp((Cycle::SunBlock - 0.3f) / 0.4f, 0.f, 1.f);
            float FinalSky = FMath::Lerp(ClearSkyLevel, OvercastSkyLevel, SkyBlend);
            // ★11-25 19:40 ：
            //   黄昏(DuskGlow>0)时天光额外提亮 + 暖橙色散射（黄昏是天空全向散射，不是方向光）。
            //   复用上面太阳段算的 DuskGlow（0~0.5 钟形），映射到天光：+最高0.5亮度、色温偏橙红。
            // ★11-25 19:45 黄昏：天光（全向散射）额外提亮 + 暖橙染色，峰值 +0.9、
            //   与太阳余光是同一条曲线 ⇒ 太阳贴地平线 + 满天暖橙散射，不再"日落即黑"。
            if (DuskBlend > 0.f)
            {
                FinalSky += 0.9f * DuskBlend;   // 天光提亮（黄昏/黎明天空亮起来）
                // ★11-25 21:23 黎明用淡金色（黄昏暖橙），避免黎明看起来像傍晚
                const FLinearColor GlowSkyTint = (DawnGlow > DuskGlow)
                    ? FLinearColor(1.0f, 0.80f, 0.64f)
                    : FLinearColor(1.0f, 0.52f, 0.28f);
                const FLinearColor DuskSkyColor = FLinearColor::LerpUsingHSV(
                    FLinearColor::White, GlowSkyTint, DuskBlend);
                SC->SetLightColor(DuskSkyColor);
            }
            else
            {
                SC->SetLightColor(FLinearColor::White);  // 非黄昏恢复白光
            }
            // ★11-26 02:20 日食食甚天光：
            //   旧代码压到 18%（1-0.82），配上直射几乎归零 ⇒ 地面只剩黄昏以下的光 ⇒ 看起来就是深夜。
            //   真实日全食是**黄昏级**的暗：太阳直射没了，但天空散射还在，环境光约剩白天的五~六成。
            //   改成保 **58%**（1-0.42），再把颜色往冷紫蓝推 —— 全食时天顶是暗紫蓝，
            //   因为被遮挡的只有直射，高层大气的短波散射仍在，天光不该是中性灰。
            const float SEclSky = FMath::Clamp(Cycle::SolarEclipse, 0.f, 1.f);
            const float SkyEcl = 1.f - 0.42f * SEclSky;
            if (SEclSky > 0.001f)
            {
                // 日食只发生在正午（11.55~12.55），此时 DuskBlend 必为 0、上面给的是纯白，直接混冷紫即可。
                const FLinearColor EclSkyTint(0.66f, 0.70f, 1.0f, 1.f);
                SC->SetLightColor(FLinearColor::LerpUsingHSV(FLinearColor::White, EclSkyTint, SEclSky * 0.8f));
            }
            SC->SetIntensity(Cycle::SkyIntensityBase * FinalSky * SkyEcl);
        }

        // ---- 黄昏/黎明地面补光----
        //   日落前后方向光贴地平线（sin≈0）根本打不到地面，靠天光又只有 0.32 底 ⇒ 空窗。
        //   这盏灯俯角 -70° 直打地面、无阴影、不参与大气，强度跟 DuskBlend 同曲线，白天/深夜自动 0。
        if (IsValid(Cycle::FillLight) && Cycle::FillLight->GetWorld() == World)
        {
            // ★11-26 02:20 日全食复用这盏灯当"360° 地平线辉光"：
            //   真实的日全食，月球只遮住太阳本体，**遮挡锥之外的大气仍被阳光照亮** ——
            //   于是天空出现一圈 360° 的橙红"晚霞"，地面被这圈暖光从四面八方染成暖色，
            //   而头顶反而偏冷紫（见上面天光）。这个"头顶冷、地面暖"的对比就是日全食最标志性的观感。
            //   灯是无阴影、不参与大气的方向光，正好适合当这种全向环境光。
            const float SEclFill = FMath::Clamp(Cycle::SolarEclipse, 0.f, 1.f);
            const float DuskFill = 0.45f * DuskBlend;        // 0 ~ 0.45（黄昏/黎明）
            const float EclFill = 0.34f * SEclFill;          // 0 ~ 0.34（日食地平线辉光）
            // ★11-28 14:38 天文夜大气余辉(现实光源,非星光)：太阳落到-18°以下后DuskBlend=0,
            //   但大气气辉+黄道光仍有极弱冷蓝散射——黄昏末~深夜~黎明前连续,填掉"日落~月出"和
            //   "月落~日出"两个黑洞。晴天满额、阴天衰减；强度0.20(远低于黄昏0.45,不喧宾夺主)。
            // ★★11-30 07:56 。实测（同一次游戏内连续采样）：
            //     h=4.2 moon=0.55 / h=4.7 moon=0.39 / h=5.3 moon=0.40，但月亮此刻 elev 已 −3.6°~−9°，
            //     它那 0.39 的方向是**地平线以下**（SetWorldRotation(-MoonElev)）⇒ 从下往上打，
            //     地面一点收不到，等于没有月光。
            //   同时旧闸门要求太阳 < −12° 才起补、−20° 才满额，而**月落恰好发生在太阳 ≈ −13°**（黎明前）
            //   ⇒ MoonlessFill 只有 0.10，补光形同虚设。这就是"月一落就黑"的算术原因。
            //   ⇒ 气辉/月光缺口闸门提前到 −5° 起补、−11° 满额。
            //   ★★11-30 08:05 。把两条补光曲线叠在一张表上看：
            //       太阳 −3° 黄昏 0.36 / 气辉 0.00 ⇒ 0.36
            //       太阳 −6° 黄昏 0.27 / 气辉 0.00 ⇒ 0.27   ← 全夜最黑点（日落约 1 小时后）
            //       太阳 −8° 黄昏 0.19 / 气辉 0.00 ⇒ 0.19   ← 更黑
            //       太阳 −10° 黄昏 0.13 / 气辉 0.15 ⇒ 0.28
            //     黄昏余光按 elev 衰减到 −18° 才归零，而气辉要太阳到 −12° 以下才起补
            //     ⇒ **−6°~−9° 这段两条曲线都接近 0，中间裂开一个黑洞**。
            //     这就是"天黑透了但周围看不见"的算术原因；月出/月落的早晚只是把这个洞照亮或加深。
            const float OvercastDamp = 1.f - FMath::Clamp((Cycle::SunBlock - 0.3f) / 0.4f, 0.f, 1.f);
            const float AstroNightK = FMath::Clamp((-5.f - Cycle::SunElev) / 6.f, 0.f, 1.f) * OvercastDamp;
            // ★11-29 01:45 ⇒ 0.20→0.45(取中值0.25增量)
            // ★★11-30 14:40 ：**这条是 lux 单位**，不是 0~1 的比例！
            //   FillLight 是 DirectionalLight，SetIntensity 走 lux（太阳是 10 万级）。
            //   旧值合计 1.40 lux ≈ 满月的 5 倍 ⇒ 在固定曝光（r.DefaultFeature.AutoExposure=0）
            //   下几乎等于无光，地面只剩轮廓。整体 ×2.5 抬到"有月光的夜"档位：
            //   气辉 0.45→1.1、无月补光 0.95→2.4、地板 0.55→1.4（合计约 3.5 lux）。
            const float AirglowFill = 1.1f * AstroNightK;   // 0 ~ 1.1 冷蓝余辉
            // ★★11-29 14:33
            //   这段的照明账（一手公式）：
            //     月光 = MoonBase(1.25) × MoonIllum(相位) × MoonAboveK(月落地平线下仍有 0.35 地板)
            //            ⇒ 月落后最多剩 ~0.44，新月夜相位≈0 时**直接归零**；
            //     补光 = 气辉 0.45；天光 = 0.95（环境光）。
            //   无月 + 无日 + 固定曝光 ⇒ 地面只剩轮廓，就是。
            //   现实里这段也不是纯黑：黄道光/银河/气辉的漫射光有个下限亮度。
            //   ⇒ 按"月亮在地平线下"的权重补一盏冷蓝漫射（0~0.80）：
            //     月亮高悬时 MoonUpK=1 ⇒ 不补；
            //     月亮落到 -6° 以下 ⇒ 满额补到 1.25，与月落过程线性衔接，不会"啪"地变亮。
            //   AstroNightK 已含"太阳落到 -12° 以下 + 非阴天"两个闸门 ⇒ 白天/黄昏/阴天自动为 0。
            // ★★11-30 07:56 ⇒ 0.80 → 0.95。
            //   这段没有任何直射光：太阳 −13°~0°（照度≈0）、月亮已在地平线下且方向朝下。
            //   现实里靠星光+气辉的漫射，亮度约为满月的 1/100，肉眼适应后才看得见轮廓；
            //   游戏里固定曝光、玩家还要开船，必须给到"能看清但明显是夜"的量级。
            // ★★11-30 08:05  moonlight 有效度取代"月亮高度"：
            //   旧算法按 MoonElev 判，但**新月贴着地平线**时 MoonUpK≈0.5 会砍掉一半补光，
            //   而那时相位 illum≈0，月光本来就是 0 ⇒ 新月夜反而最黑。
            //   现在按"实际能用的月光" = 相位亮度 × 高度有效度：
            //     满月高悬 ⇒ 1.0，完全不补（夜里仍是月光主导）；
            //     半月高悬 ⇒ 0.5，补一点点；
            //     新月 / 月亮落到 −6° 以下 ⇒ 0，补满。
            const float IllumNow = 0.5f * (1.f - FMath::Cos(Cycle::DebugPhase * 6.2831853f));
            const float MoonUpK = FMath::Clamp((Cycle::MoonElev + 6.f) / 12.f, 0.f, 1.f);
            const float MoonUsefulK = IllumNow * MoonUpK;
            const float MoonlessFill = 2.4f * AstroNightK
                * (1.f - FMath::Clamp(MoonUsefulK / 0.55f, 0.f, 1.f));   // 0 ~ 2.4 lux
            // ★★11-30 08:05 夜间照度地板：上面两条曲线无论怎么衔接，都保证太阳落到 −7° 以下后
            //   环境光不低于 0.55（阴天按 OvercastDamp 衰减，阴雨夜本来就该暗）。
            //   与曲线取 max，所以不会叠加成"夜里发亮"，只填最黑那个缺口。
            //   ★地板同样乘 moonlight 缺口权重：满月高悬时地板不触发，否则会在满月夜多糊一层冷蓝。
            const float MoonGapK = 1.f - FMath::Clamp(MoonUsefulK / 0.55f, 0.f, 1.f);
            const float NightFloor = 1.4f
                * FMath::Clamp((-3.f - Cycle::SunElev) / 4.f, 0.f, 1.f) * OvercastDamp * MoonGapK;
            const float FillIntensity = FMath::Max(
                FMath::Max(FMath::Max(DuskFill, EclFill), AirglowFill) + MoonlessFill,
                NightFloor);
            Cycle::FillLight->SetIntensity(FillIntensity);
            // ★诊断（每 5 秒）：把补光灯的各分量打出来。
            //   之前只有 sun/moon/sky 三个量，看不出"天黑了但补光没上来"——这次的黑窗就是这么漏掉的。
            {
                static double LastFillLog = -1.0e9;
                const double FillLogNow = World->GetTimeSeconds();
                if (FillLogNow - LastFillLog >= 5.0)
                {
                    LastFillLog = FillLogNow;
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPFill] elev=%.1f phase=%.2f | dusk=%.2f airglow=%.2f moonless=%.2f floor=%.2f => fill=%.2f (moonUse=%.2f sunBlock=%.2f)"),
                        Cycle::SunElev, Cycle::DebugPhase, DuskFill, AirglowFill,
                        MoonlessFill, NightFloor, FillIntensity, MoonUsefulK, Cycle::SunBlock);
                }
            }
            if (FillIntensity > 0.001f)
            {
                const FLinearColor FillCol = (EclFill >= DuskFill && EclFill >= AirglowFill)
                    ? FLinearColor(1.0f, 0.44f, 0.26f)     // 日食：地平线橙红
                    : (AirglowFill >= DuskFill
                        ? FLinearColor(0.62f, 0.72f, 1.0f) // 天文夜：冷蓝余辉(气辉/黄道光)
                        : ((DawnGlow > DuskGlow)
                            ? FLinearColor(1.0f, 0.84f, 0.72f) // 黎明：淡金
                            : FLinearColor(1.0f, 0.60f, 0.40f))); // 黄昏：暖橙
                Cycle::FillLight->SetLightColor(FillCol);
            }
        }

        // ---- 夜晚三件套：月光 + 月亮本体（东升西落）+ 星空 ----
        SEPInitNightActors(World);
        APawn* CyclePawn = UGameplayStatics::GetPlayerPawn(World, 0);
        FVector PlayerLoc = CyclePawn ? CyclePawn->GetActorLocation() : FVector::ZeroVector;
        // ★★11-25 22:35 肥鱼口径（一手纠正）："别用绝对坐标，拿方向乘半径加到玩家位置上"，
        //   而且"星空球每帧挪到相机位置、只保旋转"。
        //   这里把天体/FX 的锚点从"角色位置"升级成"相机位置"：建造模式自由相机、载具视口、
        //   第三人称都会让相机离开角色几十米，对 500km 星壳就是角度偏差（星群随视角漂移）。
        //   相机拿不到时退回角色位置（保底，绝不退回世界原点）。
        if (APlayerController* SepPC = UGameplayStatics::GetPlayerController(World, 0))
        {
            if (SepPC->PlayerCameraManager)
            {
                PlayerLoc = SepPC->PlayerCameraManager->GetCameraLocation();
            }
        }
        // ★2026-11-24 肥鱼骨架：把周期状态写进 SEP_CycleMPC（一个口子）。
        //   月相相位 = 当前游戏小时 / 24（朔望月 8 相位连续变化）。
        //   ★★21:42 暂关 MPC 写入：
        //     UKismetMaterialLibrary::SetScalarParameterValue → World 的 MPC instance 反复崩
        //     （GetParameterData resize 21 亿 / 空指针 / Collection.IsValid 断言，崩点漂移）。
        //     分锅诊断已确证：资产干净（scalar 11 / vector 2 值全对）、对象同一、ABI 正常。
        //     当前无任何材质引用 SEP_CycleMPC（CollectionParameter 节点还没接），写入无收益。
        //     ★以后要恢复：把下面 bEnableCycleMPCWrite 改成 true（先解决 instance TMap 那条线）。
        {
            // ★★2026-11-26 02:30 关回 false —— 21:44 那次"抓现行临时开回"忘了关，直接导致连续崩档。
            //   崩溃实证（dmp 还原，非猜测）：
            //     · UEMinidump 模块基址 0x7ffbb4e40000 → 4 帧 RVA 0x32ce9/0x3257a/0x363c8/0x2d148
            //       经 SEP.pdb 行号还原 = OnWorldBeginPlay(2557 的 Update() 调用) → Update 内
            //       SaveKey(341) / MPCWho(564) / 太阳段(2034) / 崩点(2193)。
            //     · 关键旁证：崩溃帧号 [716] 从 18:27:39 一直卡到 18:27:50（11 秒同一帧），
            //       且 39.361 打出 [MPCWatch] 之后**再没有一条 5 秒周期的 [SEPCycleDiag]** ——
            //       Update 卡死在 SEPWriteCycleMPC 的 13 次 SetScalarParameterValue 里，最后 AV。
            //     · 读地址 0x1e3150450 = RAX(0x1e31502d0)+0x180 ⇒ 写坏的内存被当对象指针解引用，
            //       正是注释里写的"GetParameterData resize 21 亿 / 崩点漂移"。
            //   所以：MPC 写入这条线没解决 instance TMap 之前，**永远保持 false**。
            //   当前没有任何材质引用 SEP_CycleMPC，关掉无视觉损失。
            static const bool bEnableCycleMPCWrite = false;
            if (bEnableCycleMPCWrite)
            {
                const float MoonPhaseNow = FMath::Fmod(Hours / 24.f, 1.f);
                SEPWriteCycleMPC(World, Hours, DayFactor, (float)Season, MoonPhaseNow);
            }
        }
        SEPUpdateNight(Hours, DayFactor, PlayerLoc, World, Elapsed);
        // ★天气粒子每帧按当前平滑天气强度显隐（重建只在 OnWorldBeginPlay，防死循环）
        // ★原版雨 Actor：跟随玩家 + 按雨强度显隐（独立于已止血的旧粒子系统）
        //   ★05:33 验证开关：肥鱼"rain=1 跑一趟验真下雨"。true=强制下雨验证 BP_RainActor，
        //     验完改回 false 恢复按天气自动。
        static const bool bForceRainForTest = false;
        // ★11-26 06:05 雨改由自建粒子池负责（原版 BP_RainActor 只是"能 spawn 成功"，
        //   强度/覆盖范围都不可控，且和自建雨叠在一起会双份下雨）⇒ 原版雨 Actor 直接隐藏。
        SEPUpdateVanillaRain(-1.f, PlayerLoc, World);   // -1 ⇒ Rain<=0.1 ⇒ SetActorHiddenInGame(true)
        SEPUpdateWeatherFX(Cycle::CurWeather.Rain, Cycle::CurWeather.Snow, Cycle::CurWeather.Lightning, World, PlayerLoc);
        // 自建天气粒子（雨/雪/闪电）：强度直接取当前平滑天气值。
        // ★11-26 06:30 实际推进已移到每帧的 FTSTicker（主 Update 是 0.1s 定时器，
        //   在这里推进会变成"1/6 速度 + 10Hz 跳步"）。这里只负责把最新天气值喂进去。
        {
            GWxRain      = Cycle::CurWeather.Rain;
            GWxSnow      = FMath::Max(0.f, Cycle::CurWeather.Snow);
            GWxLightning = Cycle::CurWeather.Lightning;
            GWxWind      = Cycle::CurWeather.Wind;
            GWxPlayerLoc = PlayerLoc;
            SEPEnsureWeatherTick(World);
        }

        // ★诊断（每5秒）：打出真实时刻/昼夜因子/实际太阳强度，定位"夜晚还亮"
        if (Elapsed - Cycle::LastDiagLog >= 5.0)
        {
            Cycle::LastDiagLog = Elapsed;
            float ActualSun = -1.f, ActualSky = -1.f, ActualMoon = -1.f;
            TArray<AActor*> DiagLights;
            UGameplayStatics::GetAllActorsOfClass(World, ADirectionalLight::StaticClass(), DiagLights);
            for (AActor* L : DiagLights)
            {
                if (!L) continue;
                if (L->GetName().Contains(TEXT("SEPMoonLight")))
                {
                    if (UDirectionalLightComponent* C = Cast<UDirectionalLightComponent>(L->GetComponentByClass(UDirectionalLightComponent::StaticClass())))
                        ActualMoon = C->Intensity;
                }
                else if (L->GetName().Contains(TEXT("SEPTwilightFill")))
                {
                    // 黄昏补光也是DirectionalLight,别当太阳读(否则sun=0假象)
                }
                else if (UDirectionalLightComponent* C = Cast<UDirectionalLightComponent>(L->GetComponentByClass(UDirectionalLightComponent::StaticClass())))
                {
                    ActualSun = C->Intensity;
                }
            }
            TArray<AActor*> DiagSkies;
            UGameplayStatics::GetAllActorsOfClass(World, ASkyLight::StaticClass(), DiagSkies);
            for (AActor* SkyA : DiagSkies)
                if (SkyA)
                    if (USkyLightComponent* SC = Cast<USkyLightComponent>(SkyA->GetComponentByClass(USkyLightComponent::StaticClass()))) ActualSky = SC->Intensity;
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPCycleDiag] h=%.1f dayF=%.2f sunBlock=%.2f | sun=%.2f moon=%.2f sky=%.2f | clouds=%.2f rain=%.2f"),
                Hours, DayFactor, Cycle::SunBlock, ActualSun, ActualMoon, ActualSky,
                Cycle::CurWeather.Cloud, Cycle::CurWeather.Rain);
            // ★11-28 09:36 天文校验日志：太阳/月亮真实高度角+方位+纬度（挂机读日志用）
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[AstroDiag] h=%.2f lat=%.1f lon=%.1f | SUN elev=%.1f yaw=%.1f | MOON elev=%.1f yaw=%.1f | Hm-Hs=%.1f phase=%.3f"),
                Hours, Cycle::ObserverLatitude, Cycle::ObserverLongitude, Cycle::SunElev, Cycle::SunAziYaw,
                Cycle::MoonElev, Cycle::MoonAziYaw, Cycle::DebugHourAngleDiff, Cycle::DebugPhase);
        }
    }

    // ★11-25 18:44 ：SEP.TimeScale <倍率>
    //   平滑快进时间（黄昏→入夜→星空渐现全程可见），季节/天气/昼夜同步加速。
    //   例：SEP.TimeScale 20 → 20倍速，约3分钟到夜晚；SEP.TimeScale 1 → 恢复正常。
    static FAutoConsoleCommand GSepCmdTimeScale(
        TEXT("SEP.TimeScale"),
        TEXT("Set time speed (1=normal, 20=fast-forward to night for star test, 0=pause)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() < 1)
            {
                UE_LOG(LogSEPEnv, Warning, TEXT("[SETimeScale] usage: SEP.TimeScale <0-100> (1=normal, 20=fast)"));
                return;
            }
            Cycle::TimeScale = FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 100.f);
            UE_LOG(LogSEPEnv, Warning, TEXT("[SETimeScale] time speed = %.1fx (day=%.0fs, night in ~%.1f min at this speed)"),
                Cycle::TimeScale, Cycle::DAY_CYCLE_SEC / FMath::Max(0.01f, Cycle::TimeScale),
                Cycle::DAY_CYCLE_SEC / FMath::Max(0.01f, Cycle::TimeScale) / 60.f);
        }));

    // ★11-26 02:24 时间跳转：SEP.Time 12 → 直接跳到中午（验日食/月亮不必等）；无参打印当前时间
    static FAutoConsoleCommand GSepCmdTime(
        TEXT("SEP.Time"),
        TEXT("Jump to hour: SEP.Time <0-24>; no arg = print current time"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            const float CurH = FMath::Fmod(8.f + (Cycle::CurrentElapsed + Cycle::TimeOffsetSec)
                / Cycle::DAY_CYCLE_SEC * 24.f, 24.f);
            if (Args.Num() > 0)
            {
                SEPSetHour(FCString::Atof(*Args[0]));
            }
            else
            {
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPTime] now %02d:%02d"),
                    FMath::FloorToInt(CurH), FMath::RoundToInt((CurH - FMath::FloorToInt(CurH)) * 60.f));
            }
        }));

    // ★11-25 19:35 星空材质切换测试：SEP.StarMat <0-5>，运行时换球材质不用重开游戏
    //   0=SEP自造 1=MM_Sky_03_Inst 2=MM_Sky_03 3=MM_Sky 4=MM_Aurora 5=C_NightSky_01
    static FAutoConsoleCommand GSepCmdStarMat(
        TEXT("SEP.StarMat"),
        TEXT("Switch star sphere material index 0-5 (test which shows stars at night)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() < 1)
            {
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEStarMat] usage: SEP.StarMat <0-5>"));
                return;
            }
            const int32 Idx = FMath::Clamp(FCString::Atoi(*Args[0]), 0, Cycle::StarMatCount - 1);
            UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr, Cycle::StarMatPaths[Idx]);
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEStarMat] idx=%d mat=%s path=%s"),
                Idx, Mat ? TEXT("OK") : TEXT("FAIL"), Cycle::StarMatPaths[Idx]);
            if (Mat)
            {
                // ★11-25 21:40 星点改独立组件后，换材质 = 遍历所有组件
                int32 Applied = 0;
                for (const TWeakObjectPtr<UStaticMeshComponent>& WC : Cycle::StarComps)
                {
                    if (WC.IsValid()) { WC->SetMaterial(0, Mat); ++Applied; }
                }
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEStarMat] applied to %d star components"), Applied);
                if (Applied == 0 && IsValid(Cycle::StarSphere))
                {
                    if (AStaticMeshActor* SMA = Cast<AStaticMeshActor>(Cycle::StarSphere))
                    {
                        SMA->GetStaticMeshComponent()->SetMaterial(0, Mat);
                    }
                }
            }
        }));

    // ★★11-28 14:18 极光彩蛋：SEP.Aurora <0|1>。只证明"原版MM_Aurora材质挂平面能亮"，
    //   不缝天气流程、不cook(材质已在原版pak)。1=spawn挂玩家上空的极光平面，0=销毁。
    static FAutoConsoleCommand GSepCmdAuroraEgg(
        TEXT("SEP.Aurora"),
        TEXT("Aurora easter egg: 1=spawn aurora plane, 0=remove"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            UWorld* W = Cycle::SessionWorld.Get();
            if (!W) { UE_LOG(LogSEPEnv, Warning, TEXT("[SEAurora] no world")); return; }
            const int32 On = Args.Num() > 0 ? FMath::Clamp(FCString::Atoi(*Args[0]), 0, 1) : 1;
            if (On == 0)
            {
                if (IsValid(Cycle::AuroraEgg)) { Cycle::AuroraEgg->Destroy(); }
                Cycle::AuroraEgg = nullptr;
                Cycle::CurWeather.Aurora = 0.f;   // ★14:29 关彩蛋恢复Aurora=0(交还天气)
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEAurora] removed"));
                return;
            }
            if (IsValid(Cycle::AuroraEgg)) { Cycle::AuroraEgg->Destroy(); Cycle::AuroraEgg = nullptr; }
            // ★11-28 14:29 真凶2：MM_Aurora材质靠MPC的Aurora参数驱动(=0全透明)。
            //   每帧tick会写CurWeather.Aurora到MPC⇒彩蛋必须设CurWeather.Aurora=1才不被覆盖。
            Cycle::CurWeather.Aurora = 1.f;
            UKismetMaterialLibrary::SetScalarParameterValue(W, Cycle::WeatherMPC,
                FName(TEXT("Aurora")), 1.f);
            UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
            // ★11-29 02:14 极光自建渐变材质(肥鱼：绿白→亮绿→青→顶端淡紫,渐变×噪声)：
            //   M_SEP_Aurora 已cook进SEP容器。双路径尝试(项目布局/Game/SEP + plugin布局/SEP)。
            UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr,
                TEXT("/Game/SEP/Materials/M_SEP_Aurora.M_SEP_Aurora"));
            if (!Mat)
            {
                Mat = LoadObject<UMaterialInterface>(nullptr,
                    TEXT("/SEP/Materials/M_SEP_Aurora.M_SEP_Aurora"));
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEAurora] plane=%s mat=%s"),
                Plane ? TEXT("OK") : TEXT("FAIL"), Mat ? TEXT("OK") : TEXT("FAIL"));
            if (!Plane || !Mat) { return; }
            FActorSpawnParameters SP;
            SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
            AStaticMeshActor* A = W->SpawnActor<AStaticMeshActor>(
                AStaticMeshActor::StaticClass(), FTransform::Identity, SP);
            if (!A) { UE_LOG(LogSEPEnv, Warning, TEXT("[SEAurora] spawn FAIL")); return; }
            UStaticMeshComponent* C = A->GetStaticMeshComponent();
            C->SetStaticMesh(Plane);
            C->SetMobility(EComponentMobility::Movable);
            // ★11-29 02:14 用材质自带渐变(绿白→亮绿→青→淡紫×噪声)，不再MID设单色覆盖。
            //   AuroraTint 参数控制整体亮度，MID只设它一个。
            UMaterialInstanceDynamic* AurMID = UMaterialInstanceDynamic::Create(Mat, A);
            if (AurMID)
            {
                AurMID->SetVectorParameterValue(FName(TEXT("AuroraTint")),
                    FLinearColor(4.f, 4.f, 4.f, 1.f));   // 亮度倍率(加色材质需够亮压过大气)
            }
            C->SetMaterial(0, AurMID ? Cast<UMaterialInterface>(AurMID) : Mat);
            C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            C->CastShadow = false;
            // ★11-28 14:26 真凶：Plane只有1m×1m,挂20km高空视角0.003°肉眼不可见。
            //   放大到2km×600m(scale 2000×600)⇒视角约5.7°×1.7°,像一条极光带。
            A->SetActorScale3D(FVector(2000.f, 600.f, 1.f));
            Cycle::AuroraEgg = A;
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEAurora] spawned MM_Aurora plane (easter egg)"));
        }));

    // ★11-25 21:40 星星亮度实时调节：SEP.StarBright <0-60>（默认 6）
    //   夜景曝光高，嫌刺眼就调小；嫌看不见就调大（自发光线性色，>1 会触发泛光）。
    // ★11-28 14:43 北斗七星+北极星彩蛋开关：SEP.BigDipper <0|1>(默认关)
    static FAutoConsoleCommand GSepCmdBigDipper(
        TEXT("SEP.BigDipper"),
        TEXT("Big Dipper + Polaris easter egg: 1=show, 0=hide (default 0)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            Cycle::bBigDipperEgg = Args.Num() > 0 ? (FCString::Atoi(*Args[0]) != 0) : true;
            Cycle::StarFadeState = -1.f;   // 强制下一帧重写缩放，立即生效
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPBD] BigDipper easter egg %s"),
                Cycle::bBigDipperEgg ? TEXT("ON") : TEXT("OFF"));
        }));

    static FAutoConsoleCommand GSepCmdStarBright(
        TEXT("SEP.StarBright"),
        TEXT("Set star emissive brightness (default 6, range 0-60)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            const float V = (Args.Num() > 0) ? FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 60.f) : 6.f;
            Cycle::StarBright = V;
            const FLinearColor StarCol(V, V, V * 1.08f, 1.f);
            int32 Touched = 0;
            if (IsValid(Cycle::StarMID))
            {
                TArray<FMaterialParameterInfo> VecInfos;
                TArray<FGuid> VecIds;
                Cycle::StarMID->GetAllVectorParameterInfo(VecInfos, VecIds);
                for (const FMaterialParameterInfo& Info : VecInfos)
                {
                    Cycle::StarMID->SetVectorParameterValue(Info.Name, StarCol);
                    ++Touched;
                }
            }
            // ★11-25 22:31 改成"只改系数 + 让渐变重算"，不再直接写组件缩放
            //   （直接在两条路各写 SetRelativeScale3D 会互相覆盖：StarBright 设完下一帧又被 fade 冲掉）。
            const float K = FMath::Clamp(V / 6.f, 0.06f, 3.f);
            Cycle::StarScaleK = K;
            Cycle::StarFadeState = -1.f;   // 强制下一帧按新系数重写
            int32 Scaled = Cycle::StarComps.Num();
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEStarBright] brightness=%.2f (matParamsHit=%d, scaledComps=%d, scaleK=%.2f)"),
                V, Touched, Scaled, K);
        }));

    // ★★11-25 22:45 动态星空的两个测试指令
    //   SEP.StarSpin <0|1>：夜内缓慢自转开关（真星空一天转一圈，每小时 15°）
    //   SEP.StarShuffle [salt]：立刻换一套星空（不用等到下一夜），salt 相同则结果相同（可复现）
    static FAutoConsoleCommand GSepCmdStarSpin(
        TEXT("SEP.StarSpin"),
        TEXT("Toggle slow star-field spin (one full turn per in-game day): SEP.StarSpin 0|1"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            Cycle::bStarSpin = (Args.Num() > 0) ? (FCString::Atoi(*Args[0]) != 0) : !Cycle::bStarSpin;
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPStarSky] spin=%d"), Cycle::bStarSpin ? 1 : 0);
        }));

    static FAutoConsoleCommand GSepCmdStarShuffle(
        TEXT("SEP.StarShuffle"),
        TEXT("Reshuffle the star field right now: SEP.StarShuffle [salt] (no arg = random)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            Cycle::StarSeedSalt = (Args.Num() > 0)
                ? static_cast<uint32>(FCString::Atoi(*Args[0]))
                : static_cast<uint32>(FPlatformTime::Cycles());
            Cycle::StarNightIdx = -999999;   // 让下一帧判定"换夜"，用新盐重排
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPStarSky] manual reshuffle salt=%08X"),
                Cycle::StarSeedSalt);
        }));

    // ★11-25 22:30 云层厚度现场对比：SEP.CloudTest <0.05-12>（0 = 交还天气自动）
    //   用途：。云是半透明介质，薄云透星是物理正常的，
    //   所以先让人现场把云压厚，看厚云到底能不能挡星 —— 再决定改云还是改星。
    static FAutoConsoleCommand GSepCmdCloudTest(
        TEXT("SEP.CloudTest"),
        TEXT("Force cloud thickness: SEP.CloudTest <0.05-12> (0 = back to weather-driven)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            const float V = (Args.Num() > 0) ? FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 12.f) : 0.f;
            Cycle::bCloudOverride = (V > 0.f);
            Cycle::CloudOverrideVal = (V > 0.f) ? V : 1.f;
            UWorld* W = nullptr;
            if (GEngine)
            {
                for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
                {
                    if (Ctx.WorldType == EWorldType::Game && Ctx.World())
                    {
                        W = Ctx.World();
                        break;
                    }
                }
            }
            if (Cycle::bCloudOverride)
            {
                SEPSetCloudIntensity(Cycle::CloudOverrideVal);
                if (W && Cycle::WeatherMPC)
                {
                    UKismetMaterialLibrary::SetScalarParameterValue(W, Cycle::WeatherMPC,
                        FName(TEXT("Cloudiness")),
                        FMath::Clamp(0.3f + (Cycle::CloudOverrideVal - 1.f) / 35.f, 0.f, 1.f));
                }
            }
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPCloudTest] override=%d intensity=%.2f (0=auto). 云越厚越应该挡住星点"),
                Cycle::bCloudOverride ? 1 : 0, Cycle::CloudOverrideVal);
        }));

    // ★11-25 21:40 月亮本体总开关：SEP.Moon 0/1（不想看到自建月亮就关掉）
    static FAutoConsoleCommand GSepCmdMoon(
        TEXT("SEP.Moon"),
        TEXT("Moon body: SEP.Moon 0=off 1=force(day OK) 2=auto"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                const int32 Mode = FCString::Atoi(*Args[0]);
                if (Mode <= 0)
                {
                    Cycle::bMoonEnabled = false;      // 彻底关闭
                    Cycle::bMoonDebugForce = false;
                }
                else if (Mode == 1)
                {
                    Cycle::bMoonEnabled = true;       // 强制：白天也挂出来（验材质用）
                    Cycle::bMoonDebugForce = true;
                }
                else
                {
                    Cycle::bMoonEnabled = true;       // 自动：夜晚/黄昏判据决定
                    Cycle::bMoonDebugForce = false;
                }
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPMoon] enabled=%d force=%d (0=off 1=force 2=auto)"),
                Cycle::bMoonEnabled ? 1 : 0, Cycle::bMoonDebugForce ? 1 : 0);
        }));

    // ★11-25 23:06 日月食调试：SEP.Eclipse 0=自然 1=强制日食 2=强制月食 3=禁止
    static FAutoConsoleCommand GSepCmdEclipse(
        TEXT("SEP.Eclipse"),
        TEXT("Eclipse debug: SEP.Eclipse 0=natural 1=force solar 2=force lunar 3=disable"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                Cycle::EclipseForce = FMath::Clamp(FCString::Atoi(*Args[0]), 0, 3);
                Cycle::EclipseLogState = -1.f;   // 允许下一帧打日志
                // ★★11-26 03:33
                //   ⇒ 这里 **一律不跳时间、不搬天体**。
                //   日食：黑盘每帧从主方向光的实时 -Forward 取太阳方向 ⇒ 太阳走到哪就咬到哪；
                //   月食：直接在当前月亮本体上做血色渐变 ⇒ 月亮在哪就在哪变红。
                //   代价：太阳已落到地平线以下时按日食看不到东西；
                //   白天月亮不在天上时按月食也看不到东西 —— 想换个时候看就自己用 SEP.Time <0-24>。
                const float CurH = FMath::Fmod(
                    8.f + (static_cast<float>(Cycle::CurrentElapsed) + Cycle::TimeOffsetSec)
                        / Cycle::DAY_CYCLE_SEC * 24.f, 24.f);
                const bool bSunUp = (CurH > 6.2f && CurH < 17.6f);
                const bool bMoonUp = !(CurH > 6.0f && CurH < 19.0f);
                const bool bBodyUp = (Cycle::EclipseForce == 1) ? bSunUp
                    : ((Cycle::EclipseForce == 2) ? bMoonUp : true);
                if (!bBodyUp)
                {
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPEclipse] NOTE: h=%.2f 时该天体不在地平线以上 —— 保持原位不搬，"
                             "想看画面请用 SEP.Time <0-24> 挪时间"), CurH);
                }
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEclipse] force=%d (0=natural 1=solar 2=lunar 3=off)"),
                Cycle::EclipseForce);
        }));

    // ★★11-26 03:20 太阳盘尺寸：SEP.SunSize <角直径度>
    //   0 = 还原引擎原值（0.5357°，小点，日食也跟着变小）；
    //   0.2~8 = 强制该角直径（日食黑盘自动等比跟随）。
    static FAutoConsoleCommand GSepCmdSunSize(
        TEXT("SEP.SunSize"),
        TEXT("Sun disk angular diameter in degrees (0=restore original, default auto=max(orig,2.0))"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                const float Deg = FCString::Atof(*Args[0]);
                if (Deg <= 0.f)
                {
                    Cycle::SunAngleForce = 0.f;
                    Cycle::SunAngleOriginal = 0.5357f;   // 自动档 = 引擎太阳原值
                }
                else
                {
                    Cycle::SunAngleForce = FMath::Clamp(Deg, 0.2f, 8.f);
                }
            }
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPSun] force=%.3f deg -> effective %.3f deg (0=original 0.5357)"),
                Cycle::SunAngleForce,
                Cycle::SunAngleForce > 0.f ? Cycle::SunAngleForce
                    : FMath::Max(Cycle::SunAngleOriginal, 2.0f));
        }));

    // ★11-28 09:32 观测纬度（度，北正）。真实天文：纬度决定昼长/正午高度/日月升落方位。
    static FAutoConsoleCommand GSepCmdLatitude(
        TEXT("SEP.Latitude"),
        TEXT("Observer latitude in degrees (north positive, -90..90). Default 40"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                Cycle::ObserverLatitude = FMath::Clamp(FCString::Atof(*Args[0]), -90.f, 90.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCelestial] latitude=%.1f obliquity=%.2f lunarIncl=%.2f"),
                Cycle::ObserverLatitude, Cycle::Obliquity, Cycle::LunarIncl);
        }));

    // ★11-28 12:49 观测经度（度，东正）。15°=1小时，进时角⇒影响太阳/月亮/星空整套天文。
    static FAutoConsoleCommand GSepCmdLongitude(
        TEXT("SEP.Longitude"),
        TEXT("Observer longitude in degrees (east positive, -180..180). Default 0. 15deg=1hour"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                Cycle::ObserverLongitude = FMath::Clamp(FCString::Atof(*Args[0]), -180.f, 180.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPCelestial] lat=%.1f lon=%.1f (local solar time = UT + lon/15)"),
                Cycle::ObserverLatitude, Cycle::ObserverLongitude);
        }));

    // ★11-26 03:31 月亮角直径（度）。0 = 自动跟随太阳（×1.06）；0.2~12 = 强制。
    //   用途：嫌月亮小/大就现场调，不用重新编译。改太阳尺寸时月亮默认自动跟随。
    static FAutoConsoleCommand GSepCmdMoonSize(
        TEXT("SEP.MoonSize"),
        TEXT("Moon disk angular diameter in degrees (0=follow sun x1.06, 0.2-12=force)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                const float Deg = FCString::Atof(*Args[0]);
                Cycle::MoonAngleForce = (Deg <= 0.f) ? 0.f : FMath::Clamp(Deg, 0.2f, 12.f);
            }
            const float Eff = (Cycle::MoonAngleForce > 0.f)
                ? Cycle::MoonAngleForce
                : FMath::Clamp(Cycle::SunAngleDeg, 0.2f, 12.f) * 1.06f;
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPMoon] force=%.3f deg -> effective %.3f deg (0=follow sun)"),
                Cycle::MoonAngleForce, Eff);
        }));

    // ★★11-30 06:20 `SEP.MoonRealistic 0/1`：月亮轨迹口径的总开关。
    //   0（默认）= 月亮挂在太阳对面：日落月出、整夜可见、日出西沉；
    //   1          = 真实天象（时角跟黄经差走）：新月前后几天整夜没有月亮。
    static FAutoConsoleCommand GSepCmdMoonRealistic(
        TEXT("SEP.MoonRealistic"),
        TEXT("1 = realistic moon track (default, no moon around new moon); 0 = moon pinned opposite the sun (up all night)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                GSEPMoonRealistic = (FCString::Atoi(*Args[0]) != 0);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPMoon] realistic = %d (1=real track, 0=pinned opposite sun)"),
                GSEPMoonRealistic ? 1 : 0);
        }));

    // ★11-26 04:10 月面地照底光现场调节（材质 Ambient 参数，纯白常数不乘 albedo）。
    //   0 = 纯 albedo*lit*Bright；0.05~0.1 = 暗面带点地照微光。
    static FAutoConsoleCommand GSepCmdMoonAmb(
        TEXT("SEP.MoonAmb"),
        TEXT("Moon ambient earthshine scalar (0=pure albedo lighting, 0.05-0.1=faint earthshine)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                Cycle::MoonAmbient = FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 1.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPMoon] ambient=%.3f"), Cycle::MoonAmbient);
        }));

    // ★11-30 13:03 水下后处理现场调参。
    //   三个旋钮：增益 / Bloom / 水下额外雾权重。默认全对齐原版（1 1 0）。
    //   用法：潜水站定 → `SEP.Water 1.2 1.0 0` → 下一帧立刻重挂；
    //   雾权重单独切：`SEP.WaterFog 0.3`（0=清水+PP青绿，1=旧行为满雾）。
    static FAutoConsoleCommand GSepCmdWaterTune(
        TEXT("SEP.Water"),
        TEXT("Underwater PP tuning: SEP.Water <colorGain 1..2.5> <bloomScale 0..1> <fog 0..1>; no args = print current"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() >= 1)
            {
                GSEPUnderwaterColorGain = FMath::Clamp(FCString::Atof(*Args[0]), 1.f, 2.5f);
            }
            if (Args.Num() >= 2)
            {
                GSEPUnderwaterBloomScale = FMath::Clamp(FCString::Atof(*Args[1]), 0.f, 1.f);
            }
            if (Args.Num() >= 3)
            {
                Cycle::UnderwaterFogAmount = FMath::Clamp(FCString::Atof(*Args[2]), 0.f, 1.f);
            }
            GSEPWaterPPTuningDirty = true;
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPWaterPP] tune queued: gain=%.2f bloom=%.2f fog=%.2f (re-applies next frame underwater)"),
                GSEPUnderwaterColorGain, GSEPUnderwaterBloomScale, Cycle::UnderwaterFogAmount);
        }));

    // 雾权重单独一个命令（只改雾、不动后处理，方便二分定位）。
    static FAutoConsoleCommand GSepCmdWaterFog(
        TEXT("SEP.WaterFog"),
        TEXT("Underwater extra fog weight: 0 = clear water + PP tint (vanilla-like), 1 = old full fog"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() >= 1)
            {
                Cycle::UnderwaterFogAmount = FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 1.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWaterPP] underwater fog amount=%.2f"), Cycle::UnderwaterFogAmount);
        }));

    // ★11-30 14:05 黄昏渐变时长：。
    //   参数是**游戏小时**，内部按本纬度太阳沉没速率换算成高度角窗口（15·cosφ 度/游戏小时）。
    //   直射光、雾色、星空、黄昏补光共用这条曲线，改一处全跟着变。
    static FAutoConsoleCommand GSepCmdDusk(
        TEXT("SEP.Dusk"),
        TEXT("Dusk/dawn transition length in GAME HOURS (default 1.74h). SEP.Dusk 2 = two hours, SEP.Dusk alone = print current"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            const float RatePerHour = 15.f * FMath::Cos(FMath::DegreesToRadians(
                FMath::Clamp(Cycle::ObserverLatitude, -89.f, 89.f)));
            if (Args.Num() >= 1)
            {
                const float WantHours = FMath::Clamp(FCString::Atof(*Args[0]), 0.2f, 6.f);
                Cycle::NightRampDeg = FMath::Clamp(WantHours * RatePerHour, 2.f, 60.f);
            }
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPDusk] window=%.2f deg => %.2f game hours (%.0f s real; rate %.2f deg/h, lat %.1f). SEP.Dusk <hours> to change"),
                Cycle::NightRampDeg, Cycle::NightRampDeg / FMath::Max(0.01f, RatePerHour),
                Cycle::NightRampDeg / FMath::Max(0.01f, RatePerHour) / 24.f * Cycle::DAY_CYCLE_SEC,
                RatePerHour, Cycle::ObserverLatitude);
        }));

    // ★11-26 04:40 月面直出诊断：1 = 绕过相位链直接 albedo×1.5（满月亮盘、必带环形山）；
    //   0 = 正常相位。用来分辨"黑盘是贴图没采到"还是"lit 链算出 0"。
    static FAutoConsoleCommand GSepCmdMoonRaw(
        TEXT("SEP.MoonRaw"),
        TEXT("Moon raw albedo bypass (1=full lit albedo, 0=normal phase lighting)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                Cycle::MoonRaw = (FCString::Atof(*Args[0]) > 0.5f) ? 1.f : 0.f;
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPMoon] raw=%.0f"), Cycle::MoonRaw);
        }));

    // ★★11-26 05:15 流星雨控制
    //   SEP.Meteor 0 = 自动（每天 0.015% 概率一场）；1 = 立刻来一场（18 秒）；2 = 全部关闭。
    //   SEP.MeteorRate <n> = 每秒颗数（0.2~20，默认 3）。
    //   SEP.MeteorFlip <0/1> = 拖尾头尾方向校正。
    static FAutoConsoleCommand GSepCmdMeteor(
        TEXT("SEP.Meteor"),
        TEXT("Meteor shower: 0=auto (0.015% per day) 1=trigger now (18s) 2=off"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                const int32 MMode = FMath::Clamp(FCString::Atoi(*Args[0]), 0, 2);
                Cycle::MeteorMode = MMode;
                if (MMode == 1)
                {
                    // ★白天/黄昏敲命令时流星雨条件不满足（StarVis<=0.55），会"看起来没反应"。
                    //   直接把时间推到 22:00（只偏移太阳位置，不动天气/季节/月相节奏）。
                    const float CurH = FMath::Fmod(8.f + (static_cast<float>(Cycle::CurrentElapsed)
                        + Cycle::TimeOffsetSec) / Cycle::DAY_CYCLE_SEC * 24.f, 24.f);
                    if (CurH < 20.5f || CurH > 23.5f)
                    {
                        SEPSetHour(22.f);
                    }
                }
            }
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPMeteor] mode=%d (0=auto 1=trigger 2=off) active=%d tonight=%d pool=%d"),
                Cycle::MeteorMode, Cycle::bRainActive ? 1 : 0,
                Cycle::bMeteorRainTonight ? 1 : 0, Cycle::MeteorComps.Num());
        }));

    static FAutoConsoleCommand GSepCmdMeteorRate(
        TEXT("SEP.MeteorRate"),
        TEXT("Meteor shower rate (meteors per second, 0.2-20, default 3)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                Cycle::RainRate = FMath::Clamp(FCString::Atof(*Args[0]), 0.2f, 20.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPMeteor] rate=%.2f /s"), Cycle::RainRate);
        }));

    static FAutoConsoleCommand GSepCmdMeteorFlip(
        TEXT("SEP.MeteorFlip"),
        TEXT("Meteor streak head/tail flip (0=normal, 1=flipped)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                Cycle::MeteorFlip = (FCString::Atof(*Args[0]) > 0.5f) ? 1.f : 0.f;
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPMeteor] flip=%.0f"), Cycle::MeteorFlip);
        }));

    // ★11-26 05:30 SEP.MeteorSize <n>：拖尾尺寸倍率（长度与粗细同比缩放，0.2~6，默认 1）。
    //   默认 1.0 = 长 4° / 粗 0.12°（4° 约 8 个满月直径）。嫌小敲 2，嫌大敲 0.6。
    static FAutoConsoleCommand GSepCmdMeteorSize(
        TEXT("SEP.MeteorSize"),
        TEXT("Meteor streak size multiplier (0.2-6, default 1 = 4deg long)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                Cycle::MeteorSize = FMath::Clamp(FCString::Atof(*Args[0]), 0.2f, 6.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPMeteor] size=%.2f (len=%.0fuu wide=%.0fuu)"),
                Cycle::MeteorSize, 3400000.f * Cycle::MeteorSize, 105000.f * Cycle::MeteorSize);
        }));

    // ★★11-26 06:06 `SEP.Weather <0..16>`：强制某种天气（-1 交还自动）。
    //   现场验天气粒子用：4 小雨 / 6 大雨 / 8 雷暴（带闪电）/ 10 中雪 / 11 暴风雪 / 13 雾 / 16 雾霾。
    static FAutoConsoleCommand GSepCmdWeatherForce(
        TEXT("SEP.Weather"),
        TEXT("Force weather preset 0-16 (-1 = auto). 4=LightRain 6=HeavyRain 8=Thunderstorm 10=Snowfall 13=Fog 16=Haze"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                Cycle::WeatherForce = FMath::Clamp(FCString::Atoi(*Args[0]), -1, Cycle::WEATHER_COUNT - 1);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWx] force=%d (%s) cur rain=%.2f snow=%.2f bolt=%.2f"),
                Cycle::WeatherForce,
                Cycle::WeatherForce < 0 ? TEXT("auto")
                    : Cycle::WeatherPresets[Cycle::WeatherForce].Name,
                Cycle::TgtWeather.Rain, Cycle::TgtWeather.Snow, Cycle::TgtWeather.Lightning);
        }));

    // ★★11-26 06:12 天气粒子现场调节（改完不用重编译）：
    //   `SEP.WxDensity <0.1~3>` 雨/雪数量倍率（默认 1；嫌太密 0.5，嫌太稀 2）
    //   `SEP.WxLen <0.3~3>`     雨丝长度倍率（默认 1；黏在镜头前的长条太抢戏就 0.6）
    static FAutoConsoleCommand GSepCmdWxDensity(
        TEXT("SEP.WxDensity"),
        TEXT("Weather particle density multiplier 0.1-3 (default 1)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                WxDensity = FMath::Clamp(FCString::Atof(*Args[0]), 0.1f, 3.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxP] density=%.2f (rainMax=%d snowMax=%d)"),
                WxDensity,
                FMath::RoundToInt(WxRainMax * WxDensity),
                FMath::RoundToInt(WxSnowMax * WxDensity));
        }));

    // ★11-26 23:42 粒子半径分布偏置旋钮：越小越均匀铺开，越大越挤中心
    static FAutoConsoleCommand GSepCmdWxBias(
        TEXT("SEP.WxBias"),
        TEXT("Particle radial bias 0.5-3 (default 1.2; lower=more even, higher=denser center)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                WxRadBias = FMath::Clamp(FCString::Atof(*Args[0]), 0.5f, 3.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxP] radialBias=%.2f"), WxRadBias);
        }));

    // ★11-26 23:38 雪斑覆盖半径现场旋钮（改完触发雪线重建）
    static FAutoConsoleCommand GSepCmdWxCoverRad(
        TEXT("SEP.WxCoverRad"),
        TEXT("Snow cover radius in meters 10-600 (default 600); rebuilds snow line on change"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                const float NewRadM = FMath::Clamp(FCString::Atof(*Args[0]), 10.f, 600.f);
                WxCoverRad = NewRadM * 100.f;
                bSnowLineDirty = true;
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPSnowLine] coverRad=%.0fm (snowLineZ=%.0f)"),
                   WxCoverRad * 0.01f, GSnowLineZ);
        }));

    static FAutoConsoleCommand GSepCmdWxLen(
        TEXT("SEP.WxLen"),
        TEXT("Rain streak length multiplier 0.3-3 (default 1)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                WxLenMul = FMath::Clamp(FCString::Atof(*Args[0]), 0.3f, 3.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxP] rainLen=%.0fcm"),
                WxRainLen * WxLenMul);
        }));

    // ★11-26 07:2x `SEP.WxSpeed <10~110>` 暴雨档雨速（m/s），默认 48；小雨会自动降到 0.55x。
    static FAutoConsoleCommand GSepCmdWxSpeed(
        TEXT("SEP.WxSpeed"),
        TEXT("Rain fall speed at full storm in m/s (10-110, default 48)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                WxRainSpeed = FMath::Clamp(FCString::Atof(*Args[0]) * 100.f, 1000.f, 11000.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxP] rainSpeed=%.1f m/s"), WxRainSpeed * 0.01f);
        }));

    // ★11-26 07:55 雪的现场旋钮：尺寸/亮度分开调，进游戏微调到满意。
    //   `SEP.WxSnow <0.3~3>`      雪花尺寸倍率（默认 1）
    //   `SEP.WxSnowGlow <0.2~3>`  雪花亮度倍率（默认 1；雪天亮背景上还看不见就加到 2）
    static FAutoConsoleCommand GSepCmdWxSnowSize(
        TEXT("SEP.WxSnow"),
        TEXT("Snowflake size multiplier 0.3-3 (default 1)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                WxSnowSizeMul = FMath::Clamp(FCString::Atof(*Args[0]), 0.3f, 3.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxP] snowSize=%.2fx"), WxSnowSizeMul);
        }));

    static FAutoConsoleCommand GSepCmdWxSnowGlow(
        TEXT("SEP.WxSnowGlow"),
        TEXT("Snowflake brightness multiplier 0.2-3 (default 1)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            if (Args.Num() > 0)
            {
                WxSnowGlowMul = FMath::Clamp(FCString::Atof(*Args[0]), 0.2f, 3.f);
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWxP] snowGlow=%.2fx"), WxSnowGlowMul);
        }));

    // ★11-26 04:55 `SEP.CycleReset`：把当前存档的时钟打回「春天 08:00」。
    //   需求：选完图以后首次载入的存档，默认就是春天 + 8:00AM。
    //   机制本来是"没有状态文件 ⇒ 春8点"（见 SEPLoadCycleState），
    //   但测试存档的状态文件里已经累计了几十个游戏日，载入就是夏/秋 + 白天。
    //   这条指令删掉本存档的状态文件并从春8点重新写盘，等价于"重新第一次载入"。
    // ★11-29 03:38 水下测试传送：SEP.TP <z> 把玩家传到指定世界Z(默认95000=海面下5m)。
    //   旧存档出生z=150(1km偏移前)不在水体里，用这条传送到海面下验证浮力/游泳/FOV。
    static FAutoConsoleCommand GSepCmdTP(
        TEXT("SEP.TP"),
        TEXT("Teleport player to world Z (default 95000 = 5m below sea surface)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            UWorld* W = Cycle::SessionWorld.Get();
            APawn* P = W ? UGameplayStatics::GetPlayerPawn(W, 0) : nullptr;
            if (!W || !P) { UE_LOG(LogSEPEnv, Warning, TEXT("[SEPTP] no world/pawn")); return; }
            const float Z = Args.Num() > 0 ? FCString::Atof(*Args[0]) : 95000.f;
            const FVector Old = P->GetActorLocation();
            const FVector NewLoc(Old.X, Old.Y, Z);
            const bool bOK = P->TeleportTo(NewLoc, P->GetActorRotation(), false, true);
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPTP] %s z=%.0f -> %.0f (%s)"),
                bOK ? TEXT("OK") : TEXT("FAIL"), Old.Z, Z, *NewLoc.ToString());
        }));

    static FAutoConsoleCommand GSepCmdCycleReset(
        TEXT("SEP.CycleReset"),
        TEXT("Reset current save's clock to spring 08:00 (deletes its cycle state file)"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            Cycle::SavedElapsed = 0.0;
            Cycle::TimeAccum = 0.0;
            Cycle::TimeOffsetSec = 0.f;
            Cycle::LastSeason = -1;   // 下一帧强制按春季重算天气/雾/星空
            Cycle::WeatherSegmentStart = -1.f;   // ★12:36 天气段重置(换图后重新roll)
            Cycle::WeatherSegmentIdx = 0;
            if (UWorld* W = Cycle::SessionWorld.Get())
            {
                const FString P = Cycle::StateFilePath(W);
                IFileManager::Get().Delete(*P, false, true, true);
                Cycle::SessionStart = (double)W->GetTimeSeconds();
                SEPSaveCycleState(W, 0.0);
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPCycle] reset -> spring 08:00 (deleted %s)"), *P);
            }
            else
            {
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPCycle] reset -> spring 08:00 (no world yet, in-memory only)"));
            }
        }));

}

// ★草叶禁燃：全局禁止 Desc_Leaves 直接当燃料，强制走 草→构造站→生物质→燃烧。
//   做法：反射改燃料生成器 CDO 的燃料类数组，移除 Desc_Leaves。
//   纯反射（FindFProperty + FScriptArrayHelper），不碰成员偏移/虚表 —— 旧 SDK 跑 520140 的 ABI 铁律。
//   幂等：一张图跑一次即可；改 CDO 影响之后新建的所有发电机。
static void SEPBanLeavesAsFuel(UWorld* World)
{
    // CDO 只改一次（全局，改完对所有图生效）
    static bool bDone = false;
    const bool bFirst = !bDone;
    bDone = true;

    // 只认 Desc_Leaves 这个类（按路径匹配，避免硬编码类指针在 cook 里失效）
    auto IsLeavesPath = [](const FString& Path)
    {
        return Path.Contains(TEXT("Desc_Leaves"))
            || Path.Contains(TEXT("/GenericBiomass/Desc_Leaves"));
    };

    // 燃料生成器类：C++ 基类 + 已知 BP 子类（GetDerivedClasses 只返回已加载的，故显式 LoadObject）
    if (bFirst)
    {
    TArray<UClass*> Classes;
    if (UClass* Base = AFGBuildableGeneratorFuel::StaticClass())
    {
        Classes.Add(Base);
        TArray<UClass*> Derived;
        GetDerivedClasses(Base, Derived, true);
        for (UClass* C : Derived) { if (C) { Classes.AddUnique(C); } }
    }
    static const TCHAR* const BpPaths[] = {
        TEXT("/Game/FactoryGame/Buildable/Factory/GeneratorBiomass/Build_GeneratorBiomass.Build_GeneratorBiomass_C"),
        TEXT("/Game/FactoryGame/Buildable/Factory/GeneratorBiomass/Build_GeneratorBiomass_Automated.Build_GeneratorBiomass_Automated_C"),
        TEXT("/Game/FactoryGame/Buildable/Factory/GeneratorBiomass/Build_GeneratorIntegratedBiomass.Build_GeneratorIntegratedBiomass_C"),
    };
    for (const TCHAR* Path : BpPaths)
    {
        if (UClass* C = LoadObject<UClass>(nullptr, Path)) { Classes.AddUnique(C); }
    }

    // 要清的三个属性（soft class / class / 存档兼容的 deprecated 数组）
    // ★12-01 10:2x 实测草叶仍能烧 ⇒ 补上 mFuelClassesInInventory。
    //   SDK: GetAvailableFuelClasses/CalculateUnlockedFuelTypes/FilterFuelClasses 才是运行时判定，
    //   mFuelClassesInInventory 是 Replicated 的"背包里能用的燃料类"，漏清它就会出现 CDO 清了仍可烧。
    static const TCHAR* const PropNames[] = {
        TEXT("mDefaultFuelClasses"),
        TEXT("mAvailableFuelClasses"),
        TEXT("mFuelClassesInInventory"),
        TEXT("mFuelClasses_DEPRECATED"),
    };

    int32 Removed = 0, Touched = 0;
    for (UClass* C : Classes)
    {
        if (!C || !C->IsChildOf(AFGBuildableGeneratorFuel::StaticClass())) { continue; }
        UObject* CDO = C->GetDefaultObject();
        if (!CDO) { continue; }
        bool bTouchedClass = false;
        for (const TCHAR* PropName : PropNames)
        {
            FArrayProperty* Arr = FindFProperty<FArrayProperty>(C, PropName);
            if (!Arr) { continue; }
            void* Ptr = Arr->ContainerPtrToValuePtr<void>(CDO);
            FScriptArrayHelper Helper(Arr, Ptr);
            // 从后往前删，避免索引错位
            for (int32 i = Helper.Num() - 1; i >= 0; --i)
            {
                void* Elem = Helper.GetRawPtr(i);
                FString Path;
                if (FSoftObjectProperty* Soft = CastField<FSoftObjectProperty>(Arr->Inner))
                {
                    Path = Soft->GetPropertyValue_InContainer(Elem).ToString();
                }
                else if (FClassProperty* Cls = CastField<FClassProperty>(Arr->Inner))
                {
                    const UObject* O = Cls->GetObjectPropertyValue_InContainer(Elem);
                    Path = O ? O->GetPathName() : FString();
                }
                else if (FObjectProperty* Obj = CastField<FObjectProperty>(Arr->Inner))
                {
                    const UObject* O = Obj->GetObjectPropertyValue_InContainer(Elem);
                    Path = O ? O->GetPathName() : FString();
                }
                if (IsLeavesPath(Path))
                {
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPLeavesFuelBan] CDO remove: class=%s prop=%s idx=%d path=%s"),
                        *C->GetName(), PropName, i, *Path);
                    Helper.RemoveValues(i, 1);
                    ++Removed;
                    bTouchedClass = true;
                }
            }
        }
        if (bTouchedClass) { ++Touched; }
    }

    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPLeavesFuelBan] CDO classes=%d touched=%d removed=%d (Desc_Leaves removed from fuel generator CDOs)"),
        Classes.Num(), Touched, Removed);
    } // if (bFirst)

    (void)World;   // 实例清理由 SEPBanLeavesInWorldInstances() 负责（进图一次 + Update 低频兜底）
}

// ★清掉本世界所有燃料生成器实例上的草叶燃料类。
//   mAvailableFuelClasses/mFuelClassesInInventory 是 Replicated 快照、mDefaultFuelClasses 是 CDO 拷贝，
//   三者都要清。进图调一次 + Update 每 1s 兜底 —— 覆盖读档晚 spawn / 新建 / 存档恢复的实例。
//   纯反射，不碰成员偏移（ABI 铁律）。
static void SEPBanLeavesInWorldInstances(UWorld* World)
{
    if (!World) { return; }
    auto IsLeavesPath = [](const FString& Path)
    {
        return Path.Contains(TEXT("Desc_Leaves"))
            || Path.Contains(TEXT("/GenericBiomass/Desc_Leaves"));
    };
    TArray<AActor*> Gens;
    UGameplayStatics::GetAllActorsOfClass(World, AFGBuildableGeneratorFuel::StaticClass(), Gens);
    static const TCHAR* const InstProps[] = {
        TEXT("mAvailableFuelClasses"),
        TEXT("mFuelClassesInInventory"),
        TEXT("mDefaultFuelClasses"),
    };
    int32 InstTouched = 0, InstRemoved = 0;
    for (AActor* A : Gens)
    {
        AFGBuildableGeneratorFuel* Gen = Cast<AFGBuildableGeneratorFuel>(A);
        if (!Gen || !IsValid(Gen)) { continue; }
        bool bTouchedInst = false;
        for (const TCHAR* PropName : InstProps)
        {
            FArrayProperty* Arr = FindFProperty<FArrayProperty>(Gen->GetClass(), PropName);
            if (!Arr) { continue; }
            void* Ptr = Arr->ContainerPtrToValuePtr<void>(Gen);
            FScriptArrayHelper Helper(Arr, Ptr);
            for (int32 i = Helper.Num() - 1; i >= 0; --i)
            {
                void* Elem = Helper.GetRawPtr(i);
                FString Path;
                if (FSoftObjectProperty* Soft = CastField<FSoftObjectProperty>(Arr->Inner))
                {
                    Path = Soft->GetPropertyValue_InContainer(Elem).ToString();
                }
                else if (FClassProperty* Cls = CastField<FClassProperty>(Arr->Inner))
                {
                    const UObject* O = Cls->GetObjectPropertyValue_InContainer(Elem);
                    Path = O ? O->GetPathName() : FString();
                }
                else if (FObjectProperty* Obj = CastField<FObjectProperty>(Arr->Inner))
                {
                    const UObject* O = Obj->GetObjectPropertyValue_InContainer(Elem);
                    Path = O ? O->GetPathName() : FString();
                }
                if (IsLeavesPath(Path))
                {
                    Helper.RemoveValues(i, 1);
                    ++InstRemoved;
                    bTouchedInst = true;
                }
            }
        }
        if (bTouchedInst) { ++InstTouched; }
    }
    // 只在真的清到东西时打日志，避免每 1s 刷屏
    if (InstRemoved > 0)
    {
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPLeavesFuelBan] world instances=%d touched=%d removed=%d (existing generators)"),
            Gens.Num(), InstTouched, InstRemoved);
    }
}

void USEPEnvironmentSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
    // 草叶禁燃：CDO 全局改一次 + 本世界已建好的发电机实例逐个清。
    SEPBanLeavesAsFuel(&InWorld);
    SEPBanLeavesInWorldInstances(&InWorld);
    Super::OnWorldBeginPlay(InWorld);

    // Only the SEP sea map carries an actor tagged "SEPEnvSun" (stamped in
    // gen_sea_map.py). All level actors are spawned by BeginPlay, so this lookup
    // is reliable here (unlike Initialize, which can run before actor load).
    TArray<AActor*> Found;
    UGameplayStatics::GetAllActorsWithTag(&InWorld, FName("SEPEnvSun"), Found);

    // Belt-and-suspenders activation: if the tag was lost during cook, also
    // recognise the map by its asset path/name. Getting this wrong means the
    // whole fix silently no-ops (which is exactly what happened across three
    // earlier attempts) -- hence the explicit diagnosis below.
    const FString MapName = InWorld.GetMapName();
    const bool bNameLooksSep =
        MapName.Contains(TEXT("SeaLevel")) ||
        InWorld.GetName().Contains(TEXT("SeaLevel")) ||
        MapName.Contains(TEXT("/SEP/"));

    int32 NSun = 0, NSky = 0;
    {
        TArray<AActor*> Suns, Skies;
        UGameplayStatics::GetAllActorsOfClass(&InWorld, ADirectionalLight::StaticClass(), Suns);
        UGameplayStatics::GetAllActorsOfClass(&InWorld, ASkyLight::StaticClass(), Skies);
        NSun = Suns.Num(); NSky = Skies.Num();
    }

    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPEnv] begin map='%s' taggedSun=%d nameLooksSep=%d suns=%d skylights=%d"),
        *MapName, Found.Num(), bNameLooksSep ? 1 : 0, NSun, NSky);

    if (Found.Num() == 0 && !bNameLooksSep)
    {
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEnv] dormant: not the SEP map"));
        // ★2026-11-24 诊断：主菜单/原版图里有正常渲染的云，dump 它的一手参数供对比
        // （只 dump 名字含 Menu 或 Persistent 的图，避免每张图刷屏）
        if (MapName.Contains(TEXT("Menu")) || MapName.Contains(TEXT("Persistent")))
        {
            SEPProbeVanillaCloud(&InWorld);
        }
        return; // not the SEP map -- stay dormant in every other world
    }

    bIsSEPMap = true;

    // 平台外沿的只挡载具空气墙（ 定）。
    CreateVehicleAirWalls(InWorld);

    // ★★11-27 07:20 虚空模式：运行时海床固体 + 真实水体全关（平台周围虚空，从虚空开始做海床）
    // 海床能穿过去（序列化丢碰撞）——运行时补实体海底。
    // CreateSeabedSolid(InWorld);
    // 真实水体（ 定：整片海洋要真水，能游泳、走原版游泳姿势）。
    // CreateWaterVolume(InWorld);

    // ★2026-11-24 天气粒子（现实规律）：雨丝/雪花/闪电，跟随玩家按天气显隐
    SEPInitWeatherFX(&InWorld, true);   // ★换图强制重建：清掉旧 Pawn 上的粒子组件引用
    SEPInitVanillaRain(&InWorld, true); // ★原版雨 Actor 换图重建（不 root，靠这里重建）
    SEPInitWeatherParticles(&InWorld, true); // ★11-26 06:05 自建天气粒子（雨/雪/闪电）换图重建

    // 原版 AFGWaterVolume —— 抽水站能放的前置条件（ 报抽水站放不了）。
    if (bCreateVanillaWaterVolume)
    {
        CreateVanillaWaterVolume(InWorld);

        // 全息图生成监听：抽水站全息图出现时**即时**放行水面盒的
        // BuildGun 通道，不等 0.1 s 轮询；全息图销毁由 Update() 轮询兜底收回。
        InWorld.AddOnActorSpawnedHandler(
            FOnActorSpawned::FDelegate::CreateUObject(
                this, &USEPEnvironmentSubsystem::OnActorSpawnedForWaterBox));
    }

    // 光照整体回归原版单位体系（本轮核心修复）。
    //
    // 【的症状】
    // (1) 我利用 Smart 建造时，左下角的 Smart 相机视角是白茫茫一片
    // (2) 原版中建筑放置时有个白色的立方体白线（可以对齐的碰撞箱），我们地图看不出来
    //
    // 【一手证据】（probe_sun_curves.py -> probe_sun.log，本工程 + 本引擎）
    // r.DefaultFeature.AutoExposure = 0 <- 原版不启用自动曝光
    // r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange = 0
    // r.LightUnits = 0 <- 原版用无单位光照
    // r.CustomDepth = 3 <- stencil 已可用（描边后处理能用）
    // Config/DefaultEngine.ini:409 r.DefaultFeature.AutoExposure=False
    //
    // 【之前错在哪】
    // 地图里太阳被设成 100000（那是 lux 物理光照的量级），可本工程是 r.LightUnits=0
    // 的无单位体系 —— 无单位下 100000 相当于比原版亮了几万倍。
    // 为了让这盏灯不爆白，我们又强行打开 AutoExposure + 把 histogram 的
    // min/max 拉到 0.001 / 100 这种极端值去硬压。
    // 后果：
    // · 主视口是靠眼睛适应硬掰回来的，画面永远在追一个过亮的场景；
    // · Smart! 的预览用的是 SceneCapture，不走同一个眼睛适应 -> 直接全白；
    // · 白色线框（全息/净空盒描边）在纯白背景上 100% 消失，什么都看不见。
    // ⇒ 过曝和看不见白线是同一个根因。
    //
    // 【现在的做法 = 原版怎么做就怎么搬】
    // 不再碰 AutoExposure（工程默认就是关的，原版固定曝光）；
    // 把太阳/天光强度改回无单位量级，让固定曝光下的亮度就等于原版白天。
    // 地图（gen_sea_map.py）里也同步成同一组数值，运行时这里只是双保险。
    ApplyVanillaLighting(InWorld);

    // 原版的建造全息 / 拆除 / 净空盒描边，是靠 PPV 上挂的后处理材质画的
    // （UFGOutlineComponent + r.CustomDepth=3 的 stencil；见 FGOutlineComponent.h）。
    // 我们的空 Level 没有原版关卡那个 PPV，所以把这层补上。
    AttachOutlinePostProcess(InWorld);

    // Satisfactory ships r.SkyAtmosphere=0 via its DeviceProfiles SystemSettings,
    // which overrides project settings AND the Atmosphere show-flag. Flip it on.
    if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(
            TEXT("r.SkyAtmosphere")))
    {
        bSkyAtmosphereWasEnabled = (CVar->GetInt() != 0);
        CVar->Set(1, ECVF_SetByCode);
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEnv] r.SkyAtmosphere was=%d -> 1"),
            bSkyAtmosphereWasEnabled ? 1 : 0);
    }
    // ★11-28 11:52 回退 r.AllowGlobalClipPlane=1：实测开它导致主视图全黑
    //   (裁剪面把主视图一起裁了)，sun/sky都有光但画面全黑。平面反射容器+材质保留，
    //   反射本身不强依赖此cvar(它只管SceneCapture的bEnableClipPlane)。

    if (UGameViewportClient* Viewport = InWorld.GetGameViewport())
    {
        bSkyLightingWasEnabled = Viewport->EngineShowFlags.SkyLighting;
        Viewport->EngineShowFlags.SetAtmosphere(true);
        Viewport->EngineShowFlags.SetSkyLighting(true);
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEnv] show flags: atmos=1 skylighting=1 (was %d)"),
            bSkyLightingWasEnabled ? 1 : 0);
    }

    // 太阳 / 天光的具体处理已经移进 ApplyVanillaLighting()（见上面调用点）。

    // ★2026-11-23：运行时视觉升级——原版体积云 + 原版水面材质（波纹/反射）。
    // 放在 SEP 地图判定之后，只在本图执行；失败只打日志、保持原样。
    SEPApplyVanillaVisuals(&InWorld);

    // 0.1 s 而不是 0.3 s：水下浮力要每帧级别地接管竖直速度，0.3 s 一次会让
    // 悬停变成上下抖 40 cm；0.1 s 抖动只有几厘米，另外光照 cvar 的设置也更稳。
    InWorld.GetTimerManager().SetTimer(
        UpdateTimer, this, &USEPEnvironmentSubsystem::Update, 0.1f, true);
    Update();
}

void USEPEnvironmentSubsystem::Deinitialize()
{
    // ★11-25 19:40 退出补写累计秒数（按存档标识，下次进档续接退出时刻）
    UWorld* World = GetWorld();
    if (bIsSEPMap && World && Cycle::CurrentElapsed > 0.0)
    {
        SEPSaveCycleState(World, Cycle::CurrentElapsed);
    }
    if (World)
    {
        World->GetTimerManager().ClearTimer(UpdateTimer);
    }
    // ★11-26 06:30 天气粒子的每帧 ticker 一并撤掉（换图/退出后由下一次 BeginPlay 重挂）
    SEPStopWeatherTick();
    // ★★11-26 11:3x 换图崩溃根治：这里清空粒子池，别把上一张图的裸指针留到下一张图的 BeginPlay
    SEPResetWeatherParticles(World);
    // 还原离开 SEP 世界时被我们改过的 cvar，保证原版地图 / 其它 mod 不受影响。
    // ：AutoExposure / ExtendDefaultLuminanceRange 这两个已经**不再修改**
    // （改为照抄原版的固定曝光），所以这里也不再需要还原它们。
    if (bIsSEPMap)
    {
        if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(
                TEXT("r.SkyAtmosphere")))
        {
            CVar->Set(bSkyAtmosphereWasEnabled ? 1 : 0, ECVF_SetByCode);
        }
        if (UGameViewportClient* Viewport = (World ? World->GetGameViewport() : nullptr))
        {
            Viewport->EngineShowFlags.SetSkyLighting(bSkyLightingWasEnabled);
        }
    }
    Super::Deinitialize();
}

// --------------------------------------------------------------------------- //
// 海面近处"发黑"
// --------------------------------------------------------------------------- //
namespace
{
    // 探测定案（probe_ocean_deep）：MI_SEP_Ocean 把这两个 vector 参数覆盖成了接近纯黑，
    // 而原版 OceanWater 的默认值是深蓝：
    //   Ocean Water Color          MI (0, 0.0163, 0.020)  ← 原版 (0.0324, 0.0452, 0.240)
    //   Ocean Water Fresnel Color  MI (0, 0.0053, 0.011)  ← 原版 (0.1975, 0.2096, 0.395)
    // 水面近处（俯视）菲涅尔反射弱，颜色几乎全由 Water Color 决定 ⇒ 整片近海发黑；
    // 远处掠射角反射天空才亮 —— 就是"平台下方一片黑"的成因。
    // 这里运行时用 MID 改回原版深蓝、再按"别太黑"提亮一档，不动 MI 资产（保持与 1.0.0 字节一致）。
    // ★11-29 14:12
    //   斜纹的方向性来自**几何位移**：WaterPlane 是 4 顶点大平面，Tesselation(2) 把它细分后
    //   Displacement(100uu) 一抬，起伏只能沿三角形对角线方向拉伸 ⇒ 整片海是一道道斜纹。
    //   法线波幅(Large 0.8)又把这些斜纹描成硬边。
    //   改成：主面不细分、不位移，只留法线细节（0.30 / 0.035）；颜色去掉红/绿成分
    //   ，只留蓝 ⇒ 近处是纯蓝、远处掠射自然发亮。
    // ★11-29 14:34
    //   定调 = 墨蓝（ink blue）：暗、蓝为主、不要宝蓝也不要灰。
    //   display 换算过来约 RGB(28,48,77) —— 比上一版 (39,63,100) 再暗一档，
    //   蓝/绿仍然 2.5:1，红留一点点避免死板。
    // ★★11-30 21:1x 。
    //   定量看旧值：water(0.010,0.028,0.070) ⇒ B/R = 7.0、B/G = 2.5，sRGB 约 RGB(53,84,140)
    //   —— 这是宝蓝，不是海。fresnel(0.040,0.080,0.165) 同样 B/G=2.06。
    //   原版 OceanWater 的水色是 (0, 0.0163, 0.020)（B/G=1.23，墨青），我一直往蓝里调是错的。
    //   新口径 = **墨青绿、蓝分量不许压过绿**：
    //     water   B/G = 0.92 (蓝略低于绿)  ⇒ 近处墨青，sRGB 约 RGB(48,76,72)
    //     fresnel B/G = 0.87                ⇒ 远处掠射是青灰天光色，不再整片发蓝
    //   现场想再改：`SEP.OceanTint <r> <g> <b>` / `SEP.OceanFresnel <r> <g> <b>`，即时生效不用重编。
    // ★★11-30 21:45
    //   不再由我调色 —— 直接抄原版 OceanWater_Inst 的线性色值，一个数都不改：
    //     水体 (0, 0.0163, 0.020)  ⇒ sRGB 约 (0,33,35) 近乎黑的深水
    //     Fresnel 按同一比例 G/B 放宽一档，掠射才有一点点天光，不会变成"有色"的海
    //   要再改：`SEP.OceanTint <r> <g> <b> [fr fg fb]`，即时生效。
    FLinearColor GSEPOceanWaterColor(0.000f, 0.0163f, 0.0200f, 1.f);
    FLinearColor GSEPOceanFresnelColor(0.000f, 0.0420f, 0.0520f, 1.f);

    // ★11-29 14:05 （水体/海床 OK），但从水下**抬头看水面**是一片
    //   灰紫石头感的硬壳。两个原因叠在一起：
    //   ① 海面组件 CastShadow/CastDynamicShadow 都是 true ⇒ 水面在给水下投阴影，
    //      Underside 这一面永远落在阴影里，只有间接光 ⇒ 再亮的水色也发灰；
    //   ② 这一面用的是主面同一套偏灰的颜色（Fresnel 的 R≈G）。
    //   解法：水面不投阴影（波浪只是法线、几何只有 4 个顶点，投影本来没意义），
    //   再给 Underside 单独一套**更亮的青蓝**，从下面看才像透光的水面。
    const FLinearColor GSEPOceanUnderWaterColor(0.030f, 0.180f, 0.360f, 1.f);
    const FLinearColor GSEPOceanUnderFresnelColor(0.120f, 0.300f, 0.520f, 1.f);

    // ★★11-30 15:5x 。
    //   现在这三个值还是 11-29 压"地平线白带"时砍死的：Reflection 0.10 / Max Specular 0.35 /
    //   大浪波幅 0 ⇒ 水面几乎不反射任何东西（近处只有 Fresnel 4% 的暗蓝，远处也没有天空带）。
    //   而白带的真正主因已在两次一手定位中分别证伪"反射"：
    //     · 11-29 16:37 血月截图逐像素：白带 = 恒定 (208,218,225) 纯色面 = 雾的
    //       fog_inscattering_luminance，密度 0.00002/m × 100km ⇒ 86% 雾色；
    //     · 11-30 15:26：FogMaxOpacity 被水下状态抖动拉到 1.0（(227,232,236) 硬边），已修。
    //   ⇒ 反射放回来，白带由"雾封顶 + 大气散射"负责，不靠砍反射。
    //   现场可调：`SEP.OceanRefl <refl> [spec] [wave]`（0 反射 / 0.7 默认 / 1.0+ 夸张）。
    // ★★11-30 21:44 。
    //   ⇒ cubemap 反射归零，planar 也关（见 GSEPPlanarEnabled）。海面只留水色 + 日月高光。
    //   原因：SkyLight 的 cubemap 是白天捕获的，夜里没法实时更新（RealTimeCapture 会毁性能），
    //   低视角掠射时整片海被刷成白天天光色 —— 这就是，不是雾。
    static float GSEPOceanReflAmt = 0.0f;    // 0 = 完全不吃 cubemap 反射
    static float GSEPOceanSpec    = 0.80f;   // 原版 1.0（11-29 曾压到 0.35 灭高光）
    // ★★11-30 21:1x 。
    //   日志实测（21:05）：相机 P.z=122392（水面上 **224m**）、pitch=-22°、h=7.4 清晨、
    //   太阳 elev 15.9°、cloud=0.20、density=0.00002。
    //   按这个几何算，视线打到水面只有 224/tan22° ≈ **554m**：
    //     · 高度雾   0.00002/m × 554m = **1.1%**
    //     · 大气透视 Rayleigh 0.0331/km × 0.554km = **1.8%**
    //   两者都不可能形成肉眼可见的一层 ⇒ 那层"雾"**不是雾**，是**水面自己反射天空**。
    //   水材质 BaseColor/Emissive 都乘 Fresnel（build_ocean_mat_v2.py:241-261），
    //   224m 俯视 22°（入射角 68°）Fresnel≈0.10，但 Reflection Amount 0.70 +
    //   Roughness 0.055 + Max Specular 1.0 让整片海面被抬成清晨天空的浅蓝白 ⇒
    //   俯视时它就是"贴在海面上的一层白雾"。夜里天空暗，同样的参数反而变成星空倒影（要的）。
    //   ⇒ 三档一起压：反射 0.70→0.42、镜面 1.00→0.80、浪幅 0.12→0.16（高光更碎、不成片）。
    //   现场想找回强倒影：`SEP.OceanRefl 0.7 1.0 0.12`。
    static float GSEPOceanWaveAmp = 0.16f;   // 大浪法线幅度：0 = 死板镜面，0.18 = 原版手感

    // ★★11-30 16:1x 。
    //   ★一手结论（引擎着色器源码，非猜测）：
    //     · `PlanarReflectionShaders.usf` 里的 `PlanarReflectionPS` 在 `#if SHADING_PATH_DEFERRED`
    //       分支下读 GBuffer（Depth / WorldNormal / Roughness）调 `ComputePlanarReflections`，
    //       再合成回场景色 ⇒ **本引擎 fork 的延迟渲染是支持平面反射的**，不是"UE5 延迟没有"。
    //     · 但 `PlanarReflectionShared.ush` 的 `ComputePlanarReflections` 有三道硬门槛：
    //         ① 到反射面距离衰减 `DistanceFade`；
    //         ② **局部 X/Y 轴衰减 `XAxisFade * YAxisFade`**（阈值就是组件 Scale 换算出的半宽）；
    //         ③ 粗糙度衰减 `RoughnessFade = 1 - saturate((Roughness - 0.2) * 10)`
    //            ⇒ 接收面（海面）的 Roughness 必须 < 0.2，最好 ≈0。
    //     · 地图里的 `SEP_OceanPlanarReflection` 探针实测 **scale=(1,1,1)** ⇒ 半宽只有几十厘米，
    //       除了原点那一小块，整片海面 XAxisFade/YAxisFade 全为 0 ⇒ 倒影"从来就没有"。
    //       这不是材质参数问题，是平面反射的覆盖范围没给。
    //   ⇒ 这一版在运行时把平面反射放大到覆盖海面 + 强制激活捕获 + 隐藏海面本身。
    //     现场可调：`SEP.PlanarRefl <scale> [screenPct] [distortion]`，`SEP.PlanarDiag` 看状态。
    static float GSEPPlanarExtent     = 200000.f; // 组件 Scale（×100uu ⇒ 覆盖 200km 以上）
    static int32 GSEPPlanarScreenPct  = 70;       // 倒影渲染分辨率百分比（100 最清晰、最贵）
    static float GSEPPlanarDistortion = 100.f;    // 法线扰动强度（波浪感；0 = 死平镜面）
    // ★★11-30 16:3x **默认关闭**：
    //   ① 地基重影：`ComputePlanarReflections` 只按"到反射面距离"筛接收像素，
    //      平台顶与海面**共面**（都是 z=100000）⇒ 地基被当成镜面，把自己的边/栏杆
    //      倒映在自己身上（截图 16:21 红框）。距离衰减对"共面物体"天然无解。
    //   ② 地平线蓝带：海面是 R=6371km 抛物面，2.2km 外就比反射面低 0.4m，
    //      超过 fade 上限(40uu) ⇒ 反射在那圈突然断掉，远端海面只剩本色深蓝，
    //      形成横贯全屏的深蓝硬带（截图 16:22/16:23）。曲率越大带越明显。
    //   ⇒ 引擎的平面反射是"整屏近似"，无法只作用于水面；要用只能是自建
    //     SceneCapture 镜像 + 只让水材质采样的方案（要新增材质 + 重 cook，另立项）。
    //   现场想再看一眼：`SEP.PlanarRefl 200000` 打开，`SEP.PlanarRefl off` 关。
    // ★★11-30 19:3x 重新打开。
    //   上一版关闭的两个理由，这次分别对症：
    //     ② 地平线深蓝硬带（抛物面 2.2km 外下沉 0.4m 超出 40uu fade）→ 把 fade 放到 0..1200uu
    //        （12m 深度差），覆盖到 12km 外的海面下沉（10km 处仅 7.85m=785uu）⇒ 不再断带；
    //     ① 地基共面重影 → 只靠 fade 无法区分（几何上与海面共面），改为**依赖材质 usage**：
    //        水面材质 M_SEP_Ocean 已勾 use_planar_forward_reflections=True，
    //        而原版地基材质 MI_Foundation_* 不勾（材质 usage 决定 shader 里是否调
    //        ComputePlanarReflections）⇒ 地板不会变镜面。若实测仍有，`SEP.PlanarRefl off` 即关。
    //   现场想关：`SEP.PlanarRefl off`；想加强：`SEP.PlanarRefl 200000 100 0`。
    //
    // ★★11-30 20:58 **再次默认关闭**。
    //   19:3x 那版的两个前提都被实测推翻：
    //     · "地基材质不勾 use_planar_forward_reflections ⇒ 地板不会变镜面" —— 错。
    //       延迟管线里平面反射是在 **GBuffer 之后整屏合成**（PlanarReflectionComposite），
    //       跟材质勾不勾 usage 无关，唯一接收判据就是 shader 里的
    //         DistanceFade（到反射面的距离）+ XAxisFade/YAxisFade（局部范围）+ RoughnessFade。
    //       为了②把 fade 从 40uu 放到 1200uu 之后，水面下 50uu 的地基顶面 DistanceFade≈0.96
    //       ⇒ 整块地基都在"反射接收面"里，于是把上面的东西投到自己身上。
    //     · "fade 放宽能救远处海面" —— 治不了根本：海面是 R=6371km 抛物面，
    //       远处海面与反射面的高差连续增长，和"共面的地基"在同一连续函数里，
    //       不可能用一条距离阈值把两者分开。放宽只会把地基拉进反射区（就是现在这张图）。
    // ★★11-30 21:1x **改回默认开启**。
    //   关掉是逃避，正确做法是把接收面从"整块水下"收回到"水面这一层"。
    //   一手依据是引擎 shader 本身（PlanarReflectionShared.ush:11-23）：
    //     DistanceFade = 1 - saturate(|PlaneDistance| * P.x + P.y)
    //     XAxisFade/YAxisFade = saturate((Extent - |axis|) * P.x)
    //     AngleFade   = saturate(dot(PlaneN, WorldNormal) * P2.x + P2.y)
    //     RoughnessFade = 1 - saturate((Roughness - 0.2) * 10)   ← ≥0.3 才天然为 0
    //     FinalFade = DistanceFade * XAxisFade * YAxisFade * AngleFade * RoughnessFade
    //   ⇒ 只要把 DistanceFade 的带宽压到 **小于地基顶面到水面的高差**，地基就被完全排除，
    //     而海面本身 d≈0 拿满反射。19:3x 的错不是"开了平面反射"，是"把带宽放到 1200uu"。
    //   默认 0..40uu（0.4m）：地基在水面下 50uu ⇒ DistanceFade 恒 0 ⇒ 绝不可能变镜面；
    //   海面抛物面在 2.4km 内 |d|<40uu，这一段是玩家真正看倒影的范围，再远已被雾吃掉。
    //   现场可调：`SEP.PlanarFade <start> <end>`（例如地基又冒出来就压到 0 30）。
    static bool  GSEPPlanarEnabled    = false;  // ★11-30 21:44 ⇒ 关
    static float GSEPPlanarFadeStart  = 0.f;    // uu（1uu = 1cm）
    static float GSEPPlanarFadeEnd    = 40.f;

    /**
     * 取材质的「基底资产路径」——沿 Parent 链找到第一个含 MI_SEP_Ocean 的资产。
     *
     * ★11-29 14:56 修 bug（无限海面跟随从未生效）：
     *   染色时 SMC->CreateDynamicMaterialInstance(0) 会把材质槽换成 UMaterialInstanceDynamic，
     *   而 MID 的 GetPathName() 是 `/Engine/Transient.MaterialInstanceDynamic_0`，
     *   **不含** MI_SEP_Ocean ⇒ 之后 SEPFollowOceanPlane 用 `GetPathName().Contains("MI_SEP_Ocean")`
     *   识别水面必然失败 ⇒ OceanA/UnderA 缓存永远为空 ⇒ 640km 水布钉死在原点不跟相机。
     *   所以识别一律走这个函数（沿 Parent 上溯），染色后的 MID 也能认出来。
     */
    FString SEPOceanAssetPath(UMaterialInterface* M)
    {
        for (int32 Guard = 0; M && Guard < 8; ++Guard)
        {
            const FString P = M->GetPathName();
            if (P.Contains(TEXT("MI_SEP_Ocean")))
            {
                return P;
            }
            UMaterialInstance* MI = Cast<UMaterialInstance>(M);
            if (!MI)
            {
                break;
            }
            M = MI->Parent;
        }
        return FString();
    }

    /**
     * 判断某个静态网格 actor 是不是「水下那一面」（WaterPlaneUnderSide_01）。
     *
     * ★11-29 15:08 修 bug（UnderSide 从来没被认出来，z-fighting 一直在）：
     *   原来靠 `材质路径.Contains("Under")` 判断。但 SEPVisualUpgrade 的 SEPOceanTile
     *   会把**两块水面都 SetMaterial(MI_SEP_Ocean)**（它只认 MI_SEP_Ocean，两个都命中），
     *   于是 Underside 的材质变成了和主面一模一样的 MI_SEP_Ocean。
     *   运行时日志实证：`ocean follow cache: main=ok under=MISSING`，且两条
     *   `ocean tint applied ... (base MI_SEP_Ocean)` —— 两块都被当主面处理。
     *   ⇒ 上一版"永久隐藏 Underside 以消除 z-fighting"的那段代码**一次都没执行过**，
     *     两块 640km 平面依旧相差 5uu 共面打架。
     *   所以识别只能靠 mesh 名 / actor 名，不能靠材质名。
     */
    bool SEPIsOceanUnderside(const AStaticMeshActor* SMA, const UStaticMeshComponent* SMC)
    {
        if (!SMA)
        {
            return false;
        }
        const FString ActorName = SMA->GetName();
        if (ActorName.Contains(TEXT("Underside")) || ActorName.Contains(TEXT("UnderSide")))
        {
            return true;
        }
        if (SMC)
        {
            const UStaticMesh* SM = SMC->GetStaticMesh();
            if (SM)
            {
                const FString MeshName = SM->GetName();   // WaterPlaneUnderSide_01
                if (MeshName.Contains(TEXT("UnderSide")) || MeshName.Contains(TEXT("Underside")))
                {
                    return true;
                }
            }
        }
        return false;
    }

    /**
     * 收紧水下后处理体积的混合半径。
     *
     * ★11-29 15:08 一手数据（_probe_sky_fog.txt）：
     *   `SEP_UnderwaterPP [PostProcessVolume]` 的 `scene_color_tint = (0.18, 0.42, 0.40)`
     *   —— 正是截图里那片青绿的准确来源。它是**空间体积**，玩家浮出水面后
     *   引擎会按 `BlendRadius` 的渐变慢慢褪色 ⇒ 出水后仍旧长时间带色。
     *   把 BlendRadius 收到 200uu（2m）：盒顶面本来就是水面 z=100000，
     *   出水面 2 米即完全失效；水下照旧满权重（地图里 blend_weight=1、priority=2）。
     */
    void SEPClampUnderwaterPPVolume(UWorld* World)
    {
        if (!World)
        {
            return;
        }
        static double LastTry = 0.0;
        const double Now = FPlatformTime::Seconds();
        if (Now - LastTry < 5.0)
        {
            return;
        }
        LastTry = Now;

        TArray<AActor*> Vols;
        UGameplayStatics::GetAllActorsOfClass(World, APostProcessVolume::StaticClass(), Vols);

        // ★★11-30 14:26 修「出水后相机一点没清」的真正原因。
        //   上一版按 `GetName().Contains("UnderwaterPP")` 找体积，结果一条日志都没打出来
        //   ——因为 **`SEP_UnderwaterPP` 是编辑器里的 Actor Label，运行时 GetName() 拿到的是
        //   `PostProcessVolume_0/1`**（日志 [SEPEnv] ppv 'PostProcessVolume_0' 已实证）。
        //   ⇒ 清零代码从来没命中过任何体积，BlendWeight 仍是地图里的 1.0、BlendRadius 仍是原值，
        //     玩家出水 1.5m 还在渐变区内 ⇒ 全屏（连天空）持续青绿。这就是"一点没清"。
        //   现在改成**按内容判据**：名字命中 或 (空间体积 + SceneColorTint 偏青绿)。
        //   tint 青绿判据来自 11-29 探针一手值 (0.18, 0.42, 0.40)：G、B 明显高于 R。
        static bool bPPVDumped = false;
        for (AActor* A : Vols)
        {
            APostProcessVolume* PPV = Cast<APostProcessVolume>(A);
            if (!PPV || !IsValid(PPV))
            {
                continue;
            }
            const FPostProcessSettings& S = PPV->Settings;

            // 首次把每个体积的真实参数打全（这轮之后就有了一手对照，不用再猜）。
            if (!bPPVDumped)
            {
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPEnv] ppv '%s' unbound=%d weight=%.2f pri=%.1f radius=%.0f | ")
                    TEXT("tintOverride=%d tint=(%.3f,%.3f,%.3f) gain=(%.2f,%.2f,%.2f) sat=(%.2f,%.2f,%.2f) | ")
                    TEXT("blendables=%d"),
                    *PPV->GetName(), PPV->bUnbound ? 1 : 0, PPV->BlendWeight,
                    PPV->Priority, PPV->BlendRadius,
                    S.bOverride_SceneColorTint ? 1 : 0,
                    S.SceneColorTint.R, S.SceneColorTint.G, S.SceneColorTint.B,
                    S.ColorGain.X, S.ColorGain.Y, S.ColorGain.Z,
                    S.ColorSaturation.X, S.ColorSaturation.Y, S.ColorSaturation.Z,
                    S.WeightedBlendables.Array.Num());
            }

            const bool bByName = PPV->GetName().Contains(TEXT("UnderwaterPP"));
            // 青绿判据：G/B 明显高于 R（11-29 探针一手值 tint=(0.18,0.42,0.40) 就是这种形状）。
            //   tint 与 gain 两条通路都查——地图是 tint，但以后有人改成 gain 也不会漏。
            //   只认**空间体积**（unbound=0）：unbound 的是全图后处理，染色会连天空一起，
            //   那属于另一个问题，本函数只 dump 不擅自清。
            const bool bTealTint = !PPV->bUnbound
                && ((S.bOverride_SceneColorTint
                        && S.SceneColorTint.G > S.SceneColorTint.R * 1.15f
                        && S.SceneColorTint.B > S.SceneColorTint.R * 1.05f
                        && S.SceneColorTint.G > 0.02f)
                    || (S.bOverride_ColorGain
                        && S.ColorGain.Y > S.ColorGain.X * 1.15f
                        && S.ColorGain.Z > S.ColorGain.X * 1.05f
                        && S.ColorGain.Y < 5.f));
            if (!bByName && !bTealTint)
            {
                continue;
            }
            if (PPV->BlendWeight > 0.f)
            {
                PPV->BlendWeight = 0.f;
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPEnv] ppv '%s': BlendWeight -> 0 (tint owned by camera PP only)"),
                    *PPV->GetName());
            }
            if (PPV->BlendRadius > 200.f)
            {
                const float Old = PPV->BlendRadius;
                PPV->BlendRadius = 200.f;
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPEnv] ppv '%s': BlendRadius %.0f -> 200 (fade out 2m above surface, no more lingering tint)"),
                    *PPV->GetName(), Old);
            }
        }
        bPPVDumped = true;   // 参数只在首轮打印一次，之后只做清理
    }

    // ★11-29 14:38
    //   一手数据（_probe_horizon_band.txt + 资产二进制）：
    //   · 地图里 SEP_Ocean / SEP_Ocean_Underside 的 actor scale = 15625，WaterPlane mesh 边长 256uu
    //     ⇒ 边长 4,000,000uu = **40km**，四条边是笔直的硬边（4 个顶点的一个大四边形）；
    //   · 运行时雾被天气压到 0.00002/m ⇒ 40km 处只衰减 e^-0.8 ≈ 0.45，边缘看得清清楚楚，
    //     从高空看就是一块"方形水布"。40km 之外直接是天空。
    //   · 父材质 OceanWater 的波浪由 **WorldPosition** 驱动（资产里只有 WorldPosition/Multiply/
    //     TextureSample，**没有** TextureCoordinate / Panner / Time 节点）⇒ 放大 actor scale
    //     不会把波纹拉大、也不会让纹理滑动，是安全的。
    //   ★★11-29 16:20 放大到 640km 的方案**证伪，已回退**。硬证据（今天的截图统计）：
    //     · 14:38（还在地上 40km）水面截图：水域近黑像素占比 0.0%，水区均值 173；
    //     · 14:59（放大到 640km 之后）同角度：近黑占比 8.3% / 17.8% / 19.8%，水区均值掉到 27；
    //     · 16:09（仍 640km，参数全归零）依旧 20.7% / 26.0%，纯黑像素 RGB≈(1,2,4)。
    //   即：**不是材质参数、不是波浪、不是 cook**，而是把 4 顶点四边形撑到 640km 后，
    //   顶点属性（世界坐标/切线基）在 fp16/fp32 插值下精度崩了，整片海出现成片纯黑 + 一条硬边
    //   。
    //   ⇒ 恢复 1.0.0 的 40km 单块（scale 15625），再用 5×5 **拼块**铺到 200km：
    //     每块仍是 40km 精度，边缘离相机最远 100km（≈地平线），方形感消失且不碰精度。
    //     父材质波浪是世界坐标驱动（无 UV/Panner/Time）⇒ 拼块之间没有接缝。
    constexpr double GSEPOceanExpandScale = 15625.0;    // 1.0.0 原值：256uu × 15625 = 40km（球面网格加载失败时的降级尺寸）

    // ★★11-29 17:40
    //     "不要按块做，原版就不是按块做的"
    //     "原版中做好了地形后，就把网格+块给隐藏了"
    //
    //   ⇒ 把 11-29 16:53 铺的 289 块拼块**全部删掉**，改用**一张**网格：
    //     /SEP/Meshes/SM_SEP_OceanSphere（129×129 = 16,641 顶点 / 32,768 三角形，
    //     由 gen_ocean_sphere.py 生成、import_ocean_sphere.py 导入）。
    //
    //   网格顶点按真实地球曲率抛物面 z = -(x²+y²)/(2R) 下沉（R=6371km，半宽 400km）：
    //     · 一张网格 ⇒ 没有拼缝、没有"方形四角"、没有按块倾斜的折痕；
    //     · 自带曲率 ⇒ 地平线落在 √(2Rh) 处并随高度下沉，几何边缘之外直接是天空；
    //     · 顶点间距 6.25km ⇒ 三角面 vs 球面误差 s²/8R ≈ 0.77m（海面上不可见），
    //       同时避开"4 顶点平面撑到几百公里就顶点精度崩坏"的老问题（16:09 实测 20~26% 纯黑）。
    //
    //   ★C++ 里 LoadObject 的字符串路径 cook 扫描不到 ⇒
    //     Config/DefaultGame.ini 必须保留 +DirectoriesToAlwaysCook=(Path="/SEP/Meshes")。
    //   ★OBJ 是用"米"的数值导入的（1 unit = 1cm），所以 actor scale 100 才是真实尺寸。
    const FName GSEPOceanSphereTag(TEXT("SEP_OceanSphere"));
    const TCHAR* GSEPOceanSphereMeshPath = TEXT("/SEP/Meshes/SM_SEP_OceanSphere.SM_SEP_OceanSphere");
    constexpr double GSEPOceanSphereScale = 100.0;

    void SEPApplyOceanTint(UWorld* World)
    {
        if (!World)
        {
            return;
        }
        // 2 秒一次就够（扫全图 StaticMeshActor 只是为了找那两块水面，幂等）。
        static double LastTry = 0.0;
        const double Now = FPlatformTime::Seconds();
        if (Now - LastTry < 2.0)
        {
            return;
        }
        LastTry = Now;

        TArray<AActor*> Actors;
        UGameplayStatics::GetAllActorsOfClass(World, AStaticMeshActor::StaticClass(), Actors);
        int32 Tinted = 0;
        for (AActor* A : Actors)
        {
            AStaticMeshActor* SMA = Cast<AStaticMeshActor>(A);
            if (!SMA || !IsValid(SMA) || SMA->GetWorld() != World)
            {
                continue;
            }
            UStaticMeshComponent* SMC = SMA->GetStaticMeshComponent();
            if (!SMC || !SMC->IsValidLowLevelFast())
            {
                continue;
            }
            // ★11-29 17:40 拼块已删（海面是一张球面网格），这里不再需要按 tag 跳过。
            UMaterialInterface* Base = SMC->GetMaterial(0);
            const FString OceanAsset = SEPOceanAssetPath(Base);
            if (OceanAsset.IsEmpty())
            {
                continue;
            }
            // ★11-29 15:08 识别改成 mesh/actor 名（见 SEPIsOceanUnderside 注释）：
            //   材质名不可靠 —— SEPOceanTile 启动时把两块水面都 SetMaterial(MI_SEP_Ocean)，
            //   运行时日志实证 `under=MISSING` + 两条 `base MI_SEP_Ocean`。
            //   ⇒ 上一版「隐藏 Underside 消 z-fighting」整段从未执行，斜线一直在。
            const bool bUnder = SEPIsOceanUnderside(SMA, SMC);
            if (bUnder)
            {
                // 永久不渲染：水上它被主面完全遮住（零视觉损失），水下抬头看天空+水下雾。
                // 关键是它和主面只差 5uu，两块 640km 平面共面打架 = 那条笔直斜线。
                if (SMC->IsVisible())
                {
                    SMC->SetVisibility(false, /*bPropagateToChildren=*/true);
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPEnv] ocean underside '%s' hidden (mesh=%s) -> kills 5uu z-fighting seam"),
                        *SMA->GetName(),
                        SMC->GetStaticMesh() ? *SMC->GetStaticMesh()->GetName() : TEXT("none"));
                }
                continue;
            }

            // 水面不投阴影（见上面 ② 的说明）：它一投影，水下与 Underside 就永远在阴影里发灰。
            // 这一条必须放在"已处理过就跳过"之前 —— 不然老版本 MID 还在时改不到投影标志。
            SMC->SetCastShadow(false);

            // ★11-29 16:20 尺寸只回到 1.0.0 的 40km（见 GSEPOceanExpandScale 的硬证据）。
            //   条件写成"不等于目标就纠正"，这样已经被上一版撑到 640km 的存档/场景也会被收回来。
            // ★11-29 17:40 已换成球面网格（scale 100）的主面不受这条约束 —— 它天生就是 800km。
            const FVector CurScale = SMA->GetActorScale3D();
            if (!SMA->Tags.Contains(GSEPOceanSphereTag) &&
                FMath::Abs(CurScale.X - GSEPOceanExpandScale) > 1.0)
            {
                // Static 组件上改 scale 会被引擎忽略，先转 Movable（水面跟随相机也用同一个前提）。
                if (SMC->Mobility != EComponentMobility::Movable)
                {
                    SMC->SetMobility(EComponentMobility::Movable);
                }
                SMA->SetActorScale3D(FVector(GSEPOceanExpandScale, GSEPOceanExpandScale, CurScale.Z));
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPEnv] ocean plane resized: %s scale %.0f -> %.0f (edge %.0f km)"),
                    *SMA->GetName(), CurScale.X, GSEPOceanExpandScale,
                    256.0 * GSEPOceanExpandScale / 100000.0);
            }

            // ★11-29 17:40 拼块整段删除。海面现在是一张球面网格，
            //   由 SEPFollowOceanPlane 一次性挂上；这里只染色，不再 spawn 任何 actor。

            // 已经是动态实例 ⇒ 上一轮处理过了（地图里的原始材质是 MaterialInstanceConstant）。
            if (Cast<UMaterialInstanceDynamic>(Base))
            {
                continue;
            }
            UMaterialInstanceDynamic* MID = SMC->CreateDynamicMaterialInstance(0, Base);
            if (!MID)
            {
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEnv] ocean tint: MID create failed on %s"), *SMA->GetName());
                continue;
            }
            const FLinearColor WaterC = bUnder ? GSEPOceanUnderWaterColor : GSEPOceanWaterColor;
            const FLinearColor FresC = bUnder ? GSEPOceanUnderFresnelColor : GSEPOceanFresnelColor;
            MID->SetVectorParameterValue(TEXT("Ocean Water Color"), WaterC);
            MID->SetVectorParameterValue(TEXT("Ocean Water Fresnel Color"), FresC);

            if (bUnder)
            {
                // ★11-29 14:07 从水下往上看，这套波浪参数会被读成"布料/岩层"的褶皱：
                //   位移 + 两个波段的法线强度都是按**从上方看**调的，背面看就是一片疙瘩。
                //   真实的水从下面看是"接近平整、透光发亮"，所以这一面单独把起伏压平：
                //   不细分不位移、大浪 0.8→0.10、小浪 0.06→0.015，再给一点亮度偏置。
                MID->SetScalarParameterValue(TEXT("Tesselation"), 0.f);
                MID->SetScalarParameterValue(TEXT("Displacement"), 0.f);
                MID->SetScalarParameterValue(TEXT("Large Wave Amplify"), 0.06f);
                MID->SetScalarParameterValue(TEXT("Small Wave Amplify"), 0.f);
                MID->SetScalarParameterValue(TEXT("Luminance Bias"), 0.15f);
                // ★11-29 14:24 这一面之前也跟着用 0.35 的反射，从下面看整片糊成白片。
                MID->SetScalarParameterValue(TEXT("Reflection Amount"), 0.05f);
                MID->SetScalarParameterValue(TEXT("Max Specular"), 0.6f);
            }
            else
            {
                // ★11-29 14:12 从上方看：不细分、不位移（斜纹的根源，见上面的说明）。
                // ★11-29 14:36
                //   一手参数对出来了 —— MI 把 `Small Wave Scale` 从父材质 335.5 改成了 **12**：
                //   这个参数是**每个波块的边长(uu)**，12uu=12cm 一块 ⇒ 40km 海面重复 33 万次，
                //   高空一看就是一片规则网格/棋盘（细节全糊成摩尔纹）。原版 335≈3.3m 才是正常人眼尺度。
                //   三条一起改：
                //     ① Small Wave Scale 12 → 400（4m 一块，和原版同量级）⇒ 网格消失；
                //     ② Small Wave Amplify 0.035 → 0（**方向无关的兜底**：就算 ① 的语义理解反了，
                //        细波段贡献也恒为 0，棋盘绝不可能靠它冒出来）；
                //     ③ Large Wave Amplify 0.30 → 0.18（28m 的大浪只留柔和的低频起伏）。
                //   结果：整片海是"低频微起伏的墨蓝镜面"，从高空看是均匀的海色，不再是格子布。
                MID->SetScalarParameterValue(TEXT("Tesselation"), 0.f);
                MID->SetScalarParameterValue(TEXT("Displacement"), 0.f);
                MID->SetScalarParameterValue(TEXT("Small Wave Scale"), 400.f);
                // ★11-29 15:04 决定性 A/B 实验：，
                //   形态是"一个三角形的亮度与相邻三角形不同" —— 这是 quad 被几何位移折成两个斜面的特征
                //   （共用对角线就是那条直边）。所以这一版把所有位移/波幅**全部归零**，
                //   让水面成为绝对纯平的镜面：
                //     · 若平了 ⇒ 确认是波浪位移造成，之后按"只保留极小法线细节"往回加；
                //     · 若仍有斜线 ⇒ 与波浪无关（网格/深度/其他共面物），换方向查。
                //   归零后若显得"死板"，说明位移本来是好的、问题在别处，届时回调 0.18/0.30 即可。
                // ★11-30 15:5x 回调：几何位移(Tesselation/Displacement)继续为 0（斜纹来自它），
                //   但**法线波幅**要回来 —— 没有法线起伏的水面是"塑料镜子"，天空倒影会被
                //   一根根拉直、看着像贴图。0.12 是"有碎光但不糊"的中间档。
                MID->SetScalarParameterValue(TEXT("Large Wave Amplify"), GSEPOceanWaveAmp);
                MID->SetScalarParameterValue(TEXT("Small Wave Amplify"), 0.f);
                MID->SetScalarParameterValue(TEXT("Luminance Bias"), 0.04f);
                // ★11-29 14:24 地平线那条"发白的硬边带"：
                //   一手数据 —— MI 里的 Reflection Amount = 0.35，而原版 OceanWater_Inst 只有 0.0715，
                //   强了 5 倍。掠射角下反射权重本来就趋近 1，再乘 0.35 就把地平线那圈天空反射
                //   直接顶到 1.0 以上 ⇒ 削顶成一条近白（实测 217,221,232）的硬边带。
                // ★11-29 14:31
                //   ⇒ 继续往原版靠：反射 0.10（≈原版 0.0715）、Max Specular 1.0→0.35。
                //   镜面峰值是白发亮的另一半来源（掠射 GGX 峰值），压到 0.35 后水面在地平线处
                //   只剩 Fresnel 色（暗蓝），会和夜空/落日天际线自然接上，而不是一条白杠。
                // ★11-29 17:12 上一轮为压白带把它砍到 0.10。现在改由"大气散射"负责远近过渡
                //   （见 SEPApplyAtmosphereTuning），反射保持原值不参与，避免两个变量互相打架。
                // ★11-30 15:5x 要倒影 ⇒ 放开到 0.70/1.00（见上面 GSEPOceanReflAmt 的说明）。
                MID->SetScalarParameterValue(TEXT("Reflection Amount"), GSEPOceanReflAmt);
                MID->SetScalarParameterValue(TEXT("Max Specular"), GSEPOceanSpec);

                // 回读校验：确认参数真的写进了 MID（不是名字写错/被忽略）。
                // 日志里 `verify disp= tess= large= small=` 若仍显示原值 ⇒ SetScalar 没生效，换方案。
                {
                    float V_Disp = -999.f, V_Tess = -999.f, V_Large = -999.f, V_Small = -999.f;
                    MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Displacement")), V_Disp);
                    MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Tesselation")), V_Tess);
                    MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Large Wave Amplify")), V_Large);
                    MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Small Wave Amplify")), V_Small);
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPEnv] flat-water verify on %s: disp=%.2f tess=%.2f large=%.3f small=%.3f"),
                        *SMA->GetName(), V_Disp, V_Tess, V_Large, V_Small);
                }
            }
            ++Tinted;
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPEnv] ocean tint applied: %s (base %s) -> water(%.3f,%.3f,%.3f) fresnel(%.3f,%.3f,%.3f)"),
                *SMA->GetName(), *Base->GetName(),
                WaterC.R, WaterC.G, WaterC.B, FresC.R, FresC.G, FresC.B);
        }
        if (Tinted > 0)
        {
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEnv] ocean tint: %d ocean plane(s) recoloured"), Tinted);
        }
    }

    /**
     * 把当前的反射/镜面/波幅三参数重新刷到所有海面 MID 上（SEP.OceanRefl 现场调参用）。
     * ★11-30 15:5x 为什么需要这个：染色只在"第一次见到海面 actor"时执行一次，
     *   之后 `Cast<UMaterialInstanceDynamic>(Base) → continue` 直接跳过 ⇒ 光改 static 变量
     *   不会生效，必须主动遍历一遍已染色的 MID 重设。
     */
    /**
     * 把 SkyLight 的实时捕获分辨率提上去（128 → 256）。
     * ★11-30 15:5x 为什么必须做：水面的"天空倒影"最终采样的是 SkyLight 的实时 cubemap
     *   （real_time_capture=True / source_type=SLS_CAPTURED_SCENE，探针一手值）。
     *   128×128 的立方图上，一颗恒星的立体角连半个像素都不到 ⇒ 星空倒影必然是噪点；
     *   日月盘（半度）也只有十几个像素。256 是"能看出星点/月盘、开销还可接受"的档位。
     *   走的全是反射，不碰 SDK 成员偏移（520140 ABI 铁律）。
     */
    void SEPBumpSkyLightCapture(UWorld* World, int32 Res)
    {
        static int32 LastRes = 0;
        if (!World || LastRes == Res)
        {
            return;
        }
        LastRes = Res;

        TArray<AActor*> SkyLights;
        UGameplayStatics::GetAllActorsOfClass(World, ASkyLight::StaticClass(), SkyLights);
        for (AActor* A : SkyLights)
        {
            ASkyLight* SL = Cast<ASkyLight>(A);
            USkyLightComponent* SLC = SL ? Cast<USkyLightComponent>(SL->GetLightComponent()) : nullptr;
            if (!SLC)
            {
                continue;
            }
            int32 Old = 0;
            if (FIntProperty* P = FindFProperty<FIntProperty>(SLC->GetClass(), TEXT("CubemapResolution")))
            {
                Old = P->GetPropertyValue_InContainer(SLC);
                if (Old < Res)
                {
                    P->SetPropertyValue_InContainer(SLC, Res);
                    SLC->MarkRenderStateDirty();
                    SLC->RecaptureSky();
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPOceanRefl] skylight '%s' cubemap %d -> %d (star/moon reflections)"),
                        *SLC->GetName(), Old, Res);
                }
            }
        }
    }

    /**
     * ★★11-30 16:1x 把地图里的 SEP_OceanPlanarReflection 变成"真正覆盖海面的镜面"。
     *
     * 一手依据（引擎着色器源码）见 GSEPPlanarExtent 上方注释：延迟渲染的
     * `PlanarReflectionPS` 是有的，缺的是**平面反射的覆盖范围** —— 地图里那个 actor
     * scale=(1,1,1)（探针实测），`XAxisFade/YAxisFade` 只在原点几十厘米内不为 0，
     * 于是整片海面的倒影权重恒为 0。
     *
     * 全部走引擎类（APlanarReflection / UPlanarReflectionComponent，非 AFG*）⇒ 不碰 SDK ABI。
     * 现场调参：`SEP.PlanarRefl <scale> [screenPct] [distortion]` / 关掉 `SEP.PlanarRefl off`。
     */
    void SEPEnsureOceanPlanarReflection(UWorld* World, bool bForce)
    {
        if (!World)
        {
            return;
        }
        // 1s 内不重复刷（actor 迟加载 / 别处改动时能兜回来）；bForce 供控制台命令立刻生效
        static double GSEPPlanarLastSec = -100.0;
        if (!bForce && World->GetTimeSeconds() - GSEPPlanarLastSec < 1.0)
        {
            return;
        }
        GSEPPlanarLastSec = World->GetTimeSeconds();

        // 海面本身（含 underside）必须从倒影里隐藏，否则镜面自己挡自己。
        // 顺便取海面高度（取最高的那个 = 主海面；underside 比它低 5cm）。
        TArray<AActor*> OceanActors;
        float SurfZ = 0.f;
        bool bHaveSurf = false;
        {
            TArray<AActor*> Meshes;
            UGameplayStatics::GetAllActorsOfClass(World, AStaticMeshActor::StaticClass(), Meshes);
            for (AActor* A : Meshes)
            {
                AStaticMeshActor* SMA = Cast<AStaticMeshActor>(A);
                UStaticMeshComponent* SMC = SMA ? SMA->GetStaticMeshComponent() : nullptr;
                if (!SMC || SEPOceanAssetPath(SMC->GetMaterial(0)).IsEmpty())
                {
                    continue;
                }
                OceanActors.Add(SMA);
                const float Z = SMA->GetActorLocation().Z;
                if (!bHaveSurf || Z > SurfZ)
                {
                    SurfZ = Z;
                    bHaveSurf = true;
                }
            }
        }

        TArray<AActor*> PRs;
        UGameplayStatics::GetAllActorsOfClass(World, APlanarReflection::StaticClass(), PRs);
        int32 Num = 0;
        for (AActor* A : PRs)
        {
            APlanarReflection* PR = Cast<APlanarReflection>(A);
            UPlanarReflectionComponent* PRC = PR ? PR->GetPlanarReflectionComponent() : nullptr;
            if (!PRC || !IsValid(PR))
            {
                continue;
            }
            // 平面必须水平、精确贴海面（偏一点倒影就漂）
            PR->SetActorRotation(FRotator::ZeroRotator);
            if (bHaveSurf)
            {
                PR->SetActorLocation(FVector(PR->GetActorLocation().X, PR->GetActorLocation().Y, SurfZ));
            }
            if (GSEPPlanarEnabled)
            {
                const FVector S = PR->GetActorScale3D();
                PR->SetActorScale3D(FVector(GSEPPlanarExtent, GSEPPlanarExtent, S.Z));
                PRC->ScreenPercentage = FMath::Clamp(GSEPPlanarScreenPct, 25, 100);
                PRC->NormalDistortionStrength = GSEPPlanarDistortion;
                // 到反射面的距离衰减
                //    DistanceFade = 1 - saturate(|d| / (End-Start) - Start/(End-Start))
                // ★11-30 20:58 回退到窄带 10..40uu（0.1~0.4m）。
                //   19:3x 放到 0..1200 是为了让远处海面也吃反射，代价是水面下 50uu 的地基
                //   顶面 DistanceFade≈0.96 ⇒ 地基整块变成反射接收面。
                //   手动 `SEP.PlanarRefl` 打开时保持窄带：只有贴着水面（≤0.4m）的像素接收，
                //   地基虽然也在 0.5m 但起点 10uu 已经把最近的一圈排除，配合默认关闭足够安全。
                PRC->DistanceFromPlaneFadeoutStart = GSEPPlanarFadeStart;
                PRC->DistanceFromPlaneFadeoutEnd   = FMath::Max(GSEPPlanarFadeEnd, GSEPPlanarFadeStart + 1.f);
                // 倒影贴图 50% 分辨率 + 波浪法线扰动，预滤一点点粗糙度压锯齿。
                PRC->PrefilterRoughness = 0.005f;
                PRC->bShowPreviewPlane = false;
                PRC->bRenderSceneTwoSided = true;
                PRC->bCaptureEveryFrame = true;
                PRC->bCaptureOnMovement = true;
                PRC->HiddenActors.Reset();
                for (AActor* O : OceanActors)
                {
                    PRC->HiddenActors.Add(O);
                }
                if (!PRC->IsActive())
                {
                    PRC->Activate(true);
                }
                PRC->SetVisibility(true);
            }
            else
            {
                PRC->Deactivate();
            }
            ++Num;
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPPlanarRefl] '%s' z=%.0f surf=%.0f scale=(%.0f,%.0f,%.0f) screen=%d distort=%.0f fade=%.0f..%.0f active=%d vis=%d hidden=%d"),
                *PR->GetName(), PR->GetActorLocation().Z, SurfZ,
                PR->GetActorScale3D().X, PR->GetActorScale3D().Y, PR->GetActorScale3D().Z,
                PRC->ScreenPercentage, PRC->NormalDistortionStrength,
                PRC->DistanceFromPlaneFadeoutStart, PRC->DistanceFromPlaneFadeoutEnd,
                PRC->IsActive() ? 1 : 0, PRC->IsVisible() ? 1 : 0, PRC->HiddenActors.Num());
        }
        if (Num == 0)
        {
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPPlanarRefl] no APlanarReflection in world (map needs regen)"));
        }
    }

    void SEPApplyOceanSurfaceParams(UWorld* World)
    {
        if (!World)
        {
            return;
        }
        int32 Num = 0;
        TArray<AActor*> Meshes;
        UGameplayStatics::GetAllActorsOfClass(World, AStaticMeshActor::StaticClass(), Meshes);
        for (AActor* A : Meshes)
        {
            AStaticMeshActor* SMA = Cast<AStaticMeshActor>(A);
            if (!SMA || !IsValid(SMA))
            {
                continue;
            }
            UStaticMeshComponent* SMC = SMA->GetStaticMeshComponent();
            if (!SMC)
            {
                continue;
            }
            UMaterialInterface* Cur = SMC->GetMaterial(0);
            if (!Cur || SEPOceanAssetPath(Cur).IsEmpty() || SEPIsOceanUnderside(SMA, SMC))
            {
                continue;
            }
            UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(Cur);
            if (!MID)
            {
                MID = SMC->CreateDynamicMaterialInstance(0, Cur);
            }
            if (!MID)
            {
                continue;
            }
            // ★★★11-30 21:35 （夜海从地平线往下
            //   一大片 100,111,124 灰白，往下渐变到 51,77,86）。
            //   **不是雾**，一手排除：
            //     · 同场日志 [SEPFogWx] color=(0.012,0.020,0.034) max=0.10 density=0.00002
            //       ⇒ 夜雾色 sRGB(32,44,55)、封顶 10%，全雾也给不出 100 的亮度；
            //     · 实测亮度按屏幕行单调递减 100→51，是 Fresnel 曲线（掠射角），
            //       而雾沿视线累积是"越远越浓"，形态对不上；
            //     · 色相 B/G=1.14 中性偏蓝，正是天光 cubemap 的颜色。
            //   ⇒ 它是**海面掠射时反射 SkyLight 的 cubemap**。夜里 `sky=0.95`（为了看清
            //     地面刻意保的亮度），cubemap 内容却还是白天天光 ⇒ 低视角整片海被刷成灰白。
            //   修法：cubemap 反射按夜色衰减（夜里 ×0.25）；星月倒影交给平面反射
            //   （planar 捕获实时场景，本身就是黑的 + 星点），不再依赖这张白天 cubemap。
            const float NightReflScale = FMath::Lerp(1.0f, 0.25f, SEPNightK());
            MID->SetScalarParameterValue(TEXT("Reflection Amount"), GSEPOceanReflAmt * NightReflScale);
            MID->SetScalarParameterValue(TEXT("Max Specular"), GSEPOceanSpec);
            MID->SetScalarParameterValue(TEXT("Large Wave Amplify"), GSEPOceanWaveAmp);
            // ★主海面保持单一水色，不按水下状态切换。
            //   玩家在水面游泳时 camZ 每帧在 100000 附近抖（日志实证 99989/100004 反复），
            //   按 GSEPWetState 切水色会让材质被反复刷成青蓝/深青，截图抓在过渡帧就是灰白。
            //   水下青绿交给原版水下 PP 的 2 个 blendable —— 那才是原版的做法。
            MID->SetVectorParameterValue(TEXT("Ocean Water Color"), GSEPOceanWaterColor);
            MID->SetVectorParameterValue(TEXT("Ocean Water Fresnel Color"), GSEPOceanFresnelColor);
            float Rd = -1.f, Sd = -1.f, Wd = -1.f;
            MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Reflection Amount")), Rd);
            MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Max Specular")), Sd);
            MID->GetScalarParameterValue(FMaterialParameterInfo(TEXT("Large Wave Amplify")), Wd);
            // ★回读颜色参数：确认这些自定义参数在父材质链里到底存不存在。
            //   -1 = 参数不存在（写入 no-op ⇒ 颜色一直是原版父材质决定，无需 cook 恢复）；
            //   有值 = 参数存在（运行时覆盖确实生效）。
            FLinearColor Cd = FLinearColor(-1.f, -1.f, -1.f, -1.f);
            MID->GetVectorParameterValue(FMaterialParameterInfo(TEXT("Ocean Water Color")), Cd);
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPOceanRefl] %s <- refl=%.2f spec=%.2f wave=%.3f colorRead=(%.3f,%.3f,%.3f)"),
                *SMA->GetName(), Rd, Sd, Wd, Cd.R, Cd.G, Cd.B);
            ++Num;
        }
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPOceanRefl] applied to %d ocean plane(s): refl=%.2f spec=%.2f wave=%.3f"),
            Num, GSEPOceanReflAmt, GSEPOceanSpec, GSEPOceanWaveAmp);

        // 天空倒影的分辨率前提（只做一次，幂等）
        SEPBumpSkyLightCapture(World, 512);
    }

    // ★★11-29 17:40 / "原版中做好了地形后，就把网格+块给隐藏了"
    //
    //   历史（全部作废，留档以免重犯）：11-29 14:42 曾用"一块 40km 平面跟着相机走"求无限海面，
    //   16:53 又扩成 17×17=289 块拼图、17:27 给每块按曲率下沉+倾斜。明确否掉了拼块方案。
    //
    //   现在的做法是**一张网格**：/SEP/Meshes/SM_SEP_OceanSphere，
    //   129×129 顶点、按真实地球曲率 z=-(x²+y²)/2R 下沉（R=6371km，半宽 400km），
    //   固定在世界原点，不跟随相机、不拼块、不倾斜：
    //     · 一张 mesh ⇒ 没有拼缝、没有方形四角、没有按块倾斜的折痕；
    //     · 自带曲率 ⇒ 站在高度 h 时，几何边缘在 √(2Rh)（1km→113km / 10km→357km）之外，
    //       边缘外直接是天空 ⇒ 地平线自然出现并随高度下沉，这是现实里唯一正确的做法；
    //     · 顶点间距 6.25km ⇒ 三角面 vs 球面误差 0.77m，海面上不可见。
    //   网格加载不到时降级回 40km 平面 + 跟随相机。
    void SEPFollowOceanPlane(UWorld* World)
    {
        if (!World)
        {
            return;
        }

        static TWeakObjectPtr<AActor> OceanA;
        static double LastX = 1.0e18;
        static double LastY = 1.0e18;

        // ★11-30 15:5x 首帧把"倒影三参数 + SkyLight 捕获分辨率"落到位。
        //   染色函数（SEPApplyOceanTint）在初始化时已写入同样的值，这里补一次是因为：
        //   ① SkyLight 分辨率提升只在 SEPApplyOceanSurfaceParams 里做；
        //   ② 万一染色那次海面 actor 还没加载完，这里能兜回来（函数内部会自建 MID）。
        static bool bOceanReflBooted = false;
        if (!bOceanReflBooted)
        {
            bOceanReflBooted = true;
            SEPApplyOceanSurfaceParams(World);
        }

        // ★11-30 16:5x 崩溃取证：断言 `CanUseUnversionedPropertySerialization()`
        //   （UnversionedPropertySerialization.cpp:969）读的是 **运行时 GEngineIni** 的
        //   [Core.System] CanUseUnversionedPropertySerialization；而 AsyncLoading2.cpp:7447
        //   是按 **包头的 PKG_UnversionedProperties(0x2000)** 决定走 unversioned 反序列化。
        //   ⇒ cook 端 `-unversioned` 与运行时该开关必须一致，否则一加载就崩。
        //   把运行时真实值打出来（只打一次），以后 cook 该带还是不该带就有据可依，不用猜。
        static bool bUPSDiagDone = false;
        if (!bUPSDiagDone)
        {
            bUPSDiagDone = true;
            bool bAllow = false;
            const bool bFound = (GConfig != nullptr) && GConfig->GetBool(
                TEXT("Core.System"), TEXT("CanUseUnversionedPropertySerialization"),
                bAllow, GEngineIni);
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPCfgDiag] CanUseUnversionedPropertySerialization: found=%d value=%d engineIni='%s'"),
                bFound ? 1 : 0, bAllow ? 1 : 0, *GEngineIni);
        }
        // ★11-30 16:1x 平面反射覆盖范围（内部 1s 自节流）：星/云/日月倒影真正靠的是它，
        //   cubemap 那套只是模糊的环境光。见 GSEPPlanarExtent 上方的一手说明。
        SEPEnsureOceanPlanarReflection(World, false);

        // 只缓存主面（UnderSide 已在 SEPApplyOceanTint 里永久隐藏，不需要处理）。
        if (!OceanA.IsValid())
        {
            TArray<AActor*> Actors;
            UGameplayStatics::GetAllActorsOfClass(World, AStaticMeshActor::StaticClass(), Actors);
            for (AActor* A : Actors)
            {
                AStaticMeshActor* SMA = Cast<AStaticMeshActor>(A);
                if (!SMA || !IsValid(SMA) || SMA->GetWorld() != World)
                {
                    continue;
                }
                UStaticMeshComponent* SMC = SMA->GetStaticMeshComponent();
                if (!SMC)
                {
                    continue;
                }
                if (SEPIsOceanUnderside(SMA, SMC))
                {
                    continue;
                }
                if (SEPOceanAssetPath(SMC->GetMaterial(0)).IsEmpty())
                {
                    continue;
                }
                OceanA = SMA;
                break;
            }
        }

        AStaticMeshActor* SMA = Cast<AStaticMeshActor>(OceanA.Get());
        if (!SMA || !IsValid(SMA))
        {
            OceanA = nullptr;
            return;
        }
        UStaticMeshComponent* SMC = SMA->GetStaticMeshComponent();
        if (!SMC)
        {
            return;
        }

        // ★★11-29 17:40 已经换成球面网格 ⇒ 球面自带曲率、固定在世界原点，
        //   **永远不需要移动**。
        if (SMA->Tags.Contains(GSEPOceanSphereTag))
        {
            return;
        }

        // ---- 首次安装球面网格：一张 mesh 替代原来的 289 块拼块 ----
        UStaticMesh* Sphere = LoadObject<UStaticMesh>(nullptr, GSEPOceanSphereMeshPath);
        if (!Sphere)
        {
            // 降级：网格没 cook 进 pak 时，退回 1.0.0 的 40km 平面 + 跟随相机，保证不出黑洞。
            FVector ViewLoc = FVector::ZeroVector;
            if (APlayerCameraManager* PCM = UGameplayStatics::GetPlayerCameraManager(World, 0))
            {
                ViewLoc = PCM->GetCameraLocation();
            }
            else if (APawn* Pawn = UGameplayStatics::GetPlayerPawn(World, 0))
            {
                ViewLoc = Pawn->GetActorLocation();
            }
            else
            {
                return;
            }
            constexpr double Step = 200000.0;   // 2km 吸附
            const double AnchorX = FMath::FloorToDouble(ViewLoc.X / Step + 0.5) * Step;
            const double AnchorY = FMath::FloorToDouble(ViewLoc.Y / Step + 0.5) * Step;
            if (FMath::Abs(AnchorX - LastX) < 1.0 && FMath::Abs(AnchorY - LastY) < 1.0)
            {
                return;
            }
            if (SMC->Mobility != EComponentMobility::Movable)
            {
                SMC->SetMobility(EComponentMobility::Movable);
            }
            const double CurZ = SMA->GetActorLocation().Z;
            SMA->SetActorLocation(FVector(AnchorX, AnchorY, CurZ),
                /*bSweep=*/false, /*OutSweepHitResult=*/nullptr, ETeleportType::TeleportPhysics);
            LastX = AnchorX;
            LastY = AnchorY;
            {
                static double LastWarn = 0.0;
                const double T = FPlatformTime::Seconds();
                if (T - LastWarn > 10.0)
                {
                    LastWarn = T;
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPEnv] ocean sphere MISSING (%s) -> fallback to 40km plane following camera"),
                        GSEPOceanSphereMeshPath);
                }
            }
            return;
        }

        if (SMC->Mobility != EComponentMobility::Movable)
        {
            SMC->SetMobility(EComponentMobility::Movable);
        }
        SMC->SetStaticMesh(Sphere);
        SMC->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        SMC->SetCastShadow(false);
        // OBJ 是以"米"的数值导入的（1 unit = 1cm）⇒ scale 100 才是真实的 ±400km。
        SMA->SetActorScale3D(FVector(GSEPOceanSphereScale, GSEPOceanSphereScale, GSEPOceanSphereScale));
        // 抛物面顶点在世界原点 ⇒ actor 放在 (0,0,海平面高度)，整片海面就是这个曲面。
        const double BaseZ = SMA->GetActorLocation().Z;
        SMA->SetActorLocation(FVector(0.0, 0.0, BaseZ),
            /*bSweep=*/false, /*OutSweepHitResult=*/nullptr, ETeleportType::TeleportPhysics);
        SMA->SetActorRotation(FRotator::ZeroRotator, ETeleportType::TeleportPhysics);
        SMA->Tags.AddUnique(GSEPOceanSphereTag);
        LastX = 0.0;
        LastY = 0.0;
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPEnv] ocean sphere installed: %s x%.0f at z=%.0f (one mesh, curvature R=6371km, span 800km)"),
            *Sphere->GetName(), GSEPOceanSphereScale, BaseZ);
    }


    // ======================================================================= //
    // 地平线"白线"
    // ======================================================================= //
    // 一手定位（今天 16:20 截图的逐像素扫描，不是猜）：
    //   y≤323 天空 (202,202,194) 暖灰 → y=325 一步跳到 (237,238,240)
    //   → y=326..341 恒定 (236,241,245) **纯白 16px** → y=342 一步掉到 (120,155,192) 海蓝。
    //   即：这不是任何渐变，而是**上下都硬切的一段独立亮带**，横贯整幅。
    //
    //   形态判定：它贴在"海面最上边缘"上、且在**天空那一侧**。海面只有 200km
    //   （5×5 拼块 × 40km），而相机飞高后视距 √(2Rh) 迅速越过 100km：
    //     h=1km → 113km、h=3km → 195km、h=5km → 252km、h=10km → 357km。
    //   海面覆盖不到地平线 ⇒ 中间露出一段"大气低角度亮带"，飞得越高露得越宽。
    //   这正是，也解释了为什么改水面材质参数毫无反应
    //   （它根本不在水面像素上 —— 日志里 24 块海面每块都 `flat-water verify`
    //     confirm 参数写进去了、MID 也是新建的，结果画面不变，说明问题不在水）。
    //
    //   为什么它比天空还亮：UE 的 SkyAtmosphere 对**有深度**的像素走 Aerial Perspective
    //   （按光程累积散射），对**天空像素**（DeviceZ == FarDepthValue）强制 scale=1.0
    //   （引擎一手：Shaders/Private/SkyAtmosphere.usf:1044）。11-28 为消白雾把
    //   Rayleigh 压到 0.05、Mie 压到 0.02 之后，100km 处海面的大气散射几乎为零 ⇒
    //   海面保持本色（深蓝）；而天空方向光程无限长、饱和成白 ⇒ 两者硬切。
    //
    //   ★正解：只放大"**有深度像素**"的大气光程 —— AerialPespectiveViewDistanceScale
    //   （USkyAtmosphereComponent，默认 1.0；shader 里乘在 Extinction 的 dt 上，
    //    天空像素被强制 1.0 所以天顶/太阳完全不受影响）。
    //   放大后：60~100km 处海面按距离被大气吃掉、颜色收敛到该方向的天空色 ⇒
    //   几何边缘那道硬切自然消失；5km 内海面几乎不变（仍是墨蓝）。
    //   运行时就能写（SetAerialPespectiveViewDistanceScale），**不需要重新 cook**。
    //   ★控制台可现场微调：`SEP.AerialScale 1`（原样，默认）/ `3` / `6`（更早发白）。
    //   ★★11-29 16:45 实测归零：把默认 3.0 跑过一轮，
    //     **画面完全没变化** ⇒ 白带不是大气透视，是 HeightFog 的常量雾色（见 SEPApplyFog 的
    //     定位说明）。所以默认改回 **1.0**（不改原行为），只把旋钮留给现场实验。
    static float GSEPAerialScale = 1.0f;
    static bool  bGSEPAerialDumped = false;

    // ★★11-29 17:12 "还是有白带。能不能从玩家视角去做，就像现实中那样 ——
    //   海平面的线下沉，地平线也跟着下沉，天空的分界线也跟着下沉。"
    //
    //   一手数据（日志 `[SEPAtmo] radius=6360.0km height=60.0km multi=1.000 ray=0.050 mie=0.020`）：
    //   11-28 为压"地平线白雾"，把 Rayleigh 压到 **0.05**、Mie 压到 **0.02**（默认各 1.0）。
    //   这一压把**大气透视整条链路也压没了** —— 远处海面的光穿过 100km 空气本该被散射
    //   成天空色，散射系数只剩 2~5% ⇒ 海面到地平线仍是本色深蓝 ⇒ 和天空硬切。
    //   （这也解释了上一轮把 AerialPespectiveViewDistanceScale 拉到 3/6 为什么毫无变化：
    //     光程放大再多，散射系数是 0 就还是 0。）
    //
    //   现实里"海天相接"就是大气散射造成的：越远的海面，视线穿过的空气越多，
    //   颜色越接近那一方向的天空。所以正解是**把散射还给大气**，让海面自己在视距尽头
    //   溶进天空 —— 这正好就是，是同一个物理现象。
    //
    //   数值取"够用就好"：Rayleigh 0.25（天空有蓝、地平线偏浅但不糊），
    //   Mie 0.06（一点点低空雾感，压住过曝的太阳光晕）。
    //   现场可调：`SEP.Atmo 0.25 0.06`（越大越早溶进天空，但也越朦胧）。
    //   ★★17:20 像素实测：
    //     y≤372 天空 (175,178,170) → y=375 **一步跳到 (191,196,196)** → y=405 起渐暗到海面深蓝。
    //     那条"白带"比天空还亮 60，上边缘是单像素硬切 ⇒ 它是**远处海面的掠射反光**，
    //     在视线与海面平行处一条线收束（地平线），不是雾、不是独立的天空亮带。
    //     要让它消失只有一个物理正确的办法：让大气消光把远处海面（连同它的高光）洗成天空色。
    //     Rayleigh 0.05 时 100km 光程的消光不到 5% ⇒ 洗不掉；用 0.45 时约 30~35%，足够溶。
    //   ★★17:30 （Rayleigh 0.45 / Mie 0.10 那版）。
    //     Mie 是"白雾/光晕"的主因（前向散射，直接糊一层白），Rayleigh 主要给蓝天。
    //     所以 Mie 砍得更狠：0.10 -> 0.035；Rayleigh 0.45 -> 0.30（保留一点蓝和气厚度）。
    //     目标：远处海面仍能被消光洗向天空色（0.30 在 100km 光程仍有 ~22%），但天空不发白。
    //   ★★11-30 05:40 （截图逐像素：全屏 (129,147,143)~(154,156,122)，
    //     从上到下几乎没有梯度、也没有地平线 ⇒ 这是**大气散射把整幅画面糊平**，不是雾）。
    //     上一版 0.30/0.035 是按"远处海面要溶进天空"算的，代价是整片天空被洗灰。
    //     调用方实测口径优先：先保"看得清"，白带问题改由海面自身的掠射反光 + 雾封顶处理。
    //     回调到 0.18 / 0.012：100km 仍有 ~13% 消光（够柔化地平线），但天顶的蓝能透出来。
    //     现场仍可用 `SEP.Atmo <ray> <mie>` 实时对比。
    //   ★★11-30 06:35 （截图逐像素：天顶 (79,108,123)
    //     灰青、地平线 (126,148,145)，整幅几乎没有蓝色；太阳周围一大团白晕）。
    //     ★根因不是"雾"，是我把 Rayleigh 压低导致的：**Rayleigh 才是天空蓝色的来源**。
    //     0.30 → 0.18 → 0.12 一路压，蓝色被压没了，剩下的就是灰白 —— 越压越像雾天。
    //     真正会造成"白雾/光晕"的是 Mie（前向散射），它已经压到 0.006（原版 1.0 的 0.6%）。
    //     所以这一步只动 Rayleigh：0.12 → **1.0（引擎原始值）**，把蓝天还回去；
    //     灰天底下的白云对比会立刻拉开，"看不清云"随之解决。Mie 保持 0.006 不动。
    //   ★★11-30 07:40 **"天空整片橙褐"的真凶：RayleighScatteringScale 被我写成了 1.0（实际是 30 倍）**
    //     一手（引擎 SkyAtmosphereComponent.cpp:106-112 构造默认值）：
    //       const FLinearColor RayleightScatteringRaw = (0.005802, 0.013558, 0.033100);
    //       RayleighScattering      = Raw * (1 / Raw.B);   // 归一化后的"基色"（B=1）
    //       RayleighScatteringScale = Raw.B;               // = **0.0331** ← 真实值藏在这里
    //       MieScatteringScale      = 0.003996
    //     ⇒ `RayleighScatteringScale` 不是"倍率，1=标准"，它本身就是散射系数（1/km），
    //       地球标准值 0.0331。上面 06:35 那一步把它当倍率写成 1.0，
    //       等于**把大气密度加到 30 倍（≈金星大气）**：
    //         · 太阳光在任何高度都被超厚大气反复散射+吸收 ⇒ 天空只剩橙红的长波；
    //         · 亮度暴涨后被 ACES 压到同一个高光平台 ⇒ 无渐变、无太阳盘、无地平线光晕；
    //         · 与雾/云/月光统统无关 ⇒ 所以前面拆云、压雾、关月光全都"没效果"。
    //     全部实测现象一次对齐。回归引擎默认：Rayleigh 0.0331 / Mie 0.003996。
    static float GSEPRayleigh = 0.0331f;
    static float GSEPMie      = 0.003996f;

    static void SEPApplyAtmosphereTuning(UWorld* World)
    {
        if (!World)
        {
            return;
        }
        static TWeakObjectPtr<USkyAtmosphereComponent> AtmoComp;
        static double LastScan = -999.0;
        const double Now = FPlatformTime::Seconds();

        if (!AtmoComp.IsValid())
        {
            if (Now - LastScan < 2.0)
            {
                return;
            }
            LastScan = Now;

            UClass* Cls = ASkyAtmosphere::StaticClass();
            TArray<AActor*> Atmos;
            UGameplayStatics::GetAllActorsOfClass(World, Cls, Atmos);
            for (AActor* A : Atmos)
            {
                if (!IsValid(A) || A->GetWorld() != World)
                {
                    continue;
                }
                if (USkyAtmosphereComponent* C = Cast<USkyAtmosphereComponent>(
                        A->GetComponentByClass(USkyAtmosphereComponent::StaticClass())))
                {
                    AtmoComp = C;
                    break;
                }
            }
            if (!AtmoComp.IsValid())
            {
                return;
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPAtmo] sky atmosphere component cached"));
        }

        USkyAtmosphereComponent* AC = AtmoComp.Get();
        if (!AC || AC->GetWorld() != World)
        {
            AtmoComp = nullptr;
            return;
        }

        // ★★17:30 。
        //   排查：这一版把 Rayleigh 从 0.05 提到 0.30~0.45，**大气透视是全局的**，
        //   不区分水上水下 —— 水下看远处的海床，那些有深度的像素同样被大气散射
        //   染成天空色 ⇒ `SEP_UnderwaterPP` 那层青绿被一点点洗掉 = "颜色没变/又没了"。
        //   引擎一手（SkyAtmosphere.usf:1044）：AerialPespectiveViewDistanceScale 只作用于
        //   `DeviceZ != FarDepthValue` 的像素，天空不受影响 —— 正好可以"水下关掉、水上打开"。
        //   水里没有大气透视这一说（视线穿过的是水，不是空气），所以水下取 0.03 是对的。
        const float WantAerial = Cycle::bUnderwaterFogBoost ? 0.03f : GSEPAerialScale;
        if (!FMath::IsNearlyEqual(AC->AerialPespectiveViewDistanceScale, WantAerial, 0.01f))
        {
            const float Was = AC->AerialPespectiveViewDistanceScale;
            AC->SetAerialPespectiveViewDistanceScale(WantAerial);
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPAtmo] AerialPespectiveViewDistanceScale %.2f -> %.2f (%s)"),
                Was, WantAerial, Cycle::bUnderwaterFogBoost ? TEXT("underwater: aerial off") : TEXT("on surface"));
        }

        // ★★11-29 17:12 把散射还给大气（地图资产里是 0.05 / 0.02，形同没有大气）。
        //   幂等：变了才写，写完不再刷日志。
        // 容差按"相对 5%"给：0.0331 的标准值上，旧的 0.005 容差相当于 15%，会把写入判成"没变"
        if (!FMath::IsNearlyEqual(AC->RayleighScatteringScale, GSEPRayleigh,
                                  FMath::Max(0.0002f, GSEPRayleigh * 0.05f)))
        {
            const float Was = AC->RayleighScatteringScale;
            AC->SetRayleighScatteringScale(GSEPRayleigh);
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPAtmo] RayleighScatteringScale %.4f -> %.4f (engine default 0.0331 = 1x Earth atmosphere)"),
                Was, GSEPRayleigh);
        }
        if (!FMath::IsNearlyEqual(AC->MieScatteringScale, GSEPMie,
                                  FMath::Max(0.00005f, GSEPMie * 0.05f)))
        {
            const float Was = AC->MieScatteringScale;
            AC->SetMieScatteringScale(GSEPMie);
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPAtmo] MieScatteringScale %.5f -> %.5f"), Was, GSEPMie);
        }

        // ★★11-30 07:25 **天空整片橙褐的真凶候选：大气的 TransformMode + actor 位置**
        //   日志实测本图：SkyAtmosphere_0 在 Z=100000uu(=1000m)，SkyLight_0 在 Z=2100000uu(=21km)，
        //   而玩家所在的海面在 Z≈0。
        //   一手（SkyAtmosphereComponent.h:35）三种模式：
        //     0 PlanetTopAtAbsoluteWorldOrigin   行星表面 = 世界原点，**组件位置无关** ← 唯一安全
        //     1 PlanetTopAtComponentTransform    行星表面 = 组件位置 ⇒ 玩家在 Z≈0 就沉进地壳 1km
        //     2 PlanetCenterAtComponentTransform 行星中心 = 组件位置 ⇒ 玩家离地心仅 1km，深在地幔
        //   ⇒ 只要不是 0，向上看到的就不是大气，而是"从星球内部往外看"，输出是一片
        //     均匀、无渐变、无太阳、无云的底色 —— 与截图（整片橙褐）完全一致；
        //     也解释了为什么改 Rayleigh/Mie/雾/云 全都不动它。
        //   幂等：值已经对了就不写、不刷日志。
        {
            void* ModeAddr = nullptr;
            if (FEnumProperty* EP = FindFProperty<FEnumProperty>(AC->GetClass(), TEXT("TransformMode")))
            {
                ModeAddr = EP->ContainerPtrToValuePtr<void>(AC);
            }
            else if (FByteProperty* MP = FindFProperty<FByteProperty>(AC->GetClass(), TEXT("TransformMode")))
            {
                ModeAddr = MP->ContainerPtrToValuePtr<void>(AC);
            }
            if (ModeAddr)
            {
                // ESkyAtmosphereTransformMode 底层类型是 uint8（头文件一手），直接按字节读改写
                const uint8 WasMode = *(uint8*)ModeAddr;
                if (WasMode != 0)
                {
                    *(uint8*)ModeAddr = 0;
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPAtmo] TransformMode %d -> 0 (PlanetTopAtAbsoluteWorldOrigin); other modes put the player INSIDE the planet"),
                        (int32)WasMode);
                }
            }
            if (AActor* AtmoActor = AC->GetOwner())
            {
                if (!AtmoActor->GetActorLocation().IsNearlyZero(1.0))
                {
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPAtmo] atmosphere actor '%s' moved %s -> origin"),
                        *AtmoActor->GetName(), *AtmoActor->GetActorLocation().ToCompactString());
                    AtmoActor->SetActorLocation(FVector::ZeroVector);
                }
            }
        }

        if (!bGSEPAerialDumped)
        {
            bGSEPAerialDumped = true;
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPAtmo] radius=%.1fkm height=%.1fkm multi=%.3f ray=%.3f mie=%.3f mieAbs=%.3f aniso=%.2f abs=%.3f | aerial=%.2f startDepth=%.2f fogContrib=%.2f"),
                AC->BottomRadius, AC->AtmosphereHeight, AC->MultiScatteringFactor,
                AC->RayleighScatteringScale, AC->MieScatteringScale, AC->MieAbsorptionScale,
                AC->MieAnisotropy, AC->OtherAbsorptionScale,
                AC->AerialPespectiveViewDistanceScale, AC->AerialPerspectiveStartDepth,
                AC->HeightFogContribution);

            // ★★11-30 07:00 **全参数 dump**（—— 不再让玩家试错，
            //   一次进游戏把所有输入量打到日志里，离线定位"晴天 10:30、太阳 45°、天空整片橙褐"）。
            //   全部走反射读取：SDK 与运行时类布局不一致时，直接访问成员可能读到错位数据/崩，
            //   反射按属性名查，属性不存在只打 <missing>，绝不崩。
            auto DumpColorProp = [AC](const TCHAR* PropName)
            {
                if (FStructProperty* SP = FindFProperty<FStructProperty>(AC->GetClass(), PropName))
                {
                    if (SP->Struct == TBaseStructure<FLinearColor>::Get())
                    {
                        const FLinearColor* V = SP->ContainerPtrToValuePtr<FLinearColor>(AC);
                        UE_LOG(LogSEPEnv, Warning,
                            TEXT("[SEPAtmoDump] %s = (%.4f, %.4f, %.4f)"),
                            PropName, V->R, V->G, V->B);
                        return;
                    }
                    // ★GroundAlbedo 是 FColor（不是 FLinearColor）—— 上一版只认 FLinearColor，
                    //   把它误打成 <missing>，白丢了"地壳颜色"这条最关键的线索。
                    if (SP->Struct == TBaseStructure<FColor>::Get())
                    {
                        const FColor* C = SP->ContainerPtrToValuePtr<FColor>(AC);
                        const FLinearColor L = FLinearColor::FromSRGBColor(*C);
                        UE_LOG(LogSEPEnv, Warning,
                            TEXT("[SEPAtmoDump] %s = sRGB(%d,%d,%d) linear(%.4f, %.4f, %.4f)"),
                            PropName, (int32)C->R, (int32)C->G, (int32)C->B, L.R, L.G, L.B);
                        return;
                    }
                }
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPAtmoDump] %s = <missing>"), PropName);
            };
            // 散射基色：scale 只是倍率，基色偏了 scale=1 也没蓝天
            DumpColorProp(TEXT("RayleighScattering"));
            DumpColorProp(TEXT("MieScattering"));
            DumpColorProp(TEXT("MieAbsorption"));
            DumpColorProp(TEXT("Absorption"));
            DumpColorProp(TEXT("OtherAbsorption"));
            DumpColorProp(TEXT("GroundAlbedo"));
            // 天空整体亮度倍率（非物理光照单位下对齐天空亮度的唯一正确旋钮）
            DumpColorProp(TEXT("SkyLuminanceFactor"));
            DumpColorProp(TEXT("SkyAndAerialPerspectiveLuminanceFactor"));

            auto DumpFloatProp = [AC](const TCHAR* PropName)
            {
                if (FFloatProperty* FP = FindFProperty<FFloatProperty>(AC->GetClass(), PropName))
                {
                    UE_LOG(LogSEPEnv, Warning, TEXT("[SEPAtmoDump] %s = %.4f"),
                        PropName, FP->GetPropertyValue_InContainer(AC));
                    return;
                }
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPAtmoDump] %s = <missing>"), PropName);
            };
            DumpFloatProp(TEXT("RayleighExponentialDistribution"));
            DumpFloatProp(TEXT("MieExponentialDistribution"));
            DumpFloatProp(TEXT("MieAbsorptionScale"));

            // 枚举属性在 UE5 是 FEnumProperty（底层 uint8），上一版只查 FByteProperty 所以误报
            // <missing>；这里按字节读，打印的是"纠正之后"的值（纠正前的原始值见 [SEPAtmo] TransformMode N -> 0）
            if (FEnumProperty* EP = FindFProperty<FEnumProperty>(AC->GetClass(), TEXT("TransformMode")))
            {
                if (const void* ModeAddr = EP->ContainerPtrToValuePtr<void>(AC))
                {
                    UE_LOG(LogSEPEnv, Warning, TEXT("[SEPAtmoDump] TransformMode = %d (0=planetTop@worldOrigin)"),
                        (int32)*(const uint8*)ModeAddr);
                }
            }
            else
            {
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPAtmoDump] TransformMode = <no enum property>"));
            }
            DumpFloatProp(TEXT("TransmittanceMinLightElevationAngle"));
            DumpFloatProp(TEXT("BottomRadius"));
            DumpFloatProp(TEXT("AtmosphereHeight"));

            // 相机真实高度：配合 TransformMode 判断"玩家是否站在星球内部"
            if (APlayerController* PC0 = World->GetFirstPlayerController())
            {
                if (APlayerCameraManager* CM = PC0->PlayerCameraManager)
                {
                    const FVector CamLoc = CM->GetCameraLocation();
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPAtmoDump] camera loc=(%.0f, %.0f, %.0f) upZ=%.0f"),
                        CamLoc.X, CamLoc.Y, CamLoc.Z,
                        (double)(CamLoc.Z - AC->GetOwner()->GetActorLocation().Z));
                }
            }

            // 太阳光实色：若这里不是近白，整片天空的散射就必然是暖色（Rayleigh 只放大不染色）
            TArray<AActor*> DumpLights;
            UGameplayStatics::GetAllActorsOfClass(World, ADirectionalLight::StaticClass(), DumpLights);
            for (AActor* L : DumpLights)
            {
                if (!IsValid(L)) continue;
                UDirectionalLightComponent* LC = Cast<UDirectionalLightComponent>(
                    L->GetComponentByClass(UDirectionalLightComponent::StaticClass()));
                if (!LC) continue;
                FBoolProperty* AtmoSun = FindFProperty<FBoolProperty>(LC->GetClass(), TEXT("bAtmosphereSunLight"));
                // AtmosphereSunLightIndex 在不同引擎版本可能是 int32 或 uint8 —— 两种都认，避免读错宽度
                int32 SunIdxVal = -999;
                if (FIntProperty* IP = FindFProperty<FIntProperty>(LC->GetClass(), TEXT("AtmosphereSunLightIndex")))
                {
                    SunIdxVal = IP->GetPropertyValue_InContainer(LC);
                }
                else if (FByteProperty* BP2 = FindFProperty<FByteProperty>(LC->GetClass(), TEXT("AtmosphereSunLightIndex")))
                {
                    SunIdxVal = (int32)BP2->GetPropertyValue_InContainer(LC);
                }
                const FLinearColor Col = LC->GetLightColor();
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPAtmoDump] light '%s' color=(%.3f,%.3f,%.3f) inten=%.3f atmoSun=%d idx=%d"),
                    *L->GetName(), Col.R, Col.G, Col.B, LC->Intensity,
                    (AtmoSun && AtmoSun->GetPropertyValue_InContainer(LC)) ? 1 : 0,
                    SunIdxVal);
            }

            // 天光：RealTimeCapture 会把天空颜色烘进环境光，颜色/强度不对也会整体偏色
            TArray<AActor*> DumpSkies;
            UGameplayStatics::GetAllActorsOfClass(World, ASkyLight::StaticClass(), DumpSkies);
            for (AActor* S : DumpSkies)
            {
                if (!IsValid(S)) continue;
                USkyLightComponent* SC = Cast<USkyLightComponent>(
                    S->GetComponentByClass(USkyLightComponent::StaticClass()));
                if (!SC) continue;
                const FLinearColor Col = SC->GetLightColor();
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPAtmoDump] skylight '%s' color=(%.3f,%.3f,%.3f) inten=%.3f rtc=%d"),
                    *S->GetName(), Col.R, Col.G, Col.B, SC->Intensity,
                    SC->IsRealTimeCaptureEnabled() ? 1 : 0);
            }

            // 引擎侧总开关：曝光/色调映射/雾/云 —— 这几个决定了"天空被染成什么色"
            auto DumpCVarF = [](const TCHAR* Name)
            {
                IConsoleVariable* CV = IConsoleManager::Get().FindConsoleVariable(Name);
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPAtmoDump] cvar %s = %s"),
                    Name, CV ? *FString::SanitizeFloat(CV->GetFloat()) : TEXT("<missing>"));
            };
            DumpCVarF(TEXT("r.DefaultFeature.AutoExposure"));
            DumpCVarF(TEXT("r.EyeAdaptation.ExposureCompensation"));
            DumpCVarF(TEXT("r.Tonemapper.Quality"));
            DumpCVarF(TEXT("r.VolumetricFog"));
            DumpCVarF(TEXT("r.VolumetricCloud"));
            DumpCVarF(TEXT("r.Fog"));
            DumpCVarF(TEXT("r.SkyAtmosphere"));
            DumpCVarF(TEXT("r.LightUnits"));
        }
    }

    /** SEP.AerialScale <float>：现场对比"地平线白带"用。1 = 原样，越大远处海面越早融进天空。 */
    static FAutoConsoleCommandWithWorldAndArgs GSEPCmdAerialScale(
        TEXT("SEP.AerialScale"),
        TEXT("Set SkyAtmosphere AerialPespectiveViewDistanceScale (default 1.0). Larger => far ocean absorbs more aerial perspective. Usage: SEP.AerialScale 3"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& Args, UWorld* World)
            {
                if (Args.Num() > 0)
                {
                    GSEPAerialScale = FMath::Clamp(FCString::Atof(*Args[0]), 0.05f, 20.f);
                }
                bGSEPAerialDumped = false;
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPAtmo] requested aerial scale = %.2f"), GSEPAerialScale);
                SEPApplyAtmosphereTuning(World);
            }));

    /** SEP.Atmo <ray> <mie>：现场调"海面多早溶进天空"。ray 越大远处海面越早发浅。
     *  例：`SEP.Atmo 0.25 0.06`（默认）/ `SEP.Atmo 0.5 0.15`（更早融合、更朦胧）/
     *      `SEP.Atmo 0.05 0.02`。 */
    static FAutoConsoleCommandWithWorldAndArgs GSEPCmdAtmo(
        TEXT("SEP.Atmo"),
        TEXT("Set SkyAtmosphere Rayleigh/Mie scattering scale (default 0.25 / 0.06). Usage: SEP.Atmo 0.25 0.06"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& Args, UWorld* World)
            {
                if (Args.Num() > 0)
                {
                    GSEPRayleigh = FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 3.f);
                }
                if (Args.Num() > 1)
                {
                    GSEPMie = FMath::Clamp(FCString::Atof(*Args[1]), 0.f, 3.f);
                }
                bGSEPAerialDumped = false;
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPAtmo] requested ray=%.3f mie=%.3f"), GSEPRayleigh, GSEPMie);
                SEPApplyAtmosphereTuning(World);
            }));

    /** SEP.FogMax <0..1>：现场对比"地平线白带"用。晴天默认 0.22；1 = 回到旧行为（远景被雾染满）。 */
    static FAutoConsoleCommand GSEPCmdFogMax(
        TEXT("SEP.FogMax"),
        TEXT("Set height fog max opacity (default 0.22 clear / 1.0 foggy; 1 = old white-band behaviour). Usage: SEP.FogMax 0.22"),
        FConsoleCommandWithArgsDelegate::CreateStatic(
            [](const TArray<FString>& Args)
            {
                if (Args.Num() < 1)
                {
                    UE_LOG(LogSEPEnv, Warning, TEXT("[SEPFogWx] usage: SEP.FogMax <0..1> (now %.2f)"),
                        Cycle::TgtFogMaxOpacity);
                    return;
                }
                Cycle::TgtFogMaxOpacity = FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 1.f);
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPFogWx] override FogMaxOpacity target = %.2f"),
                    Cycle::TgtFogMaxOpacity);
            }));

    // ★11-29 14:44
    //   ① "从中心向外扩散 35km 是安全区，35km 外是危险区【扣血】"
    //   ② "水下扣血的开启"
    //   中心 = 地图原点 (0,0)（平台/出生点就在原点）。35km = 3,500,000 uu。
    //   离得越远越疼：35km 处 4 HP/s，到 40km 起封顶 12 HP/s；水面/水下、水上/水下同样生效
    //   。
    //   伤害走 ApplyEnvDamage —— 它就是原版伤害流水线，受击红屏、死亡回城全部自动生效。
    static constexpr double GSEPSafeRadiusUU = 3500000.0;   // 35km
    static constexpr float  GSEPEnvTickSeconds = 0.1f;      // 与 Update 的定时器周期一致

    void SEPUpdateDangerZone(UWorld* World, APawn* Pawn)
    {
        if (!Pawn || !World)
        {
            return;
        }
        const FVector P = Pawn->GetActorLocation();
        const double R = FMath::Sqrt(P.X * P.X + P.Y * P.Y);
        if (R <= GSEPSafeRadiusUU)
        {
            return;
        }
        // 距离越远伤害越高：0~5km 外溢区间线性 4→12 HP/s。
        const double Over = R - GSEPSafeRadiusUU;
        const float DPS = 4.f + static_cast<float>(FMath::Min(Over / 500000.0, 1.0)) * 8.f;
        ApplyEnvDamage(Pawn, DPS * GSEPEnvTickSeconds);

        // 屏幕警告（固定 Key：每 0.1s 刷新同一条，不会刷屏）。
        if (GEngine)
        {
            GEngine->AddOnScreenDebugMessage(
                /*Key=*/0x5E901, /*TimeToDisplay=*/0.15f, FColor(255, 92, 64),
                FString::Printf(TEXT("危险区：距中心 %.1f km（安全区 35 km），正在受伤"),
                    R / 100000.0),
                /*bNewerOnTop=*/false, FVector2D(1.6f, 1.6f));
        }
    }
}

void USEPEnvironmentSubsystem::Update()
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return;
    }

    // ★★11-26 02:59 双保险：世界一换就立刻作废全部跨世界缓存。
    //   即使将来有人把 SEPInitNightActors 挪到 SEPUpdateNight 之后，这里也能挡住
    //   "拿旧世界的野指针做 IsValid()" 这条必崩路径。
    //   判据用弱指针 TWeakObjectPtr<UWorld>：旧世界销毁后自动失效，比较安全。
    if (!Cycle::NightActorsInitWorld.IsValid() || Cycle::NightActorsInitWorld.Get() != World)
    {
        SEPClearWorldCaches();
    }

    if (!bIsSEPMap)
    {
        return;
    }

    // ★草叶禁燃兜底：每 1 秒扫一次世界里的燃料生成器，清掉草叶燃料类。
    //   覆盖进图那一刻还没 spawn / 读档晚生成 / 新建的实例 —— 玩家只能收草做生物质。
    {
        static double LastLeavesBanSweep = -100.0;
        const double NowSweep = World->GetTimeSeconds();
        if (NowSweep - LastLeavesBanSweep >= 1.0)
        {
            LastLeavesBanSweep = NowSweep;
            SEPBanLeavesInWorldInstances(World);
        }
    }

    // ★★2026-11-24 时钟+MPC 是骨架，其余都是挂件。
    //   时钟控件创建放最前 —— 即使后续挂件崩，时钟也必须先出现（可诊断）。
    //   ★2026-11-25 03:22 肥鱼：World 对象一律不 root；用前 IsValid + GetWorld()==当前World 双检，
    //     失效就重建（换图后旧控件属于旧 World，裸调用会读坏指针 0x1e31f0ba0）。
    const bool bWidgetOK = IsValid(AltitudeWidget) && AltitudeWidget->GetWorld() == World;
    if (!bWidgetOK)
    {
        if (IsValid(AltitudeWidget))
        {
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEnv] altitude widget stale (old world) -> recreate"));
        }
        AltitudeWidget = nullptr;
        if (APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0))
        {
            AltitudeWidget = CreateWidget<USEPSepAltitudeWidget>(PC, USEPSepAltitudeWidget::StaticClass());
            if (AltitudeWidget)
            {
                AltitudeWidget->AddToViewport(999);   // 顶层，盖在原版 HUD 上
                // ★2026-11-24 AddToViewport 后才注册 NativeTick（MyGCWidget 已有效）。
                AltitudeWidget->UpdateCanTick();
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEnv] altitude widget added to viewport (clock+height)"));
            }
            else
            {
                UE_LOG(LogSEPEnv, Error, TEXT("[SEPEnv] altitude widget create FAILED"));
            }
        }
    }
    // ★用前再双检一次（上面重建可能失败/换图中途失效）
    if (IsValid(AltitudeWidget) && AltitudeWidget->GetWorld() == World)
    {
        const double PawnZEarly = UGameplayStatics::GetPlayerPawn(World, 0)
            ? UGameplayStatics::GetPlayerPawn(World, 0)->GetActorLocation().Z : 0.0;
        AltitudeWidget->SEPUpdateAltitude(PawnZEarly);
    }

    // ★2026-11-24 环境周期：昼夜（太阳角度/强度/色温）+ 四季（天气参数）。
    // SEPDriveCloudMPC 已停用——它每0.1s覆盖MPC全部参数会和四季打架；
    // 且云动画由引擎 MaterialExpressionTime 自动驱动，不需外部写。
    SEPUpdateCycle(World, 0.1f);

    // ★11-29 —— 海面 Water Color 被压成近黑，
    //   近处俯视看不到反射 ⇒ 整片近海发黑。改回深蓝并按"别太黑"提亮一档（幂等，2s 节流）。
    SEPApplyOceanTint(World);

    // ★11-29 14:42 无限海面：水面平面跟随相机 XY（吸附 50m），边缘永远在 320km 外，
    //   看不到几何边 ⇒ 只剩大气收束出来的圆形地平线。
    SEPFollowOceanPlane(World);

    // ★11-29 16:40 地平线白带：只放大有深度像素的大气光程，让远处海面融进天空
    //   （详见 SEPApplyAtmosphereTuning 的一手定位说明）。
    SEPApplyAtmosphereTuning(World);

    // ★11-29 15:09
    //   收紧水下后处理体积的混合半径，出水面 2m 即彻底失效（水下观感不变）。
    SEPClampUnderwaterPPVolume(World);

    // Keep the SEP sky alive: re-assert the master cvar and the real-time
    // sky-light capture show-flag every tick so nothing can silently revert the
    // world to black mid-session.
    if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(
            TEXT("r.SkyAtmosphere")))
    {
        CVar->Set(1, ECVF_SetByCode);
    }
    if (UGameViewportClient* Viewport = World->GetGameViewport())
    {
        Viewport->EngineShowFlags.SetAtmosphere(true);
        Viewport->EngineShowFlags.SetSkyLighting(true);
    }

    APawn* Pawn = UGameplayStatics::GetPlayerPawn(World, 0);
    // ★11-29 02:58 心跳诊断：确认Update是否取到Pawn(每2秒),定位WaterEnter缺失
    {
        static double LastHb = -100.0;
        const double HNow = World->GetTimeSeconds();
        if (HNow - LastHb > 2.0)
        {
            LastHb = HNow;
            UE_LOG(LogSEPEnv, Warning, TEXT("[UpdateHb] bSEP=%d pawn=%d vol=%d"),
                bIsSEPMap ? 1 : 0, Pawn ? 1 : 0, VanillaWaterVolume ? 1 : 0);
        }
    }
    if (!Pawn)
    {
        return;
    }

    // 水面盒 BuildGun 通道轮询兜底：全息图销毁（换建筑/放完）后 0.1s 内
    // 收回 Block，防止刚放完抽水站立刻换个地基还能点海面的窗口。
    RefreshWaterSurfaceBox();

    const double PawnZ = Pawn->GetActorLocation().Z;

    // 实时显示高度/深度（时钟控件已在 Update 开头创建；这里只喂最新高度/诊断）。
    // ★双检：控件可能在上次喂数据后被 GC/换图，裸调用崩 0x1e31f0ba0。
    if (IsValid(AltitudeWidget) && AltitudeWidget->GetWorld() == World)
    {
        AltitudeWidget->SEPUpdateAltitude(PawnZ);

        // 诊断（指引）：便携矿机放置 = 准星往下 Visibility trace。
        // 从玩家相机沿准星方向打 ECC_Visibility，命中谁显示到屏幕第二行（黄字）。
        // · HitActor=探针/节点 → 探针 Visibility Block 生效（落点=探针顶面=统一高度，
        // 问题在落点取的高度）
        // · HitActor=岩石 → 射线已穿探针命中岩石（落点应随表面）
        // · 空 → 通道被滤（profile/object type）
        // （节点依旧是装饰）：手挖准星交互走**原版 Interact
        // 通道**，
        // 不是 Visibility ⇒ 这里**两条通道各打一枪**，一眼看出手挖 trace 命中的是谁。
        if (APlayerController* PC0 = UGameplayStatics::GetPlayerController(World, 0))
        {
            FVector CamLoc; FRotator CamRot;
            PC0->GetPlayerViewPoint(CamLoc, CamRot);
            const FVector Dir = CamRot.Vector();
            FHitResult Hit;
            FCollisionQueryParams QP(TEXT("SEPPortableMinerDiag"), /*bTraceComplex*/ false);
            FString DiagVis = TEXT("vis=none");
            if (World->LineTraceSingleByChannel(
                    Hit, CamLoc, CamLoc + Dir * 3000.f, ECC_Visibility, QP))
            {
                const FString ActorName = Hit.GetActor() ? Hit.GetActor()->GetName() : TEXT("none");
                const FString CompName = Hit.GetComponent() ? Hit.GetComponent()->GetName() : TEXT("none");
                DiagVis = FString::Printf(
                    TEXT("vis=%s/%s@%.0f"), *ActorName, *CompName, Hit.ImpactPoint.Z);
            }
            FString DiagInteract = TEXT("int=none");
            if (World->LineTraceSingleByChannel(
                    Hit, CamLoc, CamLoc + Dir * 3000.f, ECC_GameTraceChannel13, QP))
            {
                const FString ActorName = Hit.GetActor() ? Hit.GetActor()->GetName() : TEXT("none");
                const FString CompName = Hit.GetComponent() ? Hit.GetComponent()->GetName() : TEXT("none");
                DiagInteract = FString::Printf(
                    TEXT("int=%s/%s@%.0f"), *ActorName, *CompName, Hit.ImpactPoint.Z);
            }
            AltitudeWidget->SEPShowDiag(FString::Printf(
                TEXT("diag %s | %s"), *DiagVis, *DiagInteract));
        }
    }

    // 定：整个海洋要的是真实的水+在水中可以游泳，走原版的游泳姿势。
    // 做法见 CreateWaterVolume()：给角色根组件挂一个 bWaterVolume=true 的
    // APhysicsVolume -> 引擎 UCharacterMovementComponent::PhysicsVolumeChanged 自动
    // SetMovementMode(MOVE_Swimming) -> 原版游泳动画/阻尼/出水跳跃全部自动生效，
    // 我们一行动画代码都不用写。这里只负责进出水判定和按跳跃上浮。
    UpdateWaterState(Pawn);

    if (PawnZ > CeilingHeightUU)
    {
        ApplyEnvDamage(Pawn, AltitudeDamagePerTick);
        return;
    }

    // 定：海平面以下 100m（FloorHeightUU = 90000 uu）开始持续扣血。
    // 背景：海床顶面现在在 -200m（SeabedTopUU），所以潜到海床会持续待在扣血区
    // —— 深海是危险区，要快速上浮。板子外面是空 Level，掉出去无限下坠也照样扣血。
    // 原版能靠 Landscape + KillZ 兜住，我们没有地形，用持续掉血代替：
    // 血掉光走原版死亡流程，自动回城。若要海床本身安全，把 FloorHeightUU 调到 -200m 以下。
    // ★11-29 14:44 —— .h 里的 DepthDamagePerTick 原本是 0（关闭）。
    //   改 .h 的默认值会触发本机 UHT 过时的 C2143（.h 类成员不能动），所以在这里用文件级常量打开：
    //   0.5 / 0.1s = **5 HP/s**（满血 100 需要 20 秒耗尽，够玩家察觉并上浮）。
    //   想关掉就把它设 0；想更狠/更松直接改这个数。
    static constexpr float GSEPDepthDamagePerTick = 0.5f;
    if (PawnZ < FloorHeightUU)
    {
        if (!bLoggedDepthDamage)
        {
            bLoggedDepthDamage = true;
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPEnv] below floor: z=%.0f uu (< %.0f) -> depth damage %.1f per tick"),
                PawnZ, FloorHeightUU, GSEPDepthDamagePerTick);
        }
        ApplyEnvDamage(Pawn, GSEPDepthDamagePerTick);
    }

    // ★11-29 14:44 35km 安全区 / 外侧危险区扣血（见 SEPUpdateDangerZone 的说明）。
    SEPUpdateDangerZone(World, Pawn);
}

void USEPEnvironmentSubsystem::CreateVehicleAirWalls(UWorld& World)
{
    // 定：地基与海平面相接处加空气墙，**只阻挡载具，其他一律不阻挡**。
    //
    // 为什么在 C++ 里建、而不是编辑器里摆 4 个 StaticMeshActor：
    // （verify_air_wall.log / gen_sea_map_fix12.log）在编辑器里给关卡里的
    // StaticMeshActor 设自定义碰撞响应，内存读回完全正确
    // （profile=Custom, VEHICLE=BLOCK, PAWN=IGNORE），但 **保存进 .umap 再读回来
    // 就退回 BlockAll（全 BLOCK）** —— 关卡 delta 序列化没把 BodyInstance 的
    // 自定义响应写进去。运行时创建的碰撞体不经过这层序列化，不会被吞。
    //
    // 为什么只开载具通道：`probe_vehicle_and_damage.py` 实读原版 CDO，
    // BP_WheeledVehicle / BP_Explorer 的 VehicleMesh 用的就是 ECC_Vehicle；
    // 玩家胶囊走 Pawn；轮子悬挂/自驾驶走 OC_VehicleWheelQuery。
    // => 全部 Ignore + 只把这三个载具通道开 Block，就是精确的只挡载具。
    const float Half    = PlatformHalfWidthUU;   // 2000 uu = 20 m（5 x 5 块 8 m 地基）
    const float Thick   = 60.f;                  // 墙厚 0.6 m
    const float Len     = 2.f * Half + Thick;    // 40.6 m，四角不留缝
    const float Height  = 600.f;                 // 高 6 m
    // +1km：改成相对海面（SeaSurfaceUU），不再硬编码绝对高度，抬高海图自动跟随。
    const float ZCenter = SeaSurfaceUU + 100.f;  // 海面上 1m => 盖住水面与平台顶(+0.5)

    struct FSideDef { FVector Loc; FVector Extent; };
    const FSideDef Sides[4] = {
        { FVector( Half + Thick * 0.5f, 0.f, ZCenter), FVector(Thick * 0.5f, Len * 0.5f, Height * 0.5f) },
        { FVector(-Half - Thick * 0.5f, 0.f, ZCenter), FVector(Thick * 0.5f, Len * 0.5f, Height * 0.5f) },
        { FVector(0.f,  Half + Thick * 0.5f, ZCenter), FVector(Len * 0.5f, Thick * 0.5f, Height * 0.5f) },
        { FVector(0.f, -Half - Thick * 0.5f, ZCenter), FVector(Len * 0.5f, Thick * 0.5f, Height * 0.5f) },
    };

    int32 Made = 0;
    for (int32 i = 0; i < 4; ++i)
    {
        const FSideDef& S = Sides[i];

        FActorSpawnParameters Params;
        Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        AActor* Holder = World.SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
        if (!Holder)
        {
            continue;
        }

        UBoxComponent* Box = NewObject<UBoxComponent>(
            Holder, *FString::Printf(TEXT("SEP_AirWall_%d"), i));
        if (!Box)
        {
            Holder->Destroy();
            continue;
        }

        Holder->SetRootComponent(Box);
        Box->SetBoxExtent(S.Extent, false);
        Box->RegisterComponent();
        Holder->SetActorLocation(S.Loc);

        // 先全部 Ignore，再只开三个载具通道 —— 只挡载具就靠这个顺序。
        // 通道号来源：工程 Config/DefaultEngine.ini 的 DefaultChannelResponses 明写
        // ECC_GameTraceChannel7 = "VehicleWheelQuery"
        // ECC_GameTraceChannel11 = "RailroadVehicle"
        // 不用 FactoryGame.h 里的 OC_VehicleWheelQuery / OC_RailroadVehicle 常量：
        // 那两个在这里只有声明、FactoryGame.dll 里没有对应导出符号 -> LNK2019。
        Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
        Box->SetCollisionObjectType(ECC_WorldStatic);
        Box->SetCollisionResponseToAllChannels(ECR_Ignore);
        Box->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Block);
        Box->SetCollisionResponseToChannel(ECC_GameTraceChannel7, ECR_Block);   // VehicleWheelQuery
        Box->SetCollisionResponseToChannel(ECC_GameTraceChannel11, ECR_Block);  // RailroadVehicle
        Box->SetHiddenInGame(true);

        ++Made;
    }

    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPEnv] vehicle air walls: %d/4 at half=%.0f uu "
             "(Block ECC_Vehicle+WheelQuery+RailroadVehicle only, everything else Ignore)"),
        Made, Half);
}

void USEPEnvironmentSubsystem::CreateSeabedSolid(UWorld& World)
{
    // ：海床（gen_sea_map.py 的 SEP_SeabedSolid Cube）在游戏里
    // 可以直接穿过去 —— 同一个坑：关卡 StaticMeshActor 的碰撞设置过不了 .umap
    // 序列化（编辑器里 set_actor_enable_collision(True)，存盘再读回来就变
    // NoCollision）。空气墙早就用运行时建 UBoxComponent绕开了这个坑，
    // 海床照抄：BeginPlay 时直接补一块 8km x 8km x 500m 的物理实心盒。
    //
    // 顶面 -200m（200m 深， 定：能看见底），底面 -700m，
    // 与 gen_sea_map.py 的 SEP_SeabedSolid 完全重合 —— 视觉上还是地图里那块 Cube，
    // 碰撞由这个运行时盒兜住，双保险，玩家能站在海底。
    //
    // 碰撞响应：全部 Block（BlockAll 行为）。只挡物理（Pawn/Vehicle），
    // 深度 trace 是 WorldStatic 通道 QueryOnly 也会命中它 —— 这正是抽水站
    // 深水判定要的（深度 = 200m = 必过）。BuildGun 也命中 = 玩家可以在
    // 海底上放东西，行为与原版地形一致。
    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    AActor* Holder = World.SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
    if (!Holder)
    {
        UE_LOG(LogSEPEnv, Error, TEXT("[SEPEnv] seabed holder spawn FAILED"));
        return;
    }

    UBoxComponent* Box = NewObject<UBoxComponent>(Holder, TEXT("SEP_SeabedSolid_Runtime"));
    if (!Box)
    {
        Holder->Destroy();
        UE_LOG(LogSEPEnv, Error, TEXT("[SEPEnv] seabed box component FAILED"));
        return;
    }

    Holder->SetRootComponent(Box);
    // 中心在顶面以下半厚处：顶面 = SeabedTopUU，底面 = SeabedTopUU - SeabedThickUU。
    Box->SetBoxExtent(
        FVector(SeabedHalfExtentUU, SeabedHalfExtentUU, SeabedThickUU * 0.5f), false);
    Box->RegisterComponent();
    Holder->SetActorLocation(FVector(0.f, 0.f, SeabedTopUU - SeabedThickUU * 0.5f));

    Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    Box->SetCollisionObjectType(ECC_WorldStatic);
    // 全通道 Block —— 这就是实体海底：玩家、载具、投射物都站得住/挡得住。
    Box->SetCollisionResponseToAllChannels(ECR_Block);
    Box->SetHiddenInGame(true);

    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPEnv] seabed solid runtime: 8km x 8km x %.0fm box at z=%.0f..%.0f uu "
             "(BlockAll, player can stand)"),
        SeabedThickUU / 100.f, SeabedTopUU - SeabedThickUU, SeabedTopUU);
}

void USEPEnvironmentSubsystem::CreateWaterVolume(UWorld& World)
{
    // 为什么不在地图里摆 AFGWaterVolume：AVolume 必须有 brush 几何才有判定范围，
    // 而 brush(UModel) 在运行时/Python 里都造不出来（Python 侧 CubeBuilder 未导出）。
    // 引擎的 USceneComponent::UpdatePhysicsVolume 又是靠**碰撞重叠查询**去找体积的
    // （SceneComponent.cpp:3141 ComponentOverlapMultiByChannel），没 brush 的 volume
    // 永远查不到。所以这里换个思路：建一个无 brush 的水体积，然后由我们手动把它
    // 塞给玩家根组件（SetPhysicsVolume），完全不依赖引擎的自动查找。
    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

    APhysicsVolume* Vol = World.SpawnActor<APhysicsVolume>(
        APhysicsVolume::StaticClass(), FTransform::Identity, Params);
    if (!Vol)
    {
        UE_LOG(LogSEPEnv, Error, TEXT("[SEPEnv] water volume spawn FAILED"));
        return;
    }

    Vol->bWaterVolume = true;
    Vol->Priority = 1.f;                       // 高于 DefaultPhysicsVolume(-1000000)
    Vol->SetActorEnableCollision(false);       // 没有几何，别让它参与任何碰撞
#if WITH_EDITOR
    Vol->SetActorLabel(TEXT("SEP_WaterVolume"));  // editor-only API, absent in Shipping
#endif
    WaterVolume = Vol;

    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPEnv] water volume created: bWaterVolume=1, z band %.0f..%.0f uu, half extent %.0f uu"),
        SeaFloorUU, SeaSurfaceUU, WaterHalfExtentUU);
}

void USEPEnvironmentSubsystem::CreateVanillaWaterVolume(UWorld& World)
{
    // 报原版建造【抽水站】放不了。
    //
    // 【一手依据】SDK Public/FGWaterVolume.h：
    // class AFGWaterVolume : public APhysicsVolume,
    // public IFGExtractableResourceInterface,
    // ... { bool mCanPlaceExtractor; ... }
    // 即原版把水当成一种**可采掘资源**（跟矿脉一样），抽水站的全息
    // （Public/Hologram/FGWaterPumpHologram.h，IsValidHitResult / TrySnapToExtractableResource）
    // 只会认实现了 IFGExtractableResourceInterface 的 actor。
    //
    // 【我们缺什么】地图里只有一张视觉平面 + 一个手搓的无 brush APhysicsVolume，
    // 两者都不是 AFGWaterVolume ⇒ 抽水站判定失败，直接放不了。
    //
    // 【做法】运行时 spawn 一个**原版** AFGWaterVolume（不是子类、不改原版代码），
    // 再手动给它挂一个薄盒碰撞体。原因：AVolume 的判定范围来自 brush，
    // 而 brush(UModel) 在运行时造不出来；不补碰撞体的话建造枪的 trace 打不到它。
    // 盒子的顶面贴着海平面（z=0），只对 BuildGun 通道 Block —— 等同于原版
    // 水面不能直接建造的行为，同时完全不挡玩家（游泳照常）。
    //
    // 顺带好处：AFGWaterVolume 也是原版水下后处理 / 水下音效的载体。
    AFGWaterVolume* Vol = nullptr;

    // 幂等：世界里已经有一个就用它，绝不复数叠。
    {
        TArray<AActor*> WaterVols;
        UGameplayStatics::GetAllActorsOfClass(&World, AFGWaterVolume::StaticClass(), WaterVols);
        if (WaterVols.Num() > 0)
        {
            Vol = Cast<AFGWaterVolume>(WaterVols[0]);
        }
    }

    if (!Vol)
    {
        FActorSpawnParameters Params;
        Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        Vol = World.SpawnActor<AFGWaterVolume>(
            AFGWaterVolume::StaticClass(),
            FTransform(FRotator::ZeroRotator, FVector(0.f, 0.f, SeaSurfaceUU - 200.f)),
            Params);
    }

    if (!Vol)
    {
        UE_LOG(LogSEPEnv, Error, TEXT("[SEPEnv] vanilla water volume spawn FAILED"));
        return;
    }

    Vol->SetActorEnableCollision(true);
    Vol->SetActorLocation(FVector(0.f, 0.f, SeaSurfaceUU - 200.f));
    // ★11-29 06:35 游泳姿势的前置：APhysicsVolume::bWaterVolume 必须为 true，
    //   否则 SetPhysicsVolume() 不会触发 CharacterMovement 的 MOVE_Swimming。
    //   原版 AFGWaterVolume 构造里应当已经是 true，这里反射兜一刀并打日志确认。
    if (FBoolProperty* WaterProp =
        FindFProperty<FBoolProperty>(APhysicsVolume::StaticClass(), TEXT("bWaterVolume")))
    {
        const bool bWas = WaterProp->GetPropertyValue_InContainer(Vol);
        if (!bWas)
        {
            WaterProp->SetPropertyValue_InContainer(Vol, true);
        }
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPEnv] water volume bWaterVolume was %d -> now %d (swimming)"),
            bWas ? 1 : 0, WaterProp->GetPropertyValue_InContainer(Vol) ? 1 : 0);
    }
    // 抽水站放不上实锤修复：`AFGWaterVolume::mCanPlaceExtractor`
    // 是 EditDefaultsOnly protected 成员（FGWaterVolume.h:139），运行时 spawn 的
    // volume 默认 false ⇒ 抽水站全息图命中 volume 后 `CanPlaceResourceExtractor()`
    // 返回 false ⇒ 判不能放。反射写 true（同节点储量兜底手法）。
    if (FBoolProperty* CanProp =
        FindFProperty<FBoolProperty>(Vol->GetClass(), TEXT("mCanPlaceExtractor")))
    {
        CanProp->SetPropertyValue_InContainer(Vol, true);
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPEnv] water volume mCanPlaceExtractor -> true (water pump can place)"));
    }
    else
    {
        UE_LOG(LogSEPEnv, Error,
            TEXT("[SEPEnv] mCanPlaceExtractor property not found on %s"),
            *Vol->GetClass()->GetName());
    }
    VanillaWaterVolume = Vol;

    // 碰撞体：顶面 z = SeaSurfaceUU，向下 4 m 厚。
    // 抽水站必须建造在深水区域实锤修复：抽水站全息图
    // `IsValidHitResult`/`TrySnapToExtractableResource` 判定脚下是 AFGWaterVolume
    // 的 trace 走 Visibility/World* 通道——之前只挡 BuildGun ⇒ trace 穿过去 ⇒
    // 判定没有水体积⇒ RequiresDeepWater。⇒ 开 Visibility/WorldStatic/WorldDynamic
    // Block（QueryOnly 不产生物理、不挡玩家游泳），只放 Pawn/Vehicle/Camera。
    // ⚠️ 深水判定（CheckMinimumDepth 的深度 trace）会命中这个盒顶（0m）⇒ 水深=0？
    // ——不会：CheckMinimumDepth 的 trace 是**物理通道**（WorldStatic），QueryOnly
    // 盒不参与物理 trace ⇒ 深度 trace 继续穿到 -200m 海底 ⇒ 水深足够 ⇒ 判定通过。
    UBoxComponent* Box = NewObject<UBoxComponent>(Vol, TEXT("SEP_WaterSurfaceBox"));
    if (Box)
    {
        Box->SetupAttachment(Vol->GetRootComponent());
        Box->RegisterComponent();
        // 水面还能放除了抽水站以外的建筑：原盒只厚 4m（0..-4m），
        // 玩家在水面附近（建造枪全息落在 -4m 以下、或在 0 附近采样）能绕过去 ->
        // 非抽水站建筑仍可放。加厚到 50m 厚、顶面贴海平面（z=0），覆盖整片近水面水层
        // （0..-50m）；海底（-200m）不受影响，玩家照常能在海底建造。抽水站仍靠
        // mCanPlaceExtractor=true 放行，其余建筑一律被挡。
        const float SurfaceBoxHalfZ = 2500.f;     // 25m 半高 -> 总厚 50m
        Box->SetBoxExtent(FVector(WaterHalfExtentUU, WaterHalfExtentUU, SurfaceBoxHalfZ), false);
        Box->SetWorldLocation(FVector(0.f, 0.f, SeaSurfaceUU - SurfaceBoxHalfZ));  // 中心 -25m -> 覆盖 0..-50m
        // ★11-29 11:58 (截图)：02:42 那版 QueryAndPhysics+Pawn Block
        //   把海面做成了硬地板。游泳（MOVE_Swimming，走 VanillaWaterVolume）已修好，
        //   不需要"接住"了 ⇒ 退回 QueryOnly，Pawn 一律 Ignore：玩家直接穿过水面入水游泳，
        //   走路时也不会被水面挡。保留 WorldStatic/WorldDynamic Block 供抽水站 trace 用。
        Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Box->SetCollisionObjectType(ECC_WorldStatic);
        Box->SetCollisionResponseToAllChannels(ECR_Ignore);
        // 修复（E 无反应（手挖）+ 实证探针诊断命中水面盒）：
        // Visibility **必须 Ignore** —— 水面盒只该挡建造枪（海面禁建），
        // 绝不能挡玩家交互射线（手挖/便携矿机/拆除都走 Visibility），
        // 否则玩家准星打节点先被水面盒挡住 ⇒ 节点不可交互（E 无反应）。
        Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
        Box->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
        Box->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Block);
        Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);   // ★11-29 11:58 不再接住玩家，穿过入水
        // 物理状态刷新铁律：profile 后的通道覆盖不自动生效，必须重建。
        Box->RecreatePhysicsState();
        Box->SetHiddenInGame(true);
        // 修海面能放任意建筑：BuildGun 通道改为
        // **动态开关** —— 默认 Ignore（普通建筑的建造射线穿过水面打到海底，海面
        // 红屏放不了），只有场上出现抽水站全息图（AFGWaterPumpHologram）时才
        // Block（让水泵全息图命中水体积完成吸附）。见 RefreshWaterSurfaceBox()。
        Box->SetCollisionResponseToChannel(ECC_GameTraceChannel5, ECR_Ignore); // BuildGun
        Box->RecreatePhysicsState();
        WaterSurfaceBox = Box;
        bSurfaceBoxBlocksBuildGun = false;
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPEnv] water surface box cached (BuildGun=Ignore default; pump hologram toggles to Block)"));
    }

    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPEnv] vanilla AFGWaterVolume ready at z=%.0f (class=%s, box=%s, "
             "surface top=%.0f uu, blocks BuildGun only) -> water pump placement should work"),
        Vol->GetActorLocation().Z, *Vol->GetClass()->GetName(),
        Box ? TEXT("ok") : TEXT("MISSING"), SeaSurfaceUU);
}

void USEPEnvironmentSubsystem::OnActorSpawnedForWaterBox(AActor* Actor)
{
    if (Actor && Actor->IsA<AFGHologram>())
    {
        RefreshWaterSurfaceBox();
    }
}

void USEPEnvironmentSubsystem::RefreshWaterSurfaceBox()
{
    UWorld* World = GetWorld();
    if (!bIsSEPMap || !World || !WaterSurfaceBox || !VanillaWaterVolume)
    {
        return;
    }

    // 只有抽水站全息图（AFGWaterPumpHologram 及子类）在场上才放行水面盒命中
    //（水泵全息图靠 build gun trace 命中 AFGWaterVolume 完成吸附，
    // mSnappedExtractableResource 一手见 FGResourceExtractorHologram.h）。
    // 其余建筑：BuildGun Ignore —— 射线穿过水面打到 -200m 海底，海面红屏。
    bool bPumpActive = false;
    {
        TArray<AActor*> Pumps;
        UGameplayStatics::GetAllActorsOfClass(World, AFGWaterPumpHologram::StaticClass(), Pumps);
        bPumpActive = Pumps.Num() > 0;
    }

    if (bPumpActive == bSurfaceBoxBlocksBuildGun)
    {
        return;   // 状态没变，绝不开销 RecreatePhysicsState
    }

    bSurfaceBoxBlocksBuildGun = bPumpActive;
    WaterSurfaceBox->SetCollisionResponseToChannel(
        ECC_GameTraceChannel5,                       // BuildGun（DefaultEngine.ini 通道表一手确认）
        bPumpActive ? ECR_Block : ECR_Ignore);
    // 碰撞状态刷新铁律：通道覆盖不自动生效，必须重建物理状态。
    WaterSurfaceBox->RecreatePhysicsState();

    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPEnv] water surface box BuildGun -> %s (pump hologram %s)"),
        bPumpActive ? TEXT("Block") : TEXT("Ignore"),
        bPumpActive ? TEXT("ACTIVE") : TEXT("none"));
}

// ★11-29 02:30 水下相机视野：进水FOV收窄、出水恢复。文件级static(不改.h避C2143)。
static float SEPWaterFOV = -1.f;          // -1=未记录原始FOV
static float SEPWaterFOVCur = 0.f;
static bool  SEPWaterFOVWasUnder = false;

// ★11-29 06:35 水下相机色：原版水下视野的颜色来自 AFGWaterVolume 上的
//   mPostProcessSettings（TSubclassOf<UFGSharedPostProcessSettings>，FGWaterVolume.h:143），
//   那个类里就是一份 FPostProcessSettings + mBlendWeight（FGSharedPostProcessSettings.h 一手）。
//   问题是：AFGWaterVolume 靠 IInterface_PostProcessVolume::EncompassesPoint 生效，
//   而我们这个 volume 是运行时 spawn 的**无 brush** 体积 ⇒ 包围盒为空 ⇒ 点永远不在体积内
//   ⇒ 原版后处理不会自动生效。
//   对策：把原版那套 FPostProcessSettings 直接贴到玩家相机组件上，出水恢复。数值全是原版的，
//   我们只负责在进水/出水时开关。全部文件级 static（不改 .h，避免 C2143）。
static bool  GSEPWaterPPReady = false;
static bool  GSEPWaterPPValid = false;
static bool  GSEPWaterPPApplied = false;
/**
 * ★11-29 13:12 。
 * 海床现在在 200~330m 深，原版 Lake 那套水下后处理在这个深度近乎全黑。
 * 用 **ColorGain 乘性提亮**（不是 AutoExposureBias）：ColorGain 与曝光模式无关，
 * Histogram / Manual 都只会更亮，不会出现"改完反而变暗"的反向坑。
 *
 * ★★11-30 08:50 （像隔着一层奶）。原实现有两处错：
 *   ① `ColorGain` 是**乘性**增益，
 *      ×3 之后海床/建筑的亮部全部 >1，被 ACES 白剪裁压成**纯白**，色相与饱和一起丢掉
 *      ⇒ 画面越亮越"奶"。增益只能给到"中间调够亮、高光刚好不 clip"的位置。
 *   ② `AutoExposureMinBrightness = -4` 是**字段误用**：它是场景亮度（原版 Lake = 0.03，
 *      即 EV100 ≈ -5），不是 EV 偏移；负亮度在物理上不存在。且本工程是**固定曝光**
 *      （r.DefaultFeature.AutoExposure=0，见 5795/8077 的注释），改它根本不生效，
 *      属于纯脏数据，已删除。
 *   ③ 过曝的高光被 Bloom 继续扩散 ⇒ "白雾"放大。Bloom 同步压到 0.55 倍。
 *   现口径：Gain 1.7（够亮、不 clip）+ Bloom ×0.55 + 不碰任何曝光字段。
 *   现场可调：`SEP.Water <gain> <bloom>`（改完立刻重挂，无需重进图）。
 *   （两个变量定义已提到 namespace 开头，控制台命令要能看到它们。）
 */
static FPostProcessSettings GSEPWaterPPSettings;
static float GSEPWaterPPWeight = 1.f;
static FPostProcessSettings GSEPCamPPBackup;
static float GSEPCamPPBackupWeight = 0.f;
static TWeakObjectPtr<UCameraComponent> GSEPWaterPPCam;
// ★11-30 08:50 原版 Lake 后处理的**原始**副本。每次调参都从这份重新叠加，
//   否则反复调 Gain/Bloom 会累乘（第一版就踩过：Bloom ×0.55 调两次变 0.30）。
static FPostProcessSettings GSEPWaterPPRaw;

/**
 * 把"我们的调整"叠到原版水下后处理上。resolve 成功后调一次，`SEP.Water` 可随时重调。
 * 只动两项：
 *   · ColorGain —— 乘性提亮，钳在 1.0~2.5。这是唯一与曝光模式无关的提亮手段
 *     （工程固定曝光，Bias/MinBrightness 不生效，见上方 7455 的注释）。
 *   · BloomIntensity —— 过曝高光被 Bloom 扩散成"白雾"，压到 0.55 倍。
 * 曝光/色调/Bloom 之外的原版参数一律不动。
 */
static void SEPBuildUnderwaterPPSettings()
{
    GSEPWaterPPSettings = GSEPWaterPPRaw;

    const float Gain = FMath::Clamp(GSEPUnderwaterColorGain, 1.f, 2.5f);
    GSEPWaterPPSettings.bOverride_ColorGain = true;
    GSEPWaterPPSettings.ColorGain = FVector4(Gain, Gain, Gain, 1.f);

    // 原版没覆盖 BloomIntensity 时，实际生效值就是 1.0（Scene.h:1535 默认）。
    const float BloomBase = GSEPWaterPPSettings.bOverride_BloomIntensity
        ? GSEPWaterPPSettings.BloomIntensity : 1.f;
    GSEPWaterPPSettings.bOverride_BloomIntensity = true;
    GSEPWaterPPSettings.BloomIntensity =
        BloomBase * FMath::Clamp(GSEPUnderwaterBloomScale, 0.f, 1.f);

    // ★11-30 12:58 要拿原版做对照，dump 扩到**全字段**（一次看全，不用再猜）。
    //   一行色彩分级 + 一行镜头/曝光。原版 Lake 若全是中性值，说明它的"水色"根本不靠后处理。
    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPWaterPP] vanilla grading: gain=(%.2f,%.2f,%.2f) gamma=(%.2f,%.2f,%.2f) "
             "offset=(%.3f,%.3f,%.3f) contrast=(%.2f,%.2f,%.2f) sat=(%.2f,%.2f,%.2f) tint=(%.2f,%.2f,%.2f)"),
        GSEPWaterPPRaw.ColorGain.X, GSEPWaterPPRaw.ColorGain.Y, GSEPWaterPPRaw.ColorGain.Z,
        GSEPWaterPPRaw.ColorGamma.X, GSEPWaterPPRaw.ColorGamma.Y, GSEPWaterPPRaw.ColorGamma.Z,
        GSEPWaterPPRaw.ColorOffset.X, GSEPWaterPPRaw.ColorOffset.Y, GSEPWaterPPRaw.ColorOffset.Z,
        GSEPWaterPPRaw.ColorContrast.X, GSEPWaterPPRaw.ColorContrast.Y, GSEPWaterPPRaw.ColorContrast.Z,
        GSEPWaterPPRaw.ColorSaturation.X, GSEPWaterPPRaw.ColorSaturation.Y, GSEPWaterPPRaw.ColorSaturation.Z,
        GSEPWaterPPRaw.SceneColorTint.R, GSEPWaterPPRaw.SceneColorTint.G, GSEPWaterPPRaw.SceneColorTint.B);
    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPWaterPP] vanilla lens: bloom=%.2f thr=%.2f vignette=%.2f dofF=%.0f fstop=%.1f "
             "motionBlur=%.2f whiteTemp=%.0f | exp method=%d bias=%.2f min=%.3f max=%.2f "
             "| blendables=%d | applied: gain=%.2f bloom=%.2f"),
        GSEPWaterPPRaw.BloomIntensity, GSEPWaterPPRaw.BloomThreshold,
        GSEPWaterPPRaw.VignetteIntensity, GSEPWaterPPRaw.DepthOfFieldFocalDistance,
        GSEPWaterPPRaw.DepthOfFieldFstop, GSEPWaterPPRaw.MotionBlurAmount,
        GSEPWaterPPRaw.WhiteTemp,
        static_cast<int32>(GSEPWaterPPRaw.AutoExposureMethod.GetValue()),
        GSEPWaterPPRaw.AutoExposureBias,
        GSEPWaterPPRaw.AutoExposureMinBrightness,
        GSEPWaterPPRaw.AutoExposureMaxBrightness,
        GSEPWaterPPRaw.WeightedBlendables.Array.Num(),
        Gain, GSEPWaterPPSettings.BloomIntensity);
}

// ★11-29 14:39 + "水下相机视野颜色也没了"
//   根因一条：`bInWater` 是拿 pawn 的 Z 和固定的 SeaSurfaceUU 做**每帧硬比较**。
//   玩家浮在水面时 Z 就在 100000 上下几厘米来回抖 ⇒ 游泳体积 + 水下后处理**每帧开关**
//   ⇒ 画面硬切成"有颜色/没颜色"两帧交替 = 一闪一闪；截图正好抓在 OFF 那一帧，
//   所以看着"水下颜色没了"（其实那一帧确实没挂 PP）。
//   修法两条：
//   ① 滞回（hysteresis）：进水要沉到水面下 0.6m、出水要浮到水面上 0.6m 才切换，
//      缓冲带里维持上一状态 ⇒ 水面附近小幅浮动不再来回切；
//   ② 后处理权重改成淡入淡出：settings 一次装好，只把 blend weight 在 ~0.3s 内插到目标，
//      出水时等权重落到 0.01 以下才还原相机原值 ⇒ 视觉是渐变，不是开关。
static constexpr float GSEPWaterHysteresisUU = 60.f;   // 0.6m 缓冲带（Pawn/游泳体积用）
// ★11-30 15:2x 判定拆两套：**相机是否在水下**才是"要不要水下染色"的唯一依据。
//   旧版拿 Pawn 的 Z 同时管游泳体积和后处理 ⇒ 玩家在水面游泳（相机明明在水上）也挂染色，
//   且 Pawn 每帧上下游几厘米就穿越滞回带 ⇒ target 每帧 0/1 翻转、权重卡在 0.4~0.7
//   半罩。GSEPWetState 从此只表示**相机在水下**。
static constexpr float GSEPCamSubmergeUU = 20.f;       // 相机低于水面 20uu(2cm) 才算水下
static constexpr float GSEPCamStateHoldSec = 0.25f;    // 状态要连续稳定 0.25s 才切换（去抖）
static bool  GSEPWetState = false;        // ★相机在水下（稳定后）；驱动 PP/FOV/雾
static bool  GSEPCamStateCand = false;    // 稳定计时中的候选状态
static float GSEPCamStateHold = 0.f;      // 候选状态已持续的时间
static float GSEPWetBlend = 0.f;          // 水下后处理当前实际权重（插值用）
static TWeakObjectPtr<UWorld> GSEPWetWorld;

static void SEPResolveWaterPostProcess()
{
    // ★11-29 12:16 不在这里立刻置 ready：首次调用可能早于蓝图资产注册完成，
    //   置了就会永久失败（旧版就是这样只试一次）。限定尝试次数，约 5 秒内反复试。
    static int32 Attempts = 0;
    if (GSEPWaterPPReady || ++Attempts > 300)
    {
        return;
    }

    UClass* SettingsClass = nullptr;
    // ① 首选：原版 AFGWaterVolume 的 CDO 上挂着哪个预设类
    if (UClass* VolCls = AFGWaterVolume::StaticClass())
    {
        if (FClassProperty* ClsProp =
            FindFProperty<FClassProperty>(VolCls, TEXT("mPostProcessSettings")))
        {
            if (UObject* VolCDO = VolCls->GetDefaultObject())
            {
                SettingsClass = Cast<UClass>(ClsProp->GetObjectPropertyValue_InContainer(VolCDO));
            }
        }
    }
    // ② ★11-29 12:15 正解：直接加载原版水体后处理**蓝图**。
    //   为什么前两种都不行：
    //     · AFGWaterVolume 的 mPostProcessSettings 是 EditInstanceOnly ⇒ CDO 上是空的；
    //     · 具体实现是 Blueprintable 蓝图子类，GetDerivedClasses 只返回**已加载**的类，
    //       蓝图没被谁引用就根本没在内存里 ⇒ 永远查不到（11-29 日志实锤 no subclass found）。
    //   原版资产（AR 一手列出）：
    //     /Game/FactoryGame/World/Environment/Water/PostProcess/
    //       BP_WaterPostProcess_Lake / _Pond / _Svamp / _SulfurPond
    //   海洋按 Lake 取值，失败退 Pond，再退老逻辑。
    if (!SettingsClass)
    {
        static const TCHAR* PPGuidPaths[] = {
            TEXT("/Game/FactoryGame/World/Environment/Water/PostProcess/BP_WaterPostProcess_Lake.BP_WaterPostProcess_Lake_C"),
            TEXT("/Game/FactoryGame/World/Environment/Water/PostProcess/BP_WaterPostProcess_Pond.BP_WaterPostProcess_Pond_C"),
            TEXT("/Game/FactoryGame/World/Environment/Water/PostProcess/BP_WaterPostProcess_Svamp.BP_WaterPostProcess_Svamp_C"),
            TEXT("/Game/FactoryGame/World/Environment/Water/PostProcess/BP_WaterPostProcess_SulfurPond.BP_WaterPostProcess_SulfurPond_C"),
        };
        for (const TCHAR* Path : PPGuidPaths)
        {
            UClass* C = LoadObject<UClass>(nullptr, Path);
            if (C && C->IsChildOf(UFGSharedPostProcessSettings::StaticClass()))
            {
                SettingsClass = C;
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWaterPP] loaded vanilla water PP blueprint: %s"), Path);
                break;
            }
        }
    }
    // ③ 兜底：全局找 UFGSharedPostProcessSettings 的具体子类（抽象类跳过）
    if (!SettingsClass)
    {
        TArray<UClass*> Derived;
        GetDerivedClasses(UFGSharedPostProcessSettings::StaticClass(), Derived, true);
        for (UClass* C : Derived)
        {
            if (C && !C->HasAnyClassFlags(CLASS_Abstract))
            {
                SettingsClass = C;
                break;
            }
        }
    }
    if (!SettingsClass)
    {
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPWaterPP] no UFGSharedPostProcessSettings subclass found -> no underwater tint"));
        return;
    }

    UObject* CDO = SettingsClass->GetDefaultObject();
    FStructProperty* SP =
        FindFProperty<FStructProperty>(SettingsClass, TEXT("mPostProcessSettings"));
    if (!CDO || !SP)
    {
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPWaterPP] %s missing mPostProcessSettings"),
            *SettingsClass->GetName());
        return;
    }
    GSEPWaterPPRaw = *SP->ContainerPtrToValuePtr<FPostProcessSettings>(CDO);
    if (FFloatProperty* WP = FindFProperty<FFloatProperty>(SettingsClass, TEXT("mBlendWeight")))
    {
        GSEPWaterPPWeight = WP->GetPropertyValue_InContainer(CDO);
    }
    if (GSEPWaterPPWeight <= 0.f)
    {
        GSEPWaterPPWeight = 1.f;
    }
    GSEPWaterPPValid = true;
    GSEPWaterPPReady = true;   // 只在真正解析成功时锁定

    // ★11-30 08:50 调参统一走 SEPBuildUnderwaterPPSettings：从 Raw 重新叠加 Gain/Bloom，
    //   不再在这里改写值。
    SEPBuildUnderwaterPPSettings();

    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPWaterPP] vanilla underwater post process resolved: %s (blend %.2f)"),
        *SettingsClass->GetName(), GSEPWaterPPWeight);
}

void USEPEnvironmentSubsystem::UpdateWaterState(APawn* Pawn)
{
    // ★11-29 02:44 入口诊断(守卫之前)：确认函数进没进、Pawn/Volume是否有效。每2秒一次。
    {
        static double LastEnterDiag = -100.0;
        UWorld* DW = GetWorld();
        const double DWNow = DW ? DW->GetTimeSeconds() : 0.0;
        if (DWNow - LastEnterDiag > 2.0)
        {
            LastEnterDiag = DWNow;
            UE_LOG(LogSEPEnv, Warning, TEXT("[WaterEnter] pawn=%d vanillaVol=%d oldVol=%d"),
                Pawn ? 1 : 0, VanillaWaterVolume ? 1 : 0, WaterVolume ? 1 : 0);
        }
    }
    if (!VanillaWaterVolume && !WaterVolume)
    {
        return;
    }
    if (!Pawn)
    {
        return;
    }

    UWorld* World = GetWorld();
    USceneComponent* Root = Pawn->GetRootComponent();
    if (!World || !Root)
    {
        return;
    }

    // 关掉引擎的自动体积判定。它只认碰撞重叠得到的体积，我们这个是手动挂的，
    // 留着自动判定会在角色每帧移动后把 PhysicsVolume 改回 DefaultPhysicsVolume，
    // 于是游泳状态一闪一闪（MOVE_Swimming 被踢回 Falling）。
    Root->SetShouldUpdatePhysicsVolume(false);

    const FVector P = Pawn->GetActorLocation();

    // ★11-29 14:39 换世界时清状态。
    if (!GSEPWetWorld.IsValid() || GSEPWetWorld.Get() != World)
    {
        GSEPWetWorld = World;
        GSEPWetState = false;
        GSEPCamStateCand = false;
        GSEPCamStateHold = 0.f;
        GSEPWetBlend = 0.f;
        Cycle::bUnderwaterFogBoost = false;
    }

    // ── ① 游泳体积判定：用 Pawn（胶囊）位置，±0.6m 滞回。只负责 MOVE_Swimming 切换。
    bool bInWater;
    {
        const float SurfZ = SeaSurfaceUU;
        const bool bWithinXY =
            FMath::Abs(P.X) < WaterHalfExtentUU && FMath::Abs(P.Y) < WaterHalfExtentUU;
        if (!bWithinXY || P.Z <= SeaFloorUU)
        {
            bInWater = false;
            GSEPWetState = false;
        }
        else if (P.Z < SurfZ - GSEPWaterHysteresisUU)
        {
            bInWater = true;
            GSEPWetState = true;
        }
        else if (P.Z > SurfZ + GSEPWaterHysteresisUU)
        {
            bInWater = false;
            GSEPWetState = false;
        }
        else
        {
            bInWater = GSEPWetState;   // 水面 ±0.6m 缓冲带：不切状态，防每帧抖
        }
    }

    // ── ② 相机水下判定：用**相机实际位置**，2cm 阈值 + 0.25s 稳定去抖。
    //   ★11-30 15:2x 这一段是"出水后颜色不退 / 一整屏发灰"的真正修法：
    //   旧版 ① 的 GSEPWetState 同时驱动 PP/雾/FOV，而 Pawn 在水面游泳时 Z 每帧抖动
    //   ⇒ 状态 0↔1 反复翻（日志 5 次翻转/20s）⇒ 权重卡半罩。现在 ① 只管游泳，
    //   ② 用相机判定，不受 Pawn 浮动影响，且必须连续 0.25s 一致才切换。
    FVector CamLoc = P;
    if (APlayerCameraManager* PCM0 = UGameplayStatics::GetPlayerCameraManager(World, 0))
    {
        CamLoc = PCM0->GetCameraLocation();
    }
    {
        // ★12-01 18:1x ⇒ 去抖**两侧都做**（原来只做进水一侧）：
        //   · 旧版出水 = 相机一升到水面-2cm 就瞬间 OUT ⇒ 玩家在水面游动时相机反复冒头，
        //     PP 淡入到一半被硬切还原、水下染色永远建立不起来
        //     （12-01 截图 RGB(116,124,137) 灰白、日志 camZ 97758→100015 就是证据）。
        //   · 现在：进水沉到水面下 0.6m 保持 0.2s → 正式进水；
        //           出水浮到水面**以上 0.6m** 保持 0.2s → 正式出水；
        //           中间缓冲带（水面 ±0.6m）维持原状态 ⇒ 水面附近浮动不再反复切。
        const bool bCamInBounds =
            CamLoc.Z > SeaFloorUU
            && FMath::Abs(CamLoc.X) < WaterHalfExtentUU
            && FMath::Abs(CamLoc.Y) < WaterHalfExtentUU;
        const bool bCamFarAbove = !bCamInBounds || (CamLoc.Z > SeaSurfaceUU + GSEPWaterHysteresisUU);
        const bool bCamDeep = bCamInBounds && (CamLoc.Z < SeaSurfaceUU - GSEPWaterHysteresisUU);
        // 候选状态用 GSEPCamStateCand 表示"当前计时对应的目标值"。
        // 进入某方向时：若当前候选≠目标，重置计时并改候选；否则继续累加。
        if (bCamDeep)
        {
            const bool bTarget = true;
            if (GSEPCamStateCand != bTarget)
            {
                GSEPCamStateCand = bTarget;
                GSEPCamStateHold = 0.f;
            }
            GSEPCamStateHold += World->GetDeltaSeconds();
            if (!GSEPWetState && GSEPCamStateHold >= GSEPCamStateHoldSec)
            {
                GSEPWetState = true;       // 沉满 0.2s 才正式进水
            }
        }
        else if (bCamFarAbove)
        {
            const bool bTarget = false;
            if (GSEPCamStateCand != bTarget)
            {
                GSEPCamStateCand = bTarget;
                GSEPCamStateHold = 0.f;
            }
            GSEPCamStateHold += World->GetDeltaSeconds();
            if (GSEPWetState && GSEPCamStateHold >= GSEPCamStateHoldSec)
            {
                GSEPWetState = false;      // 浮出水面 0.6m 并保持 0.2s 才正式出水
            }
        }
        else
        {
            // 缓冲带：维持原状态，但不清计时（轻微浮动出缓冲带再回来，计时继续）
            // 只有真正跨越到反方向才由上面两个分支重置。
        }
    }
    // ★11-29 16:58 把"水下"状态同步给雾（水下恢复满雾 ⇒ 青绿回来，见 bUnderwaterFogBoost）。
    Cycle::bUnderwaterFogBoost = GSEPWetState;


    // ★11-29 02:36 水下诊断(一次性定位"入水即下沉")：每2秒打一次坐标/判定/体积状态
    static double LastWaterDiag = -100.0;
    const double NowW = World->GetTimeSeconds();
    if (NowW - LastWaterDiag > 2.0)
    {
        LastWaterDiag = NowW;
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[WaterDiag] P=(%.0f,%.0f,%.0f) surf=%.0f floor=%.0f halfXY=%.0f inWater=%d vol=%d physicsVol=%s"),
            P.X, P.Y, P.Z, SeaSurfaceUU, SeaFloorUU, WaterHalfExtentUU,
            bInWater ? 1 : 0, WaterVolume ? 1 : 0,
            Root->GetPhysicsVolume() ? *Root->GetPhysicsVolume()->GetName() : TEXT("null"));

        // ★11-30 15:10 青绿染色兜底：地图里那块带 tint 的空间体积权重随时可能被别的
        //   逻辑/重载写回 1.0。
        //   这里每 2 秒复查一遍，凡是"空间体积 + tint 偏青绿"的一律压回 0。
        //   不碰 unbound 全局体积（那是全图调色，另有通路）。
        TArray<AActor*> TealPPVs;
        UGameplayStatics::GetAllActorsOfClass(World, APostProcessVolume::StaticClass(), TealPPVs);
        for (AActor* TA : TealPPVs)
        {
            APostProcessVolume* TV = Cast<APostProcessVolume>(TA);
            if (!TV || TV->bUnbound)
            {
                continue;
            }
            const FPostProcessSettings& TS = TV->Settings;
            const bool bTeal = TS.bOverride_SceneColorTint
                && TS.SceneColorTint.G > TS.SceneColorTint.R * 1.15f
                && TS.SceneColorTint.B > TS.SceneColorTint.R * 1.05f
                && TS.SceneColorTint.G > 0.02f;
            if (bTeal && TV->BlendWeight > 0.f)
            {
                const float Was = TV->BlendWeight;
                TV->BlendWeight = 0.f;
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPEnv] teal ppv '%s' weight %.2f -> 0 (re-asserted)"), *TV->GetName(), Was);
            }
        }
    }

    APhysicsVolume* Current = Root->GetPhysicsVolume();

    // ★11-29 06:35 游泳姿势实锤修复：CreateWaterVolume()（手搓 APhysicsVolume）在
    //   InitEnvironment 里早被注释掉 ⇒ WaterVolume 恒为 null ⇒ 下面 SetPhysicsVolume(null)
    //   每帧把 PhysicsVolume 打回 DefaultPhysicsVolume ⇒ 永远进不了 MOVE_Swimming ⇒
    //   没有游泳姿势、入水即下沉。现在统一用**原版 AFGWaterVolume**（它本身就是
    //   bWaterVolume=true 的 APhysicsVolume），SetPhysicsVolume 后引擎
    //   UCharacterMovementComponent::PhysicsVolumeChanged 自动切 MOVE_Swimming，
    //   原版游泳动画/水阻/出水跳跃全部自动生效。
    APhysicsVolume* SwimVol = Cast<APhysicsVolume>(VanillaWaterVolume.Get());
    if (!SwimVol)
    {
        SwimVol = WaterVolume.Get();
    }
    if (!SwimVol)
    {
        return;
    }

    // ★11-29 11:58 水面"主动穿越"已删除：Pawn 现在恒为 Ignore（QueryOnly），
    //   玩家直接穿过水面入水游泳。旧的按升降键切 Block/Ignore 会把 Pawn 又改回 Block
    //   ⇒ 又变成"能在水面上走"，必须整块去掉。

    if (bInWater)
    {
        if (Current != SwimVol)
        {
            Root->SetPhysicsVolume(SwimVol, /*bTriggerNotifiers=*/true);
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPEnv] entered water at z=%.0f uu -> vanilla swimming"), P.Z);
        }

        // 原版 PhysSwimming 的 Buoyancy 默认是 0（只给水阻不托人），走原版游泳姿势。
        // ★11-29 02:30 ：不再自动上浮(会顶住下潜)。
        //   空格(跳跃键)上浮 / C(潜行键,Crouch)下潜 / 都不按=水阻自然悬停。
        //   ★11-29 02:43 原版Ctrl=对齐网格、C=潜行⇒下潜走IsCrouched()即C键，不是Ctrl。
        if (ACharacter* Char = Cast<ACharacter>(Pawn))
        {
            UCharacterMovementComponent* CM = Char->GetCharacterMovement();
            if (CM)
            {
                FVector V = CM->Velocity;
                if (Char->bPressedJump)
                {
                    V.Z = SwimUpSpeedUU;              // 空格上浮
                }
                else if (Char->IsCrouched())
                {
                    V.Z = -SwimUpSpeedUU * 0.8f;      // C键潜行下潜(略慢于上浮)
                }
                CM->Velocity = V;
            }
        }
    }
    else if (Current == SwimVol)
    {
        Root->SetPhysicsVolume(World->GetDefaultPhysicsVolume(), /*bTriggerNotifiers=*/true);
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPEnv] left water at z=%.0f uu -> back to walking"), P.Z);
    }

    // ★11-29 02:30 水下相机视野：平滑插值到水下FOV(65)/恢复原版。
    if (APlayerCameraManager* CM = UGameplayStatics::GetPlayerCameraManager(World, 0))
    {
        const float CurFOV = CM->GetFOVAngle();
        if (SEPWaterFOV < 0.f) { SEPWaterFOV = CurFOV; }   // 首次记录原版FOV
        const float TargetFOV = GSEPWetState ? 65.f : SEPWaterFOV;
        if (FMath::Abs(CurFOV - TargetFOV) > 0.15f)
        {
            const float NewFOV = FMath::FInterpTo(CurFOV, TargetFOV,
                World->GetDeltaSeconds(), 2.5f);
            CM->SetFOV(NewFOV);
        }
    }

    // ★11-29 06:35 水下相机色（原版数值）：进水贴原版水下后处理，出水还原相机原值。
    // ★11-29 14:39 改成**淡入淡出**：
    //   原来 bInWater 一翻转就整个替换 PostProcessSettings + weight ⇒ 硬切闪烁。
    //   现在 settings 只在进水那一刻装一次，之后每帧把 blend weight 往目标插（~0.3s），
    //   出水时等权重 < 0.01 再还原相机原值 ⇒ 水面附近抖动只会轻微变化，不再闪。
    {
        SEPResolveWaterPostProcess();
        UCameraComponent* Cam = GSEPWaterPPCam.Get();
        if (!IsValid(Cam))
        {
            Cam = Pawn->FindComponentByClass<UCameraComponent>();
            GSEPWaterPPCam = Cam;
        }
        const bool bWantPP = GSEPWetState && GSEPWaterPPValid;
        if (Cam)
        {
            if (bWantPP && !GSEPWaterPPApplied)
            {
                // ★11-30 08:50 水上用 SEP.Water 调过参：进水安装前先从 Raw 重建，保证用的是新值。
                if (GSEPWaterPPTuningDirty)
                {
                    SEPBuildUnderwaterPPSettings();
                    GSEPWaterPPTuningDirty = false;
                }
                GSEPCamPPBackup = Cam->PostProcessSettings;
                GSEPCamPPBackupWeight = Cam->PostProcessBlendWeight;
                Cam->PostProcessSettings = GSEPWaterPPSettings;
                GSEPWaterPPApplied = true;
                GSEPWetBlend = 0.f;   // 从透明开始淡入
                // ★11-30 15:08 肥鱼："打印 weight，出水那下多半没收到 exit"。
                //   备份本身就带 tint/blendables 的话，出水"还原"等于把染色装回去 —— 这里把备份摊开。
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPWaterPP] underwater camera post process IN (blend %.2f) | backup: w=%.2f ")
                    TEXT("tintOv=%d tint=(%.2f,%.2f,%.2f) gainOv=%d gain=(%.2f,%.2f,%.2f) blendables=%d"),
                    GSEPWaterPPWeight, GSEPCamPPBackupWeight,
                    GSEPCamPPBackup.bOverride_SceneColorTint ? 1 : 0,
                    GSEPCamPPBackup.SceneColorTint.R, GSEPCamPPBackup.SceneColorTint.G, GSEPCamPPBackup.SceneColorTint.B,
                    GSEPCamPPBackup.bOverride_ColorGain ? 1 : 0,
                    GSEPCamPPBackup.ColorGain.X, GSEPCamPPBackup.ColorGain.Y, GSEPCamPPBackup.ColorGain.Z,
                    GSEPCamPPBackup.WeightedBlendables.Array.Num());
            }
            if (GSEPWaterPPApplied)
            {
                // ★★11-30 15:4x 。
                //   所以出水**不做任何插值/等待**：相机一露出水面，当帧就把备份原样装回去、
                //   权重归位、清空 applied —— 下一帧起这条支路根本不进，物理上不可能残留。
                //   （旧版出水要走 8.0 的 FInterpTo，再等 <=0.01 才还原 ⇒ 有 ~0.4s 的拖尾。）
                if (!bWantPP)
                {
                    Cam->PostProcessSettings = GSEPCamPPBackup;
                    Cam->PostProcessBlendWeight = GSEPCamPPBackupWeight;
                    GSEPWaterPPApplied = false;
                    GSEPWetBlend = 0.f;
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPWaterPP] OUT restored (instant): cam='%s' w=%.3f | tintOv=%d tint=(%.2f,%.2f,%.2f) | ")
                        TEXT("gainOv=%d gain=(%.2f,%.2f,%.2f) | blendables=%d | camZ=%.0f surf=%.0f"),
                        *Cam->GetName(), Cam->PostProcessBlendWeight,
                        Cam->PostProcessSettings.bOverride_SceneColorTint ? 1 : 0,
                        Cam->PostProcessSettings.SceneColorTint.R,
                        Cam->PostProcessSettings.SceneColorTint.G,
                        Cam->PostProcessSettings.SceneColorTint.B,
                        Cam->PostProcessSettings.bOverride_ColorGain ? 1 : 0,
                        Cam->PostProcessSettings.ColorGain.X,
                        Cam->PostProcessSettings.ColorGain.Y,
                        Cam->PostProcessSettings.ColorGain.Z,
                        Cam->PostProcessSettings.WeightedBlendables.Array.Num(),
                        CamLoc.Z, SeaSurfaceUU);
                }
                else
                {
                const float TargetW = GSEPWaterPPWeight;
                // 进水淡入（0.2s 左右）：出水已经硬切，这里只负责"别一猛子变青"。
                GSEPWetBlend = FMath::FInterpTo(GSEPWetBlend, TargetW,
                    World->GetDeltaSeconds(), 8.f);
                // 每 0.5s 打一次实际权重，直接看它有没有到 1。
                static double GSEPLastWetTrace = -100.0;
                if (World->GetTimeSeconds() - GSEPLastWetTrace > 0.5)
                {
                    GSEPLastWetTrace = World->GetTimeSeconds();
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPWaterPP] trace cam='%s' w=%.3f target=%.2f camUnder=%d camW=%.3f pawnInWater=%d camZ=%.0f surf=%.0f"),
                        *Cam->GetName(), GSEPWetBlend, TargetW, bWantPP ? 1 : 0,
                        Cam->PostProcessBlendWeight, bInWater ? 1 : 0, CamLoc.Z, SeaSurfaceUU);
                }
                // ★11-30 08:50 SEP.Water 现场调参后立刻重挂，不打断淡入淡出、不用重进图。
                if (GSEPWaterPPTuningDirty)
                {
                    SEPBuildUnderwaterPPSettings();
                    Cam->PostProcessSettings = GSEPWaterPPSettings;
                    GSEPWaterPPTuningDirty = false;
                }
                Cam->PostProcessBlendWeight = GSEPWetBlend;
                }
            }
        }
    }

    // ★11-29 06:35 抽水站：全息图生成回调有时抓不到（同一帧生成+存档加载顺序），
    //   这里每 0.5s 兜一次水面盒 BuildGun 开关，保证抽水站全息图在场时一定能命中水体积。
    {
        static double LastPumpRefresh = -100.0;
        const double NowP = World->GetTimeSeconds();
        if (NowP - LastPumpRefresh > 0.5)
        {
            LastPumpRefresh = NowP;
            RefreshWaterSurfaceBox();
        }
    }
}

/**
 * ★11-25 21:55 天空天体诊断（一次）：确认天上到底有几个月亮、哪些是原版的。
 * 全程走反射（FindObject<UClass> + ProcessEvent + GetAllActorsOfClass），不碰 SDK 成员偏移，
 * 避免 520140 ABI 下的崩点。日志前缀 [SEPDiagSky]。
 */
static void SEPDiagCelestial(UWorld* World)
{
    if (!World)
    {
        return;
    }

    // ① 原版时间（AFGTimeOfDaySubsystem::GetTimeOfDayHours 是 BlueprintPure UFUNCTION）
    if (UClass* TimeCls = FindObject<UClass>(nullptr, TEXT("/Script/FactoryGame.FGTimeOfDaySubsystem")))
    {
        TArray<AActor*> TimeActors;
        UGameplayStatics::GetAllActorsOfClass(World, TimeCls, TimeActors);
        for (AActor* TA : TimeActors)
        {
            if (!IsValid(TA))
            {
                continue;
            }
            if (UFunction* Fn = TimeCls->FindFunctionByName(FName(TEXT("GetTimeOfDayHours"))))
            {
                float VanillaHours = -1.f;
                TA->ProcessEvent(Fn, &VanillaHours);
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPDiagSky] vanilla(FG time) hour = %.2f  (SEP 时钟独立运行，两者不同步就会出现'夜里挂太阳')"),
                    VanillaHours);
            }
            break;
        }
    }

    // ② 原版行星/天体（AFGPlanet = BP_Planet_xx 的 C++ 基类）
    if (UClass* PlanetCls = FindObject<UClass>(nullptr, TEXT("/Script/FactoryGame.FGPlanet")))
    {
        TArray<AActor*> Planets;
        UGameplayStatics::GetAllActorsOfClass(World, PlanetCls, Planets);
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPDiagSky] AFGPlanet count=%d"), Planets.Num());
        int32 N = 0;
        for (AActor* Pl : Planets)
        {
            if (!IsValid(Pl))
            {
                continue;
            }
            if (++N > 8)
            {
                break;
            }
            const FVector PLoc = Pl->GetActorLocation();
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPDiagSky]   planet[%d] '%s' loc=(%.0f,%.0f,%.0f) hidden=%d scale=%.0f"),
                N, *Pl->GetName(), PLoc.X, PLoc.Y, PLoc.Z, Pl->IsHidden() ? 1 : 0,
                Pl->GetActorScale3D().X);
        }
    }

    // ③ 原版天空球（AFGSkySphere 自己会画太阳/月亮/星星圆盘，跑的是原版时间）
    if (UClass* SkyCls = FindObject<UClass>(nullptr, TEXT("/Script/FactoryGame.FGSkySphere")))
    {
        TArray<AActor*> SkySpheres;
        UGameplayStatics::GetAllActorsOfClass(World, SkyCls, SkySpheres);
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPDiagSky] AFGSkySphere count=%d"), SkySpheres.Num());
        int32 N = 0;
        for (AActor* Sk : SkySpheres)
        {
            if (!IsValid(Sk)) { continue; }
            if (++N > 4) { break; }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPDiagSky]   skysphere[%d] '%s' hidden=%d loc=%s"),
                N, *Sk->GetName(), Sk->IsHidden() ? 1 : 0, *Sk->GetActorLocation().ToString());
        }
    }

    // ④ 天上所有"超大缩放"的静态网格（天体本体无论谁 spawn 的都逃不掉：45km 外必然 scale 上千）
    {
        const APawn* Pawn = UGameplayStatics::GetPlayerPawn(World, 0);
        const FVector PPos = Pawn ? Pawn->GetActorLocation() : FVector::ZeroVector;
        TArray<AActor*> Meshes;
        UGameplayStatics::GetAllActorsOfClass(World, AStaticMeshActor::StaticClass(), Meshes);
        int32 NBig = 0;
        for (AActor* M : Meshes)
        {
            if (!IsValid(M)) { continue; }
            const float Sc = M->GetActorScale3D().X;
            if (Sc < 100.f) { continue; }
            const FVector ML = M->GetActorLocation();
            const float DistM = FVector::Dist(ML, PPos) / 100.f;   // uu → m
            if (DistM < 500.f) { continue; }                      // 近处的大网格不关心
            if (++NBig > 12) { break; }
            FString MeshName = TEXT("-");
            if (AStaticMeshActor* SMA = Cast<AStaticMeshActor>(M))
            {
                if (UStaticMeshComponent* SMC = SMA->GetStaticMeshComponent())
                {
                    if (UStaticMesh* SMSH = SMC->GetStaticMesh())
                    {
                        MeshName = SMSH->GetName();
                    }
                }
            }
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPDiagSky]   bigMesh '%s' mesh=%s scale=%.0f dist=%.1fkm hidden=%d loc=(%.0f,%.0f,%.0f)"),
                *M->GetName(), *MeshName, Sc, DistM / 1000.f, M->IsHidden() ? 1 : 0, ML.X, ML.Y, ML.Z);
        }
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPDiagSky] bigMesh(scale>100, >500m) count=%d"), NBig);
    }

    // ⑤ 所有方向光的方向（判断原版太阳此刻在地平线哪一侧）
    TArray<AActor*> Lights;
    UGameplayStatics::GetAllActorsOfClass(World, ADirectionalLight::StaticClass(), Lights);
    for (AActor* L : Lights)
    {
        if (!IsValid(L))
        {
            continue;
        }
        UDirectionalLightComponent* C = Cast<UDirectionalLightComponent>(
            L->GetComponentByClass(UDirectionalLightComponent::StaticClass()));
        if (!C)
        {
            continue;
        }
        const FVector D = C->GetDirection();
        // 光源"从哪来" = -D；UE 世界坐标 X=东、Y=南 ⇒ srcYaw 0=东 90=南 180=西
        const float SrcYaw = FMath::RadiansToDegrees(FMath::Atan2(-D.Y, -D.X));
        const float SrcElev = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(-D.Z, -1.f, 1.f)));
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPDiagSky] dirLight '%s' intensity=%.3f dir=(%.2f,%.2f,%.2f) srcYaw=%.0f srcElev=%.0f"),
            *L->GetName(), C->Intensity, D.X, D.Y, D.Z, SrcYaw, SrcElev);
    }
}

void USEPEnvironmentSubsystem::ApplyVanillaLighting(UWorld& World)
{
    // 一手证据见 OnWorldBeginPlay 里的大段注释：本工程 r.LightUnits=0（无单位光照），
    // r.DefaultFeature.AutoExposure=0（固定曝光）。所以太阳必须用个位数强度，
    // 而不是 lux 量级的 100000。之前那个 100000 正是 Smart 预览全白、白线看不见的根因。
    int32 NSun = 0, NSky = 0;
    TArray<AActor*> VanillaSuns, VanillaSkies;
    UGameplayStatics::GetAllActorsOfClass(&World, ADirectionalLight::StaticClass(), VanillaSuns);
    for (AActor* L : VanillaSuns)
    {
        UDirectionalLightComponent* C = Cast<UDirectionalLightComponent>(L->GetComponentByClass(UDirectionalLightComponent::StaticClass()));
        if (!C)
        {
            continue;
        }
        C->SetVisibility(true);
        // 注意：这里不强制改 Mobility。地图里（gen_sea_map.py）已经建成 Movable；
        // 运行时给已注册组件改 Mobility 会被引擎拒绝并刷警告，得不偿失。
        if (C->Mobility.GetValue() == EComponentMobility::Movable)
        {
            C->SetIntensity(VanillaSunIntensity);
        }
        const FVector Dir = C->GetDirection();
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPEnv] sun '%s' mob=%d intensity=%.4f (wanted %.4f) visible=%d atmosSun=%d dir=(%.2f,%.2f,%.2f)"),
            *L->GetName(), (int32)C->Mobility.GetValue(), C->Intensity, VanillaSunIntensity,
            C->IsVisible() ? 1 : 0, C->IsUsedAsAtmosphereSunLight() ? 1 : 0,
            Dir.X, Dir.Y, Dir.Z);
        ++NSun;
    }

    UGameplayStatics::GetAllActorsOfClass(&World, ASkyLight::StaticClass(), VanillaSkies);
    for (AActor* S : VanillaSkies)
    {
        USkyLightComponent* SC = Cast<USkyLightComponent>(S->GetComponentByClass(USkyLightComponent::StaticClass()));
        if (!SC)
        {
            continue;
        }
        SC->SetVisibility(true);
        SC->SetRealTimeCaptureEnabled(true);
        SC->SetIntensity(VanillaSkyLightIntensity);
        SC->RecaptureSky();
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPEnv] skylight '%s' mob=%d intensity=%.3f rt=%d visible=%d"),
            *S->GetName(), (int32)SC->Mobility.GetValue(), SC->Intensity,
            SC->bRealTimeCapture ? 1 : 0, SC->IsVisible() ? 1 : 0);
        ++NSky;
    }

    // 把关键 cvar 的真实状态打出来 —— 以后再看就能立刻判断是不是又被别的
    // 东西（DeviceProfile / 其它 mod）改回去了。
    auto CVarInt = [](const TCHAR* Name) -> int32
    {
        if (IConsoleVariable* CV = IConsoleManager::Get().FindConsoleVariable(Name))
        {
            return CV->GetInt();
        }
        return -999;
    };
    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPEnv] lighting: suns=%d skylights=%d | LightUnits=%d AutoExposure=%d "
             "ExtendLumRange=%d CustomDepth=%d"),
        NSun, NSky,
        CVarInt(TEXT("r.LightUnits")),
        CVarInt(TEXT("r.DefaultFeature.AutoExposure")),
        CVarInt(TEXT("r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange")),
        CVarInt(TEXT("r.CustomDepth")));
}

void USEPEnvironmentSubsystem::AttachOutlinePostProcess(UWorld& World)
{
    // 原版的建造全息 / 拆除 / 净空盒白色描边是后处理材质画的：
    // UFGOutlineComponent（SDK Public/FGOutlineComponent.h）负责给目标套描边代理，
    // 最终在屏幕上是 /Game/FactoryGame/PostProcess/Materials/PPI_OutlineHologram
    // 这个后处理材质按 CustomDepth stencil 上色。
    // 原版关卡自带一个 unbound PPV 把它挂在自己身上；我们的空 Level 没有，
    // 所以画面上能建/能拆，但跟原材质完全分不出来。
    // r.CustomDepth 为 3（With Stencil），所以 stencil 通路本身是可用的。
    if (!bAttachOutlinePostProcess)
    {
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEnv] outline PPM disabled by config"));
        return;
    }

    // PPI = Post Process Instance（实例，优先）；PPM = 父材质，兜底。
    static const TCHAR* Candidates[] = {
        TEXT("/Game/FactoryGame/PostProcess/Materials/PPI_OutlineHologram.PPI_OutlineHologram"),
        TEXT("/Game/FactoryGame/PostProcess/Materials/PPM_OutlineHologram.PPM_OutlineHologram"),
    };

    UMaterialInterface* Outline = nullptr;
    for (const TCHAR* Path : Candidates)
    {
        Outline = LoadObject<UMaterialInterface>(nullptr, Path);
        if (Outline)
        {
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEnv] outline PPM loaded: %s"), Path);
            break;
        }
        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPEnv] outline PPM missing: %s"), Path);
    }
    if (!Outline)
    {
        return;
    }

    int32 Attached = 0;
    TArray<AActor*> PPVs;
    UGameplayStatics::GetAllActorsOfClass(&World, APostProcessVolume::StaticClass(), PPVs);
    for (AActor* VA : PPVs)
    {
        APostProcessVolume* V = Cast<APostProcessVolume>(VA);
        if (!V)
        {
            continue;
        }
        FPostProcessSettings& S = V->Settings;

        // ① 把自动曝光相关的 override 全部撤掉。
        // 之前为了让 100000 的太阳不爆白，这里强行改成 histogram + 极端 min/max，
        // 结果 Smart 的 SceneCapture 预览整个糊成白的。现在回到原版：
        // 工程默认 r.DefaultFeature.AutoExposure=0，固定曝光，谁都不 override。
        S.bOverride_AutoExposureMethod        = false;
        S.bOverride_AutoExposureMinBrightness = false;
        S.bOverride_AutoExposureMaxBrightness = false;
        S.bOverride_AutoExposureBias          = false;
        S.bOverride_AutoExposureSpeedUp       = false;
        S.bOverride_AutoExposureSpeedDown     = false;

        // ② 挂描边后处理（幂等：已经挂过就不重复加，避免每次进图叠一层）。
        bool bAlready = false;
        for (const FWeightedBlendable& WB : S.WeightedBlendables.Array)
        {
            if (WB.Object.Get() == Outline)
            {
                bAlready = true;
                break;
            }
        }
        if (!bAlready)
        {
            S.WeightedBlendables.Array.Add(FWeightedBlendable(1.0f, Outline));
        }

        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPEnv] ppv '%s' unbound=%d outlinePPM=%s blendables=%d AE override cleared"),
            *V->GetName(), V->bUnbound ? 1 : 0,
            bAlready ? TEXT("already") : TEXT("added"),
            S.WeightedBlendables.Array.Num());
        ++Attached;
    }

    UE_LOG(LogSEPEnv, Warning,
        TEXT("[SEPEnv] outline post process applied to %d post process volume(s)"), Attached);
}

namespace
{
    /**
     * ★11-30 15:10 整屏发青的**来源审计**。
     * 现状：相机 PP 已 OUT 还原、地图 PPV 权重已清零、雾 0.10、大气 1 倍地球，
     *       画面依然整屏青绿（近处地板像素 #2f746d = 白色 × (0.18,0.42,0.40)）。
     * 上面三条都排除了，说明还有一条常驻通路 —— 最可能是挂在 **unbound 全局 PPV**
     * 上的 `PPI_OutlineHologram` 后处理材质（全息描边，青色，每次进图都挂）。
     * 这个命令把**此刻**所有能染色的东西一次性打全（相机 / 全部 PPV / 天光），
     * 每次调用都重新枚举，运行期新生的体积也能抓到。
     */
    static void SEPTintAudit()
    {
        UWorld* World = GSEPWetWorld.Get();
        if (!World)
        {
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPTint] no world (landmark not initialised yet)"));
            return;
        }

        // ① 玩家相机
        if (APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0))
        {
            if (APawn* P = PC->GetPawn())
            {
                if (UCameraComponent* Cam = P->FindComponentByClass<UCameraComponent>())
                {
                    const FPostProcessSettings& S = Cam->PostProcessSettings;
                    UE_LOG(LogSEPEnv, Warning,
                        TEXT("[SEPTint] cam w=%.2f | tintOv=%d tint=(%.3f,%.3f,%.3f) | ")
                        TEXT("gainOv=%d gain=(%.2f,%.2f,%.2f) | satOv=%d sat=(%.2f,%.2f,%.2f) | blendables=%d"),
                        Cam->PostProcessBlendWeight,
                        S.bOverride_SceneColorTint ? 1 : 0,
                        S.SceneColorTint.R, S.SceneColorTint.G, S.SceneColorTint.B,
                        S.bOverride_ColorGain ? 1 : 0,
                        S.ColorGain.X, S.ColorGain.Y, S.ColorGain.Z,
                        S.bOverride_ColorSaturation ? 1 : 0,
                        S.ColorSaturation.X, S.ColorSaturation.Y, S.ColorSaturation.Z,
                        S.WeightedBlendables.Array.Num());
                    for (const FWeightedBlendable& WB : S.WeightedBlendables.Array)
                    {
                        UE_LOG(LogSEPEnv, Warning, TEXT("[SEPTint]   cam blendable w=%.2f %s"),
                            WB.Weight, WB.Object ? *WB.Object->GetName() : TEXT("null"));
                    }
                }
            }
        }

        // ② 全部后处理体积（重新枚举）
        TArray<AActor*> PPVs;
        UGameplayStatics::GetAllActorsOfClass(World, APostProcessVolume::StaticClass(), PPVs);
        for (AActor* A : PPVs)
        {
            APostProcessVolume* V = Cast<APostProcessVolume>(A);
            if (!V)
            {
                continue;
            }
            const FPostProcessSettings& S = V->Settings;
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPTint] ppv '%s' unbound=%d w=%.2f pri=%.1f | tintOv=%d tint=(%.3f,%.3f,%.3f) | ")
                TEXT("gainOv=%d gain=(%.2f,%.2f,%.2f) | satOv=%d sat=(%.2f,%.2f,%.2f) | blendables=%d"),
                *V->GetName(), V->bUnbound ? 1 : 0, V->BlendWeight, V->Priority,
                S.bOverride_SceneColorTint ? 1 : 0,
                S.SceneColorTint.R, S.SceneColorTint.G, S.SceneColorTint.B,
                S.bOverride_ColorGain ? 1 : 0,
                S.ColorGain.X, S.ColorGain.Y, S.ColorGain.Z,
                S.bOverride_ColorSaturation ? 1 : 0,
                S.ColorSaturation.X, S.ColorSaturation.Y, S.ColorSaturation.Z,
                S.WeightedBlendables.Array.Num());
            for (const FWeightedBlendable& WB : S.WeightedBlendables.Array)
            {
                UE_LOG(LogSEPEnv, Warning, TEXT("[SEPTint]   ppv blendable w=%.2f %s"),
                    WB.Weight, WB.Object ? *WB.Object->GetName() : TEXT("null"));
            }
        }

        // ③ 天光（颜色偏青会整体染色，且不影响天空本身，容易和 PP 混淆）
        TArray<AActor*> SkyLights;
        UGameplayStatics::GetAllActorsOfClass(World, ASkyLight::StaticClass(), SkyLights);
        for (AActor* SA : SkyLights)
        {
            USkyLightComponent* SC = SA ? Cast<USkyLightComponent>(
                SA->GetComponentByClass(USkyLightComponent::StaticClass())) : nullptr;
            if (!SC)
            {
                continue;
            }
            const FLinearColor C = SC->GetLightColor();
            UE_LOG(LogSEPEnv, Warning,
                TEXT("[SEPTint] skylight '%s' intensity=%.3f color=(%.3f,%.3f,%.3f) realtime=%d"),
                *SA->GetName(), SC->Intensity, C.R, C.G, C.B, SC->bRealTimeCapture ? 1 : 0);
        }
    }

    /** 全息描边后处理材质的权重开关（0 = 摘掉，1 = 恢复）。用于现场二分"整屏发青"。 */
    static void SEPSetOutlineWeight(float W)
    {
        UWorld* World = GSEPWetWorld.Get();
        if (!World)
        {
            return;
        }
        int32 Touched = 0;
        TArray<AActor*> PPVs;
        UGameplayStatics::GetAllActorsOfClass(World, APostProcessVolume::StaticClass(), PPVs);
        for (AActor* A : PPVs)
        {
            APostProcessVolume* V = Cast<APostProcessVolume>(A);
            if (!V)
            {
                continue;
            }
            for (FWeightedBlendable& WB : V->Settings.WeightedBlendables.Array)
            {
                UObject* Obj = WB.Object.Get();
                if (Obj && Obj->GetName().Contains(TEXT("OutlineHologram")))
                {
                    WB.Weight = W;
                    ++Touched;
                }
            }
        }
        UE_LOG(LogSEPEnv, Warning,
            TEXT("[SEPTint] outline blendable weight -> %.2f on %d slot(s)"), W, Touched);
    }

    static FAutoConsoleCommand GSepCmdTintAudit(
        TEXT("SEP.TintAudit"),
        TEXT("Dump every tint source now: camera PP, all post process volumes, skylight"),
        FConsoleCommandDelegate::CreateStatic(&SEPTintAudit));

    /** SEP.OceanRefl <refl> [spec] [wave]：现场调海面倒影（星空/云/日月/天气都走这条路）。
     *  0 = 原样（几乎无倒影） / 0.70 = 默认 / 1.2~2 = 夸张（能确认反射通路是否活着）。
     *  例：`SEP.OceanRefl 1.5` → 看反射是否明显变强；`SEP.OceanRefl 0.7 1.0 0.12` 回默认。 */
    static FAutoConsoleCommandWithWorldAndArgs GSepCmdOceanRefl(
        TEXT("SEP.OceanRefl"),
        TEXT("SEP.OceanRefl <refl 0..2> [spec 0..1] [wave 0..0.5] : live-tune ocean reflection (sky/stars/clouds/sun/moon)"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& Args, UWorld* World)
            {
                if (Args.Num() >= 1)
                {
                    GSEPOceanReflAmt = FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 2.f);
                }
                if (Args.Num() >= 2)
                {
                    GSEPOceanSpec = FMath::Clamp(FCString::Atof(*Args[1]), 0.f, 1.f);
                }
                if (Args.Num() >= 3)
                {
                    GSEPOceanWaveAmp = FMath::Clamp(FCString::Atof(*Args[2]), 0.f, 0.5f);
                }
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPOceanRefl] request refl=%.2f spec=%.2f wave=%.3f"),
                    GSEPOceanReflAmt, GSEPOceanSpec, GSEPOceanWaveAmp);
                SEPApplyOceanSurfaceParams(World);
            }));

    /** SEP.OceanTint <r> <g> <b> [fr fg fb]：现场改海面水色 / 远处菲涅尔色（线性 0..1），即时生效。
     *  ★11-30 21:1x ⇒ 颜色不再写死在代码里等重编，给一条能当场试的命令。
     *  默认墨青（蓝分量低于绿），想更黑：`SEP.OceanTint 0.006 0.014 0.013`。 */
    static FAutoConsoleCommandWithWorldAndArgs GSepCmdOceanTint(
        TEXT("SEP.OceanTint"),
        TEXT("SEP.OceanTint <r> <g> <b> [fr fg fb] : live-tune ocean water / fresnel colour (linear 0..1)"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& Args, UWorld* World)
            {
                if (Args.Num() >= 3)
                {
                    GSEPOceanWaterColor = FLinearColor(
                        FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 1.f),
                        FMath::Clamp(FCString::Atof(*Args[1]), 0.f, 1.f),
                        FMath::Clamp(FCString::Atof(*Args[2]), 0.f, 1.f), 1.f);
                }
                if (Args.Num() >= 6)
                {
                    GSEPOceanFresnelColor = FLinearColor(
                        FMath::Clamp(FCString::Atof(*Args[3]), 0.f, 1.f),
                        FMath::Clamp(FCString::Atof(*Args[4]), 0.f, 1.f),
                        FMath::Clamp(FCString::Atof(*Args[5]), 0.f, 1.f), 1.f);
                }
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPOceanTint] water(%.3f,%.3f,%.3f) fresnel(%.3f,%.3f,%.3f)"),
                    GSEPOceanWaterColor.R, GSEPOceanWaterColor.G, GSEPOceanWaterColor.B,
                    GSEPOceanFresnelColor.R, GSEPOceanFresnelColor.G, GSEPOceanFresnelColor.B);
                SEPApplyOceanSurfaceParams(World);
            }));

    /** SEP.PlanarFade <start> <end>：平面反射的接收带宽（uu，1uu=1cm）。
     *  默认 0..40（0.4m）—— 水面 d≈0 满反射、水面下 50uu 的地基恒为 0 ⇒ 地基不会变镜面。
     *  地基又冒出来就把 end 压小（如 `SEP.PlanarFade 0 25`）；想要更远倒影就加大（会拉进地基）。 */
    static FAutoConsoleCommandWithWorldAndArgs GSepCmdPlanarFade(
        TEXT("SEP.PlanarFade"),
        TEXT("SEP.PlanarFade <startUU> <endUU> : planar reflection receive band (default 0 40)"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& Args, UWorld* World)
            {
                if (Args.Num() >= 2)
                {
                    GSEPPlanarFadeStart = FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 5000.f);
                    GSEPPlanarFadeEnd   = FMath::Clamp(FCString::Atof(*Args[1]), 1.f, 5000.f);
                }
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPPlanarFade] fade=%.1f..%.1f uu"), GSEPPlanarFadeStart, GSEPPlanarFadeEnd);
                SEPEnsureOceanPlanarReflection(World, true);
            }));

    /** SEP.PlanarRefl <scale|off> [screenPct] [distortion]：平面反射（真正的星空/云/日月镜像）。
     *  无参 = 打印当前状态并原地重挂；`SEP.PlanarRefl off` 直接关。
     *  例：`SEP.PlanarRefl 200000` 默认；`SEP.PlanarRefl 200000 100 0` 最清晰的死平镜面。 */
    static FAutoConsoleCommandWithWorldAndArgs GSepCmdPlanarRefl(
        TEXT("SEP.PlanarRefl"),
        TEXT("SEP.PlanarRefl <scale|off> [screenPct 25..100] [distortion 0..1000] : ocean planar reflection"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& Args, UWorld* World)
            {
                if (Args.Num() >= 1)
                {
                    if (Args[0].Equals(TEXT("off"), ESearchCase::IgnoreCase)
                        || FCString::Atof(*Args[0]) <= 0.0)
                    {
                        GSEPPlanarEnabled = false;
                    }
                    else
                    {
                        GSEPPlanarEnabled = true;
                        GSEPPlanarExtent = FMath::Clamp(FCString::Atof(*Args[0]), 100.f, 2000000.f);
                    }
                }
                if (Args.Num() >= 2)
                {
                    GSEPPlanarScreenPct = FMath::Clamp(FCString::Atoi(*Args[1]), 25, 100);
                }
                if (Args.Num() >= 3)
                {
                    GSEPPlanarDistortion = FMath::Clamp(FCString::Atof(*Args[2]), 0.f, 1000.f);
                }
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPPlanarRefl] request on=%d scale=%.0f screen=%d distort=%.0f"),
                    GSEPPlanarEnabled ? 1 : 0, GSEPPlanarExtent,
                    GSEPPlanarScreenPct, GSEPPlanarDistortion);
                SEPEnsureOceanPlanarReflection(World, true);
            }));

    /** SEP.FogFalloff <v>：雾的高度衰减。0.15=地图原值（高空一层雾），1.2=SEP 默认（高空干净）。 */
    static FAutoConsoleCommandWithWorldAndArgs GSepCmdFogFalloff(
        TEXT("SEP.FogFalloff"),
        TEXT("SEP.FogFalloff <0..2> : ExponentialHeightFog height falloff (0.15 map default, 1.2 SEP default)"),
        FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(
            [](const TArray<FString>& Args, UWorld* World)
            {
                if (Args.Num() >= 1)
                {
                    GSEPFogHeightFalloff = FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 2.f);
                }
                UE_LOG(LogSEPEnv, Warning,
                    TEXT("[SEPFogWx] FogHeightFalloff request = %.3f (0.15 = map default haze, 1.2 = clear altitude)"),
                    GSEPFogHeightFalloff);
                SEPApplyFog(World, 1.f);
            }));

    static FAutoConsoleCommand GSepCmdOutlinePP(
        TEXT("SEP.OutlinePP"),
        TEXT("SEP.OutlinePP <0|1> : hologram outline post process material weight on all volumes"),
        FConsoleCommandWithArgsDelegate::CreateStatic([](const TArray<FString>& Args)
        {
            SEPSetOutlineWeight(Args.Num() >= 1 ? FMath::Clamp(FCString::Atof(*Args[0]), 0.f, 1.f) : 0.f);
        }));

    static FAutoConsoleCommand GSepCmdPPVOff(
        TEXT("SEP.PPVOff"),
        TEXT("Zero BlendWeight on every post process volume (fresh enum) -- bisect 'whole screen tinted'"),
        FConsoleCommandDelegate::CreateStatic([]()
        {
            UWorld* World = GSEPWetWorld.Get();
            if (!World)
            {
                return;
            }
            TArray<AActor*> PPVs;
            UGameplayStatics::GetAllActorsOfClass(World, APostProcessVolume::StaticClass(), PPVs);
            int32 N = 0;
            for (AActor* A : PPVs)
            {
                if (APostProcessVolume* V = Cast<APostProcessVolume>(A))
                {
                    V->BlendWeight = 0.f;
                    ++N;
                }
            }
            UE_LOG(LogSEPEnv, Warning, TEXT("[SEPTint] all ppv BlendWeight -> 0 (%d volume(s))"), N);
        }));
}
