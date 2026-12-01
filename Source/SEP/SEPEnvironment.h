#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "GameFramework/PhysicsVolume.h"   // APhysicsVolume (real water body)
#include "SEPEnvironment.generated.h"

/** SEP 环境诊断专用的类别，输出到 FactoryGame.log。 */
DECLARE_LOG_CATEGORY_EXTERN(LogSEPEnv, Log, All);

/**
 * SEP 世界环境控制器（UE 按世界自动实例化）。
 *
 * 对爬升到 15km 高度上限以上的玩家角色持续扣血 —— 对应原版
 * "爬太高"行为。昼夜暂固定为静态白天；本子系统只负责高度上限扣血。
 *
 * 只在 SEP 海图生效：当存在带 "SEPEnvSun" 标签的 actor（gen_sea_map.py
 * 打上去的太阳）时才激活，其它世界是空操作。标签查找放在
 * OnWorldBeginPlay（关卡 actor 都已生成），不放在 Initialize
 * （那里 actor 加载顺序不保证）。
 */
UCLASS()
class USEPEnvironmentSubsystem : public UWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;
    virtual void Deinitialize() override;

    /** 角色在 CeilingHeightUU 以上时每 0.3 秒受到的伤害。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float AltitudeDamagePerTick = 8.f;

    /** 高度上限（uu）。15 km == 1,500,000 uu（1 m == 100 uu）。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float CeilingHeightUU = 1500000.f;

    /** Damage applied every 0.3 s while below FloorHeightUU. 0 = disabled (判定/仍在). */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float DepthDamagePerTick = 0.f;

    /** 深度扣血阈值（uu）。-100 m == -10,000 uu（1 m == 100 uu）。
 *
 * 定：海平面（0）以下 100m 开始持续扣血。
 * 海床顶面在 -200m（SeabedTopUU），所以潜到海床会一直待在扣血区里 ——
 * 深海是危险区，要快速上浮。若想让海床本身安全，把本值调到 -200m 以下
 * （如 -25000 = 海床下 50m）即可。
 * 注：本图原版没有地形 KillZ，掉出 8x8km 实心板边缘仍会无限下坠，
 * 但本阈值已远低于海床，掉出板子照样持续扣血。
 */
    // 绝对高度已整体 +1km，与 gen_sea_map.py 的 Z_OFFSET_M=1000 同口径；下面几个常量要一起改。
    UPROPERTY(EditAnywhere, Category = "SEP")
    float FloorHeightUU = 90000.f;   // 原 -10000（海面下100m）

    /** 出生平台半宽（uu）。5 x 5 块 8 m 地基 => 20 m == 2000 uu。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float PlatformHalfWidthUU = 2000.f;

    /** 海面高度（uu）。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float SeaSurfaceUU = 100000.f;

    /** 海床底面（uu）（= SeabedTopUU - SeabedThickUU），与 gen_sea_map.py 一致。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float SeaFloorUU = 30000.f;

    /**
 * 海床顶面高度（uu）（-200 m == -20000 uu），与 gen_sea_map.py 的 SEP_SeabedSolid 顶面一致。
 * 定：海底深度从 6000m 调到 200m，能看见底。
 * 运行时碰撞盒范围 [SeabedTopUU - SeabedThickUU .. SeabedTopUU]（顶面 = SeabedTopUU）。
 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float SeabedTopUU = 80000.f;   // +1km（原 -20000）

    /** 海床板厚度（uu）（500 m == 50000 uu）。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float SeabedThickUU = 50000.f;

    /** 海床板半宽（uu）。8 km == 800000 uu，与 gen_sea_map.py 一致。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float SeabedHalfExtentUU = 800000.f;

    /** 玩家在水下按住跳跃时的上浮速度（uu/s）。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float SwimUpSpeedUU = 800.f;

    /** 水体水平半宽（uu）。20 km 覆盖整个可玩海域。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float WaterHalfExtentUU = 2000000.f;

    /**
 * 太阳强度（**无单位**，不是 lux）。
 *
 * 一手证据：probe_sun_curves.py -> probe_sun.log
 * r.LightUnits = 0 -> 本工程用无单位光照
 * r.DefaultFeature.AutoExposure = 0 -> 固定曝光，没有眼睛适应
 * 所以强度必须是个位数。之前地图里写 100000（lux 量级）在无单位体系里
 * 相当于比原版亮几万倍，是Smart 预览白茫茫白色碰撞箱白线看不见的根因。
 * 3.14159 是 UE 方向光的经典日光基准值，也落在原版白天的量级上。
 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float VanillaSunIntensity = 3.14159f;

    /** 天光强度（同样是无单位）。原版白天大约 1.0。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    float VanillaSkyLightIntensity = 1.0f;

    /** 是否给 PPV 挂原版描边后处理材质（建造全息 / 拆除 / 净空盒白线）。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    bool bAttachOutlinePostProcess = true;

    /** 是否给地图补一个真正的原版 AFGWaterVolume（抽水站的前置条件）。 */
    UPROPERTY(EditAnywhere, Category = "SEP")
    bool bCreateVanillaWaterVolume = true;

private:
    FTimerHandle UpdateTimer;
    bool bIsSEPMap = false;
    bool bLoggedDepthDamage = false;        // one-shot log so the floor damage is diagnosable
    bool bSkyAtmosphereWasEnabled = false;  // r.SkyAtmosphere pre-SEP state
    bool bSkyLightingWasEnabled = false;    // SkyLighting show-flag pre-SEP state

    void Update();

    /**
 * 把地图光照拉回原版的无单位 + 固定曝光体系。
 *
 * 见 VanillaSunIntensity 的注释：本工程 r.LightUnits=0、AutoExposure=0，
 * 所以太阳/天光必须是单位数强度，绝不能用 lux 量级的 100000。
 */
    void ApplyVanillaLighting(UWorld& World);

    /**
 * 给地图的 PostProcessVolume 挂原版描边后处理材质 PPI_OutlineHologram，
 * 并撤掉之前强行塞进去的自动曝光 override。
 *
 * 这是原版建造全息 / 拆除高亮 / 净空盒（可以对齐的碰撞箱）白色线框的可视化载体：
 * UFGOutlineComponent 负责生成描边代理，屏幕上的白线由这个后处理材质按
 * CustomDepth stencil 画出来（r.CustomDepth = 3，通路可用）。
 */
    void AttachOutlinePostProcess(UWorld& World);

    /**
 * 在出生平台四周生成四道隐形墙。
 *
 * 只挡载具：先把所有通道设 Ignore，再把
 * ECC_Vehicle / VehicleWheelQuery（GameTraceChannel7）/ RailroadVehicle
 * （GameTraceChannel11）设 Block。
 * 玩家、物品、投射物以及建造/拆除的射线都直接穿过。
 *
 * 在运行时创建而不是放在关卡里：关卡 StaticMeshActor 上设的自定义碰撞
 * 响应不会在 .umap 序列化后保留 —— 读档后读回 BlockAll。
 */
    void CreateVehicleAirWalls(UWorld& World);

    /**
 * 生成一块巨大的物理盒作为海床（8 km x 8 km x 500 m，顶面在 -200 m）。
 *
 * 与 CreateVehicleAirWalls 同理：关卡 StaticMeshActor（gen_sea_map.py 的
 * SEP_SeabedSolid）的碰撞在 .umap 序列化后不保留，玩家运行时会穿过去。
 * 运行时生成的 UBoxComponent + QueryAndPhysics + 全 Block 响应保证有效
 * 。
 */
    void CreateSeabedSolid(UWorld& World);

    /**
 * 生成"真水"体：一个无 brush 的 APhysicsVolume，bWaterVolume=true。
 *
 * 为什么不用 brush：引擎 USceneComponent::UpdatePhysicsVolume 只通过
 * 碰撞重叠查询找体积，没有 brush 几何的体积永远不会被自动拾取。所以我们
 * 手动驱动 —— 玩家根组件关掉自动体积更新，玩家进出 0 .. -60 m 区间时
 * 我们自己调 SetPhysicsVolume()。这会触发
 * UCharacterMovementComponent::PhysicsVolumeChanged ->
 * SetMovementMode(MOVE_Swimming)，即原版游泳（动画、阻尼、出水跳跃），
 * 不需要自定义动画。
 */
    void CreateWaterVolume(UWorld& World);

    /**
 * 生成一个**真正的原版 `AFGWaterVolume`**，并给它补一个真实碰撞体。
 *
 * 为什么必须用原版类：原版抽水站（`AFGBuildableWaterPump` / `AFGWaterPumpHologram`）
 * 认的水源就是 `AFGWaterVolume` —— 它实现了 `IFGExtractableResourceInterface`
 * （见 SDK `Public/FGWaterVolume.h`），并有 `mCanPlaceExtractor`。
 * 我们之前只有一张平面 + 一个手搓的无 brush `APhysicsVolume`，
 * 所以抽水站判定不过、直接放不了。
 *
 * 为什么还要自己补碰撞体：`AVolume` 的判定范围来自 brush，而 brush(UModel)
 * 在运行时造不出来；不补的话建造枪的 trace 打不到这个体积，抽水站依旧放不了。
 * 这里挂一个薄盒（顶面贴海平面），只对 BuildGun 通道 Block ——
 * 等价于原版水面不能被建造穿透的行为，同时不影响玩家游泳。
 */
    void CreateVanillaWaterVolume(UWorld& World);

    void UpdateWaterState(APawn* Pawn);

    /**
 * 修海面能放任意建筑：按**当前手持全息图**动态开关水面盒的
 * BuildGun 通道。场上存在抽水站全息图（AFGWaterPumpHologram 及子类）时放行
 * 命中（水泵吸附水体用）；其余建筑一律 Ignore —— 建造枪射线穿过水面打到
 * -200m 海底，海面红屏放不了，海底照常可建。
 */
    void RefreshWaterSurfaceBox();

    /** 全息图生成监听：抽水站全息图出现时即时放行，不等 0.1 s 轮询。 */
    void OnActorSpawnedForWaterBox(AActor* Actor);

    UPROPERTY()
    TObjectPtr<APhysicsVolume> WaterVolume;

    /** 原版 AFGWaterVolume（抽水站的水源 / 水下后处理载体）。 */
    UPROPERTY()
    TObjectPtr<class AFGWaterVolume> VanillaWaterVolume;

    /** 水面碰撞盒（缓存成员，BuildGun 通道按手持全息图动态开关）。 */
    UPROPERTY()
    TObjectPtr<class UBoxComponent> WaterSurfaceBox;

    /** 水面盒当前是否处于 Block BuildGun 状态（true = 抽水站全息图在场上）。 */
    bool bSurfaceBoxBlocksBuildGun = false;

    /** 实时高度/深度显示控件（，测试用）。 */
    UPROPERTY(Transient)
    TObjectPtr<class USEPSepAltitudeWidget> AltitudeWidget;

    bool bPawnWasInWater = false;
};
